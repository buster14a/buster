// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 Arm A — Ordered Single-Pass AoS (#4336 / #4410 port, #5523 Opt-2.3):
//   Operates directly on WfOptFunc's 16 B + 16 B AoS rows (fn->insts, fn->aux) using persistent
//   generation-stamped scratch workspace (zero per-function malloc/memset):
//   - K-LiveDCE: Single-BB backward scan, acyclic single-pass reverse-RPO + cyclic worklist DCE
//                fused with cross-BB use capture, sparse SSA path-exploration liveness (no bitmatrix),
//                and exact natural-loop nesting depth & per-loop demand summary.
//   - K-Match:   Direct depth-1/2 Zen 5 jump-table matcher (SIB/RIP/frame addressing, #2829 load folding,
//                imm folding, RMW memory ops, CMP/TEST flag fusion, BMI1 ANDN/BLSR/BLSI,
//                BMI2 SHLX/SHRX/SARX, 3-op LEA) with L1-resident per-block epoch & reverse buffer.
//   - K-RA:      Demand-driven RPO Belady register allocator with O(1) busy_mask, exact per-MOP
//                next-use & intra-block call-crossing distances, AVX-512 16-lane furthest-next-use
//                victim selection, spill-aware predecessor inheritance & loop-header demand seeding,
//                phi-web coalescing, 2-addr commutative reuse, spill-operand folding, lazy on-demand
//                conflict-free spill-slot coloring (zero interval cost when 0 spills), and O(k) edges.
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_b2_edge.c>
#include <buster/compiler/c_wavefront_opt_b2_verify.c>
#include <immintrin.h>

#if defined(__clang__)
#define BUSTER_B2A_NOVEC _Pragma("clang loop vectorize(disable) interleave(disable)")
#define BUSTER_B2A_COLD __attribute__((noinline, cold))
#define BUSTER_B2A_NOINLINE __attribute__((noinline))
#define BUSTER_B2A_COLD_PMOST __attribute__((noinline, cold, preserve_most))
#else
#define BUSTER_B2A_NOVEC
#define BUSTER_B2A_COLD __attribute__((noinline, cold))
#define BUSTER_B2A_NOINLINE __attribute__((noinline))
#define BUSTER_B2A_COLD_PMOST __attribute__((noinline, cold))
#endif

typedef struct WfB2AosCtx WfB2AosCtx;
struct WfB2AosCtx
{
    uint32_t* inst_bb;
    uint32_t* use_cnt;
    uint32_t* loop_reads;
    uint8_t* crosses_call;
    uint8_t* bb_is_hdr;
    uint8_t* bb_has_call;
    uint32_t* alloca_off;
    uint32_t static_alloca_bytes;
    uint32_t max_bb_insts;
    uint32_t call_count;
};

// ---------------------------------------------------------------------------
// Arm A Kernel 1: K-LiveDCE (Ordered AoS, Acyclic 1-Pass + Cyclic Sparse SSA)
// ---------------------------------------------------------------------------

typedef struct WfB2AosVuseBuf WfB2AosVuseBuf;
struct WfB2AosVuseBuf
{
    WfOptIrArena* arena;
    uint32_t* vuse_head;
    uint32_t* vuse_bb;
    uint32_t* vuse_next;
    uint32_t* xbb_list;
    uint32_t cnt;
    uint32_t cap;
    uint32_t xbb_cnt;
    bool oom;
};

typedef struct WfB2AosLiBuf WfB2AosLiBuf;
struct WfB2AosLiBuf
{
    WfOptIrArena* arena;
    uint32_t* li_bb;
    uint32_t* li_val;
    uint32_t* live_in_cnt;
    uint32_t cnt;
    uint32_t cap;
    bool oom;
};

BUSTER_B2A_COLD
static bool wf_b2_aos_grow_u32_pair(WfOptIrArena* arena, uint32_t** a, uint32_t** b, uint32_t cnt, uint32_t* cap)
{
    bool ok = false;
    const uint32_t ncap = (*cap) * 2u;
    uint32_t* const na = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)ncap * sizeof(uint32_t), 64u);
    uint32_t* const nb = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)ncap * sizeof(uint32_t), 64u);
    if (na != NULL && nb != NULL)
    {
        memcpy(na, *a, (size_t)cnt * sizeof(uint32_t));
        memcpy(nb, *b, (size_t)cnt * sizeof(uint32_t));
        *a = na;
        *b = nb;
        *cap = ncap;
        ok = true;
    }
    return ok;
}

static inline void wf_b2_aos_push_vuse(WfB2AosVuseBuf* vb, uint32_t v, uint32_t ub)
{
    const uint32_t h = vb->vuse_head[v];
    if (h == UINT32_MAX || vb->vuse_bb[h] != ub)
    {
        if (__builtin_expect(vb->cnt >= vb->cap, 0))
        {
            if (!wf_b2_aos_grow_u32_pair(vb->arena, &vb->vuse_bb, &vb->vuse_next, vb->cnt, &vb->cap))
            {
                vb->oom = true;
            }
        }
        if (!vb->oom)
        {
            if (h == UINT32_MAX)
            {
                vb->xbb_list[vb->xbb_cnt] = v;
                vb->xbb_cnt += 1u;
            }
            const uint32_t idx = vb->cnt;
            vb->vuse_bb[idx] = ub;
            vb->vuse_next[idx] = h;
            vb->vuse_head[v] = idx;
            vb->cnt = idx + 1u;
        }
    }
}

static inline void wf_b2_aos_push_li(WfB2AosLiBuf* lb, uint32_t b, uint32_t v)
{
    if (__builtin_expect(lb->cnt >= lb->cap, 0))
    {
        if (!wf_b2_aos_grow_u32_pair(lb->arena, &lb->li_bb, &lb->li_val, lb->cnt, &lb->cap))
        {
            lb->oom = true;
        }
    }
    if (!lb->oom)
    {
        const uint32_t idx = lb->cnt;
        lb->li_bb[idx] = b;
        lb->li_val[idx] = v;
        lb->cnt = idx + 1u;
        lb->live_in_cnt[b] += 1u;
    }
}

static inline void wf_b2_aos_mark_op(uint64_t* live_bits, uint32_t* wl, uint32_t* wl_top, uint32_t* use_cnt,
                                     WfB2AosVuseBuf* vb, uint32_t v, uint32_t ni, uint32_t b, uint32_t b0, uint32_t bc)
{
    if (v < ni)
    {
        use_cnt[v] += 1u;
        const uint64_t bit = UINT64_C(1) << (v & 63u);
        uint64_t* const word = live_bits + (v >> 6);
        if ((*word & bit) == 0u)
        {
            *word |= bit;
            wl[*wl_top] = v;
            *wl_top += 1u;
        }
        if ((uint32_t)(v - b0) >= bc)
        {
            wf_b2_aos_push_vuse(vb, v, b);
        }
    }
}

static inline void wf_b2_aos_mark_acyc(uint64_t* live_bits, uint32_t* use_cnt, WfB2AosVuseBuf* vb, uint32_t v,
                                       uint32_t ni, uint32_t b, uint32_t b0, uint32_t bc)
{
    if (v < ni)
    {
        use_cnt[v] += 1u;
        live_bits[v >> 6] |= (UINT64_C(1) << (v & 63u));
        if ((uint32_t)(v - b0) >= bc)
        {
            wf_b2_aos_push_vuse(vb, v, b);
        }
    }
}

static inline bool wf_b2_aos_op_has_call(uint8_t op)
{
    return op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER || op == WF_IR_OP_MEMCPY ||
           op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET;
}

BUSTER_B2A_NOINLINE
static bool wf_b2_aos_live_dce(WfOptB2Work* work, const WfOptFunc* fn, uint32_t fi, WfOptB2FuncOut* out,
                               WfB2AosCtx* ctx)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t nwords = (ni + 63u) >> 6;
    const uint32_t nw_nz = nwords == 0u ? 1u : nwords;
    const uint32_t ni_nz = ni == 0u ? 1u : ni;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;

    memset(out, 0, sizeof(*out));
    memset(ctx, 0, sizeof(*ctx));
    out->func_idx = fi;
    out->block_count = nb;
    out->inst_count = ni;
    out->live_words = nwords;

    // Bulk-allocate core persistent outputs + context arrays in two contiguous slabs (zeroed vs unzeroed).
    const size_t sz_live = (size_t)nw_nz * sizeof(uint64_t);
    const size_t sz_nb4 = (size_t)nb_nz * sizeof(uint32_t);
    const size_t sz_ni4 = (size_t)ni_nz * sizeof(uint32_t);
    const size_t sz_ni1 = ((size_t)ni_nz + 7u) & ~(size_t)7u;
    const size_t sz_nb1 = ((size_t)nb_nz + 7u) & ~(size_t)7u;

    const size_t zbytes = sz_live + sz_nb4 * 3u + sz_ni4 * 2u + sz_ni1 + sz_nb1 * 2u;
    uint8_t* const zslab = (uint8_t*)wf_opt_ir_arena_zalloc(&work->arena, zbytes, 64u);
    const size_t ubytes = sz_nb4 * 2u + sz_ni4;
    uint8_t* const uslab = (uint8_t*)wf_opt_ir_arena_alloc(&work->arena, ubytes, 64u);

    if (zslab != NULL && uslab != NULL)
    {
        size_t zo = 0u;
        out->live_bits = (uint64_t*)(zslab + zo);
        zo += sz_live;
        out->loop_depth = (uint32_t*)(zslab + zo);
        zo += sz_nb4;
        out->live_in_off = (uint32_t*)(zslab + zo);
        zo += sz_nb4;
        out->live_in_cnt = (uint32_t*)(zslab + zo);
        zo += sz_nb4;
        ctx->use_cnt = (uint32_t*)(zslab + zo);
        zo += sz_ni4;
        ctx->loop_reads = (uint32_t*)(zslab + zo);
        zo += sz_ni4;
        ctx->crosses_call = zslab + zo;
        zo += sz_ni1;
        ctx->bb_is_hdr = zslab + zo;
        zo += sz_nb1;
        ctx->bb_has_call = zslab + zo;

        out->rpo_order = (uint32_t*)uslab;
        out->rpo_num = (uint32_t*)(uslab + sz_nb4);
        ctx->inst_bb = (uint32_t*)(uslab + sz_nb4 * 2u);

        if (nb == 1u)
        {
            // Single-BB ultra-fast path: zero DFS, zero cross-BB liveness, 1 backward AoS scan!
            out->rpo_order[0] = 0u;
            out->rpo_num[0] = 0u;
            out->rpo_count = 1u;
            const WfOptBlock* const blk = &fn->blocks[0];
            const uint32_t b0 = blk->inst_off;
            const uint32_t bc = blk->inst_count;
            ctx->max_bb_insts = bc;
            if (ni > 0u)
            {
                memset(ctx->inst_bb, 0, (size_t)ni * sizeof(uint32_t));
            }
            const WfOptInst* const insts = fn->insts;
            const WfOptInstAux* const auxs = fn->aux;
            const uint32_t* const cargs = fn->call_args;
            uint64_t* const lbits = out->live_bits;
            uint32_t* const ucnt = ctx->use_cnt;
            uint32_t live_cnt = 0u;
            uint32_t ccnt = 0u;

            for (uint32_t k = bc; k > 0u; k -= 1u)
            {
                const uint32_t i = b0 + k - 1u;
                const WfOptInst ins = insts[i];
                const uint8_t op = ins.op;
                const uint64_t bit = UINT64_C(1) << (i & 63u);
                uint64_t* const word = lbits + (i >> 6);
                if ((*word & bit) == 0u)
                {
                    if (!wf_b2_ir_is_root_side_effect(op, ins.flags, ins.op0))
                    {
                        continue;
                    }
                    *word |= bit;
                }
                live_cnt += 1u;
                if (wf_b2_aos_op_has_call(op))
                {
                    ctx->bb_has_call[0] = 1u;
                    ccnt += 1u;
                }
                if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                {
                    if (op == WF_IR_OP_CALL_IND && ins.op0 < ni)
                    {
                        ucnt[ins.op0] += 1u;
                        lbits[ins.op0 >> 6] |= (UINT64_C(1) << (ins.op0 & 63u));
                    }
                    const uint64_t imm = auxs[i].imm_u64;
                    const uint32_t off = wf_ir_aux_lo(imm);
                    const uint32_t cnt = wf_ir_aux_hi(imm);
                    for (uint32_t a = 0u; a < cnt; a += 1u)
                    {
                        const uint32_t v = cargs[off + a];
                        if (v < ni)
                        {
                            ucnt[v] += 1u;
                            lbits[v >> 6] |= (UINT64_C(1) << (v & 63u));
                        }
                    }
                }
                else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
                {
                    if (ins.op0 < ni)
                    {
                        ucnt[ins.op0] += 1u;
                        lbits[ins.op0 >> 6] |= (UINT64_C(1) << (ins.op0 & 63u));
                    }
                }
                else
                {
                    const uint32_t nops = wf_b2_ir_std_op_count(op);
                    if (nops >= 1u && ins.op0 < ni)
                    {
                        ucnt[ins.op0] += 1u;
                        lbits[ins.op0 >> 6] |= (UINT64_C(1) << (ins.op0 & 63u));
                    }
                    if (nops >= 2u && ins.op1 < ni)
                    {
                        ucnt[ins.op1] += 1u;
                        lbits[ins.op1 >> 6] |= (UINT64_C(1) << (ins.op1 & 63u));
                    }
                    if (nops >= 3u && ins.op2 < ni)
                    {
                        ucnt[ins.op2] += 1u;
                        lbits[ins.op2 >> 6] |= (UINT64_C(1) << (ins.op2 & 63u));
                    }
                }
            }
            ctx->call_count = ccnt;
            out->live_inst_count = live_cnt;
            out->live_in_vals = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sizeof(uint32_t), 64u);
            out->live_in_total = 0u;
            ok = (out->live_in_vals != NULL);
        }
        else if (wf_b2_compute_rpo(&work->arena, fn, out->rpo_order, out->rpo_num, &out->rpo_count))
        {
            const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
            bool depth_ok = true;
            if (!is_acyc)
            {
                depth_ok = wf_b2_compute_exact_loop_depth(&work->arena, fn, out->rpo_order, out->rpo_num,
                                                          out->rpo_count, out->loop_depth, ctx->bb_is_hdr);
            }

            uint32_t li_cap = ni * 4u + nb * 8u + 64u;
            uint32_t use_cap = ni * 2u + fn->phi_arg_count + fn->call_arg_count + 64u;
            uint32_t* const bb_cur = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sz_nb4, 64u);
            uint32_t* const bstack = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sz_nb4, 64u);
            uint32_t* const vuse_head = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sz_ni4, 64u);
            uint32_t* const xbb_list = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sz_ni4, 64u);
            uint32_t* const li_bb = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)li_cap * sizeof(uint32_t), 64u);
            uint32_t* const li_val = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)li_cap * sizeof(uint32_t), 64u);
            uint32_t* const vuse_bb =
                (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)use_cap * sizeof(uint32_t), 64u);
            uint32_t* const vuse_next =
                (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)use_cap * sizeof(uint32_t), 64u);

            if (depth_ok && bb_cur != NULL && bstack != NULL && vuse_head != NULL && xbb_list != NULL &&
                li_bb != NULL && li_val != NULL && vuse_bb != NULL && vuse_next != NULL)
            {
                memset(vuse_head, 0xFF, sz_ni4);

                WfB2AosVuseBuf vb;
                vb.arena = &work->arena;
                vb.vuse_head = vuse_head;
                vb.vuse_bb = vuse_bb;
                vb.vuse_next = vuse_next;
                vb.xbb_list = xbb_list;
                vb.cnt = 0u;
                vb.cap = use_cap;
                vb.xbb_cnt = 0u;
                vb.oom = false;

                WfB2AosLiBuf lb;
                lb.arena = &work->arena;
                lb.li_bb = li_bb;
                lb.li_val = li_val;
                lb.live_in_cnt = out->live_in_cnt;
                lb.cnt = 0u;
                lb.cap = li_cap;
                lb.oom = false;

                const WfOptInst* const insts = fn->insts;
                const WfOptInstAux* const auxs = fn->aux;
                const WfOptBlock* const blocks = fn->blocks;
                const uint32_t* const preds = fn->preds;
                const uint32_t* const rpo_order = out->rpo_order;
                const uint32_t* const rpo_num = out->rpo_num;
                uint64_t* const lbits = out->live_bits;
                uint32_t* const ucnt = ctx->use_cnt;
                uint32_t* const inst_bb = ctx->inst_bb;
                uint32_t live_cnt = 0u;
                uint32_t max_bb = 0u;
                uint32_t ccnt = 0u;
                bool dce_ok = true;

                if (is_acyc)
                {
                    // Acyclic single-pass reverse-RPO: exact DCE + use_cnt + inst_bb + cross-BB uses in ONE pass!
                    for (uint32_t ri = out->rpo_count; ri > 0u && !vb.oom && !lb.oom; ri -= 1u)
                    {
                        const uint32_t b = rpo_order[ri - 1u];
                        const WfOptBlock* const blk = &blocks[b];
                        const uint32_t b0 = blk->inst_off;
                        const uint32_t bc = blk->inst_count;
                        if (bc > max_bb)
                        {
                            max_bb = bc;
                        }
                        for (uint32_t k = bc; k > 0u && !vb.oom && !lb.oom; k -= 1u)
                        {
                            const uint32_t i = b0 + k - 1u;
                            inst_bb[i] = b;
                            const WfOptInst ins = insts[i];
                            const uint8_t op = ins.op;
                            const uint64_t bit = UINT64_C(1) << (i & 63u);
                            uint64_t* const word = lbits + (i >> 6);
                            if ((*word & bit) == 0u)
                            {
                                if (!wf_b2_ir_is_root_side_effect(op, ins.flags, ins.op0))
                                {
                                    continue;
                                }
                                *word |= bit;
                            }
                            live_cnt += 1u;
                            if (wf_b2_aos_op_has_call(op))
                            {
                                ctx->bb_has_call[b] = 1u;
                                ccnt += 1u;
                            }
                            if (op == WF_IR_OP_PHI2)
                            {
                                wf_b2_aos_push_li(&lb, b, i);
                                const uint32_t p0 = preds[blk->pred_off + 0u];
                                if (p0 < nb && rpo_num[p0] != UINT32_MAX)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op0, ni, p0, blocks[p0].inst_off,
                                                        blocks[p0].inst_count);
                                }
                                const uint32_t p1 = preds[blk->pred_off + 1u];
                                if (p1 < nb && rpo_num[p1] != UINT32_MAX)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op1, ni, p1, blocks[p1].inst_off,
                                                        blocks[p1].inst_count);
                                }
                            }
                            else if (op == WF_IR_OP_PHI)
                            {
                                wf_b2_aos_push_li(&lb, b, i);
                                const uint64_t imm = auxs[i].imm_u64;
                                const uint32_t off = wf_ir_aux_lo(imm);
                                const uint32_t cnt = wf_ir_aux_hi(imm);
                                for (uint32_t a = 0u; a < cnt; a += 1u)
                                {
                                    const uint32_t pr = preds[blk->pred_off + a];
                                    if (pr < nb && rpo_num[pr] != UINT32_MAX)
                                    {
                                        wf_b2_aos_mark_acyc(lbits, ucnt, &vb, fn->phi_args[off + a], ni, pr,
                                                            blocks[pr].inst_off, blocks[pr].inst_count);
                                    }
                                }
                            }
                            else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                            {
                                if (op == WF_IR_OP_CALL_IND)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op0, ni, b, b0, bc);
                                }
                                const uint64_t imm = auxs[i].imm_u64;
                                const uint32_t off = wf_ir_aux_lo(imm);
                                const uint32_t cnt = wf_ir_aux_hi(imm);
                                for (uint32_t a = 0u; a < cnt; a += 1u)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, fn->call_args[off + a], ni, b, b0, bc);
                                }
                            }
                            else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
                            {
                                wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op0, ni, b, b0, bc);
                            }
                            else
                            {
                                const uint32_t nops = wf_b2_ir_std_op_count(op);
                                if (nops >= 1u)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op0, ni, b, b0, bc);
                                }
                                if (nops >= 2u)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op1, ni, b, b0, bc);
                                }
                                if (nops >= 3u)
                                {
                                    wf_b2_aos_mark_acyc(lbits, ucnt, &vb, ins.op2, ni, b, b0, bc);
                                }
                            }
                        }
                    }
                }
                else
                {
                    // Cyclic path: single pass seeds inst_bb + bb_has_call + DCE roots, then worklist fuses DCE & vuse!
                    uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, sz_ni4, 64u);
                    if (wl == NULL)
                    {
                        dce_ok = false;
                    }
                    else
                    {
                        uint32_t wl_top = 0u;
                        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
                        {
                            const uint32_t b = rpo_order[ri];
                            const WfOptBlock* const blk = &blocks[b];
                            const uint32_t b0 = blk->inst_off;
                            const uint32_t bc = blk->inst_count;
                            if (bc > max_bb)
                            {
                                max_bb = bc;
                            }
                            for (uint32_t i = b0; i < b0 + bc; i += 1u)
                            {
                                inst_bb[i] = b;
                                const WfOptInst ins = insts[i];
                                if (wf_b2_ir_is_root_side_effect(ins.op, ins.flags, ins.op0))
                                {
                                    const uint64_t bit = UINT64_C(1) << (i & 63u);
                                    uint64_t* const word = lbits + (i >> 6);
                                    if ((*word & bit) == 0u)
                                    {
                                        *word |= bit;
                                        wl[wl_top] = i;
                                        wl_top += 1u;
                                    }
                                }
                            }
                        }

                        uint32_t* const lreads = ctx->loop_reads;
                        while (wl_top > 0u && !vb.oom && !lb.oom)
                        {
                            wl_top -= 1u;
                            const uint32_t i = wl[wl_top];
                            live_cnt += 1u;
                            const WfOptInst ins = insts[i];
                            const uint8_t op = ins.op;
                            const uint32_t b = inst_bb[i];
                            const WfOptBlock* const blk = &blocks[b];
                            const uint32_t b0 = blk->inst_off;
                            const uint32_t bc = blk->inst_count;
                            const uint32_t ld = out->loop_depth[b];
                            const uint32_t lmult = ld > 0u ? (uint32_t)wf_b2_loop_weight(ld) : 0u;

                            if (wf_b2_aos_op_has_call(op))
                            {
                                ctx->bb_has_call[b] = 1u;
                                ccnt += 1u;
                            }
                            if (op == WF_IR_OP_PHI2)
                            {
                                wf_b2_aos_push_li(&lb, b, i);
                                const uint32_t p0 = preds[blk->pred_off + 0u];
                                if (p0 < nb && rpo_num[p0] != UINT32_MAX)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op0, ni, p0,
                                                      blocks[p0].inst_off, blocks[p0].inst_count);
                                }
                                const uint32_t p1 = preds[blk->pred_off + 1u];
                                if (p1 < nb && rpo_num[p1] != UINT32_MAX)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op1, ni, p1,
                                                      blocks[p1].inst_off, blocks[p1].inst_count);
                                }
                            }
                            else if (op == WF_IR_OP_PHI)
                            {
                                wf_b2_aos_push_li(&lb, b, i);
                                const uint64_t imm = auxs[i].imm_u64;
                                const uint32_t off = wf_ir_aux_lo(imm);
                                const uint32_t cnt = wf_ir_aux_hi(imm);
                                for (uint32_t a = 0u; a < cnt; a += 1u)
                                {
                                    const uint32_t pr = preds[blk->pred_off + a];
                                    if (pr < nb && rpo_num[pr] != UINT32_MAX)
                                    {
                                        wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, fn->phi_args[off + a], ni, pr,
                                                          blocks[pr].inst_off, blocks[pr].inst_count);
                                    }
                                }
                            }
                            else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                            {
                                if (op == WF_IR_OP_CALL_IND)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op0, ni, b, b0, bc);
                                    if (lmult != 0u && ins.op0 < ni)
                                    {
                                        lreads[ins.op0] += lmult;
                                    }
                                }
                                const uint64_t imm = auxs[i].imm_u64;
                                const uint32_t off = wf_ir_aux_lo(imm);
                                const uint32_t cnt = wf_ir_aux_hi(imm);
                                for (uint32_t a = 0u; a < cnt; a += 1u)
                                {
                                    const uint32_t v = fn->call_args[off + a];
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, v, ni, b, b0, bc);
                                    if (lmult != 0u && v < ni)
                                    {
                                        lreads[v] += lmult;
                                    }
                                }
                            }
                            else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
                            {
                                wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op0, ni, b, b0, bc);
                                if (lmult != 0u && ins.op0 < ni)
                                {
                                    lreads[ins.op0] += lmult;
                                }
                            }
                            else
                            {
                                const uint32_t nops = wf_b2_ir_std_op_count(op);
                                if (nops >= 1u)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op0, ni, b, b0, bc);
                                    if (lmult != 0u && ins.op0 < ni)
                                    {
                                        lreads[ins.op0] += lmult;
                                    }
                                }
                                if (nops >= 2u)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op1, ni, b, b0, bc);
                                    if (lmult != 0u && ins.op1 < ni)
                                    {
                                        lreads[ins.op1] += lmult;
                                    }
                                }
                                if (nops >= 3u)
                                {
                                    wf_b2_aos_mark_op(lbits, wl, &wl_top, ucnt, &vb, ins.op2, ni, b, b0, bc);
                                    if (lmult != 0u && ins.op2 < ni)
                                    {
                                        lreads[ins.op2] += lmult;
                                    }
                                }
                            }
                        }
                    }
                }

                ctx->max_bb_insts = max_bb;
                ctx->call_count = ccnt;
                out->live_inst_count = live_cnt;

                // Sparse SSA Path-Exploration Liveness (#4410 1b: zero O(V*B) bitmatrix!).
                if (dce_ok && !vb.oom && !lb.oom)
                {
                    uint32_t* const gen_bb = work->gen_bb;
                    uint8_t* const xcall = ctx->crosses_call;
                    const uint8_t* const bb_call = ctx->bb_has_call;
                    for (uint32_t xi = 0u; xi < vb.xbb_cnt && !lb.oom; xi += 1u)
                    {
                        const uint32_t v = xbb_list[xi];
                        const uint32_t dbb = inst_bb[v];
                        const uint32_t vgen = wf_b2_next_gen_bb(work, nb);
                        uint32_t top = 0u;
                        for (uint32_t ui = vuse_head[v]; ui != UINT32_MAX; ui = vb.vuse_next[ui])
                        {
                            const uint32_t ub = vb.vuse_bb[ui];
                            if (ub != dbb && gen_bb[ub] != vgen)
                            {
                                gen_bb[ub] = vgen;
                                bstack[top] = ub;
                                top += 1u;
                            }
                        }
                        while (top > 0u && !lb.oom)
                        {
                            top -= 1u;
                            const uint32_t cur = bstack[top];
                            wf_b2_aos_push_li(&lb, cur, v);
                            if (bb_call[cur] != 0u)
                            {
                                xcall[v] = 1u;
                            }
                            const WfOptBlock* const cb = &blocks[cur];
                            const uint32_t poff = cb->pred_off;
                            const uint32_t pcnt = cb->pred_count;
                            BUSTER_B2A_NOVEC
                            for (uint32_t p = 0u; p < pcnt; p += 1u)
                            {
                                const uint32_t pr = preds[poff + p];
                                if (rpo_num[pr] != UINT32_MAX && pr != dbb && gen_bb[pr] != vgen)
                                {
                                    gen_bb[pr] = vgen;
                                    bstack[top] = pr;
                                    top += 1u;
                                }
                            }
                        }
                    }

                    if (!lb.oom)
                    {
                        out->live_in_total = lb.cnt;
                        out->live_in_vals = (uint32_t*)wf_opt_ir_arena_alloc(
                            &work->arena, (size_t)(lb.cnt == 0u ? 1u : lb.cnt) * sizeof(uint32_t), 64u);
                        if (out->live_in_vals != NULL)
                        {
                            // Flat 2-pass counting scatter into CSR (zero linked-list pointer chasing!).
                            uint32_t cursor = 0u;
                            BUSTER_B2A_NOVEC
                            for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
                            {
                                const uint32_t b = rpo_order[ri];
                                out->live_in_off[b] = cursor;
                                bb_cur[b] = cursor;
                                cursor += out->live_in_cnt[b];
                            }
                            const uint32_t* const f_bb = lb.li_bb;
                            const uint32_t* const f_val = lb.li_val;
                            uint32_t* const dst_vals = out->live_in_vals;
                            const uint32_t nli = lb.cnt;
                            BUSTER_B2A_NOVEC
                            for (uint32_t k = 0u; k < nli; k += 1u)
                            {
                                const uint32_t b = f_bb[k];
                                dst_vals[bb_cur[b]] = f_val[k];
                                bb_cur[b] += 1u;
                            }
                            ok = true;
                        }
                    }
                }
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Arm A Kernel 2: K-Match (Direct Depth-1/2 Zen 5 Ordered AoS Jump-Table Matcher)
// ---------------------------------------------------------------------------

