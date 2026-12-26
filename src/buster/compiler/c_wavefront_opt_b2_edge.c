// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 shared O(k) parallel-copy & rematerialization edge resolver (#5520, #5523 Opt-2.3).
// Resolves arbitrary simultaneous { dst_loc := src_loc } assignments across GPR, XMM, K-mask, and spill slots:
//   - Drains acyclic chains via ready queue (O(k)).
//   - Breaks pure GPR cycles with XCHG (zero scratch registers).
//   - Breaks XMM/K/slot cycles via a dedicated emergency slot.
//   - Moves from slot to slot go through a free register or a borrowed one, which is saved whole.
//   - Emits rematerializable constants/frame-addrs last (zero clobber of pending sources).
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>

typedef struct WfB2ParCopy WfB2ParCopy;
struct WfB2ParCopy
{
    uint32_t dst_loc;    // phys reg, BUSTER_WF_B2_PHYS_REG_COUNT + slot for spill slot
    uint32_t src_loc;    // the same, UINT32_MAX = remat
    uint32_t src_val;    // SSA value ID to rematerialize when src_loc == UINT32_MAX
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
    uint32_t borrowed; // the most registers that one operation saved to use them
    uint32_t wide_borrowed; // of the wide emergency slots, how many have a use
    uint64_t scratch_rmask; // registers written as scratch, which the allocation itself may never have used
    uint32_t count;
    uint32_t cap;
    bool oom;
};

// The certificate of a move K-RA inserted: it came from no selected operation (#5834).
static inline WfOptPhysCert wf_b2_cert_move(uint16_t slot)
{
    const WfOptPhysCert pc = { BUSTER_WF_B2_VMOP_NONE, BUSTER_WF_IR_VAL_NONE, slot, 0u };
    return pc;
}

// The certificate of the operation allocated for vmops[vmop]; SLOT is the folded or defined spill slot, if any.
static inline WfOptPhysCert wf_b2_cert_selected(uint32_t vmop, uint16_t slot)
{
    const WfOptPhysCert pc = { vmop, BUSTER_WF_IR_VAL_NONE, slot, 0u };
    return pc;
}

static inline __attribute__((always_inline)) void wf_b2_emit_pmop(WfB2MopBuf* buf, WfOptPhysMop pm, WfOptPhysCert pc)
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

// Where the spill slots are (WfOptB2FuncOut): those of 16 bytes for values, their emergency slots, in a function with wide values
// those of WIDE_BYTES, and their emergency slots.
typedef struct WfB2Slots WfB2Slots;
struct WfB2Slots
{
    uint32_t static_alloca_bytes; // of the locals, which lie above the slots of 16 bytes
    uint16_t scratch;             // the first emergency slot of 16 bytes
    uint16_t wide_first;          // the first wide slot; UINT16_MAX without wide values
    uint16_t wide_scratch;        // the first wide emergency slot
    uint8_t wide_bytes;           // 32 or 64, or 0 without wide values
    bool upper;                   // the function has xmm16 to xmm31
};

// The wide emergency slots on an edge: for a cycle's value, and for a borrowed register of xmm0 to xmm15 and one of xmm16 to
// xmm31. An operation's borrowed registers take them from the first on.
#define BUSTER_WF_B2_WIDE_LENT 1u

static inline __attribute__((always_inline)) int32_t wf_b2_slot_disp(const WfB2Slots* slots, uint16_t slot)
{
    // Frame layout: [rbp - 8 .. -static_alloca_bytes] for static allocas, followed by 16-byte aligned spill slots.
    const uint32_t base = (slots->static_alloca_bytes + 15u) & ~15u;
    return slot < slots->wide_first ? -(int32_t)(base + ((uint32_t)slot + 1u) * 16u) : (int32_t)((uint32_t)(slot - slots->wide_first) * slots->wide_bytes);
}

// Wide emergency slot NTH, which has a use now.
static inline uint16_t wf_b2_wide_emergency(WfB2MopBuf* buf, const WfB2Slots* slots, uint32_t nth)
{
    buf->wide_borrowed = nth + 1u > buf->wide_borrowed ? nth + 1u : buf->wide_borrowed;
    return (uint16_t)(slots->wide_scratch + nth);
}

