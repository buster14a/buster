// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 shared O(k) parallel-copy & rematerialization edge resolver (#5520, #5523 Opt-2.3).
// Resolves arbitrary simultaneous { dst_loc := src_loc } assignments across GPR, XMM, K-mask, and spill slots:
//   - Drains acyclic chains via ready queue (O(k)).
//   - Breaks pure GPR cycles with XCHG (zero scratch registers).
//   - Breaks XMM/K/slot cycles via free register or dedicated emergency scratch_slot.
//   - Emits rematerializable constants/frame-addrs last (zero clobber of pending sources).
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>

typedef struct WfB2ParCopy WfB2ParCopy;
struct WfB2ParCopy
{
    uint32_t dst_loc;    // 0..39 phys reg, 40+slot for spill slot
    uint32_t src_loc;    // 0..39 phys reg, 40+slot for spill slot, UINT32_MAX = remat
    uint32_t dst_val;    // SSA value ID expected by succ
    uint32_t src_val;    // SSA value ID currently held at src_loc (expected_v)
    uint8_t width;
    uint8_t rclass;
    uint8_t done;
    uint8_t pad0;
};

typedef struct WfB2MopBuf WfB2MopBuf;
struct WfB2MopBuf
{
    WfOptPhysMop* mops;
    WfOptPhysCert* certs; // NULL when !record_certs
    uint32_t count;
    uint32_t cap;
    bool oom;
};

static inline void wf_b2_emit_pmop(WfB2MopBuf* buf, WfOptPhysMop pm, WfOptPhysCert pc)
{
    if (!buf->oom)
    {
        if (buf->count < buf->cap)
        {
            buf->mops[buf->count] = pm;
            if (buf->certs != NULL)
            {
                buf->certs[buf->count] = pc;
            }
            buf->count += 1u;
        }
        else
        {
            buf->oom = true;
        }
    }
}

static inline int32_t wf_b2_slot_disp(uint16_t slot, uint32_t static_alloca_bytes)
{
    // Frame layout: [rbp - 8 .. -static_alloca_bytes] for static allocas, followed by 16-byte aligned spill slots.
    const uint32_t base = (static_alloca_bytes + 15u) & ~15u;
    return -(int32_t)(base + ((uint32_t)slot + 1u) * 16u);
}

static __attribute__((noinline)) void wf_b2_emit_remat_to_reg(WfB2MopBuf* buf, const WfOptFunc* fn,
                                                              const uint32_t* alloca_off, uint32_t val,
                                    uint8_t dst_reg, bool is_edge)
{
    const WfOptInst* const ins = &fn->insts[val];
    const WfOptInstAux* const aux = &fn->aux[val];
    const uint8_t eflag = is_edge ? BUSTER_WF_PMOP_F_EDGE_MOVE : 0u;
    WfOptPhysMop pm;
    WfOptPhysCert pc;
    memset(&pm, 0, sizeof(pm));
    memset(&pc, 0, sizeof(pc));
    pm.width = wf_b2_type_width(ins->ty);
    pm.dst_reg = dst_reg;
    pm.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
    pc.dst_val = val;
    pc.src0_val = BUSTER_WF_IR_VAL_NONE;
    pc.src1_val = BUSTER_WF_IR_VAL_NONE;
    pc.slot = BUSTER_WF_B2_SLOT_NONE;
    pc.kind = WF_CERT_REMAT;

    if (ins->op == WF_IR_OP_ICONST)
    {
        if (wf_b2_fits_i32(aux->imm_u64))
        {
            pm.op = WF_MOP2_MOV_RI32;
            pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_IMM | eflag);
            pm.imm32 = (int32_t)(int64_t)aux->imm_u64;
            pm.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(pm.imm32));
        }
        else
        {
            pm.op = WF_MOP2_MOV_RI64;
            pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_IMM | eflag);
            pm.disp = (int32_t)(uint32_t)(aux->imm_u64 & UINT64_C(0xFFFFFFFF));
            pm.imm32 = (int32_t)(uint32_t)(aux->imm_u64 >> 32);
        }
    }
    else if (ins->op == WF_IR_OP_FCONST)
    {
        pm.op = WF_MOP2_MOV_FCONST;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_IMM | eflag);
        pm.disp = (int32_t)(uint32_t)(aux->imm_u64 & UINT64_C(0xFFFFFFFF));
        pm.imm32 = (int32_t)(uint32_t)(aux->imm_u64 >> 32);
    }
    else if (ins->op == WF_IR_OP_SYMADDR || ins->op == WF_IR_OP_BLOCKADDR)
    {
        pm.op = WF_MOP2_LEA_RIP;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP | eflag);
        pm.imm32 = (int32_t)wf_ir_aux_lo(aux->imm_u64);
    }
    else if (ins->op == WF_IR_OP_ALLOCA)
    {
        pm.op = WF_MOP2_LEA_FRAME;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | eflag);
        pm.disp = -(int32_t)alloca_off[val];
    }
    else
    {
        pm.op = WF_MOP2_MOV_UNDEF;
        pm.flags = eflag;
    }
    wf_b2_emit_pmop(buf, pm, pc);
}