typedef struct WfB2AddrMatch WfB2AddrMatch;
struct WfB2AddrMatch
{
    uint32_t base_v;
    uint32_t idx_v;
    uint8_t scale_shift;
    uint8_t mem_flags; // BUSTER_WF_VMOP_F_MEM_RIP / MEM_FRAME / 0
    int32_t disp;
    uint32_t sym_id;
};

static inline void wf_b2_aos_dec_fold(uint32_t* use_cnt, uint8_t* folded, uint32_t v)
{
    if (use_cnt[v] > 0u)
    {
        use_cnt[v] -= 1u;
        if (use_cnt[v] == 0u)
        {
            folded[v] = 1u;
        }
    }
}

static inline WfB2AddrMatch wf_b2_aos_match_addr(const WfOptFunc* fn, const uint32_t* alloca_off, uint32_t* use_cnt,
                                                 uint8_t* folded, uint32_t b0, uint32_t bc, uint32_t ptr_v)
{
    WfB2AddrMatch am;
    am.base_v = ptr_v;
    am.idx_v = BUSTER_WF_IR_VAL_NONE;
    am.scale_shift = 0u;
    am.mem_flags = 0u;
    am.disp = 0;
    am.sym_id = 0u;

    const WfOptInst* const insts = fn->insts;
    const WfOptInstAux* const auxs = fn->aux;
    const WfOptInst pins = insts[ptr_v];
    if (pins.op == WF_IR_OP_ALLOCA && pins.op0 == BUSTER_WF_IR_VAL_NONE)
    {
        am.base_v = BUSTER_WF_IR_VAL_NONE;
        am.mem_flags = BUSTER_WF_VMOP_F_MEM_FRAME;
        am.disp = -(int32_t)alloca_off[ptr_v];
        wf_b2_aos_dec_fold(use_cnt, folded, ptr_v);
    }
    else if (pins.op == WF_IR_OP_SYMADDR)
    {
        am.base_v = BUSTER_WF_IR_VAL_NONE;
        am.mem_flags = BUSTER_WF_VMOP_F_MEM_RIP;
        am.sym_id = wf_ir_aux_lo(auxs[ptr_v].imm_u64);
        wf_b2_aos_dec_fold(use_cnt, folded, ptr_v);
    }
    else if (pins.op == WF_IR_OP_PTRADD && use_cnt[ptr_v] == 1u && (uint32_t)(ptr_v - b0) < bc)
    {
        const uint32_t p0 = pins.op0;
        const uint32_t p1 = pins.op1;
        const WfOptInst i1 = insts[p1];
        if (i1.op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[p1].imm_u64))
        {
            const int32_t d = (int32_t)(int64_t)auxs[p1].imm_u64;
            folded[ptr_v] = 1u;
            use_cnt[ptr_v] = 0u;
            wf_b2_aos_dec_fold(use_cnt, folded, p1);
            const WfOptInst i0 = insts[p0];
            if (i0.op == WF_IR_OP_ALLOCA && i0.op0 == BUSTER_WF_IR_VAL_NONE)
            {
                am.base_v = BUSTER_WF_IR_VAL_NONE;
                am.mem_flags = BUSTER_WF_VMOP_F_MEM_FRAME;
                am.disp = -(int32_t)alloca_off[p0] + d;
                wf_b2_aos_dec_fold(use_cnt, folded, p0);
            }
            else if (i0.op == WF_IR_OP_SYMADDR)
            {
                am.base_v = BUSTER_WF_IR_VAL_NONE;
                am.mem_flags = BUSTER_WF_VMOP_F_MEM_RIP;
                am.sym_id = wf_ir_aux_lo(auxs[p0].imm_u64);
                am.disp = d;
                wf_b2_aos_dec_fold(use_cnt, folded, p0);
            }
            else if (i0.op == WF_IR_OP_PTRADD && use_cnt[p0] == 1u && (uint32_t)(p0 - b0) < bc &&
                     insts[i0.op1].ty == WF_IR_TY_I64)
            {
                const uint32_t q1 = i0.op1;
                folded[p0] = 1u;
                use_cnt[p0] = 0u;
                am.base_v = i0.op0;
                am.disp = d;
                if (insts[q1].op == WF_IR_OP_SHL && use_cnt[q1] == 1u && (uint32_t)(q1 - b0) < bc &&
                    insts[insts[q1].op1].op == WF_IR_OP_ICONST && auxs[insts[q1].op1].imm_u64 <= 3u)
                {
                    const uint32_t sc_id = insts[q1].op1;
                    am.idx_v = insts[q1].op0;
                    am.scale_shift = (uint8_t)auxs[sc_id].imm_u64;
                    folded[q1] = 1u;
                    use_cnt[q1] = 0u;
                    wf_b2_aos_dec_fold(use_cnt, folded, sc_id);
                }
                else
                {
                    am.idx_v = q1;
                }
            }
            else
            {
                am.base_v = p0;
                am.disp = d;
            }
        }
        else if (i1.ty == WF_IR_TY_I64)
        {
            folded[ptr_v] = 1u;
            use_cnt[ptr_v] = 0u;
            am.base_v = p0;
            if (i1.op == WF_IR_OP_SHL && use_cnt[p1] == 1u && (uint32_t)(p1 - b0) < bc &&
                insts[i1.op1].op == WF_IR_OP_ICONST && auxs[i1.op1].imm_u64 <= 3u)
            {
                const uint32_t sc_id = i1.op1;
                am.idx_v = i1.op0;
                am.scale_shift = (uint8_t)auxs[sc_id].imm_u64;
                folded[p1] = 1u;
                use_cnt[p1] = 0u;
                wf_b2_aos_dec_fold(use_cnt, folded, sc_id);
            }
            else
            {
                am.idx_v = p1;
            }
        }
    }
    return am;
}

static inline bool wf_b2_aos_can_fold_load(const WfOptInst* insts, const uint32_t* use_cnt, const uint16_t* bb_ep,
                                           uint32_t b0, uint32_t bc, uint16_t cur_ep, uint32_t v, bool allow_subword)
{
    bool ok = false;
    if ((uint32_t)(v - b0) < bc)
    {
        const WfOptInst ins = insts[v];
        if (ins.op == WF_IR_OP_LOAD && (ins.flags & BUSTER_WF_IR_F_VOLATILE) == 0u && use_cnt[v] == 1u &&
            bb_ep[v - b0] == cur_ep)
        {
            const uint8_t w = wf_b2_type_width(ins.ty);
            if (allow_subword || w == 4u || w == 8u)
            {
                ok = true;
            }
        }
    }
    return ok;
}

static inline void wf_b2_aos_push_vmop(WfOptMop* dst, uint32_t* cnt, uint32_t cap, WfOptMop m, bool* oom)
{
    if (__builtin_expect(*cnt < cap, 1))
    {
        dst[*cnt] = m;
        *cnt += 1u;
    }
    else
    {
        *oom = true;
    }
}

BUSTER_B2A_COLD_PMOST
static void wf_b2_aos_match_rare(WfOptMop* m, WfOptInst ins, uint64_t imm)
{
    switch (ins.op)
    {
        case WF_IR_OP_MEMCPY:
            m->op = WF_MOP2_MEMCPY;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->v_src2 = ins.op2;
            break;
        case WF_IR_OP_MEMMOVE:
            m->op = WF_MOP2_MEMMOVE;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->v_src2 = ins.op2;
            break;
        case WF_IR_OP_MEMSET:
            m->op = WF_MOP2_MEMSET;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->v_src2 = ins.op2;
            break;
        case WF_IR_OP_AGG_LOAD:
            m->op = WF_MOP2_AGG_LOAD;
            m->v_src0 = ins.op0;
            m->aux = wf_ir_aux_lo(imm);
            break;
        case WF_IR_OP_AGG_STORE:
            m->op = WF_MOP2_AGG_STORE;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->aux = wf_ir_aux_lo(imm);
            break;
        case WF_IR_OP_ATOMIC_LOAD:
            m->op = WF_MOP2_ATOMIC_LOAD;
            m->v_src0 = ins.op0;
            break;
        case WF_IR_OP_ATOMIC_STORE:
            m->op = WF_MOP2_ATOMIC_STORE;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            break;
        case WF_IR_OP_ATOMIC_RMW:
            m->op = WF_MOP2_ATOMIC_RMW;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->aux = wf_ir_aux_lo(imm);
            break;
        case WF_IR_OP_ATOMIC_CAS:
            m->op = WF_MOP2_ATOMIC_CAS;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->v_src2 = ins.op2;
            break;
        case WF_IR_OP_FENCE:
            m->op = WF_MOP2_FENCE;
            break;
        case WF_IR_OP_LOAD_ALIGNED_PAGE:
            m->op = WF_MOP2_VLOAD_PAGE;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->v_src2 = ins.op2;
            break;
        case WF_IR_OP_VBROADCAST:
            m->op = WF_MOP2_VBROADCAST;
            m->v_src0 = ins.op0;
            break;
        case WF_IR_OP_VEXTRACT_LANE:
            m->op = WF_MOP2_VEXTRACT;
            m->v_src0 = ins.op0;
            m->aux = wf_ir_aux_lo(imm);
            break;
        case WF_IR_OP_VINSERT_LANE:
            m->op = WF_MOP2_VINSERT;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            m->aux = wf_ir_aux_lo(imm);
            break;
        case WF_IR_OP_INLINE_ASM:
            m->op = WF_MOP2_INLINE_ASM;
            break;
        case WF_IR_OP_VA_START:
            m->op = WF_MOP2_VA_START;
            m->v_src0 = ins.op0;
            break;
        case WF_IR_OP_VA_ARG:
            m->op = WF_MOP2_VA_ARG;
            m->v_src0 = ins.op0;
            break;
        case WF_IR_OP_VA_COPY:
            m->op = WF_MOP2_VA_COPY;
            m->v_src0 = ins.op0;
            m->v_src1 = ins.op1;
            break;
        default:
            m->op = WF_MOP2_VA_END;
            m->v_src0 = ins.op0;
            break;
    }
}