// The registers that a value of class RCLASS can be in, or be borrowed. xmm16 to xmm31 are for wide values alone: no other's instructions
// know them.
static inline uint64_t wf_b2_class_regs(const WfB2Slots* slots, uint8_t rclass, bool wide)
{
    const uint64_t lower = rclass == WF_B2_RC_XMM ? (uint64_t)BUSTER_WF_B2_XMM_ALLOC_MASK << BUSTER_WF_B2_XMM_BASE
                           : rclass == WF_B2_RC_K ? (uint64_t)BUSTER_WF_B2_K_ALLOC_MASK << BUSTER_WF_B2_KMASK_BASE
                                                  : (uint64_t)BUSTER_WF_B2_GPR_ALLOC_MASK;
    return lower | (wide && slots->upper ? (uint64_t)BUSTER_WF_B2_XMM_ALLOC_MASK << BUSTER_WF_B2_XMM_HIGH_BASE : 0u);
}

// The register of REGS, which isn't empty, that a value takes first: the lowest one, but one of xmm16 to xmm31 before any other,
// since those need no vzeroupper.
static inline uint8_t wf_b2_first_reg(uint64_t regs)
{
    const uint64_t upper = regs & ((uint64_t)BUSTER_WF_B2_XMM_ALLOC_MASK << BUSTER_WF_B2_XMM_HIGH_BASE);
    return (uint8_t)__builtin_ctzll(upper != 0u ? upper : regs);
}

static __attribute__((noinline)) void wf_b2_emit_remat_to_reg(WfB2MopBuf* buf, const WfOptFunc* fn,
                                                              const uint32_t* alloca_off, uint32_t val,
                                    uint8_t dst_reg, bool is_edge)
{
    const WfOptInst* const ins = &fn->insts[val];
    const WfOptInstAux* const aux = &fn->aux[val];
    const uint8_t eflag = is_edge ? BUSTER_WF_PMOP_F_EDGE_MOVE : 0u;
    const WfOptPhysCert pc = { BUSTER_WF_B2_VMOP_NONE, val, BUSTER_WF_B2_SLOT_NONE, 0u };
    WfOptPhysMop pm;
    memset(&pm, 0, sizeof(pm));
    pm.width = wf_b2_type_width(ins->ty);
    pm.dst_reg = dst_reg;
    pm.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;

    if (ins->op == WF_IR_OP_ICONST)
    {
        if (wf_b2_fits_i32(aux->imm_u64))
        {
            pm.op = WF_MOP2_MOV_RI32;
            pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_IMM | eflag);
            pm.disp = (int32_t)(int64_t)aux->imm_u64;
            pm.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(pm.disp));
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
        pm.op = ins->op == WF_IR_OP_SYMADDR ? WF_MOP2_LEA_RIP : WF_MOP2_LEA_BLOCK;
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

// The bytes to save of a register that a move or an operation borrows: all that a value in it may have, whatever it is borrowed
// for. A vector register may hold a vector, a long double or an __int128 (#6100), and in a function with wide values one of those.
static inline uint8_t wf_b2_borrowed_width(const WfB2Slots* slots, uint8_t rclass)
{
    return rclass != WF_B2_RC_XMM ? 8u : slots->wide_bytes != 0u ? slots->wide_bytes : 16u;
}

// REG's low WIDTH bytes to SLOT, or with LOAD back from it, on an edge.
static __attribute__((noinline, cold)) void wf_b2_emit_edge_slot(WfB2MopBuf* buf, const WfB2Slots* slots, uint8_t reg, uint16_t slot, uint8_t width,
                                                                 bool load)
{
    WfOptPhysMop pm;
    memset(&pm, 0, sizeof(pm));
    pm.op = load ? WF_MOP2_RELOAD_LOAD : WF_MOP2_SPILL_STORE;
    pm.width = width;
    pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_EDGE_MOVE |
                         (load ? BUSTER_WF_PMOP_F_RELOAD_LOAD : BUSTER_WF_PMOP_F_SPILL_STORE));
    pm.dst_reg = load ? reg : BUSTER_WF_B2_REG_NONE;
    pm.src0_reg = load ? BUSTER_WF_B2_REG_NONE : reg;
    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
    pm.disp = wf_b2_slot_disp(slots, slot);
    wf_b2_emit_pmop(buf, pm, wf_b2_cert_move(slot));
}