// Outlined cold slot-to-slot edge move (only reached from cold parallel-edge resolution; keeps hot single-move path tiny!).
static __attribute__((noinline, cold)) void wf_b2_emit_edge_move_slot_to_slot(WfB2MopBuf* buf, uint32_t dst_loc,
                                                                              uint32_t src_loc, uint32_t dst_val,
                                                                              uint32_t src_val, uint8_t width,
                                                                              uint8_t rclass,
                                                                              uint32_t static_alloca_bytes,
                                                                              uint16_t scratch_slot,
                                                                              uint64_t live_reg_mask)
{
    // Slot-to-slot move: use a free register in rclass if available, else save/restore a temp reg to scratch_slot+1.
    const uint16_t src_s = (uint16_t)(src_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
    const uint16_t dst_s = (uint16_t)(dst_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
    const uint16_t save_s = (uint16_t)(scratch_slot + 1u);
    uint8_t tmp_r = BUSTER_WF_B2_REG_NONE;
    const uint32_t base_r = rclass == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_BASE
                                                   : (rclass == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
    const uint16_t amask = rclass == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                                  : (rclass == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK
                                                                          : BUSTER_WF_B2_GPR_ALLOC_MASK);
    const uint16_t busy = (uint16_t)((live_reg_mask >> base_r) & 0xFFFFu);
    const uint16_t free_m = (uint16_t)(amask & (uint16_t)(~busy));
    bool need_save = false;
    if (free_m != 0u)
    {
        tmp_r = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)free_m));
    }
    else
    {
        tmp_r = rclass == WF_B2_RC_XMM ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + 15u)
                                       : (rclass == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 7u)
                                                               : (uint8_t)BUSTER_WF_B2_GPR_R11);
        need_save = true;
    }
    if (need_save)
    {
        WfOptPhysMop sp;
        WfOptPhysCert sc;
        memset(&sp, 0, sizeof(sp));
        memset(&sc, 0, sizeof(sc));
        sp.op = WF_MOP2_SPILL_STORE;
        sp.width = width < 8u ? 8u : width;
        sp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_SPILL_STORE |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        sp.dst_reg = BUSTER_WF_B2_REG_NONE;
        sp.src0_reg = tmp_r;
        sp.src1_reg = BUSTER_WF_B2_REG_NONE;
        sp.idx_reg = BUSTER_WF_B2_REG_NONE;
        sp.disp = wf_b2_slot_disp(save_s, static_alloca_bytes);
        sc.slot = save_s;
        sc.kind = WF_CERT_SCRATCH_SAVE;
        wf_b2_emit_pmop(buf, sp, sc);
    }
    {
        WfOptPhysMop lp;
        WfOptPhysCert lc;
        memset(&lp, 0, sizeof(lp));
        memset(&lc, 0, sizeof(lc));
        lp.op = WF_MOP2_RELOAD_LOAD;
        lp.width = width;
        lp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        lp.dst_reg = tmp_r;
        lp.src0_reg = BUSTER_WF_B2_REG_NONE;
        lp.src1_reg = BUSTER_WF_B2_REG_NONE;
        lp.idx_reg = BUSTER_WF_B2_REG_NONE;
        lp.disp = wf_b2_slot_disp(src_s, static_alloca_bytes);
        lc.dst_val = src_val;
        lc.src0_val = BUSTER_WF_IR_VAL_NONE;
        lc.src1_val = BUSTER_WF_IR_VAL_NONE;
        lc.slot = src_s;
        lc.kind = WF_CERT_RELOAD_LOAD;
        wf_b2_emit_pmop(buf, lp, lc);

        WfOptPhysMop stp;
        WfOptPhysCert stc;
        memset(&stp, 0, sizeof(stp));
        memset(&stc, 0, sizeof(stc));
        stp.op = WF_MOP2_SPILL_STORE;
        stp.width = width;
        stp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_SPILL_STORE |
                              BUSTER_WF_PMOP_F_EDGE_MOVE);
        stp.dst_reg = BUSTER_WF_B2_REG_NONE;
        stp.src0_reg = tmp_r;
        stp.src1_reg = BUSTER_WF_B2_REG_NONE;
        stp.idx_reg = BUSTER_WF_B2_REG_NONE;
        stp.disp = wf_b2_slot_disp(dst_s, static_alloca_bytes);
        stc.dst_val = dst_val;
        stc.src0_val = src_val;
        stc.src1_val = BUSTER_WF_IR_VAL_NONE;
        stc.slot = dst_s;
        stc.kind = WF_CERT_SPILL_STORE;
        wf_b2_emit_pmop(buf, stp, stc);
    }
    if (need_save)
    {
        WfOptPhysMop rp;
        WfOptPhysCert rc;
        memset(&rp, 0, sizeof(rp));
        memset(&rc, 0, sizeof(rc));
        rp.op = WF_MOP2_RELOAD_LOAD;
        rp.width = width < 8u ? 8u : width;
        rp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        rp.dst_reg = tmp_r;
        rp.src0_reg = BUSTER_WF_B2_REG_NONE;
        rp.src1_reg = BUSTER_WF_B2_REG_NONE;
        rp.idx_reg = BUSTER_WF_B2_REG_NONE;
        rp.disp = wf_b2_slot_disp(save_s, static_alloca_bytes);
        rc.slot = save_s;
        rc.kind = WF_CERT_SCRATCH_RESTORE;
        wf_b2_emit_pmop(buf, rp, rc);
    }
}