BUSTER_B2A_NOINLINE
static bool wf_b2_aos_match(WfOptB2Work* work, const WfOptFunc* fn, WfOptB2FuncOut* out, WfB2AosCtx* ctx)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t ni_nz = ni == 0u ? 1u : ni;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint32_t max_bb = ctx->max_bb_insts == 0u ? 1u : ctx->max_bb_insts;

    const size_t sz_ni1 = ((size_t)ni_nz + 7u) & ~(size_t)7u;
    const size_t sz_nb4 = (size_t)nb_nz * sizeof(uint32_t);
    const size_t sz_ni4 = (size_t)ni_nz * sizeof(uint32_t);
    const uint32_t vmop_cap = ni * 2u + fn->call_arg_count + nb * 2u + 64u;
    const uint32_t rev_cap = (max_bb * 2u + fn->call_arg_count + 64u < vmop_cap)
                                 ? (max_bb * 2u + fn->call_arg_count + 64u)
                                 : vmop_cap;

    uint8_t* const zslab = (uint8_t*)wf_opt_ir_arena_zalloc(&work->arena, sz_ni1 + sz_nb4 * 2u + sz_ni4, 64u);
    uint16_t* const bb_ep = (uint16_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)max_bb * sizeof(uint16_t), 64u);
    WfOptMop* const tmp_rev = (WfOptMop*)wf_opt_ir_arena_alloc(&work->arena, (size_t)rev_cap * sizeof(WfOptMop), 64u);
    out->vmops = (WfOptMop*)wf_opt_ir_arena_alloc(&work->arena, (size_t)vmop_cap * sizeof(WfOptMop), 64u);

    if (zslab != NULL && bb_ep != NULL && tmp_rev != NULL && out->vmops != NULL)
    {
        out->folded_away = zslab;
        out->bb_vmop_off = (uint32_t*)(zslab + sz_ni1);
        out->bb_vmop_cnt = (uint32_t*)(zslab + sz_ni1 + sz_nb4);
        ctx->alloca_off = (uint32_t*)(zslab + sz_ni1 + sz_nb4 * 2u);

        const WfOptInst* const insts = fn->insts;
        const WfOptInstAux* const auxs = fn->aux;
        const WfOptBlock* const blocks = fn->blocks;
        const uint64_t* const lbits = out->live_bits;
        uint32_t* const ucnt = ctx->use_cnt;
        uint8_t* const folded = out->folded_away;
        uint32_t* const alloca_off = ctx->alloca_off;

        // Per-block L1-hot mem_epoch + static ALLOCA offset assignment + backward jump-table selection!
        // Static ALLOCAs always dominate their uses (rpo(def) <= rpo(use)), so assigning offsets in RPO
        // inside this single per-block forward scan eliminates a full pass over all fn->insts[]!
        uint32_t frame_off = 0u;
        uint32_t total_mops = 0u;
        bool oom = false;
        for (uint32_t ri = 0u; ri < out->rpo_count && !oom; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const WfOptBlock* const blk = &blocks[b];
            const uint32_t b0 = blk->inst_off;
            const uint32_t bc = blk->inst_count;
            const uint32_t pcnt = blk->phi_count;

            // Compute L1-resident per-block mem_epoch & static ALLOCA offsets (warms fn->insts[b0..b0+bc] into L1D!).
            uint16_t ep = 0u;
            BUSTER_B2A_NOVEC
            for (uint32_t k = pcnt; k < bc; k += 1u)
            {
                const uint32_t i = b0 + k;
                bb_ep[k] = ep;
                if (((lbits[i >> 6] >> (i & 63u)) & 1u) != 0u)
                {
                    const uint8_t iop = insts[i].op;
                    if (wf_b2_ir_is_mem_barrier(iop, insts[i].flags))
                    {
                        ep = (uint16_t)(ep + 1u);
                    }
                    else if (iop == WF_IR_OP_ALLOCA && insts[i].op0 == BUSTER_WF_IR_VAL_NONE)
                    {
                        const uint64_t imm = auxs[i].imm_u64;
                        uint32_t sz = wf_ir_aux_lo(imm);
                        uint32_t al = wf_ir_aux_hi(imm);
                        if (sz == 0u)
                        {
                            sz = 8u;
                        }
                        if (al < 8u)
                        {
                            al = 8u;
                        }
                        frame_off = (frame_off + sz + al - 1u) & ~(al - 1u);
                        alloca_off[i] = frame_off;
                    }
                }
            }

            uint32_t rcnt = 0u;
            out->bb_vmop_off[b] = total_mops;

            for (uint32_t k = bc; k > pcnt && !oom; k -= 1u)
            {
                const uint32_t idx = k - 1u;
                const uint32_t i = b0 + idx;
                if (((lbits[i >> 6] >> (i & 63u)) & 1u) == 0u || folded[i] != 0u)
                {
                    continue;
                }
                const WfOptInst ins = insts[i];
                const uint8_t op = ins.op;
                if (op == WF_IR_OP_NOP)
                {
                    continue;
                }

                WfOptMop m;
                m.op = WF_MOP2_NOP;
                m.width = wf_b2_type_width(ins.ty);
                m.cc_scale = 0u;
                m.flags = wf_b2_ir_is_root_side_effect(op, ins.flags, ins.op0) ? BUSTER_WF_VMOP_F_SIDE_EFFECT : 0u;
                m.ir_id = i;
                m.v_dst = ins.ty != WF_IR_TY_VOID ? i : BUSTER_WF_IR_VAL_NONE;
                m.v_src0 = BUSTER_WF_IR_VAL_NONE;
                m.v_src1 = BUSTER_WF_IR_VAL_NONE;
                m.v_src2 = BUSTER_WF_IR_VAL_NONE;
                m.disp = 0;
                m.aux = 0u;

                switch (op)
                {
                    case WF_IR_OP_PARAM:
                        m.op = WF_MOP2_PARAM_IN;
                        m.aux = wf_ir_aux_lo(auxs[i].imm_u64);
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_ICONST:
                    {
                        const uint64_t imm = auxs[i].imm_u64;
                        if (wf_b2_fits_i32(imm))
                        {
                            m.op = WF_MOP2_MOV_RI32;
                            m.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
                            m.disp = (int32_t)(int64_t)imm;
                            m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(m.disp));
                        }
                        else
                        {
                            m.op = WF_MOP2_MOV_RI64;
                            m.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
                            m.disp = (int32_t)(uint32_t)(imm & UINT64_C(0xFFFFFFFF));
                            m.aux = (uint32_t)(imm >> 32);
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_FCONST:
                    {
                        const uint64_t imm = auxs[i].imm_u64;
                        m.op = WF_MOP2_MOV_FCONST;
                        m.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
                        m.disp = (int32_t)(uint32_t)(imm & UINT64_C(0xFFFFFFFF));
                        m.aux = (uint32_t)(imm >> 32);
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_SYMADDR:
                    case WF_IR_OP_BLOCKADDR:
                        m.op = WF_MOP2_LEA_RIP;
                        m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_RIP);
                        m.aux = wf_ir_aux_lo(auxs[i].imm_u64);
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_ALLOCA:
                        if (ins.op0 == BUSTER_WF_IR_VAL_NONE)
                        {
                            m.op = WF_MOP2_LEA_FRAME;
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME);
                            m.disp = -(int32_t)alloca_off[i];
                        }
                        else
                        {
                            m.op = WF_MOP2_ALL_DYN;
                            m.v_src0 = ins.op0;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_UNDEF:
                        m.op = WF_MOP2_MOV_UNDEF;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_LOAD:
                    {
                        const WfB2AddrMatch am =
                            wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, ins.op0);
                        m.op = WF_MOP2_LOAD;
                        m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                        m.v_src0 = am.base_v;
                        m.v_src1 = am.idx_v;
                        m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                        m.disp = am.disp;
                        m.aux = am.sym_id;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_STORE:
                    {
                        const uint32_t ptr_v = ins.op0;
                        const uint32_t val_v = ins.op1;
                        const WfOptInst vins = insts[val_v];
                        m.width = wf_b2_type_width(vins.ty);
                        bool did_rmw = false;
                        if ((ins.flags & BUSTER_WF_IR_F_VOLATILE) == 0u && ucnt[val_v] == 1u &&
                            (uint32_t)(val_v - b0) < bc &&
                            (vins.op == WF_IR_OP_ADD || vins.op == WF_IR_OP_SUB || vins.op == WF_IR_OP_AND ||
                             vins.op == WF_IR_OP_OR || vins.op == WF_IR_OP_XOR))
                        {
                            uint32_t lid = BUSTER_WF_IR_VAL_NONE;
                            uint32_t rhs = BUSTER_WF_IR_VAL_NONE;
                            const uint16_t cur_ep = bb_ep[idx];
                            if (wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, vins.op0, false) &&
                                insts[vins.op0].op0 == ptr_v)
                            {
                                lid = vins.op0;
                                rhs = vins.op1;
                            }
                            else if (vins.op != WF_IR_OP_SUB &&
                                     wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, vins.op1, false) &&
                                     insts[vins.op1].op0 == ptr_v)
                            {
                                lid = vins.op1;
                                rhs = vins.op0;
                            }
                            if (lid != BUSTER_WF_IR_VAL_NONE)
                            {
                                folded[val_v] = 1u;
                                ucnt[val_v] = 0u;
                                folded[lid] = 1u;
                                ucnt[lid] = 0u;
                                if (ucnt[ptr_v] > 0u)
                                {
                                    ucnt[ptr_v] -= 1u;
                                }
                                const WfB2AddrMatch am =
                                    wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, ptr_v);
                                m.op = vins.op == WF_IR_OP_ADD
                                           ? WF_MOP2_RMW_ADD
                                           : (vins.op == WF_IR_OP_SUB
                                                  ? WF_MOP2_RMW_SUB
                                                  : (vins.op == WF_IR_OP_AND
                                                         ? WF_MOP2_RMW_AND
                                                         : (vins.op == WF_IR_OP_OR ? WF_MOP2_RMW_OR
                                                                                   : WF_MOP2_RMW_XOR)));
                                m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                                m.v_src0 = am.base_v;
                                m.v_src1 = am.idx_v;
                                m.disp = am.disp;
                                m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                                if (insts[rhs].op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[rhs].imm_u64))
                                {
                                    m.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
                                    m.aux = (uint32_t)(int32_t)(int64_t)auxs[rhs].imm_u64;
                                    wf_b2_aos_dec_fold(ucnt, folded, rhs);
                                }
                                else
                                {
                                    m.v_src2 = rhs;
                                }
                                wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                                did_rmw = true;
                            }
                        }
                        if (!did_rmw)
                        {
                            const WfB2AddrMatch am =
                                wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, ptr_v);
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                            m.v_src0 = am.base_v;
                            m.v_src1 = am.idx_v;
                            m.disp = am.disp;
                            m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                            if (vins.op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[val_v].imm_u64) &&
                                am.mem_flags != BUSTER_WF_VMOP_F_MEM_RIP)
                            {
                                m.op = WF_MOP2_STORE_MI;
                                m.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
                                m.aux = (uint32_t)(int32_t)(int64_t)auxs[val_v].imm_u64;
                                wf_b2_aos_dec_fold(ucnt, folded, val_v);
                            }
                            else
                            {
                                m.op = WF_MOP2_STORE;
                                m.v_src2 = val_v;
                                m.aux = am.sym_id;
                            }
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        }
                        break;
                    }

                    case WF_IR_OP_PTRADD:
                    {
                        const uint32_t p0 = ins.op0;
                        const uint32_t p1 = ins.op1;
                        m.op = WF_MOP2_LEA_SIB;
                        m.v_src0 = p0;
                        if (insts[p1].op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[p1].imm_u64))
                        {
                            m.disp = (int32_t)(int64_t)auxs[p1].imm_u64;
                            wf_b2_aos_dec_fold(ucnt, folded, p1);
                        }
                        else if (insts[p1].op == WF_IR_OP_SHL && ucnt[p1] == 1u && (uint32_t)(p1 - b0) < bc &&
                                 insts[insts[p1].op1].op == WF_IR_OP_ICONST && auxs[insts[p1].op1].imm_u64 <= 3u)
                        {
                            const uint32_t sc_id = insts[p1].op1;
                            m.v_src1 = insts[p1].op0;
                            m.cc_scale = wf_b2_pack_cc_scale(0u, (uint8_t)auxs[sc_id].imm_u64, false);
                            folded[p1] = 1u;
                            ucnt[p1] = 0u;
                            wf_b2_aos_dec_fold(ucnt, folded, sc_id);
                        }
                        else
                        {
                            m.v_src1 = p1;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_ADD:
                    case WF_IR_OP_SUB:
                    case WF_IR_OP_MUL:
                    case WF_IR_OP_AND:
                    case WF_IR_OP_OR:
                    case WF_IR_OP_XOR:
                    {
                        uint32_t a = ins.op0;
                        uint32_t rhs = ins.op1;
                        const bool commut = (op != WF_IR_OP_SUB);
                        bool matched_spec = false;
                        if (op == WF_IR_OP_AND && (m.width == 4u || m.width == 8u))
                        {
                            if (insts[rhs].op == WF_IR_OP_NOT && ucnt[rhs] == 1u && (uint32_t)(rhs - b0) < bc)
                            {
                                folded[rhs] = 1u;
                                ucnt[rhs] = 0u;
                                m.op = WF_MOP2_ANDN;
                                m.v_src0 = insts[rhs].op0;
                                m.v_src1 = a;
                                matched_spec = true;
                            }
                            else if (insts[a].op == WF_IR_OP_NOT && ucnt[a] == 1u && (uint32_t)(a - b0) < bc)
                            {
                                folded[a] = 1u;
                                ucnt[a] = 0u;
                                m.op = WF_MOP2_ANDN;
                                m.v_src0 = insts[a].op0;
                                m.v_src1 = rhs;
                                matched_spec = true;
                            }
                            else if (insts[rhs].op == WF_IR_OP_NEG && ucnt[rhs] == 1u && (uint32_t)(rhs - b0) < bc &&
                                     insts[rhs].op0 == a)
                            {
                                folded[rhs] = 1u;
                                ucnt[rhs] = 0u;
                                m.op = WF_MOP2_BLSI;
                                m.v_src0 = a;
                                matched_spec = true;
                            }
                            else if (insts[rhs].op == WF_IR_OP_SUB && ucnt[rhs] == 1u && (uint32_t)(rhs - b0) < bc &&
                                     insts[rhs].op0 == a && insts[insts[rhs].op1].op == WF_IR_OP_ICONST &&
                                     auxs[insts[rhs].op1].imm_u64 == 1u)
                            {
                                const uint32_t c1 = insts[rhs].op1;
                                folded[rhs] = 1u;
                                ucnt[rhs] = 0u;
                                wf_b2_aos_dec_fold(ucnt, folded, c1);
                                m.op = WF_MOP2_BLSR;
                                m.v_src0 = a;
                                matched_spec = true;
                            }
                        }
                        if (!matched_spec && op == WF_IR_OP_ADD && (m.width == 4u || m.width == 8u))
                        {
                            if (insts[rhs].op == WF_IR_OP_SHL && ucnt[rhs] == 1u && (uint32_t)(rhs - b0) < bc &&
                                insts[insts[rhs].op1].op == WF_IR_OP_ICONST && auxs[insts[rhs].op1].imm_u64 >= 1u &&
                                auxs[insts[rhs].op1].imm_u64 <= 3u)
                            {
                                const uint32_t sc_id = insts[rhs].op1;
                                folded[rhs] = 1u;
                                ucnt[rhs] = 0u;
                                wf_b2_aos_dec_fold(ucnt, folded, sc_id);
                                m.op = WF_MOP2_LEA_SIB;
                                m.v_src0 = a;
                                m.v_src1 = insts[rhs].op0;
                                m.cc_scale = wf_b2_pack_cc_scale(0u, (uint8_t)auxs[sc_id].imm_u64, false);
                                matched_spec = true;
                            }
                        }
                        if (!matched_spec)
                        {
                            if (commut && insts[a].op == WF_IR_OP_ICONST && insts[rhs].op != WF_IR_OP_ICONST)
                            {
                                const uint32_t t = a;
                                a = rhs;
                                rhs = t;
                            }
                            if (insts[rhs].op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[rhs].imm_u64))
                            {
                                const int32_t imm = (int32_t)(int64_t)auxs[rhs].imm_u64;
                                wf_b2_aos_dec_fold(ucnt, folded, rhs);
                                if (op == WF_IR_OP_ADD && (m.width == 4u || m.width == 8u) && ucnt[a] > 1u)
                                {
                                    m.op = WF_MOP2_LEA_SIB;
                                    m.v_src0 = a;
                                    m.disp = imm;
                                    m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm));
                                }
                                else
                                {
                                    m.op = op == WF_IR_OP_ADD
                                               ? WF_MOP2_ADD_RI
                                               : (op == WF_IR_OP_SUB
                                                      ? WF_MOP2_SUB_RI
                                                      : (op == WF_IR_OP_MUL
                                                             ? WF_MOP2_MUL_RI
                                                             : (op == WF_IR_OP_AND
                                                                    ? WF_MOP2_AND_RI
                                                                    : (op == WF_IR_OP_OR ? WF_MOP2_OR_RI
                                                                                         : WF_MOP2_XOR_RI))));
                                    m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_IMM |
                                                         (op != WF_IR_OP_MUL ? BUSTER_WF_VMOP_F_TWO_ADDR : 0u));
                                    m.v_src0 = a;
                                    m.disp = imm;
                                    m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm));
                                }
                            }
                            else
                            {
                                uint32_t fold_load = BUSTER_WF_IR_VAL_NONE;
                                uint32_t reg_op = a;
                                const uint16_t cur_ep = bb_ep[idx];
                                if (wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, rhs, false))
                                {
                                    fold_load = rhs;
                                    reg_op = a;
                                }
                                else if (commut &&
                                         wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, a, false))
                                {
                                    fold_load = a;
                                    reg_op = rhs;
                                }
                                if (fold_load != BUSTER_WF_IR_VAL_NONE)
                                {
                                    folded[fold_load] = 1u;
                                    ucnt[fold_load] = 0u;
                                    const WfB2AddrMatch am = wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc,
                                                                                  insts[fold_load].op0);
                                    m.op = op == WF_IR_OP_ADD
                                               ? WF_MOP2_ADD_RM
                                               : (op == WF_IR_OP_SUB
                                                      ? WF_MOP2_SUB_RM
                                                      : (op == WF_IR_OP_MUL
                                                             ? WF_MOP2_MUL_RM
                                                             : (op == WF_IR_OP_AND
                                                                    ? WF_MOP2_AND_RM
                                                                    : (op == WF_IR_OP_OR ? WF_MOP2_OR_RM
                                                                                         : WF_MOP2_XOR_RM))));
                                    m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_HAS_MEM |
                                                         am.mem_flags);
                                    m.v_src0 = reg_op;
                                    m.v_src1 = am.base_v;
                                    m.v_src2 = am.idx_v;
                                    m.disp = am.disp;
                                    m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                                    m.aux = fold_load;
                                }
                                else if (op == WF_IR_OP_ADD && (m.width == 4u || m.width == 8u) && ucnt[a] > 1u &&
                                         ucnt[rhs] > 1u)
                                {
                                    m.op = WF_MOP2_LEA_SIB;
                                    m.v_src0 = a;
                                    m.v_src1 = rhs;
                                }
                                else
                                {
                                    m.op = op == WF_IR_OP_ADD
                                               ? WF_MOP2_ADD_RR
                                               : (op == WF_IR_OP_SUB
                                                      ? WF_MOP2_SUB_RR
                                                      : (op == WF_IR_OP_MUL
                                                             ? WF_MOP2_MUL_RR
                                                             : (op == WF_IR_OP_AND
                                                                    ? WF_MOP2_AND_RR
                                                                    : (op == WF_IR_OP_OR ? WF_MOP2_OR_RR
                                                                                         : WF_MOP2_XOR_RR))));
                                    m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD |
                                                         (commut ? BUSTER_WF_VMOP_F_COMMUT : 0u));
                                    m.v_src0 = a;
                                    m.v_src1 = rhs;
                                }
                            }
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_SHL:
                    case WF_IR_OP_LSHR:
                    case WF_IR_OP_ASHR:
                    {
                        const uint32_t a = ins.op0;
                        const uint32_t s = ins.op1;
                        if (insts[s].op == WF_IR_OP_ICONST)
                        {
                            m.op = op == WF_IR_OP_SHL ? WF_MOP2_SHL_RI
                                                      : (op == WF_IR_OP_LSHR ? WF_MOP2_SHR_RI : WF_MOP2_SAR_RI);
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_HAS_IMM);
                            m.v_src0 = a;
                            m.disp = (int32_t)(auxs[s].imm_u64 & 63u);
                            m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, true);
                            wf_b2_aos_dec_fold(ucnt, folded, s);
                        }
                        else
                        {
                            m.op = op == WF_IR_OP_SHL ? WF_MOP2_SHLX
                                                      : (op == WF_IR_OP_LSHR ? WF_MOP2_SHRX : WF_MOP2_SARX);
                            m.v_src0 = a;
                            m.v_src1 = s;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_NEG:
                    case WF_IR_OP_NOT:
                        m.op = op == WF_IR_OP_NEG ? WF_MOP2_NEG : WF_MOP2_NOT;
                        m.flags |= BUSTER_WF_VMOP_F_TWO_ADDR;
                        m.v_src0 = ins.op0;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_SDIV:
                    case WF_IR_OP_UDIV:
                    case WF_IR_OP_SREM:
                    case WF_IR_OP_UREM:
                        m.op = op == WF_IR_OP_SDIV ? WF_MOP2_IDIV
                                                   : (op == WF_IR_OP_UDIV ? WF_MOP2_UDIV
                                                                          : (op == WF_IR_OP_SREM ? WF_MOP2_IREM
                                                                                                 : WF_MOP2_UREM));
                        m.v_src0 = ins.op0;
                        m.v_src1 = ins.op1;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_FADD:
                    case WF_IR_OP_FSUB:
                    case WF_IR_OP_FMUL:
                    case WF_IR_OP_FDIV:
                    {
                        const uint32_t a = ins.op0;
                        const uint32_t rhs = ins.op1;
                        const bool commut = (op == WF_IR_OP_FADD || op == WF_IR_OP_FMUL);
                        uint32_t fold_load = BUSTER_WF_IR_VAL_NONE;
                        uint32_t reg_op = a;
                        const uint16_t cur_ep = bb_ep[idx];
                        if (wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, rhs, false))
                        {
                            fold_load = rhs;
                            reg_op = a;
                        }
                        else if (commut && wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, cur_ep, a, false))
                        {
                            fold_load = a;
                            reg_op = rhs;
                        }
                        if (fold_load != BUSTER_WF_IR_VAL_NONE)
                        {
                            folded[fold_load] = 1u;
                            ucnt[fold_load] = 0u;
                            const WfB2AddrMatch am =
                                wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, insts[fold_load].op0);
                            m.op = op == WF_IR_OP_FADD
                                       ? WF_MOP2_FADD_RM
                                       : (op == WF_IR_OP_FSUB ? WF_MOP2_FSUB_RM
                                                              : (op == WF_IR_OP_FMUL ? WF_MOP2_FMUL_RM : WF_MOP2_FDIV_RM));
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                            m.v_src0 = reg_op;
                            m.v_src1 = am.base_v;
                            m.v_src2 = am.idx_v;
                            m.disp = am.disp;
                            m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                            m.aux = fold_load;
                        }
                        else
                        {
                            m.op = op == WF_IR_OP_FADD
                                       ? WF_MOP2_FADD_RR
                                       : (op == WF_IR_OP_FSUB ? WF_MOP2_FSUB_RR
                                                              : (op == WF_IR_OP_FMUL ? WF_MOP2_FMUL_RR : WF_MOP2_FDIV_RR));
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_SPILL_FOLD | (commut ? BUSTER_WF_VMOP_F_COMMUT : 0u));
                            m.v_src0 = a;
                            m.v_src1 = rhs;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_FNEG:
                    case WF_IR_OP_FMA:
                        m.op = op == WF_IR_OP_FNEG ? WF_MOP2_FNEG : WF_MOP2_FMA;
                        m.v_src0 = ins.op0;
                        if (op == WF_IR_OP_FMA)
                        {
                            m.v_src1 = ins.op1;
                            m.v_src2 = ins.op2;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_COND_BR:
                    {
                        const uint32_t cond = ins.op0;
                        const WfOptInst cins = insts[cond];
                        WfOptMop jmp_m = m;
                        jmp_m.op = WF_MOP2_JCC;
                        jmp_m.v_dst = BUSTER_WF_IR_VAL_NONE;
                        jmp_m.disp = (int32_t)ins.op1;
                        jmp_m.aux = ins.op2;

                        WfOptMop cmp_m;
                        cmp_m.cc_scale = 0u;
                        cmp_m.flags = 0u;
                        cmp_m.ir_id = i;
                        cmp_m.v_dst = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.v_src0 = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.v_src1 = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.v_src2 = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.disp = 0;
                        cmp_m.aux = 0u;

                        if (cins.op == WF_IR_OP_ICMP && ucnt[cond] == 1u && (uint32_t)(cond - b0) < bc)
                        {
                            folded[cond] = 1u;
                            ucnt[cond] = 0u;
                            uint32_t pred = wf_ir_aux_lo(auxs[cond].imm_u64);
                            uint32_t ca = cins.op0;
                            uint32_t cb = cins.op1;
                            if (insts[ca].op == WF_IR_OP_ICONST && insts[cb].op != WF_IR_OP_ICONST)
                            {
                                const uint32_t t = ca;
                                ca = cb;
                                cb = t;
                                pred = wf_b2_icmp_swap(pred);
                            }
                            jmp_m.cc_scale = wf_b2_pack_cc_scale(wf_b2_icmp_to_x86_cc(pred), 0u, false);
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, jmp_m, &oom);

                            cmp_m.width = wf_b2_type_width(insts[ca].ty);
                            if (insts[cb].op == WF_IR_OP_ICONST && wf_b2_fits_i32(auxs[cb].imm_u64))
                            {
                                const int32_t imm = (int32_t)(int64_t)auxs[cb].imm_u64;
                                wf_b2_aos_dec_fold(ucnt, folded, cb);
                                if (imm == 0 && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE) &&
                                    insts[ca].op == WF_IR_OP_AND && ucnt[ca] == 1u && (uint32_t)(ca - b0) < bc)
                                {
                                    folded[ca] = 1u;
                                    ucnt[ca] = 0u;
                                    cmp_m.op = WF_MOP2_TEST_RR;
                                    cmp_m.v_src0 = insts[ca].op0;
                                    cmp_m.v_src1 = insts[ca].op1;
                                }
                                else if (imm == 0 && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE))
                                {
                                    cmp_m.op = WF_MOP2_TEST_RR;
                                    cmp_m.v_src0 = ca;
                                    cmp_m.v_src1 = ca;
                                }
                                else
                                {
                                    cmp_m.op = WF_MOP2_CMP_RI;
                                    cmp_m.flags = BUSTER_WF_VMOP_F_HAS_IMM;
                                    cmp_m.v_src0 = ca;
                                    cmp_m.disp = imm;
                                    cmp_m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm));
                                }
                            }
                            else if (wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, bb_ep[idx], cb, false))
                            {
                                folded[cb] = 1u;
                                ucnt[cb] = 0u;
                                const WfB2AddrMatch am =
                                    wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, insts[cb].op0);
                                cmp_m.op = WF_MOP2_CMP_RM;
                                cmp_m.flags = (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                                cmp_m.v_src0 = ca;
                                cmp_m.v_src1 = am.base_v;
                                cmp_m.v_src2 = am.idx_v;
                                cmp_m.disp = am.disp;
                                cmp_m.cc_scale = wf_b2_pack_cc_scale(0u, am.scale_shift, false);
                                cmp_m.aux = cb;
                            }
                            else
                            {
                                cmp_m.op = WF_MOP2_CMP_RR;
                                cmp_m.flags = BUSTER_WF_VMOP_F_SPILL_FOLD;
                                cmp_m.v_src0 = ca;
                                cmp_m.v_src1 = cb;
                            }
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        }
                        else if (cins.op == WF_IR_OP_FCMP && ucnt[cond] == 1u && (uint32_t)(cond - b0) < bc)
                        {
                            folded[cond] = 1u;
                            ucnt[cond] = 0u;
                            const uint32_t pred = wf_ir_aux_lo(auxs[cond].imm_u64);
                            jmp_m.cc_scale = wf_b2_pack_cc_scale(wf_b2_fcmp_to_x86_cc(pred), 0u, false);
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, jmp_m, &oom);

                            cmp_m.op = WF_MOP2_UCOMIS_RR;
                            cmp_m.width = wf_b2_type_width(insts[cins.op0].ty);
                            cmp_m.flags = BUSTER_WF_VMOP_F_SPILL_FOLD;
                            cmp_m.v_src0 = cins.op0;
                            cmp_m.v_src1 = cins.op1;
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        }
                        else
                        {
                            jmp_m.cc_scale = wf_b2_pack_cc_scale(5u, 0u, false);
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, jmp_m, &oom);

                            cmp_m.op = WF_MOP2_TEST_RR;
                            cmp_m.width = 1u;
                            cmp_m.v_src0 = cond;
                            cmp_m.v_src1 = cond;
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        }
                        break;
                    }

                    case WF_IR_OP_ICMP:
                    case WF_IR_OP_FCMP:
                    {
                        const uint32_t pred = wf_ir_aux_lo(auxs[i].imm_u64);
                        const uint8_t cc = op == WF_IR_OP_ICMP ? wf_b2_icmp_to_x86_cc(pred) : wf_b2_fcmp_to_x86_cc(pred);
                        WfOptMop set_m = m;
                        set_m.op = WF_MOP2_SETCC;
                        set_m.width = 1u;
                        set_m.cc_scale = wf_b2_pack_cc_scale(cc, 0u, false);
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, set_m, &oom);

                        WfOptMop cmp_m;
                        cmp_m.width = wf_b2_type_width(insts[ins.op0].ty);
                        cmp_m.cc_scale = 0u;
                        cmp_m.flags = 0u;
                        cmp_m.ir_id = i;
                        cmp_m.v_dst = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.v_src0 = ins.op0;
                        cmp_m.v_src1 = ins.op1;
                        cmp_m.v_src2 = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.disp = 0;
                        cmp_m.aux = 0u;
                        if (op == WF_IR_OP_ICMP && insts[ins.op1].op == WF_IR_OP_ICONST &&
                            wf_b2_fits_i32(auxs[ins.op1].imm_u64))
                        {
                            const int32_t imm = (int32_t)(int64_t)auxs[ins.op1].imm_u64;
                            cmp_m.op = WF_MOP2_CMP_RI;
                            cmp_m.flags = BUSTER_WF_VMOP_F_HAS_IMM;
                            cmp_m.v_src1 = BUSTER_WF_IR_VAL_NONE;
                            cmp_m.disp = imm;
                            cmp_m.cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm));
                            wf_b2_aos_dec_fold(ucnt, folded, ins.op1);
                        }
                        else
                        {
                            cmp_m.op = op == WF_IR_OP_ICMP ? WF_MOP2_CMP_RR : WF_MOP2_UCOMIS_RR;
                            cmp_m.flags = BUSTER_WF_VMOP_F_SPILL_FOLD;
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        break;
                    }

                    case WF_IR_OP_SELECT:
                    {
                        const uint32_t cond = ins.op0;
                        const WfOptInst cins = insts[cond];
                        WfOptMop cmov = m;
                        cmov.op = WF_MOP2_CMOVCC;
                        cmov.flags |= (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD);
                        cmov.v_src0 = ins.op2;
                        cmov.v_src1 = ins.op1;
                        WfOptMop cmp_m;
                        cmp_m.cc_scale = 0u;
                        cmp_m.flags = 0u;
                        cmp_m.ir_id = i;
                        cmp_m.v_dst = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.v_src2 = BUSTER_WF_IR_VAL_NONE;
                        cmp_m.disp = 0;
                        cmp_m.aux = 0u;
                        if (cins.op == WF_IR_OP_ICMP && ucnt[cond] == 1u && (uint32_t)(cond - b0) < bc)
                        {
                            folded[cond] = 1u;
                            ucnt[cond] = 0u;
                            const uint32_t pred = wf_ir_aux_lo(auxs[cond].imm_u64);
                            cmov.cc_scale = wf_b2_pack_cc_scale(wf_b2_icmp_to_x86_cc(pred), 0u, false);
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmov, &oom);

                            cmp_m.op = WF_MOP2_CMP_RR;
                            cmp_m.width = wf_b2_type_width(insts[cins.op0].ty);
                            cmp_m.v_src0 = cins.op0;
                            cmp_m.v_src1 = cins.op1;
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        }
                        else
                        {
                            cmov.cc_scale = wf_b2_pack_cc_scale(5u, 0u, false);
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmov, &oom);

                            cmp_m.op = WF_MOP2_TEST_RR;
                            cmp_m.width = 1u;
                            cmp_m.v_src0 = cond;
                            cmp_m.v_src1 = cond;
                            wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, cmp_m, &oom);
                        }
                        break;
                    }

                    case WF_IR_OP_ZEXT:
                    case WF_IR_OP_SEXT:
                    case WF_IR_OP_FPEXT:
                    case WF_IR_OP_SITOFP:
                    {
                        const uint32_t s = ins.op0;
                        if (wf_b2_aos_can_fold_load(insts, ucnt, bb_ep, b0, bc, bb_ep[idx], s, true))
                        {
                            folded[s] = 1u;
                            ucnt[s] = 0u;
                            const WfB2AddrMatch am =
                                wf_b2_aos_match_addr(fn, alloca_off, ucnt, folded, b0, bc, insts[s].op0);
                            m.op = op == WF_IR_OP_ZEXT
                                       ? WF_MOP2_ZEXT_RM
                                       : (op == WF_IR_OP_SEXT
                                              ? WF_MOP2_SEXT_RM
                                              : (op == WF_IR_OP_FPEXT ? WF_MOP2_FPEXT_RM : WF_MOP2_SITOFP_RM));
                            m.flags |= (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
                            m.v_src0 = am.base_v;
                            m.v_src1 = am.idx_v;
                            m.disp = am.disp;
                            m.cc_scale = wf_b2_pack_cc_scale(wf_b2_type_width(insts[s].ty), am.scale_shift, false);
                            m.aux = s;
                        }
                        else
                        {
                            m.op = op == WF_IR_OP_ZEXT
                                       ? WF_MOP2_ZEXT_RR
                                       : (op == WF_IR_OP_SEXT
                                              ? WF_MOP2_SEXT_RR
                                              : (op == WF_IR_OP_FPEXT ? WF_MOP2_FPEXT_RR : WF_MOP2_SITOFP_RR));
                            m.flags |= BUSTER_WF_VMOP_F_SPILL_FOLD;
                            m.v_src0 = s;
                            m.cc_scale = wf_b2_pack_cc_scale(wf_b2_type_width(insts[s].ty), 0u, false);
                        }
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                    }

                    case WF_IR_OP_TRUNC:
                    case WF_IR_OP_FPTRUNC:
                    case WF_IR_OP_UITOFP:
                    case WF_IR_OP_FPTOSI:
                    case WF_IR_OP_FPTOUI:
                    case WF_IR_OP_PTRTOINT:
                    case WF_IR_OP_INTTOPTR:
                    case WF_IR_OP_BITCAST:
                    case WF_IR_OP_I128_LO:
                    case WF_IR_OP_I128_HI:
                        m.op = op == WF_IR_OP_TRUNC
                                   ? WF_MOP2_TRUNC
                                   : (op == WF_IR_OP_FPTRUNC
                                          ? WF_MOP2_FPTRUNC
                                          : (op == WF_IR_OP_UITOFP
                                                 ? WF_MOP2_UITOFP
                                                 : (op == WF_IR_OP_FPTOSI
                                                        ? WF_MOP2_FPTOSI
                                                        : (op == WF_IR_OP_FPTOUI
                                                               ? WF_MOP2_FPTOUI
                                                               : (op == WF_IR_OP_I128_LO
                                                                      ? WF_MOP2_I128_LO
                                                                      : (op == WF_IR_OP_I128_HI ? WF_MOP2_I128_HI
                                                                                                : WF_MOP2_BITCAST))))));
                        m.v_src0 = ins.op0;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_I128_MAKE:
                        m.op = WF_MOP2_I128_MAKE;
                        m.v_src0 = ins.op0;
                        m.v_src1 = ins.op1;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_CALL:
                    case WF_IR_OP_CALL_IND:
                    case WF_IR_OP_CALL_HELPER:
                    {
                        const WfOptInstAux aux = auxs[i];
                        m.op = op == WF_IR_OP_CALL_IND ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL;
                        m.v_src0 = op == WF_IR_OP_CALL_IND ? ins.op0 : BUSTER_WF_IR_VAL_NONE;
                        m.aux = aux.alias_id;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);

                        // Single O(acnt) forward loop filling reverse slots directly!
                        const uint32_t aoff = wf_ir_aux_lo(aux.imm_u64);
                        const uint32_t acnt = wf_ir_aux_hi(aux.imm_u64);
                        if (rcnt + acnt <= rev_cap)
                        {
                            WfOptMop* const dst_args = tmp_rev + rcnt;
                            rcnt += acnt;
                            uint32_t gpr_i = 0u;
                            uint32_t xmm_i = 0u;
                            uint32_t stk_off = 0u;
                            for (uint32_t a = 0u; a < acnt; a += 1u)
                            {
                                const uint32_t av = fn->call_args[aoff + a];
                                const uint8_t aty = insts[av].ty;
                                const uint8_t arc = wf_b2_type_rclass(aty);
                                WfOptMop am;
                                am.width = wf_b2_type_width(aty);
                                am.cc_scale = 0u;
                                am.flags = 0u;
                                am.ir_id = i;
                                am.v_dst = BUSTER_WF_IR_VAL_NONE;
                                am.v_src0 = av;
                                am.v_src1 = BUSTER_WF_IR_VAL_NONE;
                                am.v_src2 = BUSTER_WF_IR_VAL_NONE;
                                am.disp = 0;
                                am.aux = 0u;
                                if (arc == WF_B2_RC_XMM)
                                {
                                    if (xmm_i < 8u)
                                    {
                                        am.op = WF_MOP2_ARG_MOV;
                                        am.aux = (uint32_t)(BUSTER_WF_B2_XMM_BASE + xmm_i);
                                        xmm_i += 1u;
                                    }
                                    else
                                    {
                                        am.op = WF_MOP2_STK_ARG;
                                        am.disp = (int32_t)stk_off;
                                        stk_off += 8u;
                                    }
                                }
                                else if (gpr_i < 6u)
                                {
                                    am.op = WF_MOP2_ARG_MOV;
                                    am.aux = (uint32_t)wf_b2_sysv_gpr_args[gpr_i];
                                    gpr_i += 1u;
                                }
                                else
                                {
                                    am.op = WF_MOP2_STK_ARG;
                                    am.disp = (int32_t)stk_off;
                                    stk_off += 8u;
                                }
                                dst_args[acnt - 1u - a] = am;
                            }
                        }
                        else
                        {
                            oom = true;
                        }
                        break;
                    }

                    case WF_IR_OP_BR:
                        m.op = WF_MOP2_JMP;
                        m.disp = (int32_t)ins.op0;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_BR_TABLE:
                        m.op = WF_MOP2_JMP_TABLE;
                        m.v_src0 = ins.op0;
                        m.disp = (int32_t)ins.op1;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_INDIRECT_BR:
                        m.op = WF_MOP2_JMP_IND;
                        m.v_src0 = ins.op0;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_RET:
                        m.op = WF_MOP2_RET;
                        m.v_src0 = ins.op0;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    case WF_IR_OP_UNREACHABLE:
                        m.op = WF_MOP2_UD2;
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;

                    default:
                        wf_b2_aos_match_rare(&m, ins, auxs[i].imm_u64);
                        wf_b2_aos_push_vmop(tmp_rev, &rcnt, rev_cap, m, &oom);
                        break;
                }
            }

            // Copy block MOPs into forward program order.
            out->bb_vmop_cnt[b] = rcnt;
            if (total_mops + rcnt <= vmop_cap)
            {
                WfOptMop* const dst = out->vmops + total_mops;
                for (uint32_t j = 0u; j < rcnt; j += 1u)
                {
                    dst[j] = tmp_rev[rcnt - 1u - j];
                }
                total_mops += rcnt;
            }
            else
            {
                oom = true;
            }
        }
        ctx->static_alloca_bytes = frame_off;
        out->static_alloca_bytes = frame_off;
        out->vmop_count = total_mops;
        ok = !oom;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Arm A Kernel 3: K-RA (Ordered Demand-Driven Belady AoS + AVX-512 16-Lane Victim)