// The registers while the moves of one edge, or of a block's homes, are made.
typedef struct WfB2EdgeRegs WfB2EdgeRegs;
struct WfB2EdgeRegs
{
    uint64_t live;   // hold what is still needed, or are a move's source or result
    uint64_t filled; // get a constant or an address, after the moves
    uint64_t lent;   // were saved for all of the moves that were left then
    const WfB2ParCopy* copies;
    uint32_t copy_count;
};

// The registers that a move still to be made reads or writes.
static uint64_t wf_b2_edge_moving(const WfB2EdgeRegs* regs)
{
    uint64_t moving = regs->filled;
    for (uint32_t i = 0u; i < regs->copy_count; i += 1u)
    {
        const WfB2ParCopy* const c = &regs->copies[i];
        moving |= c->done == 0u && c->src_loc < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << c->src_loc : 0u;
        moving |= c->done == 0u && c->dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << c->dst_loc : 0u;
    }
    return moving;
}

// A register to carry one value, and the slot that has its own value meanwhile, or none when it has nothing to give back yet.
typedef struct WfB2Loan WfB2Loan;
struct WfB2Loan
{
    uint8_t reg;
    uint16_t slot;
};

// A register for a value of class RCLASS and WIDTH bytes: a free one, or one that is saved, whole. In a function with wide values a
// vector register that none of the moves left reads or writes serves all of them, and wf_b2_edge_return gives it back; every other
// one is saved for this value alone, a general register in SLOT. A mask goes through k0, which no value is ever in.
static __attribute__((noinline, cold)) WfB2Loan wf_b2_edge_borrow(WfB2MopBuf* buf, const WfB2Slots* slots, WfB2EdgeRegs* regs, uint8_t rclass,
                                                                  uint8_t width, uint16_t slot)
{
    const uint64_t can = wf_b2_class_regs(slots, rclass, width > 16u);
    const uint64_t unused = can & ~regs->live;
    WfB2Loan loan = { BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_SLOT_NONE };
    if (rclass == WF_B2_RC_K)
    {
        loan.reg = (uint8_t)BUSTER_WF_B2_KMASK_BASE;
    }
    else if (unused != 0u)
    {
        loan.reg = wf_b2_first_reg(unused);
        buf->scratch_rmask |= UINT64_C(1) << loan.reg;
    }
    else if ((can & regs->lent) != 0u)
    {
        loan.reg = wf_b2_first_reg(can & regs->lent);
    }
    else
    {
        const bool whole = rclass == WF_B2_RC_XMM && slots->wide_bytes != 0u;
        const uint64_t idle = whole ? can & ~wf_b2_edge_moving(regs) : 0u;
        const uint8_t last = rclass == WF_B2_RC_XMM ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + 15u) : (uint8_t)BUSTER_WF_B2_GPR_R11;
        loan.reg = idle != 0u ? wf_b2_first_reg(idle) : whole ? wf_b2_first_reg(can) : last;
        const uint16_t to = whole ? wf_b2_wide_emergency(buf, slots, BUSTER_WF_B2_WIDE_LENT + (loan.reg >= BUSTER_WF_B2_XMM_HIGH_BASE ? 1u : 0u)) : slot;
        wf_b2_emit_edge_slot(buf, slots, loan.reg, to, wf_b2_borrowed_width(slots, rclass), false);
        regs->lent |= idle != 0u ? UINT64_C(1) << loan.reg : 0u;
        loan.slot = idle != 0u ? BUSTER_WF_B2_SLOT_NONE : to;
    }
    return loan;
}