static void wf_b2_emit_edge_move_single(WfB2MopBuf* buf, uint32_t dst_loc, uint32_t src_loc, uint32_t dst_val,
                                        uint32_t src_val, uint8_t width, uint8_t rclass, uint32_t static_alloca_bytes,
                                        uint16_t scratch_slot, uint64_t live_reg_mask)
{
    WfOptPhysMop pm;
    WfOptPhysCert pc;
    memset(&pm, 0, sizeof(pm));
    memset(&pc, 0, sizeof(pc));
    pm.width = width;
    pm.dst_reg = BUSTER_WF_B2_REG_NONE;
    pm.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
    pc.dst_val = dst_val;
    pc.src0_val = src_val;
    pc.src1_val = BUSTER_WF_IR_VAL_NONE;
    pc.slot = BUSTER_WF_B2_SLOT_NONE;

    if (dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT && src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        pm.op = WF_MOP2_MOV_RR;
        pm.flags = BUSTER_WF_PMOP_F_EDGE_MOVE;
        pm.dst_reg = (uint8_t)dst_loc;
        pm.src0_reg = (uint8_t)src_loc;
        pc.kind = WF_CERT_COPY_RR;
        wf_b2_emit_pmop(buf, pm, pc);
    }
    else if (dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT && src_loc >= BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        const uint16_t s = (uint16_t)(src_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
        pm.op = WF_MOP2_RELOAD_LOAD;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        pm.dst_reg = (uint8_t)dst_loc;
        pm.disp = wf_b2_slot_disp(s, static_alloca_bytes);
        pc.slot = s;
        pc.dst_val = src_val;
        pc.kind = WF_CERT_RELOAD_LOAD;
        wf_b2_emit_pmop(buf, pm, pc);
    }
    else if (dst_loc >= BUSTER_WF_B2_PHYS_REG_COUNT && src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        const uint16_t s = (uint16_t)(dst_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
        pm.op = WF_MOP2_SPILL_STORE;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_SPILL_STORE |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        pm.src0_reg = (uint8_t)src_loc;
        pm.disp = wf_b2_slot_disp(s, static_alloca_bytes);
        pc.slot = s;
        pc.src0_val = src_val;
        pc.kind = WF_CERT_SPILL_STORE;
        wf_b2_emit_pmop(buf, pm, pc);
    }
    else
    {
        wf_b2_emit_edge_move_slot_to_slot(buf, dst_loc, src_loc, dst_val, src_val, width, rclass, static_alloca_bytes,
                                          scratch_slot, live_reg_mask);
    }
}

// Resolve parallel copies[0..nc) + remats[0..nr) on one CFG edge in O(nc + nr).
// All copies[].dst_loc are distinct and != src_loc.
static __attribute__((noinline, cold)) void wf_b2_resolve_parallel_edge(WfOptIrArena* scratch, WfB2MopBuf* buf,
                                                                  const WfOptFunc* fn,
                                        const uint32_t* alloca_off, WfB2ParCopy* copies, uint32_t nc,
                                        const WfB2ParCopy* remats, uint32_t nr, uint32_t total_locs,
                                        uint32_t static_alloca_bytes, uint16_t scratch_slot, uint64_t succ_live_reg_mask)
{
    const size_t saved = scratch->used;
    const uint32_t loc_cap = total_locs + 2u;
    if (nc > 0u)
    {
        uint32_t* const src_ref = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)loc_cap * sizeof(uint32_t), 64u);
        uint32_t* const dst_owner = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)loc_cap * sizeof(uint32_t), 64u);
        uint32_t* const ready = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(nc * 2u + 4u) * sizeof(uint32_t), 64u);
        if (src_ref != NULL && dst_owner != NULL && ready != NULL)
        {
            memset(dst_owner, 0xFF, (size_t)loc_cap * sizeof(uint32_t));
            uint64_t live_rmask = succ_live_reg_mask;
            for (uint32_t i = 0u; i < nc; i += 1u)
            {
                copies[i].done = 0u;
                src_ref[copies[i].src_loc] += 1u;
                dst_owner[copies[i].dst_loc] = i;
                if (copies[i].src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    live_rmask |= (UINT64_C(1) << copies[i].src_loc);
                }
                if (copies[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    live_rmask |= (UINT64_C(1) << copies[i].dst_loc);
                }
            }
            uint32_t rhead = 0u;
            uint32_t rtail = 0u;
            for (uint32_t i = 0u; i < nc; i += 1u)
            {
                if (src_ref[copies[i].dst_loc] == 0u)
                {
                    ready[rtail] = i;
                    rtail += 1u;
                }
            }

            uint32_t remaining = nc;
            uint32_t scan_idx = 0u;
            while (remaining > 0u && !buf->oom)
            {
                while (rhead < rtail && !buf->oom)
                {
                    const uint32_t ci = ready[rhead];
                    rhead += 1u;
                    if (copies[ci].done != 0u)
                    {
                        continue;
                    }
                    const uint32_t d = copies[ci].dst_loc;
                    const uint32_t s = copies[ci].src_loc;
                    if (d != s)
                    {
                        wf_b2_emit_edge_move_single(buf, d, s, copies[ci].dst_val, copies[ci].src_val, copies[ci].width,
                                                    copies[ci].rclass, static_alloca_bytes, scratch_slot, live_rmask);
                    }
                    copies[ci].done = 1u;
                    dst_owner[d] = UINT32_MAX;
                    remaining -= 1u;
                    if (src_ref[s] > 0u)
                    {
                        src_ref[s] -= 1u;
                        if (src_ref[s] == 0u && dst_owner[s] != UINT32_MAX)
                        {
                            ready[rtail] = dst_owner[s];
                            rtail += 1u;
                        }
                    }
                }
                if (remaining == 0u || buf->oom)
                {
                    break;
                }
                // Residual graph is a pure union of disjoint cycles (every remaining dst has src_ref == 1).
                while (scan_idx < nc && copies[scan_idx].done != 0u)
                {
                    scan_idx += 1u;
                }
                if (scan_idx >= nc)
                {
                    break;
                }
                const uint32_t ci = scan_idx;
                const uint32_t d = copies[ci].dst_loc;
                const uint32_t s = copies[ci].src_loc;
                // Find the unique pending copy reading from d.
                uint32_t reader = UINT32_MAX;
                for (uint32_t k = 0u; k < nc; k += 1u)
                {
                    if (copies[k].done == 0u && copies[k].src_loc == d)
                    {
                        reader = k;
                        break;
                    }
                }
                if (d < 16u && s < 16u && reader != UINT32_MAX)
                {
                    // Pure GPR swap step: XCHG d, s finishes ci and redirects reader's source from d -> s!
                    WfOptPhysMop xp;
                    WfOptPhysCert xc;
                    memset(&xp, 0, sizeof(xp));
                    memset(&xc, 0, sizeof(xc));
                    xp.op = WF_MOP2_XCHG_RR;
                    xp.width = 8u;
                    xp.flags = BUSTER_WF_PMOP_F_EDGE_MOVE;
                    xp.dst_reg = (uint8_t)d;
                    xp.src0_reg = (uint8_t)s;
                    xp.src1_reg = BUSTER_WF_B2_REG_NONE;
                    xp.idx_reg = BUSTER_WF_B2_REG_NONE;
                    xc.kind = WF_CERT_XCHG_RR;
                    wf_b2_emit_pmop(buf, xp, xc);

                    copies[ci].done = 1u;
                    dst_owner[d] = UINT32_MAX;
                    remaining -= 1u;
                    src_ref[d] = 0u;
                    // reader used to read d; after XCHG d,s, that value is now in s!
                    copies[reader].src_loc = s;
                    if (copies[reader].dst_loc == s)
                    {
                        copies[reader].done = 1u;
                        dst_owner[s] = UINT32_MAX;
                        remaining -= 1u;
                        src_ref[s] = 0u;
                    }
                    else
                    {
                        // src_ref[s] stays 1 (ci stopped reading s, reader started reading s)
                        if (src_ref[copies[reader].dst_loc] == 0u)
                        {
                            ready[rtail] = reader;
                            rtail += 1u;
                        }
                    }
                }
                else if (reader != UINT32_MAX)
                {
                    // XMM / K / slot cycle: save d -> scratch_slot (or free reg), redirect reader -> temp, drain cycle!
                    const uint32_t temp_loc = (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + (uint32_t)scratch_slot;
                    wf_b2_emit_edge_move_single(buf, temp_loc, d, copies[reader].src_val, copies[reader].src_val,
                                                copies[reader].width, copies[reader].rclass, static_alloca_bytes,
                                                scratch_slot, live_rmask);
                    copies[reader].src_loc = temp_loc;
                    src_ref[temp_loc] += 1u;
                    src_ref[d] = 0u;
                    ready[rtail] = ci;
                    rtail += 1u;
                }
                else
                {
                    // Defensive break if degenerate self-loop
                    copies[ci].done = 1u;
                    remaining -= 1u;
                }
            }
        }
        else
        {
            buf->oom = true;
        }
    }

    // Emit rematerializable constants / frame addrs AFTER all reg/slot reads have completed!
    uint64_t rlive = succ_live_reg_mask;
    for (uint32_t i = 0u; i < nr && !buf->oom; i += 1u)
    {
        if (remats[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            rlive |= (UINT64_C(1) << remats[i].dst_loc);
        }
    }
    for (uint32_t i = 0u; i < nr && !buf->oom; i += 1u)
    {
        const uint32_t d = remats[i].dst_loc;
        const uint32_t v = remats[i].src_val;
        if (d < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            wf_b2_emit_remat_to_reg(buf, fn, alloca_off, v, (uint8_t)d, true);
        }
        else
        {
            const uint16_t ds = (uint16_t)(d - BUSTER_WF_B2_PHYS_REG_COUNT);
            const uint8_t rc = remats[i].rclass;
            const uint32_t base_r = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_BASE
                                                       : (rc == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
            const uint16_t amask = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                                      : (rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK
                                                                          : BUSTER_WF_B2_GPR_ALLOC_MASK);
            const uint16_t busy = (uint16_t)((rlive >> base_r) & 0xFFFFu);
            const uint16_t free_m = (uint16_t)(amask & (uint16_t)(~busy));
            uint8_t tmp_r = BUSTER_WF_B2_GPR_R11;
            bool need_save = false;
            if (free_m != 0u)
            {
                tmp_r = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)free_m));
            }
            else
            {
                tmp_r = rc == WF_B2_RC_XMM ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + 15u)
                                           : (rc == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 7u)
                                                               : (uint8_t)BUSTER_WF_B2_GPR_R11);
                need_save = true;
            }
            if (need_save)
            {
                WfOptPhysMop sp;
                WfOptPhysCert sc;
                memset(&sp, 0, sizeof(sp));
                memset(&sc, 0, sizeof(sc));
                sp.op = WF_MOP2_SPILL_STORE;
                sp.width = remats[i].width < 8u ? 8u : remats[i].width;
                sp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                     BUSTER_WF_PMOP_F_SPILL_STORE | BUSTER_WF_PMOP_F_EDGE_MOVE);
                sp.dst_reg = BUSTER_WF_B2_REG_NONE;
                sp.src0_reg = tmp_r;
                sp.src1_reg = BUSTER_WF_B2_REG_NONE;
                sp.idx_reg = BUSTER_WF_B2_REG_NONE;
                sp.disp = wf_b2_slot_disp(scratch_slot, static_alloca_bytes);
                sc.slot = scratch_slot;
                sc.kind = WF_CERT_SCRATCH_SAVE;
                wf_b2_emit_pmop(buf, sp, sc);
            }
            wf_b2_emit_remat_to_reg(buf, fn, alloca_off, v, tmp_r, true);
            wf_b2_emit_edge_move_single(buf, (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + ds, tmp_r, remats[i].dst_val, v,
                                        remats[i].width, rc, static_alloca_bytes, scratch_slot, rlive);
            if (need_save)
            {
                WfOptPhysMop rp;
                WfOptPhysCert rc2;
                memset(&rp, 0, sizeof(rp));
                memset(&rc2, 0, sizeof(rc2));
                rp.op = WF_MOP2_RELOAD_LOAD;
                rp.width = remats[i].width < 8u ? 8u : remats[i].width;
                rp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                     BUSTER_WF_PMOP_F_RELOAD_LOAD | BUSTER_WF_PMOP_F_EDGE_MOVE);
                rp.dst_reg = tmp_r;
                rp.src0_reg = BUSTER_WF_B2_REG_NONE;
                rp.src1_reg = BUSTER_WF_B2_REG_NONE;
                rp.idx_reg = BUSTER_WF_B2_REG_NONE;
                rp.disp = wf_b2_slot_disp(scratch_slot, static_alloca_bytes);
                rc2.slot = scratch_slot;
                rc2.kind = WF_CERT_SCRATCH_RESTORE;
                wf_b2_emit_pmop(buf, rp, rc2);
            }
        }
    }
    scratch->used = saved;
}