// ---------------------------------------------------------------------------

typedef struct WfB2AosRaState WfB2AosRaState;
struct WfB2AosRaState
{
    WfOptIrArena* arena;
    const WfOptFunc* fn;
    const WfOptB2FuncOut* out;
    const WfB2AosCtx* ctx;
    WfB2MopBuf* buf;
    uint32_t reg_val[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint32_t reg_nu[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint64_t busy_mask;
    uint8_t* val_reg;     // current phys reg or REG_NONE
    uint16_t* val_slot;   // lazily colored physical spill slot (0..S-1) or SLOT_NONE
    uint8_t* val_saved;   // 1 iff cur_slot[val_slot[v]] holds v on current path
    uint32_t* cur_saved;  // sparse list of values with val_saved[v] == 1 in current block
    uint32_t cur_saved_cnt;
    uint32_t* val_start;  // built lazily on first spill!
    uint32_t* val_end;
    uint32_t* slot_end;
    uint16_t callee_mask;
    uint16_t spill_slot_count;
    bool intervals_ready;
};

static inline void wf_b2_aos_mark_saved(WfB2AosRaState* st, uint32_t v)
{
    if (st->val_saved[v] == 0u)
    {
        st->val_saved[v] = 1u;
        if (st->cur_saved != NULL)
        {
            st->cur_saved[st->cur_saved_cnt] = v;
            st->cur_saved_cnt += 1u;
        }
    }
}

static inline void wf_b2_aos_bind_reg(WfB2AosRaState* st, uint8_t r, uint32_t v, uint32_t nu)
{
    st->reg_val[r] = v;
    st->val_reg[v] = r;
    st->reg_nu[r] = nu;
    st->busy_mask |= (UINT64_C(1) << r);
    if (r < 16u && (((BUSTER_WF_B2_GPR_CALLEE_MASK >> r) & 1u) != 0u))
    {
        st->callee_mask |= (uint16_t)(1u << r);
    }
}

static inline void wf_b2_aos_clear_reg(WfB2AosRaState* st, uint8_t r)
{
    const uint32_t ov = st->reg_val[r];
    if (ov != BUSTER_WF_IR_VAL_NONE)
    {
        st->val_reg[ov] = BUSTER_WF_B2_REG_NONE;
        st->reg_val[r] = BUSTER_WF_IR_VAL_NONE;
        st->reg_nu[r] = 0u;
        st->busy_mask &= ~(UINT64_C(1) << r);
    }
}

// Lazily build exact RPO SSA intervals [val_start[v], val_end[v]] ONLY if a function actually spills!
BUSTER_B2A_NOINLINE
static bool wf_b2_aos_build_intervals(WfB2AosRaState* st)
{
    bool ok = false;
    const WfOptFunc* const fn = st->fn;
    const WfOptB2FuncOut* const out = st->out;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t ni_nz = ni == 0u ? 1u : ni;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;

    uint32_t* const vs = (uint32_t*)wf_opt_ir_arena_alloc(st->arena, (size_t)ni_nz * sizeof(uint32_t), 64u);
    uint32_t* const ve = (uint32_t*)wf_opt_ir_arena_zalloc(st->arena, (size_t)ni_nz * sizeof(uint32_t), 64u);
    uint32_t* const se = (uint32_t*)wf_opt_ir_arena_zalloc(st->arena, (size_t)ni_nz * sizeof(uint32_t), 64u);
    uint32_t* const bb_s = (uint32_t*)wf_opt_ir_arena_zalloc(st->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    uint32_t* const bb_e = (uint32_t*)wf_opt_ir_arena_zalloc(st->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    if (vs != NULL && ve != NULL && se != NULL && bb_s != NULL && bb_e != NULL)
    {
        memset(vs, 0xFF, (size_t)ni_nz * sizeof(uint32_t));
        uint32_t lpos = 1u;
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const WfOptBlock* const blk = &fn->blocks[b];
            bb_s[b] = lpos;
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
            {
                if (((out->live_bits[i >> 6] >> (i & 63u)) & 1u) != 0u)
                {
                    if (lpos < vs[i])
                    {
                        vs[i] = lpos;
                    }
                    if (lpos > ve[i])
                    {
                        ve[i] = lpos;
                    }
                }
            }
            lpos += 1u;
            const uint32_t moff = out->bb_vmop_off[b];
            const uint32_t mcnt = out->bb_vmop_cnt[b];
            for (uint32_t mi = 0u; mi < mcnt; mi += 1u)
            {
                const WfOptMop* const m = &out->vmops[moff + mi];
                if (m->v_src0 < ni && lpos > ve[m->v_src0])
                {
                    ve[m->v_src0] = lpos;
                }
                if (m->v_src1 < ni && lpos > ve[m->v_src1])
                {
                    ve[m->v_src1] = lpos;
                }
                if (m->v_src2 < ni && lpos > ve[m->v_src2])
                {
                    ve[m->v_src2] = lpos;
                }
                if (m->v_dst < ni)
                {
                    if (lpos < vs[m->v_dst])
                    {
                        vs[m->v_dst] = lpos;
                    }
                    if (lpos > ve[m->v_dst])
                    {
                        ve[m->v_dst] = lpos;
                    }
                }
                lpos += 1u;
            }
            bb_e[b] = lpos;
            lpos += 1u;
        }
        if (nb > 1u)
        {
            const uint64_t* const lbits = out->live_bits;
            for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
            {
                const uint32_t b = out->rpo_order[ri];
                const uint32_t bs = bb_s[b];
                const uint32_t be = bb_e[b];
                const uint32_t lo = out->live_in_off[b];
                const uint32_t lc = out->live_in_cnt[b];
                const uint32_t* const lv = out->live_in_vals + lo;
                BUSTER_B2A_NOVEC
                for (uint32_t k = 0u; k < lc; k += 1u)
                {
                    const uint32_t v = lv[k];
                    if (bs < vs[v])
                    {
                        vs[v] = bs;
                    }
                    if (be > ve[v])
                    {
                        ve[v] = be;
                    }
                }
                // Only succ's live PHIs can introduce edge-exit values not already extended by live_in[b] or live_in[succ]!
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                {
                    uint32_t ord = UINT32_MAX;
                    const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                    const WfOptBlock* const sblk = &fn->blocks[succ];
                    const uint32_t spc = sblk->phi_count;
                    if (spc > 0u)
                    {
                        const uint32_t sb0 = sblk->inst_off;
                        for (uint32_t pi = sb0; pi < sb0 + spc; pi += 1u)
                        {
                            if (((lbits[pi >> 6] >> (pi & 63u)) & 1u) != 0u)
                            {
                                const uint32_t rv = wf_b2v_phi_arg_at(fn, pi, ord);
                                if (rv < ni)
                                {
                                    if (bs < vs[rv])
                                    {
                                        vs[rv] = bs;
                                    }
                                    if (be > ve[rv])
                                    {
                                        ve[rv] = be;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        st->val_start = vs;
        st->val_end = ve;
        st->slot_end = se;
        st->intervals_ready = true;
        ok = true;
    }
    else
    {
        st->buf->oom = true;
    }
    return ok;
}

// Lazily color a physical spill slot on demand (exact non-interference via monotone slot_end[sl] < val_start[v]).
BUSTER_B2A_NOINLINE
static uint16_t wf_b2_aos_ensure_slot(WfB2AosRaState* st, uint32_t v)
{
    uint16_t sl = st->val_slot[v];
    if (sl == BUSTER_WF_B2_SLOT_NONE)
    {
        if (!st->intervals_ready)
        {
            (void)wf_b2_aos_build_intervals(st);
        }
        if (st->intervals_ready)
        {
            const uint32_t s = st->val_start[v];
            const uint32_t e = st->val_end[v];
            const uint32_t nsl = st->spill_slot_count;
            uint32_t picked = nsl;
            uint32_t k = 0u;
            const __m512i v_s = _mm512_set1_epi32((int)s);
            for (; k + 16u <= nsl; k += 16u)
            {
                const __m512i v_e = _mm512_loadu_si512((const void*)(st->slot_end + k));
                const __mmask16 m = _mm512_cmplt_epu32_mask(v_e, v_s);
                if (m != 0u)
                {
                    picked = k + (uint32_t)__builtin_ctz((uint32_t)m);
                    break;
                }
            }
            if (picked == nsl)
            {
                for (; k < nsl; k += 1u)
                {
                    if (st->slot_end[k] < s)
                    {
                        picked = k;
                        break;
                    }
                }
            }
            if (picked == nsl)
            {
                st->spill_slot_count = (uint16_t)(nsl + 1u);
            }
            st->slot_end[picked] = e;
            sl = (uint16_t)picked;
            st->val_slot[v] = sl;
        }
    }
    return sl;
}

// O(1) busy_mask + AVX-512 16-lane branchless Belady victim selection (#4410 1b).
static inline uint8_t wf_b2_aos_pick_reg(WfB2AosRaState* st, uint8_t rc, bool xcall, uint64_t exclude_mask,
                                         uint8_t pref_reg)
{
    const uint32_t base_r = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_BASE
                                               : (rc == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
    const uint16_t amask = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                              : (rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK
                                                                  : BUSTER_WF_B2_GPR_ALLOC_MASK);
    const uint16_t excl = (uint16_t)((exclude_mask >> base_r) & 0xFFFFu);
    const uint16_t avail = (uint16_t)(amask & (uint16_t)(~excl));
    const uint16_t free_m = (uint16_t)(avail & (uint16_t)(~(st->busy_mask >> base_r)));

    uint8_t chosen = BUSTER_WF_B2_REG_NONE;
    if (pref_reg != BUSTER_WF_B2_REG_NONE && wf_b2_reg_rclass(pref_reg) == rc)
    {
        const uint8_t lane = wf_b2_reg_lane(pref_reg);
        if (((free_m >> lane) & 1u) != 0u)
        {
            chosen = pref_reg;
        }
    }
    if (chosen == BUSTER_WF_B2_REG_NONE)
    {
        if (__builtin_expect(free_m != 0u, 1))
        {
            uint16_t pick_m = free_m;
            if (rc == WF_B2_RC_GPR)
            {
                const uint16_t pref_m =
                    (uint16_t)(free_m & (xcall ? BUSTER_WF_B2_GPR_CALLEE_MASK : BUSTER_WF_B2_GPR_CALLER_MASK));
                if (pref_m != 0u)
                {
                    pick_m = pref_m;
                }
            }
            chosen = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)pick_m));
        }
        else if (rc == WF_B2_RC_GPR || rc == WF_B2_RC_XMM)
        {
            // AVX-512 16-lane branchless max-next-use Belady victim selection!
            const __m512i v_nu = _mm512_loadu_si512((const void*)(st->reg_nu + base_r));
            const __m512i v_masked = _mm512_maskz_mov_epi32((__mmask16)avail, v_nu);
            const uint32_t max_nu = _mm512_reduce_max_epu32(v_masked);
            const __mmask16 eq =
                _mm512_mask_cmpeq_epi32_mask((__mmask16)avail, v_masked, _mm512_set1_epi32((int)max_nu));
            chosen = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)eq));
        }
        else
        {
            chosen = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)avail));
        }
    }
    return chosen;
}

static inline void wf_b2_aos_emit_spill(WfB2AosRaState* st, uint32_t v, uint8_t r)
{
    const uint16_t slot = wf_b2_aos_ensure_slot(st, v);
    if (slot != BUSTER_WF_B2_SLOT_NONE)
    {
        WfOptPhysMop sp;
        sp.op = WF_MOP2_SPILL_STORE;
        sp.width = wf_b2_type_width(st->fn->insts[v].ty);
        sp.cc_scale = 0u;
        sp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_SPILL_STORE);
        sp.dst_reg = BUSTER_WF_B2_REG_NONE;
        sp.src0_reg = r;
        sp.src1_reg = BUSTER_WF_B2_REG_NONE;
        sp.idx_reg = BUSTER_WF_B2_REG_NONE;
        sp.disp = wf_b2_slot_disp(slot, st->ctx->static_alloca_bytes);
        sp.imm32 = 0;

        WfOptPhysCert sc;
        sc.dst_val = BUSTER_WF_IR_VAL_NONE;
        sc.src0_val = v;
        sc.src1_val = BUSTER_WF_IR_VAL_NONE;
        sc.slot = slot;
        sc.kind = WF_CERT_SPILL_STORE;
        sc.extra_reg = 0u;
        wf_b2_emit_pmop(st->buf, sp, sc);
        wf_b2_aos_mark_saved(st, v);
    }
}

static inline void wf_b2_aos_evict_reg(WfB2AosRaState* st, uint8_t r, bool need_preserve)
{
    const uint32_t old_v = st->reg_val[r];
    if (old_v != BUSTER_WF_IR_VAL_NONE)
    {
        if (need_preserve && st->reg_nu[r] != UINT32_MAX && st->val_saved[old_v] == 0u &&
            !wf_b2_ir_is_remat(st->fn, old_v))
        {
            wf_b2_aos_emit_spill(st, old_v, r);
        }
        wf_b2_aos_clear_reg(st, r);
    }
}

static inline uint32_t wf_b2_aos_biased_nu(const WfB2AosRaState* st, uint32_t v, uint32_t nu)
{
    uint32_t r = nu;
    if (r < UINT32_MAX - 1u && (st->val_saved[v] != 0u || wf_b2_ir_is_remat(st->fn, v)))
    {
        r += 1u;
    }
    return r;
}

BUSTER_B2A_NOINLINE
static uint8_t wf_b2_aos_reload_val(WfB2AosRaState* st, uint32_t v, uint32_t next_nu, bool xcall,
                                    uint64_t exclude_mask, uint8_t pref_reg)
{
    const uint8_t rc = wf_b2_type_rclass(st->fn->insts[v].ty);
    const uint8_t r = wf_b2_aos_pick_reg(st, rc, xcall, exclude_mask, pref_reg);
    if (st->reg_val[r] != BUSTER_WF_IR_VAL_NONE)
    {
        wf_b2_aos_evict_reg(st, r, true);
    }
    if (wf_b2_ir_is_remat(st->fn, v))
    {
        wf_b2_emit_remat_to_reg(st->buf, st->fn, st->ctx->alloca_off, v, r, false);
    }
    else
    {
        const uint16_t slot = st->val_slot[v];
        WfOptPhysMop rp;
        rp.op = WF_MOP2_RELOAD_LOAD;
        rp.width = wf_b2_type_width(st->fn->insts[v].ty);
        rp.cc_scale = 0u;
        rp.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD);
        rp.dst_reg = r;
        rp.src0_reg = BUSTER_WF_B2_REG_NONE;
        rp.src1_reg = BUSTER_WF_B2_REG_NONE;
        rp.idx_reg = BUSTER_WF_B2_REG_NONE;
        rp.disp = wf_b2_slot_disp(slot, st->ctx->static_alloca_bytes);
        rp.imm32 = 0;

        WfOptPhysCert rc2;
        rc2.dst_val = v;
        rc2.src0_val = BUSTER_WF_IR_VAL_NONE;
        rc2.src1_val = BUSTER_WF_IR_VAL_NONE;
        rc2.slot = slot;
        rc2.kind = WF_CERT_RELOAD_LOAD;
        rc2.extra_reg = 0u;
        wf_b2_emit_pmop(st->buf, rp, rc2);
    }
    wf_b2_aos_bind_reg(st, r, v, wf_b2_aos_biased_nu(st, v, next_nu));
    return r;
}

static inline uint8_t wf_b2_aos_ensure_in_reg(WfB2AosRaState* st, uint32_t v, uint32_t next_nu, bool xcall,
                                              uint64_t exclude_mask, uint8_t pref_reg)
{
    uint8_t r = st->val_reg[v];
    if (__builtin_expect(r == BUSTER_WF_B2_REG_NONE, 0))
    {
        r = wf_b2_aos_reload_val(st, v, next_nu, xcall, exclude_mask, pref_reg);
    }
    else
    {
        st->reg_nu[r] = wf_b2_aos_biased_nu(st, v, next_nu);
    }
    return r;
}

static inline void wf_b2_aos_emit_copy(WfB2AosRaState* st, uint8_t width, uint8_t dst_r, uint8_t src_r, uint32_t v)
{
    WfOptPhysMop cp;
    cp.op = WF_MOP2_MOV_RR;
    cp.width = width;
    cp.cc_scale = 0u;
    cp.flags = 0u;
    cp.dst_reg = dst_r;
    cp.src0_reg = src_r;
    cp.src1_reg = BUSTER_WF_B2_REG_NONE;
    cp.idx_reg = BUSTER_WF_B2_REG_NONE;
    cp.disp = 0;
    cp.imm32 = 0;

    WfOptPhysCert cc;
    cc.dst_val = v;
    cc.src0_val = v;
    cc.src1_val = BUSTER_WF_IR_VAL_NONE;
    cc.slot = BUSTER_WF_B2_SLOT_NONE;
    cc.kind = WF_CERT_COPY_RR;
    cc.extra_reg = 0u;
    wf_b2_emit_pmop(st->buf, cp, cc);
}

BUSTER_B2A_NOINLINE
static void wf_b2_aos_ra_idiv(WfB2AosRaState* st, const WfOptMop* m, uint32_t nu0, uint32_t nu1, uint32_t dnu,
                              uint32_t ncall)
{
    const bool x1 = (st->ctx->crosses_call[m->v_src1] != 0u) || (nu1 != UINT32_MAX && nu1 > ncall);
    const bool x0 = (st->ctx->crosses_call[m->v_src0] != 0u) || (nu0 != UINT32_MAX && nu0 > ncall);
    const bool xd = (st->ctx->crosses_call[m->v_dst] != 0u) || (dnu != UINT32_MAX && dnu > ncall);
    const uint64_t div_excl = (UINT64_C(1) << BUSTER_WF_B2_GPR_RAX) | (UINT64_C(1) << BUSTER_WF_B2_GPR_RDX);

    uint8_t r_div = wf_b2_aos_ensure_in_reg(st, m->v_src1, nu1, x1, div_excl, BUSTER_WF_B2_GPR_RCX);
    if (r_div == BUSTER_WF_B2_GPR_RAX || r_div == BUSTER_WF_B2_GPR_RDX)
    {
        const uint8_t nr = wf_b2_aos_pick_reg(st, WF_B2_RC_GPR, x1, div_excl, BUSTER_WF_B2_GPR_RCX);
        if (st->reg_val[nr] != BUSTER_WF_IR_VAL_NONE)
        {
            wf_b2_aos_evict_reg(st, nr, true);
        }
        wf_b2_aos_emit_copy(st, m->width, nr, r_div, m->v_src1);
        wf_b2_aos_clear_reg(st, r_div);
        wf_b2_aos_bind_reg(st, nr, m->v_src1, wf_b2_aos_biased_nu(st, m->v_src1, nu1));
        r_div = nr;
    }

    const uint64_t keep_div = (UINT64_C(1) << r_div);
    uint8_t r_num = wf_b2_aos_ensure_in_reg(st, m->v_src0, nu0, x0, keep_div, BUSTER_WF_B2_GPR_RAX);
    if (r_num != BUSTER_WF_B2_GPR_RAX)
    {
        if (st->reg_val[BUSTER_WF_B2_GPR_RAX] != BUSTER_WF_IR_VAL_NONE)
        {
            wf_b2_aos_evict_reg(st, BUSTER_WF_B2_GPR_RAX, true);
        }
        wf_b2_aos_emit_copy(st, m->width, BUSTER_WF_B2_GPR_RAX, r_num, m->v_src0);
        if (nu0 == UINT32_MAX && r_num != r_div)
        {
            wf_b2_aos_clear_reg(st, r_num);
        }
    }
    else if (nu0 != UINT32_MAX && st->val_saved[m->v_src0] == 0u && !wf_b2_ir_is_remat(st->fn, m->v_src0))
    {
        wf_b2_aos_emit_spill(st, m->v_src0, BUSTER_WF_B2_GPR_RAX);
    }

    if (st->reg_val[BUSTER_WF_B2_GPR_RDX] != BUSTER_WF_IR_VAL_NONE)
    {
        wf_b2_aos_evict_reg(st, BUSTER_WF_B2_GPR_RDX, true);
    }
    wf_b2_aos_clear_reg(st, BUSTER_WF_B2_GPR_RAX);

    const uint8_t dst_r = (m->op == WF_MOP2_IREM || m->op == WF_MOP2_UREM) ? BUSTER_WF_B2_GPR_RDX
                                                                           : BUSTER_WF_B2_GPR_RAX;
    (void)xd;
    wf_b2_aos_bind_reg(st, dst_r, m->v_dst, wf_b2_aos_biased_nu(st, m->v_dst, dnu));

    WfOptPhysMop pm;
    pm.op = m->op;
    pm.width = m->width;
    pm.cc_scale = 0u;
    pm.flags = 0u;
    pm.dst_reg = dst_r;
    pm.src0_reg = BUSTER_WF_B2_GPR_RAX;
    pm.src1_reg = r_div;
    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
    pm.disp = 0;
    pm.imm32 = 0;

    WfOptPhysCert pc;
    pc.dst_val = m->v_dst;
    pc.src0_val = m->v_src0;
    pc.src1_val = m->v_src1;
    pc.slot = BUSTER_WF_B2_SLOT_NONE;
    pc.kind = WF_CERT_IDIV;
    pc.extra_reg = 0u;
    wf_b2_emit_pmop(st->buf, pm, pc);

    if (nu1 == UINT32_MAX && st->reg_val[r_div] == m->v_src1)
    {
        wf_b2_aos_clear_reg(st, r_div);
    }
}

typedef struct WfB2AosHdrCand WfB2AosHdrCand;
struct WfB2AosHdrCand
{
    uint32_t val;
    uint32_t score;
    uint32_t first_nu;
    uint8_t pre_reg;
    uint8_t pre_saved;
    uint8_t xcall;
    uint8_t rc;
};

BUSTER_B2A_NOINLINE
static bool wf_b2_aos_ra(WfOptB2Work* work, const WfOptFunc* fn, WfOptB2FuncOut* out, const WfB2AosCtx* ctx,
                         bool record_certs)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t ni_nz = ni == 0u ? 1u : ni;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint32_t ne_nz = fn->succ_count == 0u ? 1u : fn->succ_count;