// Gives LOAN's register back its value.
static inline void wf_b2_edge_repay(WfB2MopBuf* buf, const WfB2Slots* slots, uint8_t rclass, WfB2Loan loan)
{
    if (loan.slot != BUSTER_WF_B2_SLOT_NONE)
    {
        wf_b2_emit_edge_slot(buf, slots, loan.reg, loan.slot, wf_b2_borrowed_width(slots, rclass), true);
    }
}

// Gives the registers back that served all of an edge's moves.
static __attribute__((noinline, cold)) void wf_b2_edge_return(WfB2MopBuf* buf, const WfB2Slots* slots, WfB2EdgeRegs* regs)
{
    while (regs->lent != 0u)
    {
        const uint8_t reg = (uint8_t)__builtin_ctzll(regs->lent);
        const uint16_t slot = wf_b2_wide_emergency(buf, slots, BUSTER_WF_B2_WIDE_LENT + (reg >= BUSTER_WF_B2_XMM_HIGH_BASE ? 1u : 0u));
        wf_b2_emit_edge_slot(buf, slots, reg, slot, slots->wide_bytes, true);
        regs->lent &= regs->lent - 1u;
    }
}

// Outlined cold slot-to-slot edge move (only reached from cold parallel-edge resolution; keeps hot single-move path tiny!).
static __attribute__((noinline, cold)) void wf_b2_emit_edge_move_slot_to_slot(WfB2MopBuf* buf, const WfB2Slots* slots, WfB2EdgeRegs* regs,
                                                                              uint32_t dst_loc, uint32_t src_loc, uint8_t width, uint8_t rclass)
{
    const WfB2Loan loan = wf_b2_edge_borrow(buf, slots, regs, rclass, width, (uint16_t)(slots->scratch + 1u));
    wf_b2_emit_edge_slot(buf, slots, loan.reg, (uint16_t)(src_loc - BUSTER_WF_B2_PHYS_REG_COUNT), width, true);
    wf_b2_emit_edge_slot(buf, slots, loan.reg, (uint16_t)(dst_loc - BUSTER_WF_B2_PHYS_REG_COUNT), width, false);
    wf_b2_edge_repay(buf, slots, rclass, loan);
}

