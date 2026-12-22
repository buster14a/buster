// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 independent semantic validator, quality scorer & WFMOP1 dumper (#5520, #5523 Opt-2.3):
//   1. K-LiveDCE soundness + exact least-fixed-point check + CFG live_in fixpoint check + Arm A/B bit-identity.
//   2. K-Match SSA value-flow, side-effect ordering, and fold legality (single-use + mem-epoch barrier safety).
//   3. K-RA formal physical-register & spill-slot non-interference certificate + parallel phi-edge simulation.
//   4. Loop-depth-weighted (10^depth) static spill & machine-instruction quality accumulator.
//   5. Deterministic WFMOP1 + CRC32C binary exporter for #5525 (Opt-10 / B4 Machine Encoder Bake-Off).
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_ir.c>
#include <stdio.h>

static void wf_b2v_fail(WfOptB2VerifyErr* err, uint32_t fi, uint32_t bb, uint32_t item, const char* stage,
                        const char* msg)
{
    if (err->ok)
    {
        err->ok = false;
        err->func_idx = fi;
        err->bb_idx = bb;
        err->item_idx = item;
        (void)snprintf(err->stage, sizeof(err->stage), "%s", stage);
        (void)snprintf(err->msg, sizeof(err->msg), "%s", msg);
    }
}

#if defined(__clang__)
#define BUSTER_B2V_NOVEC _Pragma("clang loop vectorize(disable) unroll(disable)")
#else
#define BUSTER_B2V_NOVEC
#endif

static inline size_t wf_b2v_align64(size_t n)
{
    return (n + 63u) & ~(size_t)63u;
}