    // Exact upper bounds on pmops, edge moves, saved values, and max per-block MOPs (guaranteed zero OOM!).
    uint32_t max_bb_mops = 1u;
    uint32_t sum_edge_li = 0u;
    for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        if (out->bb_vmop_cnt[b] > max_bb_mops)
        {
            max_bb_mops = out->bb_vmop_cnt[b];
        }
        if (nb > 1u)
        {
            const uint32_t pcnt = fn->blocks[b].pred_count;
            sum_edge_li += (pcnt == 0u ? 1u : pcnt) * out->live_in_cnt[b];
        }
    }

    const uint32_t pmop_cap = out->vmop_count * 4u + ctx->call_count * 24u + nb * 4u + 256u;
    uint32_t edge_cap = nb > 1u ? (out->vmop_count * 2u + fn->succ_count * 8u + 4096u) : 1u;
    const uint32_t entry_cap = nb > 1u ? (out->live_in_total + 64u) : 1u;
    uint32_t saved_cap = nb > 1u ? (out->vmop_count * 2u + ni + 4096u) : 1u;
    (void)sum_edge_li;

    uint16_t* const val_slot = (uint16_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)ni_nz * sizeof(uint16_t), 64u);
    uint8_t* const val_reg = (uint8_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)ni_nz, 64u);
    uint8_t* const val_saved = (uint8_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)ni_nz, 64u);
    uint32_t* const val_nu = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)ni_nz * sizeof(uint32_t), 64u);

    // L1-resident per-block next-use & next-call tables.
    uint32_t* const bb_src_nu =
        (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)max_bb_mops * 3u * sizeof(uint32_t), 64u);
    uint32_t* const bb_def_nu =
        (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)max_bb_mops * sizeof(uint32_t), 64u);
    uint32_t* const bb_ncall =
        (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)max_bb_mops * sizeof(uint32_t), 64u);

    out->bb_pmop_off = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    out->bb_pmop_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    out->pmops = (WfOptPhysMop*)wf_opt_ir_arena_alloc(&work->arena, (size_t)pmop_cap * sizeof(WfOptPhysMop), 64u);
    out->pcerts = record_certs
                      ? (WfOptPhysCert*)wf_opt_ir_arena_alloc(&work->arena, (size_t)pmop_cap * sizeof(WfOptPhysCert), 64u)
                      : NULL;
    out->edge_mop_off = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)ne_nz * sizeof(uint32_t), 64u);
    out->edge_mop_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)ne_nz * sizeof(uint32_t), 64u);
    out->edge_mops = (WfOptPhysMop*)wf_opt_ir_arena_alloc(&work->arena, (size_t)edge_cap * sizeof(WfOptPhysMop), 64u);
    out->edge_certs =
        record_certs ? (WfOptPhysCert*)wf_opt_ir_arena_alloc(&work->arena, (size_t)edge_cap * sizeof(WfOptPhysCert), 64u)
                     : NULL;
    out->bb_entry_off = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    out->bb_entry_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    out->bb_entries =
        (WfOptB2EntryLoc*)wf_opt_ir_arena_alloc(&work->arena, (size_t)entry_cap * sizeof(WfOptB2EntryLoc), 64u);

    uint32_t* exit_regs = NULL;
    uint64_t* exit_busy = NULL;
    uint8_t* bb_done = NULL;
    uint32_t* bb_saved_off = NULL;
    uint32_t* bb_saved_cnt = NULL;
    uint32_t* bb_saved_vals = NULL;
    uint32_t* cur_saved = NULL;
    uint8_t* tmp_preg = NULL;
    WfB2AosHdrCand* hdr_cands = NULL;
    uint32_t hdr_cap = 0u;
    if (nb > 1u)
    {
        exit_regs = (uint32_t*)wf_opt_ir_arena_alloc(
            &work->arena, (size_t)nb_nz * BUSTER_WF_B2_PHYS_REG_COUNT * sizeof(uint32_t), 64u);
        exit_busy = (uint64_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint64_t), 64u);
        bb_done = (uint8_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz, 64u);
        bb_saved_off = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
        bb_saved_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
        bb_saved_vals = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)saved_cap * sizeof(uint32_t), 64u);
        cur_saved = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)ni_nz * sizeof(uint32_t), 64u);
        tmp_preg = (uint8_t*)wf_opt_ir_arena_alloc(&work->arena, (size_t)ni_nz, 64u);
        hdr_cap = ni_nz;
        hdr_cands = (WfB2AosHdrCand*)wf_opt_ir_arena_alloc(&work->arena, (size_t)hdr_cap * sizeof(WfB2AosHdrCand), 64u);
    }

    const bool multi_ok =
        (nb <= 1u) || (exit_regs != NULL && exit_busy != NULL && bb_done != NULL && bb_saved_off != NULL &&
                       bb_saved_cnt != NULL && bb_saved_vals != NULL && cur_saved != NULL && tmp_preg != NULL &&
                       hdr_cands != NULL);
    if (val_slot != NULL && val_reg != NULL && val_saved != NULL && val_nu != NULL && bb_src_nu != NULL &&
        bb_def_nu != NULL && bb_ncall != NULL && out->bb_pmop_off != NULL && out->bb_pmop_cnt != NULL &&
        out->pmops != NULL && (!record_certs || out->pcerts != NULL) && out->edge_mop_off != NULL &&
        out->edge_mop_cnt != NULL && out->edge_mops != NULL && (!record_certs || out->edge_certs != NULL) &&
        out->bb_entry_off != NULL && out->bb_entry_cnt != NULL && out->bb_entries != NULL && multi_ok)
    {
        memset(val_slot, 0xFF, (size_t)ni_nz * sizeof(uint16_t));

        WfB2MopBuf mbuf;
        mbuf.mops = out->pmops;
        mbuf.certs = out->pcerts;
        mbuf.count = 0u;
        mbuf.cap = pmop_cap;
        mbuf.oom = false;

        WfB2AosRaState st;
        memset(&st, 0, sizeof(st));
        st.arena = &work->arena;
        st.fn = fn;
        st.out = out;
        st.ctx = ctx;
        st.buf = &mbuf;
        st.val_reg = val_reg;
        st.val_slot = val_slot;
        st.val_saved = val_saved;
        st.cur_saved = cur_saved;
        st.cur_saved_cnt = 0u;

        uint32_t saved_cursor = 0u;
        uint32_t entry_cursor = 0u;

        const WfOptInst* const insts = fn->insts;
        const WfOptBlock* const blocks = fn->blocks;
        const uint8_t* const xcall_arr = ctx->crosses_call;

        for (uint32_t ri = 0u; ri < out->rpo_count && !mbuf.oom; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const WfOptBlock* const blk = &blocks[b];
            const uint32_t b0 = blk->inst_off;
            const uint32_t b_pcnt = blk->phi_count;
            const uint32_t moff = out->bb_vmop_off[b];
            const uint32_t mcnt = out->bb_vmop_cnt[b];
            const uint32_t lioff = out->live_in_off[b];
            const uint32_t licnt = out->live_in_cnt[b];

            // Reset physical register file for block b (fast ZMM memset instead of 40-iter scalar loop).
            st.busy_mask = 0u;
            memset(st.reg_val, 0xFF, sizeof(st.reg_val));
            memset(st.reg_nu, 0, sizeof(st.reg_nu));
            const uint32_t* const li_b = out->live_in_vals + lioff;
            BUSTER_B2A_NOVEC
            for (uint32_t k = 0u; k < licnt; k += 1u)
            {
                const uint32_t v = li_b[k];
                val_reg[v] = BUSTER_WF_B2_REG_NONE;
                val_nu[v] = UINT32_MAX;
            }
            BUSTER_B2A_NOVEC
            for (uint32_t mi = 0u; mi < mcnt; mi += 1u)
            {
                const uint32_t vd = out->vmops[moff + mi].v_dst;
                if (vd < ni)
                {
                    val_reg[vd] = BUSTER_WF_B2_REG_NONE;
                    val_nu[vd] = UINT32_MAX;
                }
            }

            // 1. Backward intra-block scan: exact per-MOP (nu0, nu1, nu2, def_nu) + next-call distance!
            if (nb > 1u)
            {
                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                {
                    uint32_t ord = UINT32_MAX;
                    const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                    const uint32_t penalty =
                        (out->loop_depth[b] > out->loop_depth[succ]) ? 1000000u : 10000u;
                    const uint32_t nu_exit = mcnt + penalty;
                    const uint32_t slo = out->live_in_off[succ];
                    const uint32_t slc = out->live_in_cnt[succ];
                    const uint32_t* const slv = out->live_in_vals + slo;
                    const WfOptBlock* const sblk = &blocks[succ];
                    const uint32_t spc = sblk->phi_count;
                    if (spc == 0u)
                    {
                        BUSTER_B2A_NOVEC
                        for (uint32_t k = 0u; k < slc; k += 1u)
                        {
                            const uint32_t rv = slv[k];
                            if (nu_exit < val_nu[rv])
                            {
                                val_nu[rv] = nu_exit;
                            }
                        }
                    }
                    else
                    {
                        const uint32_t sb0 = sblk->inst_off;
                        BUSTER_B2A_NOVEC
                        for (uint32_t k = 0u; k < slc; k += 1u)
                        {
                            const uint32_t sv = slv[k];
                            const uint32_t rv =
                                ((uint32_t)(sv - sb0) < spc) ? wf_b2v_phi_arg_at(fn, sv, ord) : sv;
                            if (rv < ni && nu_exit < val_nu[rv])
                            {
                                val_nu[rv] = nu_exit;
                            }
                        }
                    }
                }
            }

            uint32_t next_call = UINT32_MAX;
            for (uint32_t mi = mcnt; mi > 0u; mi -= 1u)
            {
                const uint32_t idx = mi - 1u;
                const WfOptMop* const m = &out->vmops[moff + idx];
                bb_ncall[idx] = next_call;
                if (m->op == WF_MOP2_CALL_REL || m->op == WF_MOP2_CALL_IND)
                {
                    next_call = idx;
                }
                const uint32_t vd = m->v_dst;
                bb_def_nu[idx] = vd < ni ? val_nu[vd] : UINT32_MAX;
                if (vd < ni)
                {
                    val_nu[vd] = UINT32_MAX;
                }
                const uint32_t s0 = m->v_src0;
                const uint32_t s1 = m->v_src1;
                const uint32_t s2 = m->v_src2;
                bb_src_nu[idx * 3u + 0u] = s0 < ni ? val_nu[s0] : UINT32_MAX;
                bb_src_nu[idx * 3u + 1u] = s1 < ni ? val_nu[s1] : UINT32_MAX;
                bb_src_nu[idx * 3u + 2u] = s2 < ni ? val_nu[s2] : UINT32_MAX;
                if (s0 < ni)
                {
                    val_nu[s0] = idx;
                }
                if (s1 < ni)
                {
                    val_nu[s1] = idx;
                }
                if (s2 < ni)
                {
                    val_nu[s2] = idx;
                }
            }
            const uint32_t first_call = next_call;

            // 2. Seed block b's entry physical state (spill-aware predecessor inheritance + loop-header demand).
            out->bb_entry_off[b] = entry_cursor;
            if (b != 0u && licnt > 0u)
            {
                uint32_t inherit_p = BUSTER_WF_IR_BB_NONE;
                uint32_t inherit_ord = UINT32_MAX;
                for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
                {
                    const uint32_t pr = fn->preds[blk->pred_off + p];
                    if (pr < nb && bb_done[pr] != 0u)
                    {
                        inherit_p = pr;
                        inherit_ord = p;
                        break;
                    }
                }

                uint32_t preg_gen = 0u;
                uint32_t psave_gen = 0u;
                if (inherit_p != BUSTER_WF_IR_BB_NONE)
                {
                    preg_gen = wf_b2_next_gen_inst(work, ni);
                    const uint32_t* const pregs = exit_regs + (size_t)inherit_p * BUSTER_WF_B2_PHYS_REG_COUNT;
                    uint64_t pbm = exit_busy[inherit_p];
                    while (pbm != 0u)
                    {
                        const uint8_t r = (uint8_t)__builtin_ctzll(pbm);
                        pbm &= pbm - 1u;
                        const uint32_t pv = pregs[r];
                        work->gen_inst[pv] = preg_gen;
                        tmp_preg[pv] = r;
                    }
                    const uint32_t scnt = bb_saved_cnt[inherit_p];
                    if (scnt > 0u)
                    {
                        psave_gen = wf_b2_next_gen_val(work, ni);
                        const uint32_t* const svp = bb_saved_vals + bb_saved_off[inherit_p];
                        BUSTER_B2A_NOVEC
                        for (uint32_t k = 0u; k < scnt; k += 1u)
                        {
                            work->gen_val[svp[k]] = psave_gen;
                        }
                    }
                }

                if (ctx->bb_is_hdr[b] == 0u)
                {
                    // Non-header block: inherit exact predecessor regs AND preserve already-spilled residency!
                    BUSTER_B2A_NOVEC
                    for (uint32_t k = 0u; k < licnt; k += 1u)
                    {
                        const uint32_t v = li_b[k];
                        if (wf_b2_ir_is_remat(fn, v))
                        {
                            continue;
                        }
                        const bool is_phi = ((uint32_t)(v - b0) < b_pcnt);
                        uint32_t match_v = v;
                        if (is_phi && inherit_ord != UINT32_MAX)
                        {
                            match_v = wf_b2v_phi_arg_at(fn, v, inherit_ord);
                        }
                        if (inherit_p != BUSTER_WF_IR_BB_NONE && match_v < ni && work->gen_inst[match_v] == preg_gen)
                        {
                            const uint8_t r = tmp_preg[match_v];
                            if (st.reg_val[r] == BUSTER_WF_IR_VAL_NONE && wf_b2v_reg_legal_alloc(r) &&
                                wf_b2_reg_rclass(r) == wf_b2_type_rclass(insts[v].ty))
                            {
                                wf_b2_aos_bind_reg(&st, r, v, wf_b2_aos_biased_nu(&st, v, val_nu[v]));
                                continue;
                            }
                        }
                        if (!is_phi && psave_gen != 0u && work->gen_val[v] == psave_gen &&
                            val_slot[v] != BUSTER_WF_B2_SLOT_NONE)
                        {
                            // Already spilled on inherit_p -> stay spilled at entry (0 edge moves, enables folding!).
                            wf_b2_aos_mark_saved(&st, v);
                        }
                    }

                    // Assign any remaining live-ins (PHIs from remat/spill/other pred, or un-inherited values).
                    for (uint32_t k = 0u; k < licnt; k += 1u)
                    {
                        const uint32_t v = out->live_in_vals[lioff + k];
                        if (wf_b2_ir_is_remat(fn, v) || val_reg[v] != BUSTER_WF_B2_REG_NONE || val_saved[v] != 0u)
                        {
                            continue;
                        }
                        const uint8_t rc = wf_b2_type_rclass(insts[v].ty);
                        const uint32_t base_r = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_BASE
                                                                   : (rc == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
                        const uint16_t amask = rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                                                  : (rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK
                                                                                      : BUSTER_WF_B2_GPR_ALLOC_MASK);
                        const uint16_t free_m = (uint16_t)(amask & (uint16_t)(~(st.busy_mask >> base_r)));
                        const uint32_t vnu = val_nu[v];
                        const bool xcall = (xcall_arr[v] != 0u) || (vnu != UINT32_MAX && vnu > first_call);
                        const bool used_here = (vnu < mcnt);
                        uint16_t pick_m = 0u;
                        if (free_m != 0u)
                        {
                            if (rc == WF_B2_RC_GPR)
                            {
                                const uint16_t callee_free = (uint16_t)(free_m & BUSTER_WF_B2_GPR_CALLEE_MASK);
                                const uint16_t caller_free = (uint16_t)(free_m & BUSTER_WF_B2_GPR_CALLER_MASK);
                                if (xcall)
                                {
                                    if (callee_free != 0u)
                                    {
                                        pick_m = callee_free;
                                    }
                                    else if (xcall_arr[v] == 0u && used_here && vnu < first_call)
                                    {
                                        pick_m = caller_free;
                                    }
                                }
                                else if (used_here || inherit_p == BUSTER_WF_IR_BB_NONE)
                                {
                                    pick_m = caller_free != 0u ? caller_free : callee_free;
                                }
                            }
                            else if (!xcall || (xcall_arr[v] == 0u && used_here && vnu < first_call))
                            {
                                pick_m = free_m;
                            }
                        }
                        if (pick_m != 0u)
                        {
                            const uint8_t r = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)pick_m));
                            wf_b2_aos_bind_reg(&st, r, v, wf_b2_aos_biased_nu(&st, v, vnu));
                        }
                        else
                        {
                            (void)wf_b2_aos_ensure_slot(&st, v);
                            wf_b2_aos_mark_saved(&st, v);
                        }
                    }
                }
                else
                {
                    // Loop header: rank live-ins by loop demand (loop_reads + intra-block use),
                    // keeping cold/already-spilled pass-throughs in their spill slots!
                    uint32_t ncand = 0u;
                    for (uint32_t k = 0u; k < licnt; k += 1u)
                    {
                        const uint32_t v = li_b[k];
                        if (wf_b2_ir_is_remat(fn, v))
                        {
                            continue;
                        }
                        const bool is_phi = ((uint32_t)(v - b0) < b_pcnt);
                        uint32_t match_v = v;
                        if (is_phi && inherit_ord != UINT32_MAX)
                        {
                            match_v = wf_b2v_phi_arg_at(fn, v, inherit_ord);
                        }
                        uint8_t preg = BUSTER_WF_B2_REG_NONE;
                        if (inherit_p != BUSTER_WF_IR_BB_NONE && match_v < ni && work->gen_inst[match_v] == preg_gen)
                        {
                            const uint8_t r = tmp_preg[match_v];
                            if (wf_b2v_reg_legal_alloc(r) && wf_b2_reg_rclass(r) == wf_b2_type_rclass(insts[v].ty))
                            {
                                preg = r;
                            }
                        }
                        const uint8_t psav =
                            (!is_phi && psave_gen != 0u && work->gen_val[v] == psave_gen &&
                             val_slot[v] != BUSTER_WF_B2_SLOT_NONE)
                                ? 1u
                                : 0u;
                        const uint32_t vnu = val_nu[v];
                        const uint32_t lr = ctx->loop_reads[v];
                        const uint32_t score = lr + (is_phi ? 50u : 0u) + (vnu < mcnt ? 10u : 0u);
                        WfB2AosHdrCand c;
                        c.val = v;
                        c.score = score;
                        c.first_nu = vnu;
                        c.pre_reg = preg;
                        c.pre_saved = psav;
                        c.xcall = ((xcall_arr[v] != 0u) || (vnu != UINT32_MAX && vnu > first_call)) ? 1u : 0u;
                        c.rc = wf_b2_type_rclass(insts[v].ty);
                        // Keep candidates sorted descending by loop demand (small ncand; cap insertion shift at 32).
                        uint32_t pos = ncand;
                        if (pos <= 32u)
                        {
                            while (pos > 0u && hdr_cands[pos - 1u].score < c.score)
                            {
                                hdr_cands[pos] = hdr_cands[pos - 1u];
                                pos -= 1u;
                            }
                        }
                        else if (c.score > hdr_cands[31].score)
                        {
                            hdr_cands[ncand] = hdr_cands[31];
                            pos = 31u;
                            while (pos > 0u && hdr_cands[pos - 1u].score < c.score)
                            {
                                hdr_cands[pos] = hdr_cands[pos - 1u];
                                pos -= 1u;
                            }
                        }
                        hdr_cands[pos] = c;
                        ncand += 1u;
                    }

                    for (uint32_t ci = 0u; ci < ncand; ci += 1u)
                    {
                        const WfB2AosHdrCand c = hdr_cands[ci];
                        const uint32_t v = c.val;
                        const bool hot = (c.score > 0u);
                        // Cold pass-through value already spilled in preheader -> keep spilled!
                        if (!hot && c.pre_saved != 0u)
                        {
                            wf_b2_aos_mark_saved(&st, v);
                            continue;
                        }
                        const uint32_t base_r = c.rc == WF_B2_RC_XMM
                                                    ? BUSTER_WF_B2_XMM_BASE
                                                    : (c.rc == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
                        const uint16_t amask = c.rc == WF_B2_RC_XMM
                                                   ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                                   : (c.rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK
                                                                         : BUSTER_WF_B2_GPR_ALLOC_MASK);
                        const uint16_t free_m = (uint16_t)(amask & (uint16_t)(~(st.busy_mask >> base_r)));

                        uint8_t chosen = BUSTER_WF_B2_REG_NONE;
                        if (c.pre_reg != BUSTER_WF_B2_REG_NONE && st.reg_val[c.pre_reg] == BUSTER_WF_IR_VAL_NONE)
                        {
                            const bool pre_callee = (c.pre_reg < 16u) &&
                                                    (((BUSTER_WF_B2_GPR_CALLEE_MASK >> c.pre_reg) & 1u) != 0u);
                            if (c.xcall == 0u || pre_callee)
                            {
                                chosen = c.pre_reg;
                            }
                        }
                        if (chosen == BUSTER_WF_B2_REG_NONE && free_m != 0u)
                        {
                            if (c.rc == WF_B2_RC_GPR)
                            {
                                const uint16_t callee_free = (uint16_t)(free_m & BUSTER_WF_B2_GPR_CALLEE_MASK);
                                const uint16_t caller_free = (uint16_t)(free_m & BUSTER_WF_B2_GPR_CALLER_MASK);
                                if (c.xcall != 0u)
                                {
                                    if (callee_free != 0u)
                                    {
                                        chosen = (uint8_t)__builtin_ctz((uint32_t)callee_free);
                                    }
                                    else if (xcall_arr[v] == 0u && hot && c.first_nu < first_call && caller_free != 0u)
                                    {
                                        chosen = (uint8_t)__builtin_ctz((uint32_t)caller_free);
                                    }
                                }
                                else if (hot)
                                {
                                    const uint16_t pm = caller_free != 0u ? caller_free : callee_free;
                                    chosen = (uint8_t)__builtin_ctz((uint32_t)pm);
                                }
                            }
                            else if (hot && (c.xcall == 0u || (xcall_arr[v] == 0u && c.first_nu < first_call)))
                            {
                                chosen = (uint8_t)(base_r + (uint32_t)__builtin_ctz((uint32_t)free_m));
                            }
                        }

                        if (chosen != BUSTER_WF_B2_REG_NONE)
                        {
                            wf_b2_aos_bind_reg(&st, chosen, v, wf_b2_aos_biased_nu(&st, v, c.first_nu));
                        }
                        else
                        {
                            (void)wf_b2_aos_ensure_slot(&st, v);
                            wf_b2_aos_mark_saved(&st, v);
                        }
                    }
                }

                // Record block b's exact entry locations for edge reconciliation & certificate check.
                uint32_t ec = 0u;
                for (uint32_t k = 0u; k < licnt; k += 1u)
                {
                    const uint32_t v = out->live_in_vals[lioff + k];
                    if (wf_b2_ir_is_remat(fn, v))
                    {
                        continue;
                    }
                    if (entry_cursor < entry_cap)
                    {
                        WfOptB2EntryLoc el;
                        el.val = v;
                        el.reg = val_reg[v];
                        el.pad0 = 0u;
                        el.slot = (el.reg == BUSTER_WF_B2_REG_NONE) ? val_slot[v] : BUSTER_WF_B2_SLOT_NONE;
                        out->bb_entries[entry_cursor] = el;
                        entry_cursor += 1u;
                        ec += 1u;
                    }
                }
                out->bb_entry_cnt[b] = ec;
            }

            // 3. Allocate every virtual MOP in block b forward!
            out->bb_pmop_off[b] = mbuf.count;
            uint32_t gpr_param_i = 0u;
            uint32_t xmm_param_i = 0u;
            for (uint32_t mi = 0u; mi < mcnt && !mbuf.oom; mi += 1u)
            {
                const WfOptMop* const m = &out->vmops[moff + mi];
                const uint32_t nu0 = bb_src_nu[mi * 3u + 0u];
                const uint32_t nu1 = bb_src_nu[mi * 3u + 1u];
                const uint32_t nu2 = bb_src_nu[mi * 3u + 2u];
                const uint32_t dnu = bb_def_nu[mi];
                const uint32_t ncall = bb_ncall[mi];
                const uint8_t mop = m->op;

                if (mop == WF_MOP2_PARAM_IN)
                {
                    const uint32_t v = m->v_dst;
                    const uint8_t rc = wf_b2_type_rclass(insts[v].ty);
                    uint8_t preg = BUSTER_WF_B2_REG_NONE;
                    if (rc == WF_B2_RC_XMM)
                    {
                        if (xmm_param_i < 8u)
                        {
                            preg = (uint8_t)(BUSTER_WF_B2_XMM_BASE + xmm_param_i);
                        }
                        xmm_param_i += 1u;
                    }
                    else
                    {
                        if (gpr_param_i < 6u)
                        {
                            preg = wf_b2_sysv_gpr_args[gpr_param_i];
                        }
                        gpr_param_i += 1u;
                    }
                    if (preg != BUSTER_WF_B2_REG_NONE)
                    {
                        if (st.reg_val[preg] != BUSTER_WF_IR_VAL_NONE)
                        {
                            wf_b2_aos_evict_reg(&st, preg, true);
                        }
                    }
                    else
                    {
                        const bool xd = (xcall_arr[v] != 0u) || (dnu != UINT32_MAX && dnu > ncall);
                        preg = wf_b2_aos_pick_reg(&st, rc, xd, 0u, BUSTER_WF_B2_REG_NONE);
                        if (st.reg_val[preg] != BUSTER_WF_IR_VAL_NONE)
                        {
                            wf_b2_aos_evict_reg(&st, preg, true);
                        }
                    }
                    wf_b2_aos_bind_reg(&st, preg, v, wf_b2_aos_biased_nu(&st, v, dnu));
                    WfOptPhysMop pm;
                    pm.op = WF_MOP2_PARAM_IN;
                    pm.width = m->width;
                    pm.cc_scale = 0u;
                    pm.flags = 0u;
                    pm.dst_reg = preg;
                    pm.src0_reg = BUSTER_WF_B2_REG_NONE;
                    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
                    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
                    pm.disp = 0;
                    pm.imm32 = 0;
                    WfOptPhysCert pc;
                    pc.dst_val = v;
                    pc.src0_val = BUSTER_WF_IR_VAL_NONE;
                    pc.src1_val = BUSTER_WF_IR_VAL_NONE;
                    pc.slot = BUSTER_WF_B2_SLOT_NONE;
                    pc.kind = WF_CERT_PARAM;
                    pc.extra_reg = 0u;
                    wf_b2_emit_pmop(&mbuf, pm, pc);
                    if (dnu == UINT32_MAX)
                    {
                        wf_b2_aos_clear_reg(&st, preg);
                    }
                    continue;
                }

                if (mop == WF_MOP2_ARG_MOV)
                {
                    const bool x0 = (xcall_arr[m->v_src0] != 0u) || (nu0 != UINT32_MAX && nu0 > ncall);
                    const uint8_t r0 = wf_b2_aos_ensure_in_reg(&st, m->v_src0, nu0, x0, 0u, (uint8_t)m->aux);
                    WfOptPhysMop pm;
                    pm.op = WF_MOP2_ARG_MOV;
                    pm.width = m->width;
                    pm.cc_scale = 0u;
                    pm.flags = 0u;
                    pm.dst_reg = BUSTER_WF_B2_REG_NONE;
                    pm.src0_reg = r0;
                    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
                    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
                    pm.disp = 0;
                    pm.imm32 = (int32_t)m->aux;
                    WfOptPhysCert pc;
                    pc.dst_val = BUSTER_WF_IR_VAL_NONE;
                    pc.src0_val = m->v_src0;
                    pc.src1_val = BUSTER_WF_IR_VAL_NONE;
                    pc.slot = BUSTER_WF_B2_SLOT_NONE;
                    pc.kind = WF_CERT_NORMAL;
                    pc.extra_reg = 0u;
                    wf_b2_emit_pmop(&mbuf, pm, pc);
                    if (nu0 == UINT32_MAX)
                    {
                        wf_b2_aos_clear_reg(&st, r0);
                    }
                    continue;
                }

                if (mop == WF_MOP2_CALL_REL || mop == WF_MOP2_CALL_IND)
                {
                    uint8_t target_r = BUSTER_WF_B2_REG_NONE;
                    if (mop == WF_MOP2_CALL_IND)
                    {
                        const bool x0 = (xcall_arr[m->v_src0] != 0u) || (nu0 != UINT32_MAX && nu0 > ncall);
                        target_r = wf_b2_aos_ensure_in_reg(&st, m->v_src0, nu0, x0, 0u, BUSTER_WF_B2_GPR_RAX);
                    }
                    // Save ONLY truly live caller-saved registers via O(popcount) bitmask loop!
                    uint64_t cmask = st.busy_mask & (UINT64_C(0xFFFFFF0000) | (uint64_t)BUSTER_WF_B2_GPR_CALLER_MASK);
                    while (cmask != 0u)
                    {
                        const uint8_t r = (uint8_t)__builtin_ctzll(cmask);
                        cmask &= cmask - 1u;
                        const uint32_t rv = st.reg_val[r];
                        const bool keep = (r == target_r) ? (nu0 != UINT32_MAX) : (st.reg_nu[r] != UINT32_MAX);
                        if (keep && val_saved[rv] == 0u && !wf_b2_ir_is_remat(fn, rv))
                        {
                            wf_b2_aos_emit_spill(&st, rv, r);
                        }
                        if (r != target_r)
                        {
                            wf_b2_aos_clear_reg(&st, r);
                        }
                    }
                    if (target_r != BUSTER_WF_B2_REG_NONE)
                    {
                        const bool tr_caller =
                            (target_r < 16u) ? (((BUSTER_WF_B2_GPR_CALLER_MASK >> target_r) & 1u) != 0u) : true;
                        if (tr_caller || nu0 == UINT32_MAX)
                        {
                            wf_b2_aos_clear_reg(&st, target_r);
                        }
                    }

                    uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
                    if (m->v_dst != BUSTER_WF_IR_VAL_NONE)
                    {
                        const uint8_t drc = wf_b2_type_rclass(insts[m->v_dst].ty);
                        ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE
                                                    : (drc == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 1u)
                                                                         : (uint8_t)BUSTER_WF_B2_GPR_RAX);
                        wf_b2_aos_bind_reg(&st, ret_r, m->v_dst, wf_b2_aos_biased_nu(&st, m->v_dst, dnu));
                    }
                    WfOptPhysMop pm;
                    pm.op = mop;
                    pm.width = m->width;
                    pm.cc_scale = 0u;
                    pm.flags = 0u;
                    pm.dst_reg = ret_r;
                    pm.src0_reg = target_r;
                    pm.src1_reg = BUSTER_WF_B2_REG_NONE;
                    pm.idx_reg = BUSTER_WF_B2_REG_NONE;
                    pm.disp = 0;
                    pm.imm32 = (int32_t)m->aux;
                    WfOptPhysCert pc;
                    pc.dst_val = m->v_dst;
                    pc.src0_val = m->v_src0;
                    pc.src1_val = BUSTER_WF_IR_VAL_NONE;
                    pc.slot = BUSTER_WF_B2_SLOT_NONE;
                    pc.kind = WF_CERT_CALL;
                    pc.extra_reg = 0u;
                    wf_b2_emit_pmop(&mbuf, pm, pc);
                    if (ret_r != BUSTER_WF_B2_REG_NONE && dnu == UINT32_MAX)
                    {
                        wf_b2_aos_clear_reg(&st, ret_r);
                    }
                    continue;
                }

                if (mop == WF_MOP2_IDIV || mop == WF_MOP2_UDIV || mop == WF_MOP2_IREM || mop == WF_MOP2_UREM)
                {
                    wf_b2_aos_ra_idiv(&st, m, nu0, nu1, dnu, ncall);
                    continue;
                }

                // General MOP allocation: spill-operand folding, 2-addr commutative reuse, remat, exact Belady!
                uint64_t excl = 0u;
                uint8_t r0 = BUSTER_WF_B2_REG_NONE;
                uint8_t r1 = BUSTER_WF_B2_REG_NONE;
                uint8_t r2 = BUSTER_WF_B2_REG_NONE;
                uint32_t s0_v = m->v_src0;
                uint32_t s1_v = m->v_src1;
                uint32_t s2_v = m->v_src2;
                uint32_t u0 = nu0;
                uint32_t u1 = nu1;
                uint8_t cert_kind = WF_CERT_NORMAL;
                uint16_t folded_slot = BUSTER_WF_B2_SLOT_NONE;
                uint8_t pflags = (uint8_t)(m->flags & BUSTER_WF_PMOP_F_COPY_MASK);
                int32_t pdisp = m->disp;
                const int32_t pimm = (int32_t)m->aux;

                bool s1_folded_spill = false;
                if ((m->flags & (BUSTER_WF_VMOP_F_SPILL_FOLD | BUSTER_WF_VMOP_F_HAS_MEM)) ==
                    BUSTER_WF_VMOP_F_SPILL_FOLD)
                {
                    if (s1_v < ni && val_reg[s1_v] == BUSTER_WF_B2_REG_NONE && val_saved[s1_v] != 0u &&
                        val_slot[s1_v] != BUSTER_WF_B2_SLOT_NONE && !wf_b2_ir_is_remat(fn, s1_v))
                    {
                        s1_folded_spill = true;
                        folded_slot = val_slot[s1_v];
                        pflags |= (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                            BUSTER_WF_PMOP_F_FOLDED_SPILL);
                        pdisp = wf_b2_slot_disp(folded_slot, ctx->static_alloca_bytes);
                        cert_kind = WF_CERT_FOLDED_SPILL_SRC1;
                    }
                    else if ((m->flags & BUSTER_WF_VMOP_F_COMMUT) != 0u && s0_v < ni &&
                             val_reg[s0_v] == BUSTER_WF_B2_REG_NONE && val_saved[s0_v] != 0u &&
                             val_slot[s0_v] != BUSTER_WF_B2_SLOT_NONE && !wf_b2_ir_is_remat(fn, s0_v))
                    {
                        const uint32_t t = s0_v;
                        s0_v = s1_v;
                        s1_v = t;
                        const uint32_t ut = u0;
                        u0 = u1;
                        u1 = ut;
                        s1_folded_spill = true;
                        folded_slot = val_slot[s1_v];
                        pflags |= (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                            BUSTER_WF_PMOP_F_FOLDED_SPILL);
                        pdisp = wf_b2_slot_disp(folded_slot, ctx->static_alloca_bytes);
                        cert_kind = WF_CERT_FOLDED_SPILL_SRC1;
                    }
                }

                // Commutative 2-addr reuse: if src0 stays live and src1 dies, swap to eliminate MOV_RR!
                if (!s1_folded_spill && (m->flags & (BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT)) ==
                                            (BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT) &&
                    u0 != UINT32_MAX && u1 == UINT32_MAX && s0_v < ni && s1_v < ni)
                {
                    const uint32_t t = s0_v;
                    s0_v = s1_v;
                    s1_v = t;
                    u0 = UINT32_MAX;
                    u1 = nu0;
                }

                if (s0_v < ni)
                {
                    const bool x0 = (xcall_arr[s0_v] != 0u) || (u0 != UINT32_MAX && u0 > ncall);
                    const uint8_t pref0 = (mop == WF_MOP2_RET)
                                              ? (wf_b2_type_rclass(insts[s0_v].ty) == WF_B2_RC_XMM
                                                     ? (uint8_t)BUSTER_WF_B2_XMM_BASE
                                                     : (uint8_t)BUSTER_WF_B2_GPR_RAX)
                                              : BUSTER_WF_B2_REG_NONE;
                    r0 = wf_b2_aos_ensure_in_reg(&st, s0_v, u0, x0, excl, pref0);
                    excl |= (UINT64_C(1) << r0);
                }
                if (!s1_folded_spill && s1_v < ni)
                {
                    const bool x1 = (xcall_arr[s1_v] != 0u) || (u1 != UINT32_MAX && u1 > ncall);
                    r1 = wf_b2_aos_ensure_in_reg(&st, s1_v, u1, x1, excl, BUSTER_WF_B2_REG_NONE);
                    excl |= (UINT64_C(1) << r1);
                }
                if (s2_v < ni)
                {
                    const bool x2 = (xcall_arr[s2_v] != 0u) || (nu2 != UINT32_MAX && nu2 > ncall);
                    r2 = wf_b2_aos_ensure_in_reg(&st, s2_v, nu2, x2, excl, BUSTER_WF_B2_REG_NONE);
                    excl |= (UINT64_C(1) << r2);
                }

                uint8_t rd = BUSTER_WF_B2_REG_NONE;
                if (m->v_dst < ni)
                {
                    const uint8_t drc = wf_b2_type_rclass(insts[m->v_dst].ty);
                    const bool xd = (xcall_arr[m->v_dst] != 0u) || (dnu != UINT32_MAX && dnu > ncall);
                    if ((m->flags & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u && s0_v < ni && wf_b2_reg_rclass(r0) == drc)
                    {
                        if (u0 == UINT32_MAX && (s0_v != s1_v || r0 == r1) && (s0_v != s2_v || r0 == r2))
                        {
                            rd = r0;
                            val_reg[s0_v] = BUSTER_WF_B2_REG_NONE;
                        }
                        else
                        {
                            rd = wf_b2_aos_pick_reg(&st, drc, xd, excl, BUSTER_WF_B2_REG_NONE);
                            if (st.reg_val[rd] != BUSTER_WF_IR_VAL_NONE)
                            {
                                wf_b2_aos_evict_reg(&st, rd, true);
                            }
                            wf_b2_aos_emit_copy(&st, m->width, rd, r0, s0_v);
                            r0 = rd;
                        }
                        if (cert_kind == WF_CERT_NORMAL)
                        {
                            cert_kind = WF_CERT_TWO_ADDR;
                        }
                    }
                    else
                    {
                        if (u0 == UINT32_MAX && r0 != BUSTER_WF_B2_REG_NONE && s0_v != s1_v && s0_v != s2_v)
                        {
                            excl &= ~(UINT64_C(1) << r0);
                        }
                        const uint8_t dpref =
                            mop == WF_MOP2_ATOMIC_CAS ? (uint8_t)BUSTER_WF_B2_GPR_RAX : BUSTER_WF_B2_REG_NONE;
                        rd = wf_b2_aos_pick_reg(&st, drc, xd, excl, dpref);
                        if (st.reg_val[rd] != BUSTER_WF_IR_VAL_NONE)
                        {
                            if (u0 == UINT32_MAX && rd == r0 && s0_v != s1_v && s0_v != s2_v)
                            {
                                val_reg[s0_v] = BUSTER_WF_B2_REG_NONE;
                            }
                            else
                            {
                                wf_b2_aos_evict_reg(&st, rd, true);
                            }
                        }
                    }
                    wf_b2_aos_bind_reg(&st, rd, m->v_dst, wf_b2_aos_biased_nu(&st, m->v_dst, dnu));
                }

                WfOptPhysMop pm;
                pm.op = mop;
                pm.width = m->width;
                pm.cc_scale = m->cc_scale;
                pm.flags = pflags;
                pm.dst_reg = rd;
                pm.src0_reg = r0;
                pm.src1_reg = r1;
                pm.idx_reg = r2;
                pm.disp = pdisp;
                pm.imm32 = pimm;

                WfOptPhysCert pc;
                pc.dst_val = m->v_dst;
                pc.src0_val = s0_v;
                pc.src1_val = s1_v;
                pc.slot = folded_slot;
                pc.kind = (mop == WF_MOP2_MOV_RI32 || mop == WF_MOP2_MOV_RI64 || mop == WF_MOP2_MOV_FCONST ||
                           mop == WF_MOP2_LEA_RIP || mop == WF_MOP2_LEA_FRAME || mop == WF_MOP2_MOV_UNDEF)
                              ? WF_CERT_REMAT
                              : cert_kind;
                pc.extra_reg = 0u;
                wf_b2_emit_pmop(&mbuf, pm, pc);

                // Free dead sources (and dead dest) immediately!
                if (u0 == UINT32_MAX && r0 != BUSTER_WF_B2_REG_NONE && r0 != rd && st.reg_val[r0] == s0_v)
                {
                    wf_b2_aos_clear_reg(&st, r0);
                }
                if (u1 == UINT32_MAX && r1 != BUSTER_WF_B2_REG_NONE && r1 != rd && st.reg_val[r1] == s1_v)
                {
                    wf_b2_aos_clear_reg(&st, r1);
                }
                if (nu2 == UINT32_MAX && r2 != BUSTER_WF_B2_REG_NONE && r2 != rd && st.reg_val[r2] == s2_v)
                {
                    wf_b2_aos_clear_reg(&st, r2);
                }
                if (rd != BUSTER_WF_B2_REG_NONE && dnu == UINT32_MAX)
                {
                    wf_b2_aos_clear_reg(&st, rd);
                }
            }

            out->bb_pmop_cnt[b] = mbuf.count - out->bb_pmop_off[b];
            if (nb > 1u)
            {
                bb_done[b] = 1u;
                if (blk->succ_count > 0u)
                {
                    exit_busy[b] = st.busy_mask;
                    if (st.busy_mask != 0u)
                    {
                        memcpy(exit_regs + (size_t)b * BUSTER_WF_B2_PHYS_REG_COUNT, st.reg_val, sizeof(st.reg_val));
                    }
                    bb_saved_off[b] = saved_cursor;
                    const uint32_t scnt = st.cur_saved_cnt;
                    if (scnt > 0u)
                    {
                        if (saved_cursor + scnt > saved_cap)
                        {
                            uint32_t ncap = saved_cap * 2u;
                            while (ncap < saved_cursor + scnt)
                            {
                                ncap *= 2u;
                            }
                            uint32_t* const nsv = (uint32_t*)wf_opt_ir_arena_alloc(
                                &work->arena, (size_t)ncap * sizeof(uint32_t), 64u);
                            if (nsv != NULL)
                            {
                                memcpy(nsv, bb_saved_vals, (size_t)saved_cursor * sizeof(uint32_t));
                                bb_saved_vals = nsv;
                                saved_cap = ncap;
                            }
                            else
                            {
                                mbuf.oom = true;
                            }
                        }
                        if (!mbuf.oom)
                        {
                            memcpy(bb_saved_vals + saved_cursor, cur_saved, (size_t)scnt * sizeof(uint32_t));
                            saved_cursor += scnt;
                        }
                    }
                    bb_saved_cnt[b] = scnt;
                }
                // Clear ONLY the sparse saved flags set in block b (0 iterations on spill-free blocks!).
                const uint32_t sc_clr = st.cur_saved_cnt;
                BUSTER_B2A_NOVEC
                for (uint32_t k = 0u; k < sc_clr; k += 1u)
                {
                    val_saved[cur_saved[k]] = 0u;
                }
                st.cur_saved_cnt = 0u;
            }
        }

        out->pmop_count = mbuf.count;
        out->bb_entry_total = entry_cursor;
        out->callee_saved_mask = st.callee_mask;
        out->spill_slot_count = st.spill_slot_count;
        out->scratch_slot = st.spill_slot_count;
        out->frame_bytes =
            ((ctx->static_alloca_bytes + 15u) & ~15u) + ((uint32_t)st.spill_slot_count + 2u) * 16u;

        if (nb <= 1u)
        {
            out->edge_mop_count = 0u;
            ok = !mbuf.oom;
        }
        else
        {
            // 4. Resolve ALL outgoing CFG edges (phi copies + register/slot state reconciliation) in O(k)!
            WfB2MopBuf ebuf;
            ebuf.mops = out->edge_mops;
            ebuf.certs = out->edge_certs;
            ebuf.count = 0u;
            ebuf.cap = edge_cap;
            ebuf.oom = false;

            WfB2ParCopy* const copies = (WfB2ParCopy*)wf_opt_ir_arena_alloc(
                &work->arena, (size_t)(ni_nz + 64u) * sizeof(WfB2ParCopy), 64u);
            WfB2ParCopy* const remats = (WfB2ParCopy*)wf_opt_ir_arena_alloc(
                &work->arena, (size_t)(ni_nz + 64u) * sizeof(WfB2ParCopy), 64u);

            if (copies != NULL && remats != NULL)
            {
                const uint32_t loc_count =
                    (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + (uint32_t)st.spill_slot_count + 2u;
                for (uint32_t ri = 0u; ri < out->rpo_count && !ebuf.oom; ri += 1u)
                {
                    const uint32_t b = out->rpo_order[ri];
                    const WfOptBlock* const blk = &blocks[b];
                    if (blk->succ_count == 0u)
                    {
                        continue;
                    }
                    const uint32_t* const eregs = exit_regs + (size_t)b * BUSTER_WF_B2_PHYS_REG_COUNT;
                    const uint32_t scnt = bb_saved_cnt[b];
                    uint32_t sv_gen = 0u;
                    if (scnt > 0u)
                    {
                        sv_gen = wf_b2_next_gen_val(work, ni);
                        const uint32_t* const svp = bb_saved_vals + bb_saved_off[b];
                        BUSTER_B2A_NOVEC
                        for (uint32_t k = 0u; k < scnt; k += 1u)
                        {
                            work->gen_val[svp[k]] = sv_gen;
                        }
                    }
                    const uint32_t rg_gen = wf_b2_next_gen_inst(work, ni);
                    uint64_t ebm = exit_busy[b];
                    while (ebm != 0u)
                    {
                        const uint8_t r = (uint8_t)__builtin_ctzll(ebm);
                        ebm &= ebm - 1u;
                        const uint32_t v = eregs[r];
                        work->gen_inst[v] = rg_gen;
                        val_reg[v] = r;
                    }

                    for (uint32_t s = 0u; s < blk->succ_count && !ebuf.oom; s += 1u)
                    {
                        uint32_t ord = UINT32_MAX;
                        const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                        const uint32_t e = blk->succ_off + s;
                        out->edge_mop_off[e] = ebuf.count;

                        const uint32_t seoff = out->bb_entry_off[succ];
                        const uint32_t secnt = out->bb_entry_cnt[succ];
                        if (secnt == 0u)
                        {
                            out->edge_mop_cnt[e] = 0u;
                            continue;
                        }

                        const WfOptBlock* const sblk = &blocks[succ];
                        const uint32_t sb0 = sblk->inst_off;
                        const uint32_t spc = sblk->phi_count;
                        const WfOptB2EntryLoc* const els = out->bb_entries + seoff;
                        uint32_t nc = 0u;
                        uint32_t nr = 0u;
                        uint64_t succ_rmask = 0u;
                        BUSTER_B2A_NOVEC
                        for (uint32_t k = 0u; k < secnt; k += 1u)
                        {
                            const WfOptB2EntryLoc el = els[k];
                            const uint8_t ereg = el.reg;
                            if (ereg != BUSTER_WF_B2_REG_NONE)
                            {
                                succ_rmask |= (UINT64_C(1) << ereg);
                            }
                            uint32_t expected_v = el.val;
                            if (spc != 0u && (uint32_t)(expected_v - sb0) < spc)
                            {
                                expected_v = wf_b2v_phi_arg_at(fn, expected_v, ord);
                            }
                            // Fast-path no-op checks BEFORE touching insts[expected_v] (skips ~90% of entries!).
                            if (expected_v >= ni)
                            {
                                continue;
                            }
                            if (ereg != BUSTER_WF_B2_REG_NONE)
                            {
                                if (work->gen_inst[expected_v] == rg_gen && val_reg[expected_v] == ereg)
                                {
                                    continue;
                                }
                            }
                            else if (sv_gen != 0u && work->gen_val[expected_v] == sv_gen &&
                                     val_slot[expected_v] == el.slot)
                            {
                                continue;
                            }
                            if (insts[expected_v].op == WF_IR_OP_UNDEF)
                            {
                                continue;
                            }
                            const uint32_t dst_loc =
                                ereg != BUSTER_WF_B2_REG_NONE
                                    ? (uint32_t)ereg
                                    : ((uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + (uint32_t)el.slot);
                            const uint8_t ty = insts[expected_v].ty;
                            const uint8_t w = wf_b2_type_width(ty);
                            const uint8_t rc = wf_b2_type_rclass(ty);

                            if (work->gen_inst[expected_v] == rg_gen)
                            {
                                const uint32_t src_loc = (uint32_t)val_reg[expected_v];
                                copies[nc].dst_loc = dst_loc;
                                copies[nc].src_loc = src_loc;
                                copies[nc].dst_val = el.val;
                                copies[nc].src_val = expected_v;
                                copies[nc].width = w;
                                copies[nc].rclass = rc;
                                copies[nc].done = 0u;
                                nc += 1u;
                            }
                            else if (sv_gen != 0u && work->gen_val[expected_v] == sv_gen &&
                                     val_slot[expected_v] != BUSTER_WF_B2_SLOT_NONE)
                            {
                                const uint32_t src_loc =
                                    (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + (uint32_t)val_slot[expected_v];
                                copies[nc].dst_loc = dst_loc;
                                copies[nc].src_loc = src_loc;
                                copies[nc].dst_val = el.val;
                                copies[nc].src_val = expected_v;
                                copies[nc].width = w;
                                copies[nc].rclass = rc;
                                copies[nc].done = 0u;
                                nc += 1u;
                            }
                            else if (wf_b2_ir_is_remat(fn, expected_v))
                            {
                                remats[nr].dst_loc = dst_loc;
                                remats[nr].src_loc = UINT32_MAX;
                                remats[nr].dst_val = el.val;
                                remats[nr].src_val = expected_v;
                                remats[nr].width = w;
                                remats[nr].rclass = rc;
                                remats[nr].done = 0u;
                                nr += 1u;
                            }
                        }
                        if (nc > 0u || nr > 0u)
                        {
                            const uint32_t need = nc * 3u + nr * 2u + 8u;
                            if (ebuf.count + need > ebuf.cap)
                            {
                                uint32_t ncap = ebuf.cap * 2u;
                                while (ncap < ebuf.count + need)
                                {
                                    ncap *= 2u;
                                }
                                WfOptPhysMop* const nm = (WfOptPhysMop*)wf_opt_ir_arena_alloc(
                                    &work->arena, (size_t)ncap * sizeof(WfOptPhysMop), 64u);
                                WfOptPhysCert* const ncrt =
                                    record_certs ? (WfOptPhysCert*)wf_opt_ir_arena_alloc(
                                                       &work->arena, (size_t)ncap * sizeof(WfOptPhysCert), 64u)
                                                 : NULL;
                                if (nm != NULL && (!record_certs || ncrt != NULL))
                                {
                                    memcpy(nm, ebuf.mops, (size_t)ebuf.count * sizeof(WfOptPhysMop));
                                    if (record_certs)
                                    {
                                        memcpy(ncrt, ebuf.certs, (size_t)ebuf.count * sizeof(WfOptPhysCert));
                                    }
                                    ebuf.mops = nm;
                                    ebuf.certs = ncrt;
                                    ebuf.cap = ncap;
                                    out->edge_mops = nm;
                                    out->edge_certs = ncrt;
                                    edge_cap = ncap;
                                }
                                else
                                {
                                    ebuf.oom = true;
                                }
                            }
                            if (!ebuf.oom)
                            {
                                wf_b2_resolve_parallel_edge(&work->arena, &ebuf, fn, ctx->alloca_off, copies, nc,
                                                            remats, nr, loc_count, ctx->static_alloca_bytes,
                                                            out->scratch_slot, succ_rmask);
                            }
                        }
                        out->edge_mop_cnt[e] = ebuf.count - out->edge_mop_off[e];
                    }
                }
                out->edge_mop_count = ebuf.count;
                ok = !mbuf.oom && !ebuf.oom;
            }
        }
    }
    return ok;
}

static bool wf_b2_aos_run_func(WfOptB2Work* work, const WfOptFunc* fn, uint32_t fi, uint32_t kernel_mask,
                               bool record_certs, WfOptB2FuncOut* out)
{
    wf_b2_work_reset_fn(work);
    WfB2AosCtx ctx;
    bool ok = wf_b2_aos_live_dce(work, fn, fi, out, &ctx);
    if (ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
    {
        ok = wf_b2_aos_match(work, fn, out, &ctx);
    }
    if (ok && (kernel_mask & WF_B2_K_RA) != 0u)
    {
        ok = wf_b2_aos_ra(work, fn, out, &ctx, record_certs);
    }
    return ok;
}