// One move. REGS is only read for one from slot to slot.
static void wf_b2_emit_edge_move_single(WfB2MopBuf* buf, const WfB2Slots* slots, WfB2EdgeRegs* regs, uint32_t dst_loc, uint32_t src_loc, uint8_t width,
                                        uint8_t rclass)
{
    WfOptPhysMop pm;
    memset(&pm, 0, sizeof(pm));
    pm.width = width;
    pm.dst_reg = BUSTER_WF_B2_REG_NONE;
    pm.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;

    if (dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT && src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        pm.op = WF_MOP2_MOV_RR;
        pm.flags = BUSTER_WF_PMOP_F_EDGE_MOVE;
        pm.dst_reg = (uint8_t)dst_loc;
        pm.src0_reg = (uint8_t)src_loc;
        wf_b2_emit_pmop(buf, pm, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
    }
    else if (dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT && src_loc >= BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        const uint16_t s = (uint16_t)(src_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
        pm.op = WF_MOP2_RELOAD_LOAD;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        pm.dst_reg = (uint8_t)dst_loc;
        pm.disp = wf_b2_slot_disp(slots, s);
        wf_b2_emit_pmop(buf, pm, wf_b2_cert_move(s));
    }
    else if (dst_loc >= BUSTER_WF_B2_PHYS_REG_COUNT && src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        const uint16_t s = (uint16_t)(dst_loc - BUSTER_WF_B2_PHYS_REG_COUNT);
        pm.op = WF_MOP2_SPILL_STORE;
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_SPILL_STORE |
                             BUSTER_WF_PMOP_F_EDGE_MOVE);
        pm.src0_reg = (uint8_t)src_loc;
        pm.disp = wf_b2_slot_disp(slots, s);
        wf_b2_emit_pmop(buf, pm, wf_b2_cert_move(s));
    }
    else
    {
        wf_b2_emit_edge_move_slot_to_slot(buf, slots, regs, dst_loc, src_loc, width, rclass);
    }
}

// Resolve parallel copies[0..nc) + remats[0..nr) on one CFG edge in O(nc + nr).
// All copies[].dst_loc are distinct and != src_loc.
static __attribute__((noinline, cold)) void wf_b2_resolve_parallel_edge(WfOptIrArena* scratch, WfB2MopBuf* buf,
                                                                  const WfOptFunc* fn,
                                        const uint32_t* alloca_off, WfB2ParCopy* copies, uint32_t nc,
                                        const WfB2ParCopy* remats, uint32_t nr, const WfB2Slots* slots, uint64_t succ_live_reg_mask)
{
    const uint32_t last_slot = slots->wide_bytes != 0u ? slots->wide_scratch : slots->scratch; // where a cycle's value goes
    const uint32_t total_locs = (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + last_slot + 2u;
    WfB2EdgeRegs regs = { .live = succ_live_reg_mask, .copies = copies, .copy_count = nc };
    for (uint32_t i = 0u; i < nr; i += 1u)
    {
        regs.filled |= remats[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << remats[i].dst_loc : 0u;
    }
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
            uint64_t copied = 0u;
            for (uint32_t i = 0u; i < nc; i += 1u)
            {
                copies[i].done = 0u;
                src_ref[copies[i].src_loc] += 1u;
                dst_owner[copies[i].dst_loc] = i;
                if (copies[i].src_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    copied |= (UINT64_C(1) << copies[i].src_loc);
                }
                if (copies[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    copied |= (UINT64_C(1) << copies[i].dst_loc);
                }
            }
            regs.live |= copied;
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
                        wf_b2_emit_edge_move_single(buf, slots, &regs, d, s, copies[ci].width, copies[ci].rclass);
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
                    memset(&xp, 0, sizeof(xp));
                    xp.op = WF_MOP2_XCHG_RR;
                    xp.width = 8u;
                    xp.flags = BUSTER_WF_PMOP_F_EDGE_MOVE;
                    xp.dst_reg = (uint8_t)d;
                    xp.src0_reg = (uint8_t)s;
                    xp.src1_reg = BUSTER_WF_B2_REG_NONE;
                    xp.idx_reg = BUSTER_WF_B2_REG_NONE;
                    wf_b2_emit_pmop(buf, xp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));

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
                    // XMM / K / slot cycle: save d -> an emergency slot of its size, redirect reader -> temp, drain cycle!
                    const uint32_t temp_slot = copies[reader].width > 16u ? wf_b2_wide_emergency(buf, slots, 0u) : slots->scratch;
                    const uint32_t temp_loc = (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + temp_slot;
                    wf_b2_emit_edge_move_single(buf, slots, &regs, temp_loc, d, copies[reader].width, copies[reader].rclass);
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

    // Emit rematerializable constants / frame addrs AFTER all reg/slot reads have completed! One that goes to a slot needs a
    // register, and that must be none that this batch fills. The mask lacks those of homes that begin here.
    regs.live = succ_live_reg_mask;
    for (uint32_t i = 0u; i < nc; i += 1u)
    {
        regs.live |= copies[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << copies[i].dst_loc : 0u;
    }
    for (uint32_t i = 0u; i < nr && !buf->oom; i += 1u)
    {
        if (remats[i].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            regs.live |= (UINT64_C(1) << remats[i].dst_loc);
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
            const WfB2Loan loan = wf_b2_edge_borrow(buf, slots, &regs, remats[i].rclass, remats[i].width, slots->scratch);
            wf_b2_emit_remat_to_reg(buf, fn, alloca_off, v, loan.reg, true);
            wf_b2_emit_edge_move_single(buf, slots, &regs, d, loan.reg, remats[i].width, remats[i].rclass);
            wf_b2_edge_repay(buf, slots, remats[i].rclass, loan);
        }
    }
    wf_b2_edge_return(buf, slots, &regs);
    scratch->used = saved;
}