// Compute exact natural-loop nesting depth per reachable block (used by verifier & quality scorer).
static __attribute__((noinline)) bool wf_b2_compute_exact_loop_depth(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                                     const uint32_t* restrict rpo_order,
                                                                     const uint32_t* restrict rpo_num,
                                                                     uint32_t rpo_count, uint32_t* restrict out_depth,
                                                                     uint8_t* restrict out_is_hdr)
{
    bool ok = true;
    const uint32_t nb = fn->block_count;
    const size_t saved = scratch->used;
    memset(out_depth, 0, (size_t)nb * sizeof(uint32_t));
    if (out_is_hdr != NULL)
    {
        memset(out_is_hdr, 0, (size_t)nb);
    }
    if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u && nb > 0u)
    {
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        const uint32_t* const restrict preds = fn->preds;
        const uint32_t max_be = fn->succ_count + 1u;
        const size_t sz_nb = wf_b2v_align64((size_t)nb * sizeof(uint32_t));
        const size_t sz_be = wf_b2v_align64((size_t)max_be * sizeof(uint32_t));
        uint8_t* const slab = (uint8_t*)wf_opt_ir_arena_alloc(scratch, sz_nb * 4u + sz_be * 2u, 64u);
        if (slab == NULL)
        {
            ok = false;
        }
        else
        {
            uint32_t* const restrict hdr_head = (uint32_t*)(slab + 0u);
            uint32_t* const restrict hdrs = (uint32_t*)(slab + sz_nb);
            uint32_t* const restrict mark = (uint32_t*)(slab + sz_nb * 2u);
            uint32_t* const restrict wl = (uint32_t*)(slab + sz_nb * 3u);
            uint32_t* const restrict be_src = (uint32_t*)(slab + sz_nb * 4u);
            uint32_t* const restrict be_next = (uint32_t*)(slab + sz_nb * 4u + sz_be);
            memset(hdr_head, 0xFF, (size_t)nb * sizeof(uint32_t));
            uint32_t be_cnt = 0u;
            uint32_t nhdr = 0u;
            for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
            {
                const uint32_t u = rpo_order[ri];
                const WfOptBlock* const blk = &blocks[u];
                const uint32_t so = blk->succ_off;
                const uint32_t sc = blk->succ_count;
                BUSTER_B2V_NOVEC
                for (uint32_t s = 0u; s < sc; s += 1u)
                {
                    const uint32_t h = succs[so + s];
                    if (h < nb && rpo_num[h] <= ri)
                    {
                        // Check if h dominates u via stored dom_parent chain; also record back-edge for irreducible headers.
                        uint32_t cur = u;
                        uint32_t steps = 0u;
                        bool doms = (cur == h);
                        BUSTER_B2V_NOVEC
                        while (!doms && cur != 0u && cur < nb && steps < nb)
                        {
                            cur = blocks[cur].dom_parent;
                            if (cur == h)
                            {
                                doms = true;
                            }
                            steps += 1u;
                        }
                        if (doms || (blocks[h].flags & BUSTER_WF_BB_IRREDUCIBLE) != 0u)
                        {
                            if (hdr_head[h] == UINT32_MAX)
                            {
                                hdrs[nhdr] = h;
                                nhdr += 1u;
                                if (out_is_hdr != NULL)
                                {
                                    out_is_hdr[h] = 1u;
                                }
                            }
                            be_src[be_cnt] = u;
                            be_next[be_cnt] = hdr_head[h];
                            hdr_head[h] = be_cnt;
                            be_cnt += 1u;
                        }
                    }
                }
            }
            if (nhdr > 0u)
            {
                memset(mark, 0, (size_t)nb * sizeof(uint32_t));
                uint32_t stamp = 1u;
                for (uint32_t hi = 0u; hi < nhdr; hi += 1u)
                {
                    const uint32_t h = hdrs[hi];
                    stamp += 1u;
                    mark[h] = stamp;
                    out_depth[h] += 1u;
                    uint32_t top = 0u;
                    BUSTER_B2V_NOVEC
                    for (uint32_t ei = hdr_head[h]; ei != UINT32_MAX; ei = be_next[ei])
                    {
                        const uint32_t tail = be_src[ei];
                        if (mark[tail] != stamp)
                        {
                            mark[tail] = stamp;
                            out_depth[tail] += 1u;
                            wl[top] = tail;
                            top += 1u;
                        }
                    }
                    BUSTER_B2V_NOVEC
                    while (top > 0u)
                    {
                        top -= 1u;
                        const uint32_t cur = wl[top];
                        const WfOptBlock* const cb = &blocks[cur];
                        const uint32_t po = cb->pred_off;
                        const uint32_t pc = cb->pred_count;
                        BUSTER_B2V_NOVEC
                        for (uint32_t p = 0u; p < pc; p += 1u)
                        {
                            const uint32_t pr = preds[po + p];
                            if (pr < nb && rpo_num[pr] != UINT32_MAX && mark[pr] != stamp)
                            {
                                // For irreducible cycles without dominance, stop at entry block 0.
                                if (pr == 0u && h != 0u)
                                {
                                    continue;
                                }
                                mark[pr] = stamp;
                                out_depth[pr] += 1u;
                                wl[top] = pr;
                                top += 1u;
                            }
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return ok;
}

// Iterative DFS RPO for >64-block functions (41% of SQLite IR rows -> hot, NOT cold!).
static __attribute__((noinline)) bool wf_b2_compute_rpo_wide(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                             uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
                                                             uint32_t* out_rpo_count)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const size_t saved = scratch->used;
    const uint32_t vwords = (nb + 63u) >> 6;
    const size_t sz_nb = wf_b2v_align64((size_t)nb * sizeof(uint32_t));
    const size_t sz_vis = wf_b2v_align64((size_t)vwords * sizeof(uint64_t));
    uint8_t* const slab = (uint8_t*)wf_opt_ir_arena_alloc(scratch, sz_nb * 2u + sz_vis, 64u);
    if (slab != NULL)
    {
        uint32_t* const restrict stk_b = (uint32_t*)(slab + 0u);
        uint32_t* const restrict stk_s = (uint32_t*)(slab + sz_nb);
        uint64_t* const restrict vis = (uint64_t*)(slab + sz_nb * 2u);
        memset(vis, 0, (size_t)vwords * sizeof(uint64_t));
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        uint32_t cur_b = 0u;
        uint32_t cur_s = 0u;
        uint32_t top = 0u;
        uint32_t out_pos = nb;
        vis[0] = UINT64_C(1);
        for (;;)
        {
            const WfOptBlock* const blk = &blocks[cur_b];
            const uint32_t sc = blk->succ_count;
            const uint32_t so = blk->succ_off;
            bool pushed = false;
            BUSTER_B2V_NOVEC
            while (cur_s < sc)
            {
                const uint32_t nxt = succs[so + cur_s];
                cur_s += 1u;
                const uint64_t bit = UINT64_C(1) << (nxt & 63u);
                if (nxt < nb && (vis[nxt >> 6] & bit) == 0u)
                {
                    vis[nxt >> 6] |= bit;
                    stk_b[top] = cur_b;
                    stk_s[top] = cur_s;
                    top += 1u;
                    cur_b = nxt;
                    cur_s = 0u;
                    pushed = true;
                    break;
                }
            }
            if (!pushed)
            {
                out_pos -= 1u;
                rpo_order[out_pos] = cur_b;
                rpo_num[cur_b] = out_pos;
                if (top == 0u)
                {
                    break;
                }
                top -= 1u;
                cur_b = stk_b[top];
                cur_s = stk_s[top];
            }
        }
        const uint32_t po_cnt = nb - out_pos;
        if (__builtin_expect(out_pos > 0u, 0))
        {
            memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            memmove(rpo_order, rpo_order + out_pos, (size_t)po_cnt * sizeof(uint32_t));
            BUSTER_B2V_NOVEC
            for (uint32_t i = 0u; i < po_cnt; i += 1u)
            {
                rpo_num[rpo_order[i]] = i;
            }
        }
        *out_rpo_count = po_cnt;
        ok = true;
    }
    scratch->used = saved;
    return ok;
}

// Branchless forward-acyclic fast tier + iterative DFS RPO from bb0 (zero recursion; <= 64-block register bitset).
static __attribute__((noinline)) bool wf_b2_compute_rpo(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                        uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
                                                        uint32_t* out_rpo_count)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    *out_rpo_count = 0u;
    if (nb == 1u)
    {
        rpo_order[0] = 0u;
        rpo_num[0] = 0u;
        *out_rpo_count = 1u;
        ok = true;
    }
    else if (nb > 1u && nb <= 64u)
    {
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        // Fast branchless forward-order check for acyclic functions (skips DFS & branch mispredicts completely!).
        if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u)
        {
            uint64_t reach = UINT64_C(1);
            bool all_fwd = true;
            const bool has_succs = (fn->succ_count > 0u);
            BUSTER_B2V_NOVEC
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const uint64_t rbit = (reach >> b) & UINT64_C(1);
                const WfOptBlock* const blk = &blocks[b];
                const uint32_t sc = blk->succ_count;
                const uint32_t so = blk->succ_off;
                if (has_succs)
                {
                    const uint32_t s0 = sc >= 1u ? succs[so] : nb;
                    const uint32_t s1 = sc >= 2u ? succs[so + 1u] : nb;
                    reach |= ((s0 < nb ? rbit : UINT64_C(0)) << (s0 & 63u)) |
                             ((s1 < nb ? rbit : UINT64_C(0)) << (s1 & 63u));
                    all_fwd = all_fwd && ((rbit == UINT64_C(0)) || (s0 > b && s1 > b));
                    if (__builtin_expect(sc > 2u && rbit != UINT64_C(0), 0))
                    {
                        BUSTER_B2V_NOVEC
                        for (uint32_t s = 2u; s < sc; s += 1u)
                        {
                            const uint32_t nxt = succs[so + s];
                            all_fwd = all_fwd && (nxt > b && nxt < nb);
                            reach |= ((nxt < nb ? UINT64_C(1) : UINT64_C(0)) << (nxt & 63u));
                        }
                    }
                }
            }
            if (__builtin_expect(all_fwd, 1))
            {
                const uint64_t all_m = nb == 64u ? UINT64_MAX : ((UINT64_C(1) << nb) - UINT64_C(1));
                if (__builtin_expect(reach == all_m, 1))
                {
                    BUSTER_B2V_NOVEC
                    for (uint32_t b = 0u; b < nb; b += 1u)
                    {
                        rpo_order[b] = b;
                        rpo_num[b] = b;
                    }
                    *out_rpo_count = nb;
                    ok = true;
                }
                else
                {
                    memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
                    uint32_t cnt = 0u;
                    uint64_t m = reach;
                    BUSTER_B2V_NOVEC
                    while (m != 0u)
                    {
                        const uint32_t b = (uint32_t)__builtin_ctzll(m);
                        m &= m - 1u;
                        rpo_order[cnt] = b;
                        rpo_num[b] = cnt;
                        cnt += 1u;
                    }
                    *out_rpo_count = cnt;
                    ok = true;
                }
            }
        }
        if (!ok)
        {
            memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            uint64_t vis = UINT64_C(1);
            uint32_t stk_b[64];
            uint32_t stk_s[64];
            uint32_t cur_b = 0u;
            uint32_t cur_s = 0u;
            uint32_t top = 0u;
            uint32_t out_pos = nb;
            for (;;)
            {
                const WfOptBlock* const blk = &blocks[cur_b];
                const uint32_t sc = blk->succ_count;
                const uint32_t so = blk->succ_off;
                bool pushed = false;
                BUSTER_B2V_NOVEC
                while (cur_s < sc)
                {
                    const uint32_t nxt = succs[so + cur_s];
                    cur_s += 1u;
                    const uint64_t nbit = UINT64_C(1) << (nxt & 63u);
                    if (nxt < nb && (vis & nbit) == 0u)
                    {
                        vis |= nbit;
                        stk_b[top] = cur_b;
                        stk_s[top] = cur_s;
                        top += 1u;
                        cur_b = nxt;
                        cur_s = 0u;
                        pushed = true;
                        break;
                    }
                }
                if (!pushed)
                {
                    out_pos -= 1u;
                    rpo_order[out_pos] = cur_b;
                    rpo_num[cur_b] = out_pos;
                    if (top == 0u)
                    {
                        break;
                    }
                    top -= 1u;
                    cur_b = stk_b[top];
                    cur_s = stk_s[top];
                }
            }
            const uint32_t po_cnt = nb - out_pos;
            if (__builtin_expect(out_pos > 0u, 0))
            {
                memmove(rpo_order, rpo_order + out_pos, (size_t)po_cnt * sizeof(uint32_t));
                BUSTER_B2V_NOVEC
                for (uint32_t i = 0u; i < po_cnt; i += 1u)
                {
                    rpo_num[rpo_order[i]] = i;
                }
            }
            *out_rpo_count = po_cnt;
            ok = true;
        }
    }
    else if (nb > 64u)
    {
        ok = wf_b2_compute_rpo_wide(scratch, fn, rpo_order, rpo_num, out_rpo_count);
    }
    return ok;
}

static uint32_t wf_b2v_phi_arg_at(const WfOptFunc* fn, uint32_t phi_id, uint32_t edge_ord)
{
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const ins = &fn->insts[phi_id];
    if (ins->op == WF_IR_OP_PHI2)
    {
        v = edge_ord == 0u ? ins->op0 : ins->op1;
    }
    else if (ins->op == WF_IR_OP_PHI)
    {
        const uint32_t off = wf_ir_aux_lo(fn->aux[phi_id].imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(fn->aux[phi_id].imm_u64);
        if (edge_ord < cnt)
        {
            v = fn->phi_args[off + edge_ord];
        }
    }
    return v;
}

// Independent least-fixed-point live set reference + live_in verification for K-LiveDCE.
static bool wf_b2_verify_live_dce(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                                  WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t nwords = (ni + 63u) >> 6;
    uint32_t* const rpo_ord = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
    uint32_t* const rpo_num = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
    uint64_t* const ref_live =
        (uint64_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(nwords == 0u ? 1u : nwords) * sizeof(uint64_t), 64u);
    uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint32_t* const inst_bb =
        (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint32_t ref_rpo_cnt = 0u;
    if (rpo_ord == NULL || rpo_num == NULL || ref_live == NULL || wl == NULL || inst_bb == NULL ||
        !wf_b2_compute_rpo(scratch, fn, rpo_ord, rpo_num, &ref_rpo_cnt))
    {
        wf_b2v_fail(err, fi, 0u, 0u, "K-LiveDCE", "verifier scratch OOM");
    }
    else
    {
        uint32_t wl_top = 0u;
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const bool reach = (rpo_num[b] != UINT32_MAX);
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
            {
                inst_bb[i] = b;
                if (reach && wf_b2_ir_is_root_side_effect(fn->insts[i].op, fn->insts[i].flags, fn->insts[i].op0))
                {
                    if (!wf_b2_bit_get(ref_live, i))
                    {
                        wf_b2_bit_set(ref_live, i);
                        wl[wl_top] = i;
                        wl_top += 1u;
                    }
                }
            }
        }
        while (wl_top > 0u)
        {
            wl_top -= 1u;
            const uint32_t id = wl[wl_top];
            const WfOptInst* const ins = &fn->insts[id];
            const uint8_t op = ins->op;
            const uint32_t b = inst_bb[id];
            if (op == WF_IR_OP_PHI2)
            {
                const uint32_t vals[2] = { ins->op0, ins->op1 };
                for (uint32_t k = 0u; k < 2u; k += 1u)
                {
                    const uint32_t pr = fn->preds[fn->blocks[b].pred_off + k];
                    const uint32_t v = vals[k];
                    if (pr < nb && rpo_num[pr] != UINT32_MAX && v < ni && !wf_b2_bit_get(ref_live, v))
                    {
                        wf_b2_bit_set(ref_live, v);
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
            }
            else if (op == WF_IR_OP_PHI)
            {
                const uint32_t off = wf_ir_aux_lo(fn->aux[id].imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(fn->aux[id].imm_u64);
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    const uint32_t pr = fn->preds[fn->blocks[b].pred_off + k];
                    const uint32_t v = fn->phi_args[off + k];
                    if (pr < nb && rpo_num[pr] != UINT32_MAX && v < ni && !wf_b2_bit_get(ref_live, v))
                    {
                        wf_b2_bit_set(ref_live, v);
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
            }
            else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
            {
                if (op == WF_IR_OP_CALL_IND && ins->op0 < ni && !wf_b2_bit_get(ref_live, ins->op0))
                {
                    wf_b2_bit_set(ref_live, ins->op0);
                    wl[wl_top] = ins->op0;
                    wl_top += 1u;
                }
                const uint32_t off = wf_ir_aux_lo(fn->aux[id].imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(fn->aux[id].imm_u64);
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    const uint32_t v = fn->call_args[off + k];
                    if (v < ni && !wf_b2_bit_get(ref_live, v))
                    {
                        wf_b2_bit_set(ref_live, v);
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
            }
            else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
            {
                if (ins->op0 < ni && !wf_b2_bit_get(ref_live, ins->op0))
                {
                    wf_b2_bit_set(ref_live, ins->op0);
                    wl[wl_top] = ins->op0;
                    wl_top += 1u;
                }
            }
            else
            {
                const uint32_t nops = wf_b2_ir_std_op_count(op);
                const uint32_t ops[3] = { ins->op0, ins->op1, ins->op2 };
                for (uint32_t k = 0u; k < nops; k += 1u)
                {
                    const uint32_t v = ops[k];
                    if (v < ni && !wf_b2_bit_get(ref_live, v))
                    {
                        wf_b2_bit_set(ref_live, v);
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
            }
        }

        if (out->rpo_count != ref_rpo_cnt)
        {
            wf_b2v_fail(err, fi, 0u, out->rpo_count, "K-LiveDCE", "rpo_count disagrees with reachable CFG");
        }
        for (uint32_t w = 0u; w < nwords && err->ok; w += 1u)
        {
            if (out->live_bits[w] != ref_live[w])
            {
                wf_b2v_fail(err, fi, 0u, w << 6, "K-LiveDCE", "live_bits differs from exact least-fixed-point DCE");
            }
        }

        // Check block live_in fixpoint soundness across every reachable block & edge.
        if (err->ok)
        {
            uint32_t* const in_mark =
                (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
            if (in_mark == NULL)
            {
                wf_b2v_fail(err, fi, 0u, 0u, "K-LiveDCE", "verifier live_in scratch OOM");
            }
            else
            {
                uint32_t stamp = 1u;
                for (uint32_t ri = 0u; ri < ref_rpo_cnt && err->ok; ri += 1u)
                {
                    const uint32_t b = rpo_ord[ri];
                    const WfOptBlock* const blk = &fn->blocks[b];
                    stamp += 1u;
                    if (out->live_in_use_bitset)
                    {
                        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
                        {
                            if (wf_b2_bit_get(out->live_bits, i))
                            {
                                in_mark[i] = stamp;
                            }
                        }
                        if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
                        {
                            const uint64_t* const row = out->live_in_bits + (size_t)b * (size_t)out->live_in_stride_u64;
                            for (uint32_t q = 0u; q < out->live_in_stride_u64 && err->ok; q += 1u)
                            {
                                uint64_t m = row[q];
                                while (m != 0u)
                                {
                                    const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                                    m &= m - 1u;
                                    const uint32_t xi = (q << 6) + bit;
                                    const uint32_t v =
                                        xi < out->live_in_xbb_count ? out->live_in_xbb_val[xi] : UINT32_MAX;
                                    if (v >= ni || !wf_b2_bit_get(ref_live, v))
                                    {
                                        wf_b2v_fail(err, fi, b, v, "K-LiveDCE",
                                                    "dead or out-of-range value in bitset live_in");
                                        break;
                                    }
                                    in_mark[v] = stamp;
                                }
                            }
                        }
                    }
                    else
                    {
                        const uint32_t loff = out->live_in_off[b];
                        const uint32_t lcnt = out->live_in_cnt[b];
                        for (uint32_t k = 0u; k < lcnt; k += 1u)
                        {
                            const uint32_t v = out->live_in_vals[loff + k];
                            if (v >= ni || !wf_b2_bit_get(ref_live, v))
                            {
                                wf_b2v_fail(err, fi, b, v, "K-LiveDCE", "dead or out-of-range value in live_in");
                                break;
                            }
                            in_mark[v] = stamp;
                        }
                    }
                    // Every live non-phi operand defined outside b must be in live_in[b]; every live phi in b must be in live_in[b].
                    for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && err->ok; i += 1u)
                    {
                        if (!wf_b2_bit_get(ref_live, i))
                        {
                            continue;
                        }
                        const WfOptInst* const ins = &fn->insts[i];
                        const uint8_t op = ins->op;
                        if (op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI)
                        {
                            if (in_mark[i] != stamp)
                            {
                                wf_b2v_fail(err, fi, b, i, "K-LiveDCE", "live phi missing from block live_in");
                            }
                        }
                        else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                        {
                            if (op == WF_IR_OP_CALL_IND && inst_bb[ins->op0] != b && in_mark[ins->op0] != stamp)
                            {
                                wf_b2v_fail(err, fi, b, i, "K-LiveDCE", "cross-BB call.ind target missing from live_in");
                            }
                            const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
                            const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
                            for (uint32_t k = 0u; k < cnt && err->ok; k += 1u)
                            {
                                const uint32_t v = fn->call_args[off + k];
                                if (inst_bb[v] != b && in_mark[v] != stamp)
                                {
                                    wf_b2v_fail(err, fi, b, i, "K-LiveDCE", "cross-BB call arg missing from live_in");
                                }
                            }
                        }
                        else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
                        {
                            if (ins->op0 < ni && inst_bb[ins->op0] != b && in_mark[ins->op0] != stamp)
                            {
                                wf_b2v_fail(err, fi, b, i, "K-LiveDCE", "cross-BB ret/alloca op missing from live_in");
                            }
                        }
                        else
                        {
                            const uint32_t nops = wf_b2_ir_std_op_count(op);
                            const uint32_t ops[3] = { ins->op0, ins->op1, ins->op2 };
                            for (uint32_t k = 0u; k < nops && err->ok; k += 1u)
                            {
                                const uint32_t v = ops[k];
                                if (v < ni && inst_bb[v] != b && in_mark[v] != stamp)
                                {
                                    wf_b2v_fail(err, fi, b, i, "K-LiveDCE", "cross-BB operand missing from live_in");
                                }
                            }
                        }
                    }
                    // Every outgoing edge (b -> succ): succ's non-phi live_in & phi_arg(edge_ord) must be defined in b or in live_in[b].
                    for (uint32_t s = 0u; s < blk->succ_count && err->ok; s += 1u)
                    {
                        uint32_t ord = UINT32_MAX;
                        const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                        if (out->live_in_use_bitset)
                        {
                            const WfOptBlock* const sblk = &fn->blocks[succ];
                            for (uint32_t pi = sblk->inst_off; pi < sblk->inst_off + sblk->phi_count && err->ok;
                                 pi += 1u)
                            {
                                if (wf_b2_bit_get(out->live_bits, pi))
                                {
                                    const uint32_t req_v = wf_b2v_phi_arg_at(fn, pi, ord);
                                    if (req_v < ni && inst_bb[req_v] != b && in_mark[req_v] != stamp)
                                    {
                                        wf_b2v_fail(err, fi, b, req_v, "K-LiveDCE",
                                                    "phi-arg live value missing from predecessor live_in");
                                    }
                                }
                            }
                            if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
                            {
                                const uint64_t* const srow =
                                    out->live_in_bits + (size_t)succ * (size_t)out->live_in_stride_u64;
                                for (uint32_t q = 0u; q < out->live_in_stride_u64 && err->ok; q += 1u)
                                {
                                    uint64_t m = srow[q];
                                    while (m != 0u && err->ok)
                                    {
                                        const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                                        m &= m - 1u;
                                        const uint32_t sv = out->live_in_xbb_val[(q << 6) + bit];
                                        if (sv < ni && inst_bb[sv] != b && in_mark[sv] != stamp)
                                        {
                                            wf_b2v_fail(err, fi, b, sv, "K-LiveDCE",
                                                        "edge-required live value missing from predecessor live_in");
                                        }
                                    }
                                }
                            }
                        }
                        else
                        {
                            const uint32_t sloff = out->live_in_off[succ];
                            const uint32_t slcnt = out->live_in_cnt[succ];
                            for (uint32_t k = 0u; k < slcnt && err->ok; k += 1u)
                            {
                                const uint32_t sv = out->live_in_vals[sloff + k];
                                uint32_t req_v = sv;
                                if (inst_bb[sv] == succ &&
                                    (fn->insts[sv].op == WF_IR_OP_PHI2 || fn->insts[sv].op == WF_IR_OP_PHI))
                                {
                                    req_v = wf_b2v_phi_arg_at(fn, sv, ord);
                                }
                                if (req_v < ni && inst_bb[req_v] != b && in_mark[req_v] != stamp)
                                {
                                    wf_b2v_fail(err, fi, b, req_v, "K-LiveDCE",
                                                "edge-required live value missing from predecessor live_in");
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

// A JMP names its block's only successor in disp; a JCC names the taken one in disp and the other in aux.
static bool wf_b2v_branch_targets_ok(const WfOptFunc* fn, uint32_t b, const WfOptMop* m)
{
    bool ok = true;
    if (m->op == WF_MOP2_JMP || m->op == WF_MOP2_JCC)
    {
        const uint32_t want = m->op == WF_MOP2_JMP ? 1u : 2u;
        ok = wf_opt_term_succ_count(fn, b) == want && (uint32_t)m->disp == wf_opt_term_succ_at(fn, b, 0u, NULL) &&
             (m->op == WF_MOP2_JMP || m->aux == wf_opt_term_succ_at(fn, b, 1u, NULL));
    }
    return ok;
}

// Verify K-Match value-flow equivalence, side-effect ordering, fold legality and branch targets against B1's IR.
static bool wf_b2_verify_match(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                               WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    uint32_t* const inst_bb =
        (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint32_t* const use_cnt =
        (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint32_t* const mem_epoch =
        (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint32_t* const def_mark =
        (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
    uint8_t* const emitted_root = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(ni == 0u ? 1u : ni), 64u);
    if (inst_bb == NULL || use_cnt == NULL || mem_epoch == NULL || def_mark == NULL || emitted_root == NULL)
    {
        wf_b2v_fail(err, fi, 0u, 0u, "K-Match", "verifier scratch OOM");
    }
    else
    {
        // 1. Compute inst_bb, per-block mem_epoch, and live SSA use counts.
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            uint32_t ep = 0u;
            const bool reach = (out->rpo_num[b] != UINT32_MAX);
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
            {
                inst_bb[i] = b;
                mem_epoch[i] = ep;
                if (!reach || !wf_b2_bit_get(out->live_bits, i))
                {
                    continue;
                }
                const WfOptInst* const ins = &fn->insts[i];
                const uint8_t op = ins->op;
                if (wf_b2_ir_is_mem_barrier(op, ins->flags))
                {
                    ep += 1u;
                }
                if (op == WF_IR_OP_PHI2)
                {
                    if (out->rpo_num[fn->preds[blk->pred_off + 0u]] != UINT32_MAX && ins->op0 < ni)
                    {
                        use_cnt[ins->op0] += 1u;
                    }
                    if (out->rpo_num[fn->preds[blk->pred_off + 1u]] != UINT32_MAX && ins->op1 < ni)
                    {
                        use_cnt[ins->op1] += 1u;
                    }
                }
                else if (op == WF_IR_OP_PHI)
                {
                    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        if (out->rpo_num[fn->preds[blk->pred_off + k]] != UINT32_MAX && fn->phi_args[off + k] < ni)
                        {
                            use_cnt[fn->phi_args[off + k]] += 1u;
                        }
                    }
                }
                else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                {
                    if (op == WF_IR_OP_CALL_IND && ins->op0 < ni)
                    {
                        use_cnt[ins->op0] += 1u;
                    }
                    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        if (fn->call_args[off + k] < ni)
                        {
                            use_cnt[fn->call_args[off + k]] += 1u;
                        }
                    }
                }
                else if (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA)
                {
                    if (ins->op0 < ni)
                    {
                        use_cnt[ins->op0] += 1u;
                    }
                }
                else
                {
                    const uint32_t nops = wf_b2_ir_std_op_count(op);
                    const uint32_t ops[3] = { ins->op0, ins->op1, ins->op2 };
                    for (uint32_t k = 0u; k < nops; k += 1u)
                    {
                        if (ops[k] < ni)
                        {
                            use_cnt[ops[k]] += 1u;
                        }
                    }
                }
            }
        }

        // 2. Verify every reachable block's selected MOP sequence.
        uint32_t stamp = 1u;
        for (uint32_t ri = 0u; ri < out->rpo_count && err->ok; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const WfOptBlock* const blk = &fn->blocks[b];
            stamp += 1u;
            if (out->live_in_use_bitset)
            {
                for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
                {
                    if (wf_b2_bit_get(out->live_bits, i))
                    {
                        def_mark[i] = stamp;
                    }
                }
                if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
                {
                    const uint64_t* const row = out->live_in_bits + (size_t)b * (size_t)out->live_in_stride_u64;
                    for (uint32_t q = 0u; q < out->live_in_stride_u64; q += 1u)
                    {
                        uint64_t m = row[q];
                        while (m != 0u)
                        {
                            const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                            m &= m - 1u;
                            def_mark[out->live_in_xbb_val[(q << 6) + bit]] = stamp;
                        }
                    }
                }
            }
            else
            {
                for (uint32_t k = 0u; k < out->live_in_cnt[b]; k += 1u)
                {
                    def_mark[out->live_in_vals[out->live_in_off[b] + k]] = stamp;
                }
            }
            const uint32_t moff = out->bb_vmop_off[b];
            const uint32_t mcnt = out->bb_vmop_cnt[b];
            uint32_t last_se_ir = 0u;
            bool have_se = false;
            for (uint32_t mi = 0u; mi < mcnt && err->ok; mi += 1u)
            {
                const WfOptMop* const m = &out->vmops[moff + mi];
                if (m->op == WF_MOP2_NOP || m->op >= WF_MOP2_OP_COUNT)
                {
                    wf_b2v_fail(err, fi, b, mi, "K-Match", "invalid virtual MOP opcode");
                    break;
                }
                if (!wf_b2v_branch_targets_ok(fn, b, m))
                {
                    wf_b2v_fail(err, fi, b, mi, "K-Match", "branch MOP targets differ from the IR terminator's");
                }
                const uint32_t srcs[3] = { m->v_src0, m->v_src1, m->v_src2 };
                for (uint32_t k = 0u; k < 3u && err->ok; k += 1u)
                {
                    const uint32_t sv = srcs[k];
                    if (sv != BUSTER_WF_IR_VAL_NONE && sv != ni)
                    {
                        if (sv >= ni || !wf_b2_bit_get(out->live_bits, sv))
                        {
                            wf_b2v_fail(err, fi, b, mi, "K-Match", "MOP reads dead or out-of-range IR value");
                        }
                        else if (def_mark[sv] != stamp && !wf_b2_ir_is_remat(fn, sv))
                        {
                            wf_b2v_fail(err, fi, b, mi, "K-Match", "MOP reads value not defined/live-in before use");
                        }
                    }
                }
                if (m->ir_id < ni && err->ok)
                {
                    if (inst_bb[m->ir_id] != b || !wf_b2_bit_get(out->live_bits, m->ir_id))
                    {
                        wf_b2v_fail(err, fi, b, m->ir_id, "K-Match", "MOP ir_id belongs to wrong block or dead op");
                    }
                    else
                    {
                        emitted_root[m->ir_id] = 1u;
                        const WfOptInst* const rins = &fn->insts[m->ir_id];
                        if ((m->flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) != 0u &&
                            wf_b2_ir_is_root_side_effect(rins->op, rins->flags, rins->op0))
                        {
                            if (have_se && m->ir_id < last_se_ir)
                            {
                                wf_b2v_fail(err, fi, b, m->ir_id, "K-Match", "side-effecting IR ops reordered");
                            }
                            last_se_ir = m->ir_id;
                            have_se = true;
                        }
                        // Check memory-fold legality if RM op folded a LOAD (aux holds folded load IR id when HAS_MEM & !MEM_RIP & !MEM_FRAME & op is *_RM)
                        if ((m->op == WF_MOP2_ADD_RM || m->op == WF_MOP2_SUB_RM || m->op == WF_MOP2_MUL_RM ||
                             m->op == WF_MOP2_AND_RM || m->op == WF_MOP2_OR_RM || m->op == WF_MOP2_XOR_RM ||
                             m->op == WF_MOP2_CMP_RM || m->op == WF_MOP2_FADD_RM || m->op == WF_MOP2_FSUB_RM ||
                             m->op == WF_MOP2_FMUL_RM || m->op == WF_MOP2_FDIV_RM || m->op == WF_MOP2_UCOMIS_RM ||
                             m->op == WF_MOP2_ZEXT_RM || m->op == WF_MOP2_SEXT_RM || m->op == WF_MOP2_FPEXT_RM ||
                             m->op == WF_MOP2_SITOFP_RM) &&
                            m->aux < ni)
                        {
                            const uint32_t lid = m->aux;
                            if (fn->insts[lid].op != WF_IR_OP_LOAD ||
                                (fn->insts[lid].flags & BUSTER_WF_IR_F_VOLATILE) != 0u ||
                                inst_bb[lid] != b || use_cnt[lid] != 1u || mem_epoch[lid] != mem_epoch[m->ir_id])
                            {
                                wf_b2v_fail(err, fi, b, lid, "K-Match",
                                            "illegal memory-operand fold across barrier, volatile, or multi-use load");
                            }
                        }
                    }
                }
                if (m->v_dst != BUSTER_WF_IR_VAL_NONE && m->v_dst != ni && err->ok)
                {
                    if (m->v_dst >= ni || !wf_b2_bit_get(out->live_bits, m->v_dst))
                    {
                        wf_b2v_fail(err, fi, b, mi, "K-Match", "MOP defines dead or out-of-range SSA value");
                    }
                    else
                    {
                        def_mark[m->v_dst] = stamp;
                    }
                }
            }

            // Verify every live non-phi IR instruction in b was either legally emitted or legally folded away.
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && err->ok; i += 1u)
            {
                if (!wf_b2_bit_get(out->live_bits, i))
                {
                    continue;
                }
                const WfOptInst* const ins = &fn->insts[i];
                const uint8_t op = ins->op;
                if (op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI || op == WF_IR_OP_NOP)
                {
                    continue;
                }
                if (out->folded_away[i] != 0u)
                {
                    if (wf_b2_ir_is_root_side_effect(op, ins->flags, ins->op0) || op == WF_IR_OP_PARAM)
                    {
                        wf_b2v_fail(err, fi, b, i, "K-Match", "side-effecting or param IR op illegally folded away");
                    }
                    else if (op == WF_IR_OP_LOAD &&
                             ((ins->flags & BUSTER_WF_IR_F_VOLATILE) != 0u || use_cnt[i] != 1u))
                    {
                        wf_b2v_fail(err, fi, b, i, "K-Match", "volatile or multi-use LOAD folded away");
                    }
                }
                else
                {
                    if (emitted_root[i] == 0u)
                    {
                        wf_b2v_fail(err, fi, b, i, "K-Match", "live non-folded IR instruction missing from MOP stream");
                    }
                    else if (ins->ty != WF_IR_TY_VOID && def_mark[i] != stamp)
                    {
                        wf_b2v_fail(err, fi, b, i, "K-Match", "live value-producing IR op never defined v_dst");
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

static bool wf_b2v_reg_legal_alloc(uint8_t r)
{
    return r < BUSTER_WF_B2_PHYS_REG_COUNT && r != BUSTER_WF_B2_GPR_RSP && r != BUSTER_WF_B2_GPR_RBP &&
           r != BUSTER_WF_B2_KMASK_BASE;
}

// Execute one allocated physical MOP on simulator state (cur_reg[40], cur_slot[S+1]) and assert certificate invariants.
static void wf_b2v_step_pmop(const WfOptFunc* fn, uint32_t fi, uint32_t b, uint32_t mi, const WfOptPhysMop* pm,
                             const WfOptPhysCert* pc, uint32_t* cur_reg, uint32_t* cur_slot, uint32_t slot_cap,
                             uint16_t scratch_slot, const char* stage, WfOptB2VerifyErr* err)
{
    const uint32_t ni = fn->inst_count;
    const uint8_t kind = pc->kind;
    (void)scratch_slot;

    if (pm->dst_reg != BUSTER_WF_B2_REG_NONE && !wf_b2v_reg_legal_alloc(pm->dst_reg))
    {
        wf_b2v_fail(err, fi, b, mi, stage, "illegal allocation of reserved rsp/rbp/k0 as dst_reg");
    }
    if (err->ok)
    {
        if (kind == WF_CERT_PARAM)
        {
            if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                cur_reg[pm->dst_reg] = pc->dst_val;
            }
            if (pc->slot != BUSTER_WF_B2_SLOT_NONE && pc->slot < slot_cap)
            {
                cur_slot[pc->slot] = pc->dst_val;
            }
        }
        else if (kind == WF_CERT_REMAT)
        {
            if (pc->dst_val >= ni || !wf_b2_ir_is_remat(fn, pc->dst_val))
            {
                wf_b2v_fail(err, fi, b, mi, stage, "rematerialization of non-rematerializable IR value");
            }
            else if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                cur_reg[pm->dst_reg] = pc->dst_val;
            }
            else if (pc->slot != BUSTER_WF_B2_SLOT_NONE && pc->slot < slot_cap)
            {
                cur_slot[pc->slot] = pc->dst_val;
            }
        }
        else if (kind == WF_CERT_SPILL_STORE)
        {
            if (pm->src0_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pc->slot >= slot_cap)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "spill store reg or slot out of range");
            }
            else if (cur_reg[pm->src0_reg] != pc->src0_val)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "spill store reads clobbered/wrong physical register");
            }
            else
            {
                cur_slot[pc->slot] = pc->src0_val;
            }
        }
        else if (kind == WF_CERT_RELOAD_LOAD)
        {
            if (pm->dst_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pc->slot >= slot_cap)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "reload load reg or slot out of range");
            }
            else if (cur_slot[pc->slot] != pc->dst_val)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "reload load reads clobbered/uninitialized spill slot");
            }
            else
            {
                cur_reg[pm->dst_reg] = pc->dst_val;
            }
        }
        else if (kind == WF_CERT_COPY_RR)
        {
            if (pm->dst_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pm->src0_reg >= BUSTER_WF_B2_PHYS_REG_COUNT)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "copy reg out of range");
            }
            else if (cur_reg[pm->src0_reg] != pc->src0_val)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "copy reads clobbered/wrong physical register");
            }
            else
            {
                cur_reg[pm->dst_reg] = pc->dst_val;
            }
        }
        else if (kind == WF_CERT_XCHG_RR)
        {
            if (pm->dst_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pm->src0_reg >= BUSTER_WF_B2_PHYS_REG_COUNT)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "xchg reg out of range");
            }
            else
            {
                const uint32_t tmp = cur_reg[pm->dst_reg];
                cur_reg[pm->dst_reg] = cur_reg[pm->src0_reg];
                cur_reg[pm->src0_reg] = tmp;
            }
        }
        else if (kind == WF_CERT_SCRATCH_SAVE)
        {
            if (pm->src0_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pc->slot >= slot_cap)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "scratch save out of range");
            }
            else
            {
                cur_slot[pc->slot] = cur_reg[pm->src0_reg];
            }
        }
        else if (kind == WF_CERT_SCRATCH_RESTORE)
        {
            if (pm->dst_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || pc->slot >= slot_cap)
            {
                wf_b2v_fail(err, fi, b, mi, stage, "scratch restore out of range");
            }
            else
            {
                cur_reg[pm->dst_reg] = cur_slot[pc->slot];
            }
        }
        else
        {
            // Normal / Two-Addr / Folded-Spill / Call / IDiv / CAS instruction verification.
            if (kind == WF_CERT_FOLDED_SPILL_SRC0)
            {
                if (pc->slot >= slot_cap || cur_slot[pc->slot] != pc->src0_val)
                {
                    wf_b2v_fail(err, fi, b, mi, stage, "folded spill src0 reads wrong/clobbered spill slot");
                }
            }
            else if (pc->src0_val != BUSTER_WF_IR_VAL_NONE)
            {
                const uint8_t r0 = (kind == WF_CERT_TWO_ADDR && pm->src0_reg == BUSTER_WF_B2_REG_NONE) ? pm->dst_reg
                                                                                                      : pm->src0_reg;
                if (r0 >= BUSTER_WF_B2_PHYS_REG_COUNT || cur_reg[r0] != pc->src0_val)
                {
                    wf_b2v_fail(err, fi, b, mi, stage, "instruction src0 physical reg holds wrong SSA value");
                }
            }
            if (err->ok)
            {
                if (kind == WF_CERT_FOLDED_SPILL_SRC1)
                {
                    if (pc->slot >= slot_cap || cur_slot[pc->slot] != pc->src1_val)
                    {
                        wf_b2v_fail(err, fi, b, mi, stage, "folded spill src1 reads wrong/clobbered spill slot");
                    }
                }
                else if (pc->src1_val != BUSTER_WF_IR_VAL_NONE)
                {
                    if (pm->src1_reg >= BUSTER_WF_B2_PHYS_REG_COUNT || cur_reg[pm->src1_reg] != pc->src1_val)
                    {
                        wf_b2v_fail(err, fi, b, mi, stage, "instruction src1 physical reg holds wrong SSA value");
                    }
                }
            }
            if (err->ok && pm->idx_reg != BUSTER_WF_B2_REG_NONE && pc->extra_reg == 0xFEu)
            {
                // idx_reg validated when explicit 3rd value present (handled via pre-reloads; kept safe)
                if (!wf_b2v_reg_legal_alloc(pm->idx_reg))
                {
                    wf_b2v_fail(err, fi, b, mi, stage, "illegal idx_reg");
                }
            }
            if (err->ok)
            {
                // Architectural clobbers
                if (kind == WF_CERT_CALL)
                {
                    for (uint32_t r = 0u; r < 16u; r += 1u)
                    {
                        if (((BUSTER_WF_B2_GPR_CALLER_MASK >> r) & 1u) != 0u)
                        {
                            cur_reg[r] = BUSTER_WF_IR_VAL_NONE;
                        }
                    }
                    for (uint32_t r = 16u; r < 40u; r += 1u)
                    {
                        cur_reg[r] = BUSTER_WF_IR_VAL_NONE;
                    }
                }
                else if (kind == WF_CERT_IDIV)
                {
                    cur_reg[BUSTER_WF_B2_GPR_RAX] = BUSTER_WF_IR_VAL_NONE;
                    cur_reg[BUSTER_WF_B2_GPR_RDX] = BUSTER_WF_IR_VAL_NONE;
                }
                else if (kind == WF_CERT_CAS)
                {
                    cur_reg[BUSTER_WF_B2_GPR_RAX] = BUSTER_WF_IR_VAL_NONE;
                }
                // Destination write
                if (pm->dst_reg != BUSTER_WF_B2_REG_NONE && pc->dst_val != BUSTER_WF_IR_VAL_NONE)
                {
                    cur_reg[pm->dst_reg] = pc->dst_val;
                }
            }
        }
    }
}

// Formal K-RA certificate check across 100% of reachable blocks & 100% of outgoing CFG edges.
static bool wf_b2_verify_ra(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                            WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t slot_cap = out->spill_slot_count + 3u; // +2 for cycle-break & reg-save scratch slots
    if (out->pcerts == NULL || out->bb_entries == NULL)
    {
        wf_b2v_fail(err, fi, 0u, 0u, "K-RA", "certificate metadata not recorded");
    }
    else
    {
        uint32_t* const exit_regs =
            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * BUSTER_WF_B2_PHYS_REG_COUNT * sizeof(uint32_t), 64u);
        uint32_t* const exit_slots =
            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * slot_cap * sizeof(uint32_t), 64u);
        uint32_t* const sim_slot = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)slot_cap * sizeof(uint32_t), 64u);
        uint32_t* const inst_bb =
            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
        if (exit_regs == NULL || exit_slots == NULL || sim_slot == NULL || inst_bb == NULL)
        {
            wf_b2v_fail(err, fi, 0u, 0u, "K-RA", "verifier RA scratch OOM");
        }
        else
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                {
                    inst_bb[i] = b;
                }
            }

            // 1. Simulate every reachable basic block and record exit physical state.
            for (uint32_t ri = 0u; ri < out->rpo_count && err->ok; ri += 1u)
            {
                const uint32_t b = out->rpo_order[ri];
                uint32_t cur_reg[BUSTER_WF_B2_PHYS_REG_COUNT];
                for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
                {
                    cur_reg[r] = BUSTER_WF_IR_VAL_NONE;
                }
                for (uint32_t s = 0u; s < slot_cap; s += 1u)
                {
                    sim_slot[s] = BUSTER_WF_IR_VAL_NONE;
                }
                // Populate block entry live-in state and assert zero interference at entry.
                const uint32_t eoff = out->bb_entry_off[b];
                const uint32_t ecnt = out->bb_entry_cnt[b];
                for (uint32_t k = 0u; k < ecnt && err->ok; k += 1u)
                {
                    const WfOptB2EntryLoc* const el = &out->bb_entries[eoff + k];
                    if (el->reg != BUSTER_WF_B2_REG_NONE)
                    {
                        if (!wf_b2v_reg_legal_alloc(el->reg))
                        {
                            wf_b2v_fail(err, fi, b, el->val, "K-RA", "illegal reserved reg in block entry state");
                        }
                        else if (cur_reg[el->reg] != BUSTER_WF_IR_VAL_NONE && cur_reg[el->reg] != el->val)
                        {
                            wf_b2v_fail(err, fi, b, el->val, "K-RA", "two live-in values interfere in same phys reg");
                        }
                        else
                        {
                            cur_reg[el->reg] = el->val;
                        }
                    }
                    if (err->ok && el->slot != BUSTER_WF_B2_SLOT_NONE)
                    {
                        if (el->slot >= out->spill_slot_count)
                        {
                            wf_b2v_fail(err, fi, b, el->val, "K-RA", "entry spill slot out of range");
                        }
                        else if (sim_slot[el->slot] != BUSTER_WF_IR_VAL_NONE && sim_slot[el->slot] != el->val)
                        {
                            wf_b2v_fail(err, fi, b, el->val, "K-RA", "two live-in values interfere in same spill slot");
                        }
                        else
                        {
                            sim_slot[el->slot] = el->val;
                        }
                    }
                }
                const uint32_t poff = out->bb_pmop_off[b];
                const uint32_t pcnt = out->bb_pmop_cnt[b];
                for (uint32_t mi = 0u; mi < pcnt && err->ok; mi += 1u)
                {
                    wf_b2v_step_pmop(fn, fi, b, mi, &out->pmops[poff + mi], &out->pcerts[poff + mi], cur_reg, sim_slot,
                                     slot_cap, out->scratch_slot, "K-RA-BB", err);
                }
                memcpy(exit_regs + (size_t)b * BUSTER_WF_B2_PHYS_REG_COUNT, cur_reg, sizeof(cur_reg));
                memcpy(exit_slots + (size_t)b * slot_cap, sim_slot, (size_t)slot_cap * sizeof(uint32_t));
            }

            // 2. Simulate EVERY outgoing CFG edge (including parallel phi-edge moves) and verify succ entry state!
            for (uint32_t ri = 0u; ri < out->rpo_count && err->ok; ri += 1u)
            {
                const uint32_t b = out->rpo_order[ri];
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t s = 0u; s < blk->succ_count && err->ok; s += 1u)
                {
                    uint32_t ord = UINT32_MAX;
                    const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                    const uint32_t e = blk->succ_off + s;
                    uint32_t sim_reg[BUSTER_WF_B2_PHYS_REG_COUNT];
                    memcpy(sim_reg, exit_regs + (size_t)b * BUSTER_WF_B2_PHYS_REG_COUNT, sizeof(sim_reg));
                    memcpy(sim_slot, exit_slots + (size_t)b * slot_cap, (size_t)slot_cap * sizeof(uint32_t));

                    const uint32_t moff = out->edge_mop_off[e];
                    const uint32_t mcnt = out->edge_mop_cnt[e];
                    for (uint32_t mi = 0u; mi < mcnt && err->ok; mi += 1u)
                    {
                        wf_b2v_step_pmop(fn, fi, b, mi, &out->edge_mops[moff + mi], &out->edge_certs[moff + mi],
                                         sim_reg, sim_slot, slot_cap, out->scratch_slot, "K-RA-Edge", err);
                    }

                    // Assert EVERY live-in value of succ holds its exact expected SSA value (or phi arg along edge_ord)!
                    const uint32_t seoff = out->bb_entry_off[succ];
                    const uint32_t secnt = out->bb_entry_cnt[succ];
                    for (uint32_t k = 0u; k < secnt && err->ok; k += 1u)
                    {
                        const WfOptB2EntryLoc* const el = &out->bb_entries[seoff + k];
                        uint32_t expected_v = el->val;
                        if (inst_bb[el->val] == succ &&
                            (fn->insts[el->val].op == WF_IR_OP_PHI2 || fn->insts[el->val].op == WF_IR_OP_PHI))
                        {
                            expected_v = wf_b2v_phi_arg_at(fn, el->val, ord);
                        }
                        if (expected_v < ni && fn->insts[expected_v].op == WF_IR_OP_UNDEF)
                        {
                            continue;
                        }
                        if (el->reg != BUSTER_WF_B2_REG_NONE)
                        {
                            if (sim_reg[el->reg] != expected_v && sim_reg[el->reg] != el->val)
                            {
                                char dbuf[256];
                                (void)snprintf(dbuf, sizeof(dbuf),
                                               "edge %u->%u (ord=%u mcnt=%u): reg=%u has %u expected %u (phi/val=%u)",
                                               b, succ, ord, mcnt, el->reg, sim_reg[el->reg], expected_v, el->val);
                                wf_b2v_fail(err, fi, succ, el->val, "K-RA-Edge", dbuf);
                            }
                        }
                        if (err->ok && el->slot != BUSTER_WF_B2_SLOT_NONE)
                        {
                            if (sim_slot[el->slot] != expected_v && sim_slot[el->slot] != el->val)
                            {
                                char dbuf[256];
                                (void)snprintf(dbuf, sizeof(dbuf),
                                               "edge %u->%u (ord=%u mcnt=%u): slot=%u has %u expected %u (phi/val=%u)",
                                               b, succ, ord, mcnt, el->slot, sim_slot[el->slot], expected_v, el->val);
                                wf_b2v_fail(err, fi, succ, el->val, "K-RA-Edge", dbuf);
                            }
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

// Fan-out frequency of every reachable block (#5680), in Q16: BUSTER_WF_B2_REL_ONE is one run per run of the function
// or per turn of the innermost loop around the block, whose iterations wf_b2_loop_weight prices. A block runs as often
// as its immediate dominator, except where that dominator ends in a multiway branch (a switch or an indirect jump,
// three successors or more): such a block runs the sum of its forward in-edges, an edge out of a multiway branch
// carrying its share of that block's frequency, at most as often as the dominator. A dispatch loop's handlers then
// weigh 1/fan-out of the dispatch instead of each counting as run on every turn, the blocks inside a handler as often
// as its entry, and the join that all handlers reach before the back edge as often as the dispatch. Unreachable blocks
// are left alone.
#define BUSTER_WF_B2_REL_ONE 65536u

static uint32_t wf_b2_fanout_share(uint32_t rel, uint32_t succ_count)
{
    return succ_count > 2u ? (rel + succ_count - 1u) / succ_count : rel;
}

static void wf_b2_fanout_rel(const WfOptFunc* fn, const uint32_t* rpo_order, const uint32_t* rpo_num,
                             uint32_t rpo_count, uint32_t* rel)
{
    const uint32_t nb = fn->block_count;
    for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
    {
        const uint32_t b = rpo_order[ri];
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t d = blk->dom_parent;
        uint32_t r = BUSTER_WF_B2_REL_ONE;
        if (ri != 0u && d < nb && d != b && rpo_num[d] < ri)
        {
            r = rel[d];
            if (fn->blocks[d].succ_count > 2u)
            {
                uint64_t sum = 0u;
                for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
                {
                    const uint32_t pb = fn->preds[blk->pred_off + p];
                    if (pb < nb && rpo_num[pb] < ri)
                    {
                        sum += wf_b2_fanout_share(rel[pb], fn->blocks[pb].succ_count);
                    }
                }
                r = sum < (uint64_t)r ? (sum == 0u ? 1u : (uint32_t)sum) : r;
            }
        }
        rel[b] = r;
    }
}

// Accumulate exact unweighted and loop-depth-weighted (10^min(depth,4)) static code quality metrics, and the weighted
// ones again with each block's weight times its fan-out frequency (#5680).
static void wf_b2_accum_stats(WfOptIrArena* scratch, const WfOptFunc* fn, const WfOptB2FuncOut* out, WfOptB2Stats* st)
{
    const size_t saved = scratch->used;
    const uint32_t nb = fn->block_count;
    uint32_t* const depth = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    uint32_t* const rel = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb_nz * sizeof(uint32_t), 64u);
    if (depth != NULL && rel != NULL &&
        wf_b2_compute_exact_loop_depth(scratch, fn, out->rpo_order, out->rpo_num, out->rpo_count, depth, NULL))
    {
        memset(rel, 0, (size_t)nb * sizeof(uint32_t));
        wf_b2_fanout_rel(fn, out->rpo_order, out->rpo_num, out->rpo_count, rel);
        st->funcs += 1u;
        st->ir_insts += fn->inst_count;
        st->ir_live_insts += out->live_inst_count;
        st->total_spill_slots += out->spill_slot_count;
        if (out->spill_slot_count > st->max_spill_slots)
        {
            st->max_spill_slots = out->spill_slot_count;
        }
        if (out->folded_away != NULL)
        {
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                st->ir_folded_insts += out->folded_away[i];
            }
        }
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const uint64_t w = wf_b2_loop_weight(depth[b]);
            const uint64_t fw = w * rel[b];
            if (out->bb_vmop_cnt != NULL)
            {
                st->vmops += out->bb_vmop_cnt[b];
            }
            if (out->bb_pmop_cnt != NULL && out->pmops != NULL)
            {
                const uint32_t poff = out->bb_pmop_off[b];
                const uint32_t pcnt = out->bb_pmop_cnt[b];
                for (uint32_t mi = 0u; mi < pcnt; mi += 1u)
                {
                    const WfOptPhysMop* const pm = &out->pmops[poff + mi];
                    if (pm->op == WF_MOP2_MOV_UNDEF || pm->op == WF_MOP2_PARAM_IN)
                    {
                        continue; // zero-byte ABI entry / undef marker
                    }
                    st->pmops += 1u;
                    st->weighted_mops += w;
                    st->fo_weighted_mops += fw;
                    if ((pm->flags & BUSTER_WF_PMOP_F_SPILL_STORE) != 0u)
                    {
                        st->spill_stores += 1u;
                        st->weighted_spills += w;
                        st->fo_weighted_spills += fw;
                    }
                    else if ((pm->flags & BUSTER_WF_PMOP_F_RELOAD_LOAD) != 0u)
                    {
                        st->reload_loads += 1u;
                        st->weighted_spills += w;
                        st->fo_weighted_spills += fw;
                    }
                    else if ((pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u)
                    {
                        st->folded_spill_mem += 1u;
                        st->weighted_spill_mem += w;
                        st->fo_weighted_spill_mem += fw;
                    }
                }
            }
            if (out->edge_mop_cnt != NULL && out->edge_mops != NULL)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                {
                    const uint32_t e = blk->succ_off + s;
                    const uint32_t ec = out->edge_mop_cnt[e];
                    if (ec > 0u)
                    {
                        const uint32_t succ = fn->succs[e];
                        const uint32_t ed = depth[b] < depth[succ] ? depth[b] : depth[succ];
                        const uint64_t ew = wf_b2_loop_weight(ed);
                        const uint64_t few = ew * wf_b2_fanout_share(rel[b], blk->succ_count);
                        const uint32_t eoff = out->edge_mop_off[e];
                        for (uint32_t mi = 0u; mi < ec; mi += 1u)
                        {
                            const WfOptPhysMop* const pm = &out->edge_mops[eoff + mi];
                            if (pm->op == WF_MOP2_MOV_UNDEF)
                            {
                                continue;
                            }
                            st->edge_mops += 1u;
                            st->weighted_edge_moves += ew;
                            st->weighted_mops += ew;
                            st->fo_weighted_edge_moves += few;
                            st->fo_weighted_mops += few;
                            if ((pm->flags & BUSTER_WF_PMOP_F_SPILL_STORE) != 0u)
                            {
                                st->spill_stores += 1u;
                                st->weighted_spills += ew;
                                st->fo_weighted_spills += few;
                            }
                            else if ((pm->flags & BUSTER_WF_PMOP_F_RELOAD_LOAD) != 0u)
                            {
                                st->reload_loads += 1u;
                                st->weighted_spills += ew;
                                st->fo_weighted_spills += few;
                            }
                        }
                        if (blk->succ_count > 1u && fn->blocks[succ].pred_count > 1u)
                        {
                            st->crit_edge_stubs += 1u;
                            st->weighted_edge_moves += ew;
                            st->weighted_mops += ew;
                            st->fo_weighted_edge_moves += few;
                            st->fo_weighted_mops += few;
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
}

// ---------------------------------------------------------------------------
// WFMOP1 Binary Dump Writer (Handoff to #5525 Opt-10 / B4 Machine Encoder Bake-Off)
// ---------------------------------------------------------------------------

typedef struct WfOptMopDumpWriter WfOptMopDumpWriter;
struct WfOptMopDumpWriter
{
    uint8_t* buf;
    size_t used;
    size_t cap;
    WfOptMopBinHdr hdr;
    bool ok;
};

static bool wf_b2_mop_writer_reserve(WfOptMopDumpWriter* wr, size_t add)
{
    bool ok = wr->ok;
    if (ok && wr->used + add > wr->cap)
    {
        size_t ncap = wr->cap == 0u ? (1u << 20) : wr->cap * 2u;
        while (ncap < wr->used + add)
        {
            ncap *= 2u;
        }
        uint8_t* const nb = (uint8_t*)realloc(wr->buf, ncap);
        if (nb != NULL)
        {
            wr->buf = nb;
            wr->cap = ncap;
        }
        else
        {
            ok = false;
            wr->ok = false;
        }
    }
    return ok;
}

static void wf_b2_mop_writer_append(WfOptMopDumpWriter* wr, const void* src, size_t len)
{
    if (len > 0u && wf_b2_mop_writer_reserve(wr, len))
    {
        memcpy(wr->buf + wr->used, src, len);
        wr->used += len;
    }
}

static bool wf_b2_mop_writer_begin(WfOptMopDumpWriter* wr, const WfOptModule* mod)
{
    memset(wr, 0, sizeof(*wr));
    wr->ok = true;
    wr->hdr.magic0 = BUSTER_WF_MOP_BIN_MAGIC0;
    wr->hdr.magic1 = BUSTER_WF_MOP_BIN_MAGIC1;
    wr->hdr.version = BUSTER_WF_MOP_BIN_VERSION;
    wr->hdr.func_count = 0u;
    wr->hdr.sym_count = mod->sym_count;
    wr->hdr.str_used = mod->str_used;
    wf_b2_mop_writer_append(wr, &wr->hdr, sizeof(wr->hdr));
    wf_b2_mop_writer_append(wr, mod->syms, (size_t)mod->sym_count * sizeof(WfOptSymbol));
    wf_b2_mop_writer_append(wr, mod->str_pool, (size_t)mod->str_used);
    if (!wr->ok)
    {
        free(wr->buf);
        memset(wr, 0, sizeof(*wr));
    }
    return wr->ok;
}

static void wf_b2_mop_writer_add_func(WfOptMopDumpWriter* wr, const WfOptFunc* fn, const WfOptB2FuncOut* out)
{
    if (wr->ok)
    {
        WfOptMopBinFuncHdr fh;
        fh.sym_id = fn->sym_id;
        fh.block_count = fn->block_count;
        fh.succ_count = fn->succ_count;
        fh.pmop_count = out->pmop_count;
        fh.edge_mop_count = out->edge_mop_count;
        fh.spill_slot_count = out->spill_slot_count;
        fh.frame_bytes = out->frame_bytes;
        fh.flags = fn->flags;
        wr->hdr.func_count += 1u;
        wr->hdr.total_blocks += fn->block_count;
        wr->hdr.total_pmops += out->pmop_count;
        wr->hdr.total_edge_mops += out->edge_mop_count;
        wf_b2_mop_writer_append(wr, &fh, sizeof(fh));
        wf_b2_mop_writer_append(wr, out->bb_pmop_off, (size_t)fn->block_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->bb_pmop_cnt, (size_t)fn->block_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, fn->succs, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->edge_mop_off, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->edge_mop_cnt, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->pmops, (size_t)out->pmop_count * sizeof(WfOptPhysMop));
        wf_b2_mop_writer_append(wr, out->edge_mops, (size_t)out->edge_mop_count * sizeof(WfOptPhysMop));
    }
}

static bool wf_b2_mop_writer_finish(WfOptMopDumpWriter* wr, const char* path, size_t* out_bytes)
{
    bool ok = false;
    *out_bytes = 0u;
    if (wr->ok && wr->used >= sizeof(WfOptMopBinHdr))
    {
        wr->hdr.crc32c = wf_opt_crc32c(wr->buf + sizeof(WfOptMopBinHdr), wr->used - sizeof(WfOptMopBinHdr));
        memcpy(wr->buf, &wr->hdr, sizeof(wr->hdr));
        FILE* const fp = fopen(path, "wb");
        if (fp != NULL)
        {
            const size_t n = fwrite(wr->buf, 1u, wr->used, fp);
            const bool write_ok = (n == wr->used) && (ferror(fp) == 0);
            const int close_rc = fclose(fp);
            if (write_ok && close_rc == 0)
            {
                *out_bytes = wr->used;
                ok = true;
            }
        }
    }
    free(wr->buf);
    memset(wr, 0, sizeof(*wr));
    return ok;
}
