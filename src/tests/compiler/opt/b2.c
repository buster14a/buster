// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 Sweep 2 & 3 kernel runner & verifier (#5520, #5523 Opt-2.3):
//   - Consumes frozen dumps of the binary IR directly (zero changes to -O0 buster-cc).
//   - Runs the B2 winning AVX-512 Data-Parallel SoA engine (compiler/opt/b2_soa.c,
//     buster-performance@19d1fc8f04) across K-LiveDCE, K-Match, and K-RA.
//   - Independent semantic validation: exact live-set & CFG fixpoint soundness, K-Match
//     value-flow & fold-legality check, formal K-RA register/spill/parallel-phi-edge
//     certificate check + record_certs=false vs true bit-identity, loop-depth-weighted
//     (10^min(depth, 4)) static spill & instruction counts, and deterministic WFMOP1
//     export; --dump-enc writes the final code that #5525's encoder arms read (tests/compiler/opt/finalize.c).
//   - --exec runs what B2 makes of generated functions and compares it with the IR interpreter: its operations in an
//     interpreter of their own (#5833, tests/compiler/opt/b2_exec.c), and the native code that comes of them (#6125,
//     tests/compiler/opt/b2_native.c).
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <buster/base.h>
#include <buster/compiler/opt/b2.h>
#include <buster/compiler/opt/b2_score.c>
#include <buster/compiler/opt/b2_soa.c>
#include <buster/compiler/opt/b2_verify.c>
#include <buster/compiler/opt/ir_text.c>
#include "finalize.c"
#include "b2_exec.c"
#include "b2_faults.c"
#include "b2_native.c"
#include "b2_graphs.c"
#include "b2_prices.c"

static uint64_t b2_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint8_t* b2_read_file(const char* path, size_t* out_len)
{
    uint8_t* buf = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz > 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                uint8_t* const p = (uint8_t*)malloc((size_t)sz);
                if (p != NULL)
                {
                    if (fread(p, 1u, (size_t)sz, fp) == (size_t)sz)
                    {
                        buf = p;
                        *out_len = (size_t)sz;
                    }
                    else
                    {
                        free(p);
                    }
                }
            }
        }
        fclose(fp);
    }
    return buf;
}

static void b2_print_stats(const char* label, const WfOptB2Stats* st, double elapsed_ms)
{
    const double ns_row = st->ir_insts > 0u ? (elapsed_ms * 1e6 / (double)st->ir_insts) : 0.0;
    printf("[%s] fns=%lu ir=%lu live=%lu folded=%lu vmops=%lu pmops=%lu edge=%lu crit_stubs=%lu "
           "spills(st=%lu ld=%lu fold=%lu) slots(sum=%lu max=%u) "
           "w_mops=%lu w_spills=%lu w_sfold=%lu w_edge=%lu fo_w_mops=%lu fo_w_spills=%lu fo_w_sfold=%lu fo_w_edge=%lu "
           "time=%.3fms (%.2f ns/row)\n",
           label, (unsigned long)st->funcs, (unsigned long)st->ir_insts, (unsigned long)st->ir_live_insts,
           (unsigned long)st->ir_folded_insts, (unsigned long)st->vmops, (unsigned long)st->pmops,
           (unsigned long)st->edge_mops, (unsigned long)st->crit_edge_stubs, (unsigned long)st->spill_stores,
           (unsigned long)st->reload_loads, (unsigned long)st->folded_spill_mem, (unsigned long)st->total_spill_slots,
           st->max_spill_slots, (unsigned long)st->weighted_mops, (unsigned long)st->weighted_spills,
           (unsigned long)st->weighted_spill_mem, (unsigned long)st->weighted_edge_moves,
           (unsigned long)((st->fo_weighted_mops + BUSTER_WF_B2_REL_ONE / 2u) / BUSTER_WF_B2_REL_ONE),
           (unsigned long)((st->fo_weighted_spills + BUSTER_WF_B2_REL_ONE / 2u) / BUSTER_WF_B2_REL_ONE),
           (unsigned long)((st->fo_weighted_spill_mem + BUSTER_WF_B2_REL_ONE / 2u) / BUSTER_WF_B2_REL_ONE),
           (unsigned long)((st->fo_weighted_edge_moves + BUSTER_WF_B2_REL_ONE / 2u) / BUSTER_WF_B2_REL_ONE), elapsed_ms,
           ns_row);
}

static bool b2_func_name_eq(const WfOptModule* mod, const WfOptFunc* fn, const char* want)
{
    bool eq = false;
    if (want == NULL)
    {
        eq = true;
    }
    else
    {
        const WfOptSymbol* const sym = &mod->syms[fn->sym_id];
        const size_t wlen = strlen(want);
        eq = (sym->name_len == wlen && memcmp(mod->str_pool + sym->name_off, want, wlen) == 0);
    }
    return eq;
}

static uint64_t b2_hash_pmops(const WfOptB2FuncOut* out)
{
    uint64_t h = UINT64_C(0xCBF29CE484222325);
    h = (uint64_t)wf_opt_crc32c((const uint8_t*)out->pmops, (size_t)out->pmop_count * sizeof(WfOptPhysMop)) ^
        ((uint64_t)wf_opt_crc32c((const uint8_t*)out->edge_mops, (size_t)out->edge_mop_count * sizeof(WfOptPhysMop))
         << 32);
    return h;
}

static bool b2_edge_stream_eq(const WfOptPhysMop* a, uint32_t na, const WfOptPhysMop* b, uint32_t nb)
{
    bool eq = (na == nb);
    if (eq && na > 0u)
    {
        eq = (memcmp(a, b, (size_t)na * sizeof(WfOptPhysMop)) == 0);
    }
    return eq;
}

// Build an IR-valid function whose entry COND_BR targets bb1 on BOTH outgoing edges (t0 == t1 == 1) with
// distinct PHI inputs per edge ordinal and configurable (slot0_ord, slot1_ord). When phi_count == 2, uses
// cross-swapped inputs (v1, v2) / (v2, v1); when phi_count > 2 (e.g. 68 > 64), builds a chain of phi_count
// non-rematerializable values and reverse-permutes them across the two edges to also cover >64-PHI buffer
// growth, spilling, and slot-to-slot parallel edge resolution.
static bool b2_add_phi_t0_eq_t1_func(WfOptModule* mod, const char* name, uint32_t phi_count, uint32_t slot0_ord,
                                     uint32_t slot1_ord)
{
    bool ok = false;
    const uint32_t sym_id = wf_opt_mod_add_sym(mod, name, WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
    if (sym_id != BUSTER_WF_IR_SYM_NONE && mod->func_count < mod->func_cap && mod->param_used + 3u <= mod->param_cap &&
        phi_count >= 2u && slot0_ord < 2u && slot1_ord < 2u && slot0_ord != slot1_ord)
    {
        const uint32_t fi = mod->func_count;
        mod->func_count += 1u;
        WfOptFunc* const fn = &mod->funcs[fi];
        memset(fn, 0, sizeof(*fn));
        fn->sym_id = sym_id;
        fn->ret_ty = WF_IR_TY_I64;
        fn->flags = BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF;
        fn->param_off = mod->param_used;
        fn->param_count = 3u;
        for (uint32_t p = 0u; p < 3u; p += 1u)
        {
            mod->param_tys[mod->param_used + p] = WF_IR_TY_I64;
            mod->param_agg_sizes[mod->param_used + p] = 0u;
        }
        mod->param_used += 3u;

        WfOptSymbol* const sym = &mod->syms[sym_id];
        sym->func_idx = fi;
        sym->param_off = fn->param_off;
        sym->param_count = 3u;
        sym->flags = BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;

        const uint32_t chain_cnt = phi_count > 2u ? phi_count : 0u;
        const uint32_t bb0_cnt = 3u + chain_cnt + 2u;
        const uint32_t bb1_cnt = phi_count + (phi_count > 2u ? (2u * (phi_count - 1u)) : 1u) + 1u;
        const uint32_t total_insts = bb0_cnt + bb1_cnt;

        fn->block_count = 2u;
        fn->block_cap = 2u;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, 2u * sizeof(WfOptBlock), 64u);
        fn->inst_count = total_insts;
        fn->inst_cap = total_insts;
        fn->insts = (WfOptInst*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)total_insts * sizeof(WfOptInst), 64u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)total_insts * sizeof(WfOptInstAux), 64u);

        if (fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL)
        {
            uint32_t cur = 0u;
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = bb0_cnt;
            fn->blocks[0].phi_count = 0u;
            fn->blocks[0].dom_parent = BUSTER_WF_IR_BB_NONE;

            for (uint32_t p = 0u; p < 3u; p += 1u)
            {
                fn->insts[cur].op = WF_IR_OP_PARAM;
                fn->insts[cur].ty = WF_IR_TY_I64;
                fn->insts[cur].op0 = p;
                fn->insts[cur].op1 = BUSTER_WF_IR_VAL_NONE;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;
            }

            const uint32_t chain_base = cur;
            for (uint32_t k = 0u; k < chain_cnt; k += 1u)
            {
                const uint32_t lhs = k == 0u ? 1u : (chain_base + k - 1u);
                const uint32_t rhs = (k & 1u) == 0u ? 2u : 1u;
                fn->insts[cur].op = (k & 1u) == 0u ? WF_IR_OP_ADD : WF_IR_OP_XOR;
                fn->insts[cur].ty = WF_IR_TY_I64;
                fn->insts[cur].op0 = lhs;
                fn->insts[cur].op1 = rhs;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;
            }

            const uint32_t cmp_v = cur;
            fn->insts[cur].op = WF_IR_OP_ICMP;
            fn->insts[cur].ty = WF_IR_TY_I1;
            fn->insts[cur].op0 = 0u;
            fn->insts[cur].op1 = 1u;
            fn->insts[cur].op2 = WF_IR_ICMP_NE;
            cur += 1u;

            fn->insts[cur].op = WF_IR_OP_COND_BR;
            fn->insts[cur].ty = WF_IR_TY_VOID;
            fn->insts[cur].op0 = cmp_v;
            fn->insts[cur].op1 = 1u;
            fn->insts[cur].op2 = 1u;
            fn->aux[cur].imm_u64 = wf_ir_aux_pack(slot0_ord, slot1_ord);
            cur += 1u;

            fn->blocks[1].inst_off = cur;
            fn->blocks[1].inst_count = bb1_cnt;
            fn->blocks[1].phi_count = phi_count;
            fn->blocks[1].dom_parent = 0u;

            const uint32_t phi_base = cur;
            if (phi_count == 2u)
            {
                fn->insts[cur].op = WF_IR_OP_PHI2;
                fn->insts[cur].ty = WF_IR_TY_I64;
                fn->insts[cur].op0 = 1u;
                fn->insts[cur].op1 = 2u;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;

                fn->insts[cur].op = WF_IR_OP_PHI2;
                fn->insts[cur].ty = WF_IR_TY_I64;
                fn->insts[cur].op0 = 2u;
                fn->insts[cur].op1 = 1u;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;

                const uint32_t sub_v = cur;
                fn->insts[cur].op = WF_IR_OP_SUB;
                fn->insts[cur].ty = WF_IR_TY_I64;
                fn->insts[cur].op0 = phi_base;
                fn->insts[cur].op1 = phi_base + 1u;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;

                fn->insts[cur].op = WF_IR_OP_RET;
                fn->insts[cur].ty = WF_IR_TY_VOID;
                fn->insts[cur].op0 = sub_v;
                fn->insts[cur].op1 = BUSTER_WF_IR_VAL_NONE;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;
            }
            else
            {
                for (uint32_t k = 0u; k < phi_count; k += 1u)
                {
                    fn->insts[cur].op = WF_IR_OP_PHI2;
                    fn->insts[cur].ty = WF_IR_TY_I64;
                    fn->insts[cur].op0 = chain_base + k;
                    fn->insts[cur].op1 = chain_base + (phi_count - 1u - k);
                    fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                    cur += 1u;
                }
                uint32_t acc = phi_base;
                for (uint32_t k = 1u; k < phi_count; k += 1u)
                {
                    const uint32_t dbl = cur;
                    fn->insts[cur].op = WF_IR_OP_ADD;
                    fn->insts[cur].ty = WF_IR_TY_I64;
                    fn->insts[cur].op0 = acc;
                    fn->insts[cur].op1 = acc;
                    fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                    cur += 1u;

                    acc = cur;
                    fn->insts[cur].op = WF_IR_OP_SUB;
                    fn->insts[cur].ty = WF_IR_TY_I64;
                    fn->insts[cur].op0 = dbl;
                    fn->insts[cur].op1 = phi_base + k;
                    fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                    cur += 1u;
                }
                fn->insts[cur].op = WF_IR_OP_RET;
                fn->insts[cur].ty = WF_IR_TY_VOID;
                fn->insts[cur].op0 = acc;
                fn->insts[cur].op1 = BUSTER_WF_IR_VAL_NONE;
                fn->insts[cur].op2 = BUSTER_WF_IR_VAL_NONE;
                cur += 1u;
            }

            if (cur == total_insts && wf_opt_func_rebuild_cfg(&mod->arena, fn))
            {
                // Apply the requested outgoing edge ordinals after rebuild (both preds[0] and preds[1] are bb0).
                wf_opt_term_set_edge_ord(fn, 0u, 0u, slot0_ord);
                wf_opt_term_set_edge_ord(fn, 0u, 1u, slot1_ord);
                ok = true;
            }
        }
    }
    return ok;
}

// Two-address tie fixture (#5680): three functions built in IR, run through all three kernels with certificates and
// the verifier, then checked for whether a copy precedes each two-address op. tie_dies: a - b - c, each first operand
// dying in its block, takes its lane (no copy). tie_phi_edge: the SUB right before the block's COND_BR has its first
// operand feeding a phi on that edge, so it must keep its lane (copy). tie_live_in: the SUB's first operand is live
// into the successor (copy); there the XOR's first operand, live into the block, runs to the block's end (copy), and
// the second SUB's, defined in the block, dies before the RET (no copy). An operand's interval ending exactly at the
// tied op through a live-out extension cannot be built from IR, since every block ends in a branch vmop.
typedef struct B2TieExpect B2TieExpect;
struct B2TieExpect
{
    uint32_t func;
    uint32_t val;
    bool tied;
};

static void b2_put(WfOptFunc* fn, uint32_t* cur, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1, uint32_t op2,
                   uint64_t aux)
{
    WfOptInst* const in = &fn->insts[*cur];
    in->op = op;
    in->ty = ty;
    in->op0 = op0;
    in->op1 = op1;
    in->op2 = op2;
    fn->aux[*cur].imm_u64 = aux;
    *cur += 1u;
}

static WfOptFunc* b2_new_func(WfOptModule* mod, const char* name, uint32_t nb, uint32_t ni)
{
    WfOptFunc* fn = NULL;
    const uint32_t sym_id = wf_opt_mod_add_sym(mod, name, WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
    if (sym_id != BUSTER_WF_IR_SYM_NONE && mod->func_count < mod->func_cap && mod->param_used + 3u <= mod->param_cap)
    {
        const uint32_t fi = mod->func_count;
        mod->func_count += 1u;
        fn = &mod->funcs[fi];
        memset(fn, 0, sizeof(*fn));
        fn->sym_id = sym_id;
        fn->ret_ty = WF_IR_TY_I64;
        fn->flags = BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF;
        fn->param_off = mod->param_used;
        fn->param_count = 3u;
        for (uint32_t p = 0u; p < 3u; p += 1u)
        {
            mod->param_tys[mod->param_used + p] = WF_IR_TY_I64;
            mod->param_agg_sizes[mod->param_used + p] = 0u;
        }
        mod->param_used += 3u;
        WfOptSymbol* const sym = &mod->syms[sym_id];
        sym->func_idx = fi;
        sym->param_off = fn->param_off;
        sym->param_count = 3u;
        sym->flags = BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;
        fn->block_count = nb;
        fn->block_cap = nb;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)nb * sizeof(WfOptBlock), 64u);
        fn->inst_count = ni;
        fn->inst_cap = ni;
        fn->insts = (WfOptInst*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)ni * sizeof(WfOptInst), 64u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)ni * sizeof(WfOptInstAux), 64u);
        if (fn->blocks == NULL || fn->insts == NULL || fn->aux == NULL)
        {
            fn = NULL;
        }
    }
    return fn;
}

static void b2_set_block(WfOptFunc* fn, uint32_t b, uint32_t off, uint32_t cnt, uint32_t phis, uint32_t dom)
{
    fn->blocks[b].inst_off = off;
    fn->blocks[b].inst_count = cnt;
    fn->blocks[b].phi_count = phis;
    fn->blocks[b].dom_parent = dom;
}

static void b2_put_params(WfOptFunc* fn, uint32_t* cur)
{
    for (uint32_t p = 0u; p < 3u; p += 1u)
    {
        b2_put(fn, cur, WF_IR_OP_PARAM, WF_IR_TY_I64, p, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u);
    }
}

static bool b2_build_tie_funcs(WfOptModule* mod)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = true;
    uint32_t cur = 0u;
    // tie_dies: %3 = sub %0, %1; %4 = sub %3, %2; ret %4.
    WfOptFunc* fn = b2_new_func(mod, "tie_dies", 1u, 6u);
    if (fn != NULL)
    {
        b2_set_block(fn, 0u, 0u, 6u, 0u, BUSTER_WF_IR_BB_NONE);
        b2_put_params(fn, &cur);
        b2_put(fn, &cur, WF_IR_OP_SUB, WF_IR_TY_I64, 0u, 1u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_SUB, WF_IR_TY_I64, 3u, 2u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_RET, WF_IR_TY_VOID, 4u, none, none, 0u);
        ok = cur == 6u && wf_opt_func_rebuild_cfg(&mod->arena, fn);
    }
    // tie_phi_edge: bb0: %3 = iconst 0; %4 = icmp ne %2, %3; %5 = sub %0, %1; cond_br %4, bb1, bb2.
    // bb1: br bb2. bb2: %8 = phi [bb0: %0] [bb1: %5]; %9 = add %8, %5; ret %9.
    fn = ok ? b2_new_func(mod, "tie_phi_edge", 3u, 11u) : NULL;
    if (fn != NULL)
    {
        cur = 0u;
        b2_set_block(fn, 0u, 0u, 7u, 0u, BUSTER_WF_IR_BB_NONE);
        b2_set_block(fn, 1u, 7u, 1u, 0u, 0u);
        b2_set_block(fn, 2u, 8u, 3u, 1u, 0u);
        b2_put_params(fn, &cur);
        b2_put(fn, &cur, WF_IR_OP_ICONST, WF_IR_TY_I64, none, none, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_ICMP, WF_IR_TY_I1, 2u, 3u, WF_IR_ICMP_NE, 0u);
        b2_put(fn, &cur, WF_IR_OP_SUB, WF_IR_TY_I64, 0u, 1u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 4u, 1u, 2u, 0u);
        b2_put(fn, &cur, WF_IR_OP_BR, WF_IR_TY_VOID, none, none, none, wf_ir_aux_pack(2u, 0u));
        b2_put(fn, &cur, WF_IR_OP_PHI2, WF_IR_TY_I64, 0u, 5u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_ADD, WF_IR_TY_I64, 8u, 5u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_RET, WF_IR_TY_VOID, 9u, none, none, 0u);
        ok = cur == 11u && wf_opt_func_rebuild_cfg(&mod->arena, fn);
    }
    // tie_live_in: bb0: %3 = sub %0, %1; br bb1. bb1: %5 = xor %0, %3; %6 = sub %5, %1; ret %6.
    fn = ok ? b2_new_func(mod, "tie_live_in", 2u, 8u) : NULL;
    if (fn != NULL)
    {
        cur = 0u;
        b2_set_block(fn, 0u, 0u, 5u, 0u, BUSTER_WF_IR_BB_NONE);
        b2_set_block(fn, 1u, 5u, 3u, 0u, 0u);
        b2_put_params(fn, &cur);
        b2_put(fn, &cur, WF_IR_OP_SUB, WF_IR_TY_I64, 0u, 1u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_BR, WF_IR_TY_VOID, none, none, none, wf_ir_aux_pack(1u, 0u));
        b2_put(fn, &cur, WF_IR_OP_XOR, WF_IR_TY_I64, 0u, 3u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_SUB, WF_IR_TY_I64, 5u, 1u, none, 0u);
        b2_put(fn, &cur, WF_IR_OP_RET, WF_IR_TY_VOID, 6u, none, none, 0u);
        ok = cur == 8u && wf_opt_func_rebuild_cfg(&mod->arena, fn);
    }
    return ok && fn != NULL;
}

// Whether the two-address op defining VAL reuses its first operand's register: found, and no copy into its
// destination right before it. Returns 0 (copy), 1 (tied) or 2 (no two-address op defines VAL).
static uint32_t b2_tie_outcome(const WfOptB2FuncOut* out, uint32_t val)
{
    uint32_t outcome = 2u;
    for (uint32_t i = 0u; i < out->pmop_count && outcome == 2u; i += 1u)
    {
        const uint32_t k = out->pcerts[i].vmop;
        if (k != BUSTER_WF_B2_VMOP_NONE && out->vmops[k].v_dst == val &&
            (out->vmops[k].flags & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u)
        {
            const bool copied = i > 0u && out->pcerts[i - 1u].vmop == BUSTER_WF_B2_VMOP_NONE &&
                                out->pmops[i - 1u].op == WF_MOP2_MOV_RR &&
                                out->pmops[i - 1u].dst_reg == out->pmops[i].dst_reg;
            outcome = (!copied && out->pmops[i].dst_reg == out->pmops[i].src0_reg) ? 1u : 0u;
        }
    }
    return outcome;
}

static bool b2_run_tie_fixture(bool quiet)
{
    static const B2TieExpect expect[6] = {
        { 0u, 3u, true },
        { 0u, 4u, true },
        { 1u, 5u, false },
        { 2u, 3u, false },
        { 2u, 5u, false },
        { 2u, 6u, true },
    };
    bool ok = false;
    WfOptModule built;
    WfOptModule mod;
    WfOptSoAModule smod;
    WfOptB2Work work;
    WfOptIrArena v_arena;
    memset(&built, 0, sizeof(built));
    memset(&mod, 0, sizeof(mod));
    memset(&smod, 0, sizeof(smod));
    memset(&work, 0, sizeof(work));
    memset(&v_arena, 0, sizeof(v_arena));
    uint8_t* const bin_buf = (uint8_t*)malloc(1024u * 1024u);
    size_t bin_len = 0u;
    const bool b_ok = bin_buf != NULL && wf_opt_mod_init(&built, 16u * 1024u * 1024u);
    const bool m_ok = b_ok && wf_opt_mod_init(&mod, 16u * 1024u * 1024u);
    const bool built_ok = m_ok && b2_build_tie_funcs(&built);
    char why[160];
    const bool dumped = built_ok && wf_opt_dump_bin(&built, bin_buf, 1024u * 1024u, &bin_len);
    const bool loaded = dumped && wf_opt_load_bin(bin_buf, bin_len, &mod, why, sizeof(why));
    const bool smod_ok = loaded && wf_b2_soa_build_from_mod(&mod, &smod, 16u * 1024u * 1024u);
    const bool w_ok = smod_ok && wf_b2_work_init(&work, 32u * 1024u * 1024u);
    const bool va_ok = w_ok && wf_opt_ir_arena_init(&v_arena, 32u * 1024u * 1024u);
    if (va_ok)
    {
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        ok = mod.func_count == 3u;
        for (uint32_t fi = 0u; fi < mod.func_count && ok && err.ok; fi += 1u)
        {
            const WfOptFunc* const fn = &mod.funcs[fi];
            WfOptB2FuncOut out;
            memset(&out, 0, sizeof(out));
            ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, WF_B2_K_ALL, true, &out);
            if (ok)
            {
                wf_b2_verify_live_dce(&v_arena, fn, fi, &out, &err);
            }
            if (ok && err.ok)
            {
                wf_b2_verify_match(&v_arena, fn, fi, &out, &err);
            }
            if (ok && err.ok)
            {
                wf_b2_verify_ra(&v_arena, fn, fi, &out, &err);
            }
            for (uint32_t k = 0u; k < 6u && ok && err.ok; k += 1u)
            {
                const uint32_t got = expect[k].func == fi ? b2_tie_outcome(&out, expect[k].val) : 0u;
                if (expect[k].func == fi && got != (expect[k].tied ? 1u : 0u))
                {
                    fprintf(stderr, "TIE FIXTURE FAIL fn#%u %%%u: expected %s, got %u (0 copy, 1 tied, 2 absent)\n", fi,
                            expect[k].val, expect[k].tied ? "a tie" : "a copy", got);
                    ok = false;
                }
            }
        }
        if (!err.ok)
        {
            fprintf(stderr, "TIE FIXTURE VERIFY FAIL [%s] fn#%u bb=%u item=%u: %s\n", err.stage, err.func_idx,
                    err.bb_idx, err.item_idx, err.msg);
            ok = false;
        }
    }
    else
    {
        fprintf(stderr, "wf_opt_b2_test: tie fixture build failed\n");
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: two-address tie fixture (a dying first operand ties; phi-edge and live-in "
               "operands keep their lane)\n");
    }
    if (va_ok)
    {
        wf_opt_ir_arena_destroy(&v_arena);
    }
    if (w_ok)
    {
        wf_b2_work_destroy(&work);
    }
    if (smod_ok)
    {
        wf_b2_soa_destroy(&smod);
    }
    free(bin_buf);
    if (m_ok)
    {
        wf_opt_mod_destroy(&mod);
    }
    if (b_ok)
    {
        wf_opt_mod_destroy(&built);
    }
    return ok;
}

// Whether condition CC holds after a real `ucomisd %b, %a`.
static bool b2_cc_after_ucomisd(uint8_t cc, double a, double b)
{
    uint32_t ax = 0u;
    __asm__ volatile("ucomisd %[b], %[a]\n\tlahf" : "=a"(ax) : [a] "x"(a), [b] "x"(b) : "cc");
    const bool cf = (ax & 0x100u) != 0u;
    const bool pf = (ax & 0x400u) != 0u;
    const bool zf = (ax & 0x4000u) != 0u;
    bool holds = false;
    switch (cc)
    {
        case BUSTER_WF_B2_CC_OEQ: holds = zf && !pf; break;
        case BUSTER_WF_B2_CC_UNE: holds = !zf || pf; break;
        case 2u: case 3u: holds = cf == (cc == 2u); break;
        case 4u: case 5u: holds = zf == (cc == 4u); break;
        case 6u: case 7u: holds = (cf || zf) == (cc == 6u); break;
        case 10u: case 11u: holds = pf == (cc == 10u); break;
        default: break;
    }
    return holds;
}

// K-Match's condition for each floating-point predicate, and the ones the checker accepts, against the processor's flags
// and C's operators, over less, equal, greater and a NaN on either side (#5832).
// IR without classes for its aggregates is valid and can be interpreted, but B2 can't place them, so the checker accepts a
// function only when each aggregate that it takes, returns, passes, gets back or reads with va_arg has one (#5829).
static bool b2_run_described(bool quiet)
{
    static const struct
    {
        const char* what;
        const char* row; // with one %s where the class goes
        const char* cls;
    } rows[] = {
        { "parameter", "fn @f(ptr, agg 16) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = param 1 size 16%s\n"
                       "  agg.store %%0, %%1 size 16 align 8 alias 0\n  ret\n}\n", " abi 5" },
        { "return value", "fn @f(ptr) -> agg 16 [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = agg.load %%0 size 16 align 8 alias 0\n"
                          "  ret %%1%s\n}\n", " abi 5" },
        { "argument", "extern fn @g(agg 16) -> void\nfn @f(ptr) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n"
                      "  %%1:agg = agg.load %%0 size 16 align 8 alias 0\n  call @g(%%1)%s\n  ret\n}\n", " abi 16:5" },
        { "result", "extern fn @g() -> agg\nfn @f(ptr) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = call @g()%s\n"
                    "  agg.store %%0, %%1 size 16 align 8 alias 0\n  ret\n}\n", " abi 16:5" },
        { "variable argument", "fn @f(ptr, ptr) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:ptr = param 1\n"
                               "  %%2:agg = va_arg %%1 size 16%s\n  agg.store %%0, %%2 size 16 align 8 alias 0\n  ret\n}\n", " abi 5" },
    };
    const uint32_t count = sizeof(rows) / sizeof(rows[0]);
    bool ok = true;
    for (uint32_t i = 0u; i < 2u * count; i += 1u)
    {
        const bool described = i % 2u == 0u;
        char ir[1024];
        char why[256] = "out of memory";
        (void)snprintf(ir, sizeof(ir), rows[i / 2u].row, described ? rows[i / 2u].cls : "");
        B2xSuite s;
        WfOptB2VerifyErr err;
        memset(&s, 0, sizeof(s));
        const bool opened = wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
                            wf_opt_parse_ir(ir, strlen(ir), &s.mod, why, sizeof(why)) && wf_opt_verify_module(&s.scratch, &s.mod).ok;
        const bool accepted = opened && b2x_compile(&s.code, &s.mod) && b2x_accepted(&s, 0u, &err);
        if (!opened || accepted != described)
        {
            fprintf(stderr, "SELF-TEST FAIL [classes]: B2 or its checker %s an aggregate %s %s a class%s%s\n",
                    !opened ? "never saw" : accepted ? "accepts" : "refuses", rows[i / 2u].what, described ? "with" : "without",
                    opened ? "" : ": ", opened ? "" : why);
            ok = false;
        }
        b2x_free(&s.code);
        wf_opt_ir_arena_destroy(&s.scratch);
        wf_opt_mod_destroy(&s.mod);
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: %u uses of an aggregate, accepted with its class and refused without\n", count);
    }
    return ok;
}

// Loops that B2's search alone takes apart (#6298): two in a row, whose exits it visits after their bodies; one that only a
// `break` leaves; and one with a way out in one arm of an `if`, inside another. INSIDE has an inner loop that jumps back
// before its exit and after it. TWO_WAYS is a cycle with two entries, which stays as it is, and AROUND a loop around one.
// --exec has the same in functions of more than 64 blocks.
static bool b2_run_loop_order(bool quiet)
{
    static const char ir[] =
        "extern fn @c() -> i32\n"
        "fn @row() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n"
        "  cond_br %2, bb2, bb3\nbb2:\n  %3:i32 = call @c()\n  br bb1\nbb3:\n  %4:i32 = call @c()\n  %5:i32 = iconst 0x0\n"
        "  %6:i1 = icmp ne %4, %5\n  cond_br %6, bb4, bb5\nbb4:\n  %7:i32 = call @c()\n  br bb3\nbb5:\n  ret\n}\n"
        "fn @forever() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n"
        "  cond_br %2, bb2, bb3\nbb2:\n  br bb4\nbb3:\n  %3:i32 = call @c()\n  br bb1\nbb4:\n  %4:i32 = call @c()\n  ret\n}\n"
        "fn @nested() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n"
        "  cond_br %2, bb2, bb9\nbb2:\n  %3:i32 = call @c()\n  %4:i32 = iconst 0x0\n  %5:i1 = icmp ne %3, %4\n  cond_br %5, bb3, bb4\n"
        "bb3:\n  %6:i32 = call @c()\n  br bb6\nbb4:\n  %7:i32 = call @c()\n  %8:i32 = iconst 0x0\n  %9:i1 = icmp ne %7, %8\n"
        "  cond_br %9, bb5, bb6\nbb5:\n  %10:i32 = call @c()\n  br bb7\nbb6:\n  %11:i32 = call @c()\n  br bb2\nbb7:\n  %12:i32 = call @c()\n"
        "  %13:i32 = iconst 0x0\n  %14:i1 = icmp ne %12, %13\n  cond_br %14, bb8, bb1\nbb8:\n  %15:i32 = call @c()\n  br bb7\nbb9:\n  ret\n}\n"
        "fn @inside() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n"
        "  cond_br %2, bb2, bb7\nbb2:\n  %3:i32 = call @c()\n  %4:i32 = iconst 0x0\n  %5:i1 = icmp ne %3, %4\n  cond_br %5, bb3, bb4\n"
        "bb3:\n  %6:i32 = call @c()\n  %7:i32 = iconst 0x0\n  %8:i1 = icmp ne %6, %7\n  cond_br %8, bb5, bb6\n"
        "bb4:\n  %9:i32 = call @c()\n  br bb2\nbb5:\n  %10:i32 = call @c()\n  br bb2\nbb6:\n  %11:i32 = call @c()\n  br bb1\nbb7:\n  ret\n}\n"
        "fn @two_ways() -> void [auto] {\nbb0:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n  cond_br %2, bb1, bb2\n"
        "bb1:\n  %3:i32 = call @c()\n  br bb2\nbb2:\n  %4:i32 = call @c()\n  %5:i32 = iconst 0x0\n  %6:i1 = icmp ne %4, %5\n"
        "  cond_br %6, bb1, bb3\nbb3:\n  ret\n}\n"
        "fn @around() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  %0:i32 = call @c()\n  %1:i32 = iconst 0x0\n  %2:i1 = icmp ne %0, %1\n"
        "  cond_br %2, bb2, bb6\nbb2:\n  %3:i32 = call @c()\n  %4:i32 = iconst 0x0\n  %5:i1 = icmp ne %3, %4\n  cond_br %5, bb3, bb4\n"
        "bb3:\n  %6:i32 = call @c()\n  br bb4\nbb4:\n  %7:i32 = call @c()\n  %8:i32 = iconst 0x0\n  %9:i1 = icmp ne %7, %8\n"
        "  cond_br %9, bb3, bb5\nbb5:\n  %10:i32 = call @c()\n  br bb1\nbb6:\n  ret\n}\n";
    static const uint32_t wanted[] = { 2u, 1u, 3u, 2u, 0u, 1u };
    // The blocks of each in the order of its code, worked out by hand, a digit for each. Behind a loop's test comes what follows the
    // loop, so that one that turns no time or is left at once falls through. K-RA's order is another in all but FOREVER and
    // TWO_WAYS.
    static const char* const layouts[] = { "013542", "01324", "0192457836", "01724365", "0123", "0162345" };
    const uint32_t count = sizeof(wanted) / sizeof(wanted[0]);
    char why[256] = "out of memory";
    B2xSuite s;
    WfOptB2VerifyErr err;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, strlen(ir), &s.mod, why, sizeof(why)) && wf_opt_verify_module(&s.scratch, &s.mod).ok;
    ok = ok && s.mod.func_count == count && b2x_compile(&s.code, &s.mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [loop order]: B2 never saw the functions: %s\n", why);
    }
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        WfOptB2FuncOut out;
        uint32_t header = UINT32_MAX;
        uint32_t loops = 0u;
        memset(&out, 0, sizeof(out));
        memset(&err, 0, sizeof(err));
        err.ok = true;
        ok = wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[i], i, WF_B2_K_ALL, true, &out);
        const bool valid = ok && wf_b2_verify_live_dce(&s.scratch, &s.mod.funcs[i], i, &out, &err);
        const bool together = valid && b2x_loops_together(&s.mod.funcs[i], &out, &header, &loops);
        const uint32_t blocks = (uint32_t)strlen(layouts[i]);
        bool laid = valid && out.rpo_count == blocks;
        bool same = laid;
        for (uint32_t ri = 0u; ri < blocks && laid; ri += 1u)
        {
            laid = out.layout[ri] == (uint32_t)(layouts[i][ri] - '0');
            same = same && out.layout[ri] == out.rpo_order[ri];
        }
        laid = laid && same == (i == 1u || i == 4u);
        if (!ok || !together || !err.ok || loops != wanted[i] || !laid)
        {
            fprintf(stderr, "SELF-TEST FAIL [loop order]: function %u: %s (header bb%u, %u loops of %u)\n", i,
                    !ok ? "B2 failed" : !err.ok ? err.msg : !together ? "a loop's blocks are apart" : !laid ? "the code is laid out in another order" : "another number of loops",
                    header, loops, wanted[i]);
            ok = false;
        }
    }
    b2x_free(&s.code);
    wf_opt_ir_arena_destroy(&s.scratch);
    wf_opt_mod_destroy(&s.mod);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: the blocks of 9 loops are together, a cycle with two entries is no loop, and the code is laid out as before\n");
    }
    return ok;
}

// Which results of a division the seeded faults may lose without a trace (b2_fault_unused_result): one that nothing reads, or only
// an operation that is dead itself. One that is returned, that a phi takes or that a variable gets isn't.
static bool b2_run_unused_results(bool quiet)
{
    static const char ir[] =
        "fn @unused(i64, i64) -> i64 [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sdiv %0, %1\n  ret %0\n}\n"
        "fn @dead_reader(i64, i64) -> i64 [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sdiv %0, %1\n  %3:i64 = add %2, %0\n  ret %0\n}\n"
        "fn @returned(i64, i64) -> i64 [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sdiv %0, %1\n  ret %2\n}\n"
        "fn @joined(i64, i64) -> i64 [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sdiv %0, %1\n  %3:i1 = icmp ne %0, %1\n"
        "  cond_br %3, bb1, bb2\nbb1:\n  br bb2\nbb2:\n  %4:i64 = phi2 %2, %0\n  ret %4\n}\n"
        "fn @written(i64, i64) -> i64 [auto] {\nhomes [i64]\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sdiv %0, %1\n"
        "  home_write %h0 = %2\n  br bb1\nbb1:\n  ret %h0\n}\n";
    static const bool wanted[] = { true, true, false, false, false };
    const uint32_t count = sizeof(wanted) / sizeof(wanted[0]);
    char why[256] = "out of memory";
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && wf_opt_verify_module(&s.scratch, &s.mod).ok;
    ok = ok && s.mod.func_count == count && b2x_compile(&s.code, &s.mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [unused results]: B2 never saw the functions: %s\n", why);
    }
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        const B2Faults f = { .fn = &s.mod.funcs[i], .out = &s.code.outs[i] };
        const bool divides = f.fn->insts[2].op == WF_IR_OP_SDIV && wf_b2_bit_get(f.out->live_bits, 2u);
        ok = divides && b2_fault_unused_result(&f, 2u) == wanted[i];
        if (!ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [unused results]: function %u: %s\n", i,
                    !divides ? "its division is gone" : wanted[i] ? "nothing reads the result, but it counts as read" : "the result is read, but losing it counts as harmless");
        }
    }
    b2x_free(&s.code);
    wf_opt_ir_arena_destroy(&s.scratch);
    wf_opt_mod_destroy(&s.mod);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: a division's result that nothing reads may be lost, and one that a return, a phi or a variable takes may not\n");
    }
    return ok;
}

// Which functions the native test may have store 16 bytes of a wide value. The checker refuses all three without the store, but LOW reads only
// the 16 bytes that a short one leaves right. b2n_only_wide keeps it out, and HIGH with it, for the value of 16 bytes that they return.
static bool b2_run_short_stores(bool quiet)
{
    static const char ir[] =
        "extern fn @c() -> void\n"
        "fn @whole(v512) -> v512 [auto, x86-64-v4] {\nbb0:\n  %0:v512 = param 0\n  call @c()\n  ret %0\n}\n"
        "fn @low(v512) -> v128 [auto, x86-64-v4] {\nbb0:\n  %0:v512 = param 0\n  call @c()\n  %1:v128 = vec.un quarter %0 imm 0\n  ret %1\n}\n"
        "fn @high(v512) -> v128 [auto, x86-64-v4] {\nbb0:\n  %0:v512 = param 0\n  call @c()\n  %1:v128 = vec.un quarter %0 imm 3\n  ret %1\n}\n";
    static const bool wanted[] = { true, false, false };
    const uint32_t count = sizeof(wanted) / sizeof(wanted[0]);
    char why[256] = "out of memory";
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && wf_opt_verify_module(&s.scratch, &s.mod).ok;
    ok = ok && s.mod.func_count == count && b2x_compile(&s.code, &s.mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [short stores]: B2 never saw the functions: %s\n", why);
    }
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        B2nStore store = { 0 };
        const bool needed = b2n_find_store(&s, i, &store);
        ok = needed && b2n_only_wide(&s.mod.funcs[i]) == wanted[i];
        if (!ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [short stores]: function %u: %s\n", i,
                    !needed ? "the checker takes it without its store" : wanted[i] ? "a short store shows, but it is left out" : "it reads 16 bytes, but it isn't left out");
        }
    }
    b2x_free(&s.code);
    wf_opt_ir_arena_destroy(&s.scratch);
    wf_opt_mod_destroy(&s.mod);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: a short store goes only to a function that reads its wide values whole\n");
    }
    return ok;
}

// Whether each register has a number of its own that leads back to its class and lane, whether no other number is a register, and
// whether the numbers are the ones that the masks of 64 registers, the encoder and K-Emit count on (#6125).
static bool b2_run_register_numbers(bool quiet)
{
    static const struct
    {
        uint8_t rclass;
        uint8_t first;
        uint8_t lanes;
        uint8_t lane;
    } groups[4] = {
        { WF_B2_RC_GPR, 0u, 16u, 0u },
        { WF_B2_RC_XMM, 16u, 16u, 0u },
        { WF_B2_RC_K, 32u, 8u, 0u },
        { WF_B2_RC_XMM, 48u, 16u, 16u },
    };
    uint32_t wrong = 0u;
    for (uint32_t r = 0u; r < 256u; r += 1u)
    {
        uint8_t rclass = WF_B2_RC_NONE;
        uint8_t lane = 0u;
        for (uint32_t g = 0u; g < 4u; g += 1u)
        {
            const bool in = r >= groups[g].first && r < (uint32_t)groups[g].first + groups[g].lanes;
            rclass = in ? groups[g].rclass : rclass;
            lane = in ? (uint8_t)(r - groups[g].first + groups[g].lane) : lane;
        }
        const bool same = wf_b2_reg_rclass((uint8_t)r) == rclass && wf_b2_reg_lane((uint8_t)r) == lane;
        wrong += same && (rclass == WF_B2_RC_NONE || (wf_b2_make_reg(rclass, lane) == r && r < BUSTER_WF_B2_PHYS_REG_COUNT)) ? 0u : 1u;
    }
    if (wrong != 0u)
    {
        fprintf(stderr, "SELF-TEST FAIL [registers]: %u of 256 numbers name another register than they should\n", wrong);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: 256 register numbers, 56 of them registers\n");
    }
    return wrong == 0u;
}

// When a function of b2_wide_copies stores what it loads.
enum B2WideOrder
{
    B2_WIDE_EACH,     // each value right behind its load
    B2_WIDE_TOGETHER, // all behind all loads
    B2_WIDE_REVERSED, // the same, but the last one first
};

// B2's operations for a function that loads COUNT values of BYTES bytes, 32 for x86-64-v3 or 64 for x86-64-v4, value K from byte 64 * K
// of an object, and stores them in ORDER. S keeps them.
static const WfOptB2FuncOut* b2_wide_copies(B2xSuite* s, uint32_t count, uint32_t bytes, enum B2WideOrder order)
{
    const uint32_t steps = order == B2_WIDE_EACH ? count : 2u * count;
    const size_t room = (size_t)count * 512u + 512u;
    char* const ir = (char*)malloc(room);
    char why[256];
    size_t used = 0u;
    bool ok = ir != NULL;
    memset(s, 0, sizeof(*s));
    if (ok)
    {
        used = (size_t)snprintf(ir, room, "global @from bss align 64 size 4096\nglobal @to bss align 64 size 4096\nfn @copies() -> void [auto, x86-64-v%u] {\nbb0:\n", bytes == 64u ? 4u : 3u);
        for (uint32_t step = 0u; step < steps; step += 1u)
        {
            const uint32_t k = step < count ? step : order == B2_WIDE_REVERSED ? steps - 1u - step : step - count;
            const bool loads = step < count;
            const bool stores = order == B2_WIDE_EACH || step >= count;
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint32_t row = 100u + step * 8u + part * 3u;
                if (part == 0u ? loads : stores)
                {
                    used += (size_t)snprintf(ir + used, room - used, "  %%%u:ptr = symaddr @%s\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n", row, part == 0u ? "from" : "to", row + 1u, 64u * k,
                                             row + 2u, row, row + 1u);
                    used += part == 0u ? (size_t)snprintf(ir + used, room - used, "  %%%u:v%u = load %%%u align 64 alias 0\n", k, 8u * bytes, row + 2u)
                                       : (size_t)snprintf(ir + used, room - used, "  store %%%u, %%%u align 64 alias 0\n", row + 2u, k);
                }
            }
        }
        (void)snprintf(ir + used, room - used, "  ret\n}\n");
        ok = wf_opt_mod_init(&s->mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, used + strlen(ir + used), &s->mod, why, sizeof(why)) && b2x_compile(&s->code, &s->mod);
    }
    free(ir);
    return ok ? &s->code.outs[0] : NULL;
}

// Whether of COUNT values at once, all with the same use, value WANTED goes to a slot, alone. It is loaded to a borrowed register, whose
// own value may go to another slot meanwhile.
static bool b2_spills_value(uint32_t count, uint32_t bytes, enum B2WideOrder order, uint32_t wanted)
{
    B2xSuite s;
    const WfOptB2FuncOut* const out = b2_wide_copies(&s, count, bytes, order);
    uint32_t spills = 0u;
    int32_t from = -1;
    for (uint32_t k = 1u; out != NULL && k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const load = &out->pmops[k - 1u];
        const bool spill = load->op == WF_MOP2_LOAD && load[1].op == WF_MOP2_SPILL_STORE && load->dst_reg == load[1].src0_reg;
        spills += spill ? 1u : 0u;
        from = spill ? load->disp : from;
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    return spills == 1u && from == (int32_t)(64u * wanted);
}

// Thirty-two values of 64 bytes live across a loop that needs a register for itself, and so does a constant, made before or, if LAST,
// behind them, which the loop uses if IN_LOOP, or else the first store behind it. Whether the constant keeps its register in the one case and is made where it is needed in
// the other, so that only as many of the values are spilled as have to be. The loop's sum takes the register of its operand that dies,
// the second in the one case and the first in the other.
static bool b2_places_constant(bool in_loop, bool last)
{
    char ir[8192];
    char why[256];
    B2xSuite s;
    size_t used = (size_t)snprintf(ir, sizeof(ir), "fn @loop(ptr, i64) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i64 = param 1\n  %%2:i64 = iconst 0\n  %%3:i64 = iconst 1\n");
    for (uint32_t k = 0u; k < 33u; k += 1u)
    {
        const bool constant = k == (last ? 32u : 0u);
        used += (size_t)snprintf(ir + used, sizeof(ir) - used, constant ? "  %%4:v512 = fconst 1 2 3 4 5 6 7 8\n" : "  %%%u:v512 = load %%0 align 1 alias 0\n", 10u + k - (last ? 0u : 1u));
    }
    used += (size_t)snprintf(ir + used, sizeof(ir) - used, "  br bb1\nbb1:\n  %%50:i64 = phi2 %%2, %%51\n  %%52:v512 = load %%0 align 1 alias 0\n  %%53:v512 = vec.bin paddd %%%u, %%%u imm 0\n"
                                                           "  store %%0, %%53 align 1 alias 0\n  %%51:i64 = add %%50, %%3\n  %%54:i1 = icmp ult %%51, %%1\n  cond_br %%54, bb1, bb2\nbb2:\n  store %%0, %%4 align 1 alias 0\n", in_loop ? 4u : 52u, in_loop ? 52u : 10u);
    for (uint32_t k = 0u; k < 32u; k += 1u)
    {
        used += (size_t)snprintf(ir + used, sizeof(ir) - used, "  store %%0, %%%u align 1 alias 0\n", 10u + k);
    }
    (void)snprintf(ir + used, sizeof(ir) - used, "  ret\n}\n");
    memset(&s, 0, sizeof(s));
    const bool ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, strlen(ir), &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
    uint32_t made[3] = { 0u };
    uint32_t spills = 0u;
    for (uint32_t b = 0u; b < 3u && ok; b += 1u)
    {
        const WfOptB2FuncOut* const out = &s.code.outs[0];
        for (uint32_t k = out->bb_pmop_off[b]; k < out->bb_pmop_off[b] + out->bb_pmop_cnt[b]; k += 1u)
        {
            made[b] += out->pmops[k].op == WF_MOP2_MOV_FCONST ? 1u : 0u;
            spills += out->pmops[k].op == WF_MOP2_SPILL_STORE ? 1u : 0u;
        }
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    return ok && made[0] == (in_loop ? 1u : 0u) && made[1] == 0u && made[2] == (in_loop ? 0u : 1u) && spills == (in_loop ? 2u : 1u);
}

// Whether K-RA makes no copy for operations on 64 bytes whose operands are all needed again.
static bool b2_copies_nothing(void)
{
    static const char ir[] = "fn @keeps(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = load %0 align 1 alias 0\n  %2:v512 = vec.un psllqi %1 imm 1\n"
                             "  %3:v512 = vec.bin paddd %1, %2 imm 0\n  %4:v512 = vec.bin psubd %1, %3 imm 0\n  %5:v512 = vec.bin pand %2, %1 imm 0\n  store %0, %1 align 1 alias 0\n"
                             "  store %0, %2 align 1 alias 0\n  store %0, %3 align 1 alias 0\n  store %0, %4 align 1 alias 0\n  store %0, %5 align 1 alias 0\n  ret\n}\n";
    char why[256];
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
    for (uint32_t k = 0u; ok && k < s.code.outs[0].pmop_count; k += 1u)
    {
        ok = s.code.outs[0].pmops[k].op != WF_MOP2_MOV_RR;
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    return ok;
}

// How many instructions on vectors K-Emit makes of an i64 in every lane of 64 bytes and the store of that. With AVX-512 the first is
// one, from the general register.
static uint32_t b2_splat_instructions(void)
{
    static const char ir[] = "fn @splat(ptr, i64) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:i64 = param 1\n  %2:v512 = vec.un splat.q %1 imm 0\n  store %0, %2 align 1 alias 0\n  ret\n}\n";
    char why[256];
    B2xSuite s;
    WfOptEmitOut emit;
    uint32_t count = 0u;
    memset(&s, 0, sizeof(s));
    memset(&emit, 0, sizeof(emit));
    if (wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod) &&
        wf_opt_emit_func(&s.code.work.arena, &s.mod, &s.mod.funcs[0], &s.code.outs[0], s.code.work.isa, false, &emit))
    {
        for (uint32_t k = 0u; k < emit.op_count; k += 1u)
        {
            count += emit.ops[k].op >= BUSTER_WF_VI_OP ? 1u : 0u;
        }
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    return count;
}

// Whether K-Emit writes down a constant once, also one that is part of a wider one, and takes no other for it: not one that differs in
// its last word alone, nor one that only begins at the end of those so far. The memory behind them holds the rest of that one here.
static bool b2_pools_constants(void)
{
    static const char ir[] = "fn @pool(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = fconst 1 2 3 4 5 6 7 8\n  store %0, %1 align 1 alias 0\n"
                             "  %2:v512 = fconst 1 2 3 4 5 6 7 8\n  store %0, %2 align 1 alias 0\n  %3:v256 = fconst 3 4 5 6\n  store %0, %3 align 1 alias 0\n"
                             "  %4:v256 = fconst 5 6 7 9\n  store %0, %4 align 1 alias 0\n  %5:v256 = fconst 7 9 0x0101010101010101 0x0101010101010101\n  store %0, %5 align 1 alias 0\n  ret\n}\n";
    static const WfOptConst128 wanted[8] = {
        { 1u, 2u }, { 3u, 4u }, { 5u, 6u }, { 7u, 8u }, { 5u, 6u }, { 7u, 9u }, { 7u, 9u }, { UINT64_C(0x0101010101010101), UINT64_C(0x0101010101010101) },
    };
    const size_t room = (size_t)1u << 20;
    char why[256];
    B2xSuite s;
    WfOptEmitOut emit;
    WfOptIrArena arena;
    memset(&s, 0, sizeof(s));
    memset(&emit, 0, sizeof(emit));
    const bool opened = wf_opt_ir_arena_init(&arena, room);
    bool ok = opened && wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
    if (ok)
    {
        memset(wf_opt_ir_arena_alloc(&arena, room / 2u, 64u), 1, room / 2u);
        wf_opt_ir_arena_reset(&arena);
        ok = wf_opt_emit_func(&arena, &s.mod, &s.mod.funcs[0], &s.code.outs[0], s.code.work.isa, false, &emit) && emit.const_count == 8u && memcmp(emit.consts, wanted, sizeof(wanted)) == 0;
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&arena);
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    return ok;
}

// How many operations an edge takes that moves values of 32 bytes in one cycle through all sixteen registers and three slots, and one
// that is in a register to a fourth slot as well. UINT32_MAX without memory.
static uint32_t b2_wide_cycle(void)
{
    WfOptIrArena arena;
    WfOptPhysMop mops[64];
    WfB2ParCopy copies[20];
    WfB2MopBuf buf = { .mops = mops, .cap = 64u };
    const WfB2Slots slots = { .wide_first = BUSTER_WF_B2_BORROWED, .wide_scratch = BUSTER_WF_B2_BORROWED + 4u, .wide_bytes = 32u };
    const uint32_t first_slot = BUSTER_WF_B2_PHYS_REG_COUNT + slots.wide_first;
    const bool ok = wf_opt_ir_arena_init(&arena, UINT64_C(1) << 20);
    for (uint32_t k = 0u; k < 20u; k += 1u)
    {
        const uint32_t from = k < 19u ? (k + 1u) % 19u : 0u;
        copies[k] = (WfB2ParCopy){
            .dst_loc = k < 16u ? BUSTER_WF_B2_XMM_BASE + k : first_slot + k - 16u,
            .src_loc = from < 16u ? BUSTER_WF_B2_XMM_BASE + from : first_slot + from - 16u,
            .width = 32u,
            .rclass = WF_B2_RC_XMM,
        };
    }
    if (ok)
    {
        wf_b2_resolve_parallel_edge(&arena, &buf, NULL, NULL, copies, 20u, NULL, 0u, &slots, UINT64_C(0xFFFF) << BUSTER_WF_B2_XMM_BASE);
        wf_opt_ir_arena_destroy(&arena);
    }
    return ok ? buf.count : UINT32_MAX;
}

// Whether K-Emit sees in the operation OP on WIDTH bytes, with the result DST or none, a write to an upper half of xmm0 to xmm15.
// FREE_VECTOR is the register through which a parameter goes from the stack to its slot. In a whole function other operations hide a
// mistake here: the reload of that parameter is such a write too.
static bool b2_op_dirties(uint8_t op, uint8_t width, uint8_t dst, uint8_t free_vector)
{
    const WfOptPhysMop m = { .op = op,
                             .width = width,
                             .flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME,
                             .dst_reg = dst,
                             .src0_reg = BUSTER_WF_B2_REG_NONE,
                             .src1_reg = BUSTER_WF_B2_REG_NONE,
                             .idx_reg = BUSTER_WF_B2_REG_NONE };
    WfEmit e;
    memset(&e, 0, sizeof(e));
    e.free_vector = free_vector;
    (void)wf_ke_wide_ops(&e, &m, 1u);
    return e.dirty;
}

// Whether K-RA wastes nothing on wide values where a run only shows that they are right.
static bool b2_run_wide_choices(bool quiet)
{
    // Once the registers have theirs, one of them serves the three moves from slot to slot. The value for the fourth slot, one to an
    // emergency slot for the cycle, fifteen copies, a reload, and between the register's own save and reload three times two.
    const char* bad = b2_wide_cycle() != 26u ? "an edge's moves from slot to slot save a register more than once" : NULL;
    // Forty values, each gone before the next one comes, take one of xmm16 to xmm31.
    B2xSuite s;
    const WfOptB2FuncOut* const out = b2_wide_copies(&s, 40u, 64u, B2_WIDE_EACH);
    uint64_t used = 0u;
    for (uint32_t k = 0u; out != NULL && k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const uint8_t reg = pm->op == WF_MOP2_LOAD ? pm->dst_reg : pm->op == WF_MOP2_STORE ? pm->idx_reg : (uint8_t)BUSTER_WF_B2_REG_NONE;
        used |= reg < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << reg : 0u;
    }
    bad = out == NULL || out->wide_slot_count != 0u || used != UINT64_C(1) << BUSTER_WF_B2_XMM_HIGH_BASE ? "forty short-lived values take more than one register" : bad;
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    // One value too many: that one goes which is needed last. It is the last itself, or the first, which has xmm16.
    bad = !b2_spills_value(17u, 32u, B2_WIDE_TOGETHER, 16u) ? "of seventeen values not the one that is needed last is spilled" : bad;
    bad = !b2_spills_value(33u, 64u, B2_WIDE_REVERSED, 0u) ? "of thirty-three values not the one that is needed last is spilled" : bad;
    bad = !b2_copies_nothing() ? "a vector is copied to save it from an operation that writes to a register of its own" : bad;
    bad = b2_splat_instructions() != 2u ? "a number doesn't go from a general register to every lane at once" : bad;
    bad = !b2_pools_constants() ? "a function's constants are written down more than once, or one is taken for another" : bad;
    bad = !b2_places_constant(true, false) || !b2_places_constant(true, true) ? "a loop loads a constant on every turn, and values that it doesn't need keep their registers" : bad;
    bad = !b2_places_constant(false, false) || !b2_places_constant(false, true) ? "a constant that is needed once keeps its register, and a value is spilled for it" : bad;
    const uint8_t none = BUSTER_WF_B2_REG_NONE;
    const uint8_t lower = BUSTER_WF_B2_XMM_BASE + 15u;
    const uint8_t upper = BUSTER_WF_B2_XMM_HIGH_BASE;
    const bool to_slots = b2_op_dirties(WF_MOP2_PARAM_IN, 32u, none, lower) && b2_op_dirties(WF_MOP2_PARAM_IN, 64u, none, lower) &&
                          !b2_op_dirties(WF_MOP2_PARAM_IN, 16u, none, lower) && !b2_op_dirties(WF_MOP2_PARAM_IN, 32u, none, upper);
    const bool to_registers = b2_op_dirties(WF_MOP2_PARAM_IN, 32u, lower, upper) && !b2_op_dirties(WF_MOP2_PARAM_IN, 32u, upper, lower);
    const bool others = b2_op_dirties(WF_MOP2_RELOAD_LOAD, 32u, lower, upper) && !b2_op_dirties(WF_MOP2_STORE, 32u, none, lower);
    bad = !to_slots ? "a parameter's copy from the stack to its slot doesn't count as a write to the register that it goes through" : bad;
    bad = !to_registers || !others ? "a write to an upper half isn't found, or one that isn't there" : bad;
    if (bad != NULL)
    {
        fprintf(stderr, "SELF-TEST FAIL [wide choices]: %s\n", bad);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: wide values: one loan for an edge, registers free again, the last value spilled, a loop's constant kept, writes to upper halves found\n");
    }
    return bad == NULL;
}

// Compiles function IR, of LEN bytes, and with EMIT also its instructions, which then are in S's arena. NULL without either.
static const WfOptB2FuncOut* b2_mask_compile(B2xSuite* s, const char* ir, size_t len, WfOptEmitOut* emit)
{
    char why[256] = "out of memory";
    memset(s, 0, sizeof(*s));
    bool ok = wf_opt_mod_init(&s->mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, len, &s->mod, why, sizeof(why)) && b2x_compile(&s->code, &s->mod);
    if (ok && emit != NULL)
    {
        memset(emit, 0, sizeof(*emit));
        ok = wf_opt_emit_func(&s->code.work.arena, &s->mod, &s->mod.funcs[0], &s->code.outs[0], s->code.work.isa, false, emit) && emit->refused == NULL;
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [masks]: not compiled: %s\n", why);
    }
    return ok ? &s->code.outs[0] : NULL;
}

static void b2_mask_close(B2xSuite* s)
{
    b2x_free(&s->code);
    wf_opt_mod_destroy(&s->mod);
}

// A C computed goto uses mutable homes in B1. Force an SSA phi here too:
// the table's way to bb3 sets a value the direct way doesn't (#6065).
static bool b2_static_labels(bool quiet)
{
    static const char ir[] =
        "global @table data align 8 size 8 = hex \"0000000000000000\" reloc 0:blockaddr @dispatch bb3\n"
        "fn @dispatch(i1, i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i1 = param 0\n  %1:i64 = param 1\n  cond_br %0, bb3, bb1\n"
        "bb1:\n  %2:i64 = iconst 27\n  %3:ptr = symaddr @table\n  %4:ptr = load %3 align 8 alias 0\n  indirect_br %4 [bb3, bb2]\n"
        "bb2 [addr_taken]:\n  ret %2\n"
        "bb3 [addr_taken]:\n  %5:i64 = phi2 %1, %2\n  %6:i64 = phi2 %1, %2\n  %7:i64 = add %5, %6\n  ret %7\n}\n";
    B2xSuite s;
    WfOptEmitOut emit;
    const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, sizeof(ir) - 1u, &emit);
    bool ok = false;
    if (b2 != NULL && emit.op_count <= 64u && emit.label_count <= 32u && s.mod.reloc_count == 1u)
    {
        const WfOptFunc* const fn = s.mod.funcs;
        uint32_t* const offsets = emit.label_op;
        uint8_t bytes[1152];
        WfOptEncReloc relocs[65];
        WfOptEncWork enc;
        const WfOptBlockSites sites = { fn, b2, &emit, offsets, 128u };
        const WfOptEncJob job = {
            .ops = emit.ops, .op_count = emit.op_count, .label_count = emit.label_count, .label_op = emit.label_op,
            .label_off = offsets, .out = bytes, .out_cap = sizeof(bytes), .text_base = sites.start, .relocs = relocs, .reloc_cap = 65u, .isa = fn->isa,
        };
        uint32_t addr = 0u;
        const uint32_t stub = emit.block_label[3];
        ok = wf_opt_enc_work_init(&enc, &s.code.work.arena, emit.op_count) && wf_opt_enc_job(&job, &enc).status == WF_ENC_OK &&
             b2->edge_mop_cnt[fn->blocks[1].succ_off] != 0u && stub >= fn->block_count && stub < emit.label_count &&
             wf_opt_emit_block_address(&sites, s.mod.relocs, &addr) && addr == sites.start + offsets[stub] && addr != sites.start + offsets[3];
    }
    b2_mask_close(&s);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL: static label address must enter through the indirect edge's moves\n");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: static label address goes to the indirect edge's move stub\n");
    }
    return ok;
}

// Whether mask USED of eight, all of which are needed behind a loop, keeps its register in the loop, which compares under it. CONSTANT says
// that it is one, which could be made again.
static bool b2_loop_keeps_mask(uint32_t used, bool constant)
{
    char ir[8192];
    B2xSuite s;
    size_t at = (size_t)snprintf(ir, sizeof(ir), "fn @loop(ptr, i64) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i64 = param 1\n  %%2:i64 = iconst 0\n  %%3:i64 = iconst 1\n  %%4:v512 = load %%0 align 1 alias 0\n");
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, k == used && constant ? "  %%%u:k16 = iconst 0x5a5a\n" : "  %%%u:k16 = load %%0 align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  br bb1\nbb1:\n  %%50:i64 = phi2 %%2, %%51\n  %%52:v512 = load %%0 align 1 alias 0\n  %%53:k16 = vec.cmp cmp.i32 %%4, %%52, %%%u imm 1\n"
                                                     "  store %%0, %%53 align 1 alias 0\n  %%51:i64 = add %%50, %%3\n  %%54:i1 = icmp ult %%51, %%1\n  cond_br %%54, bb1, bb2\nbb2:\n", 10u + used);
    // The one that the loop uses is needed last of all behind it.
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  store %%0, %%%u align 1 alias 0\n", 10u + (used + 1u + k) % 8u);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  ret\n}\n");
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, at, NULL);
    bool keeps = out != NULL;
    uint32_t compares = 0u;
    for (uint32_t k = keeps ? out->bb_pmop_off[1] : 0u; keeps && k < out->bb_pmop_off[1] + out->bb_pmop_cnt[1]; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const bool makes = (pm->op == WF_MOP2_MOV_RI32 || pm->op == WF_MOP2_MOV_RI64) && wf_b2_reg_rclass(pm->dst_reg) == WF_B2_RC_K;
        keeps = !makes && pm->op != WF_MOP2_SPILL_STORE && pm->op != WF_MOP2_RELOAD_LOAD;
        compares += pm->op == WF_MOP2_VEC && wf_b2_reg_rclass(pm->idx_reg) == WF_B2_RC_K ? 1u : 0u;
    }
    b2_mask_close(&s);
    return keeps && compares == 1u;
}

// Whether the result of a comparison takes the register of its active mask, which dies there, while five other masks have the rest.
static bool b2_mask_dies(void)
{
    char ir[4096];
    B2xSuite s;
    size_t at = (size_t)snprintf(ir, sizeof(ir), "fn @dies(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:v512 = load %%0 align 1 alias 0\n  %%2:v512 = load %%0 align 1 alias 0\n");
    for (uint32_t k = 0u; k < 6u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%%u:k16 = load %%0 align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%16:k16 = vec.cmp cmp.i32 %%1, %%2, %%10 imm 1\n");
    for (uint32_t k = 1u; k < 7u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  store %%0, %%%u align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  ret\n}\n");
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, at, NULL);
    bool takes = out != NULL;
    for (uint32_t k = 0u; takes && k < out->pmop_count; k += 1u)
    {
        takes = out->pmops[k].op != WF_MOP2_SPILL_STORE;
    }
    b2_mask_close(&s);
    return takes;
}

// Whether a choice between two masks that die takes the register of one without a copy, and two masks that come from slots take registers
// of others that are dead by then, which nothing has to save. Of eight masks two are spilled, those that are needed last, each through a
// register that is saved for it.
static bool b2_mask_registers_free(void)
{
    char ir[4096];
    B2xSuite s;
    size_t at = (size_t)snprintf(ir, sizeof(ir), "fn @free(ptr, i1) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i1 = param 1\n");
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%%u:k16 = load %%0 align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%2:k16 = select %%1, %%10, %%11\n  store %%0, %%2 align 1 alias 0\n");
    for (uint32_t k = 2u; k < 6u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  store %%0, %%%u align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%3:k16 = vec.bin mask.xor %%16, %%17 imm 0\n  store %%0, %%3 align 1 alias 0\n  ret\n}\n");
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, at, NULL);
    uint32_t spills = 0u;
    uint32_t copies = 0u;
    for (uint32_t k = 0u; out != NULL && k < out->pmop_count; k += 1u)
    {
        spills += out->pmops[k].op == WF_MOP2_SPILL_STORE ? 1u : 0u;
        copies += out->pmops[k].op == WF_MOP2_MOV_RR && wf_b2_reg_rclass(out->pmops[k].dst_reg) == WF_B2_RC_K ? 1u : 0u;
    }
    b2_mask_close(&s);
    return out != NULL && spills == 4u && copies == 0u;
}

// Whether a mask with every lane set takes no register: that of a comparison of eight and of two lanes, and of a test of all eight bits.
// The test and the branch on it are one instruction each. But a test of two lanes' bits needs them, since a mask may have more.
static bool b2_every_lane_is_free(void)
{
    static const char ir[] = "fn @every(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v256 = load %0 align 1 alias 0\n  %2:v128 = load %0 align 1 alias 0\n  %3:k8 = iconst 0xff\n"
                             "  %4:k8 = iconst 3\n  %5:k8 = vec.cmp cmp.i32 %1, %1, %3 imm 1\n  %6:k8 = vec.cmp cmp.i64 %2, %2, %4 imm 1\n  %7:i1 = vec.bin mask.all %5, %3 imm 0\n  cond_br %7, bb1, bb2\n"
                             "bb1:\n  store %0, %6 align 1 alias 0\n  ret\nbb2:\n  %8:i1 = vec.bin mask.any %6, %4 imm 0\n  %9:i8 = zext %8\n  store %0, %9 align 1 alias 0\n  ret\n}\n";
    B2xSuite s;
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, sizeof(ir) - 1u, NULL);
    uint32_t constants = 0u;
    uint32_t masked = 0u;
    uint32_t tests[2] = { 0u }; // of one register and of two
    uint32_t tested = 0u;       // and the branch right behind the first
    for (uint32_t k = 0u; out != NULL && k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const bool vector = pm->op == WF_MOP2_VEC;
        const bool test = vector && wf_ir_vec_shapes[wf_ir_vec_what((uint32_t)pm->imm32)] == WF_VEC_SHAPE_KTEST;
        constants += (pm->op == WF_MOP2_MOV_RI32 || pm->op == WF_MOP2_MOV_RI64) && wf_b2_reg_rclass(pm->dst_reg) == WF_B2_RC_K ? 1u : 0u;
        masked += vector && pm->idx_reg != BUSTER_WF_B2_REG_NONE ? 1u : 0u;
        tests[0] += test && pm->src1_reg == BUSTER_WF_B2_REG_NONE ? 1u : 0u;
        tests[1] += test && pm->src1_reg != BUSTER_WF_B2_REG_NONE ? 1u : 0u;
        tested += test && pm->src1_reg == BUSTER_WF_B2_REG_NONE && pm[1].op == WF_MOP2_JCC ? 1u : 0u;
    }
    b2_mask_close(&s);
    return out != NULL && constants == 1u && masked == 0u && tests[0] == 1u && tests[1] == 1u && tested == 1u;
}

// Whether masks without a bit and with every one are made in their register, and only another one comes from memory.
static bool b2_makes_masks(void)
{
    static const char ir[] = "fn @makes(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:k16 = load %0 align 1 alias 0\n  %2:k32 = load %0 align 1 alias 0\n"
                             "  %3:k16 = iconst 0\n  %4:k16 = vec.bin mask.andn %1, %3 imm 0\n  store %0, %4 align 1 alias 0\n  %5:k16 = iconst 0xffff\n  %6:k16 = vec.bin mask.andn %1, %5 imm 0\n"
                             "  store %0, %6 align 1 alias 0\n  %7:k32 = iconst 0xffff\n  %8:k32 = vec.bin mask.andn %2, %7 imm 0\n  store %0, %8 align 1 alias 0\n  ret\n}\n";
    B2xSuite s;
    WfOptEmitOut emit;
    uint32_t made[4] = { 0u };
    const bool ok = b2_mask_compile(&s, ir, sizeof(ir) - 1u, &emit) != NULL;
    for (uint32_t k = 0u; ok && k < emit.op_count; k += 1u)
    {
        const WfOptPhysMop* const m = &emit.ops[k];
        made[0] += b2n_is_vector(m, WF_VI_K_XOR) ? 1u : 0u;
        made[1] += b2n_is_vector(m, WF_VI_K_XNOR) ? 1u : 0u;
        made[2] += b2n_is_vector(m, WF_VI_K_MOV) ? 1u : 0u;
        made[3] += b2n_is_vector(m, WF_VI_K_STORE) ? 1u : 0u;
    }
    const bool right = ok && made[0] == 1u && made[1] == 1u && made[2] == 3u && made[3] == 3u && emit.const_count == 1u; // two moves are the loads
    b2_mask_close(&s);
    return right;
}

// How many operations an edge takes that moves masks in one cycle through all six registers and three slots, and one that is in a register
// to a fourth slot as well: the value for that one, one to the emergency slot for the cycle, five copies, a reload, and three times two
// through k0, which nothing saves. UINT32_MAX without memory.
static uint32_t b2_mask_cycle(void)
{
    WfOptIrArena arena;
    WfOptPhysMop mops[64];
    WfB2ParCopy copies[10];
    WfB2MopBuf buf = { .mops = mops, .cap = 64u };
    const WfB2Slots slots = { .scratch = 4u };
    const uint32_t first_slot = BUSTER_WF_B2_PHYS_REG_COUNT;
    const bool ok = wf_opt_ir_arena_init(&arena, UINT64_C(1) << 20);
    bool named = false; // k0 for anything but a value on its way
    for (uint32_t k = 0u; k < 10u; k += 1u)
    {
        const uint32_t from = k < 9u ? (k + 1u) % 9u : 0u;
        copies[k] = (WfB2ParCopy){
            .dst_loc = k < 6u ? BUSTER_WF_B2_KMASK_BASE + 1u + k : first_slot + k - 6u,
            .src_loc = from < 6u ? BUSTER_WF_B2_KMASK_BASE + 1u + from : first_slot + from - 6u,
            .width = 8u,
            .rclass = WF_B2_RC_K,
        };
    }
    if (ok)
    {
        wf_b2_resolve_parallel_edge(&arena, &buf, NULL, NULL, copies, 10u, NULL, 0u, &slots, UINT64_C(0x7E) << BUSTER_WF_B2_KMASK_BASE);
        wf_opt_ir_arena_destroy(&arena);
    }
    for (uint32_t k = 0u; ok && k < buf.count; k += 1u)
    {
        named = named || (mops[k].op == WF_MOP2_RELOAD_LOAD && mops[k].dst_reg == BUSTER_WF_B2_KMASK_BASE && (mops[k + 1u].op != WF_MOP2_SPILL_STORE || mops[k + 1u].src0_reg != BUSTER_WF_B2_KMASK_BASE));
    }
    return !ok ? UINT32_MAX : named ? 0u : buf.count;
}

// Whether the machine interpreter's test of two masks leaves the flags undefined exactly if a bit of the active one is, or the bit of an
// active lane. A run shows a register without a value by what stands in it instead, which can be the right one.
static bool b2_mask_flags(void)
{
    static const struct
    {
        uint8_t a;
        uint8_t undef_a;
        uint8_t b;
        uint8_t undef_b;
        uint8_t flags;
        bool undefined;
    } cases[7] = {
        { 0x0Au, 0u, 0x05u, 0u, WF_B2I_ZF, false },
        { 0x0Fu, 0u, 0x05u, 0u, WF_B2I_CF, false },
        { 0x04u, 0u, 0x05u, 0u, 0u, false },
        { 0x04u, 0u, 0u, 0u, WF_B2I_ZF | WF_B2I_CF, false },
        { 0x04u, 0xF0u, 0x05u, 0u, 0u, false },
        { 0x04u, 0x01u, 0x05u, 0u, 0u, true },
        { 0x04u, 0u, 0x05u, 0x80u, 0u, true },
    };
    WfB2iMachine* const m = (WfB2iMachine*)calloc(1u, sizeof(WfB2iMachine));
    bool right = m != NULL;
    for (uint32_t k = 0u; k < 7u && right; k += 1u)
    {
        WfB2iVal a = wf_b2i_const(cases[k].a);
        WfB2iVal b = wf_b2i_const(cases[k].b);
        a.undef = cases[k].undef_a;
        b.undef = cases[k].undef_b;
        wf_b2i_mask_flags(m, a, b);
        right = m->flags_undef == (cases[k].undefined ? WF_B2I_ALL_FLAGS : 0u) && (cases[k].undefined || m->flags == cases[k].flags);
    }
    free(m);
    return right;
}

// Whether masks cost no more registers and instructions than they need, where a run only shows that they are right.
static bool b2_run_mask_choices(bool quiet)
{
    const char* bad = NULL;
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        bad = !b2_loop_keeps_mask(k % 8u, k >= 8u) ? "a loop loads the mask that it uses on every turn, and masks that it doesn't need keep their registers" : bad;
    }
    bad = !b2_mask_registers_free() ? "a choice copies a mask that dies, or a register whose mask is dead is saved to be lent" : bad;
    bad = !b2_mask_dies() ? "a mask is spilled for a comparison's result, which could have the register of the active mask" : bad;
    bad = !b2_every_lane_is_free() ? "a mask with every lane set takes a register, one that is needed gets none, or a test and its branch are more than two instructions" : bad;
    bad = !b2_makes_masks() ? "a mask of no bits or of all comes from memory, or another one doesn't" : bad;
    bad = !b2_mask_flags() ? "the machine interpreter's test of masks gives other flags, or defined ones of undefined lanes" : bad;
    bad = b2_mask_cycle() != 14u ? "an edge's moves of masks from slot to slot save a register, or leave one in k0" : bad;
    if (bad != NULL)
    {
        fprintf(stderr, "SELF-TEST FAIL [masks]: %s\n", bad);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: masks: a loop keeps the one it uses, every lane takes no register, none and all come without memory, an edge takes no register\n");
    }
    return bad == NULL;
}

// Whether every form of address is in the access itself as far as that has room: a load's index with its scale, all displacements and a place
// in the frame. A store and a gather take one addition first for an index. Every lane of a load or a store needs no mask.
static bool b2_access_places(void)
{
    static const char ir[] = "fn @places(ptr, i64, i16) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:i64 = param 1\n  %2:i16 = param 2\n  %3:k16 = vec.un mask.from.int %2 imm 0\n"
                             "  %4:v512 = load %0 align 1 alias 0\n  %5:ptr = alloca size 256 align 16\n"
                             "  %10:i64 = iconst 2\n  %11:i64 = shl %1, %10\n  %12:ptr = ptradd %0, %11\n  %13:i64 = iconst 64\n  %14:ptr = ptradd %12, %13\n  %15:v512 = vec.load load.d %14, %3 imm 0\n"
                             "  %20:i64 = iconst 2\n  %21:i64 = shl %1, %20\n  %22:ptr = ptradd %0, %21\n  %23:i64 = iconst 128\n  %24:ptr = ptradd %22, %23\n  vec.store store.d %24, %15, %3 imm 0\n"
                             "  %30:i64 = iconst 16\n  %31:ptr = ptradd %0, %30\n  %32:v512 = vec.gather gather.dd %31, %4, %3 imm 2\n"
                             "  %40:i64 = iconst 72\n  %41:ptr = ptradd %5, %40\n  vec.mask %3\n  vec.scatter scatter.dd %41, %4, %32 imm 2\n"
                             "  %50:ptr = ptradd %0, %1\n  %51:v512 = vec.gather gather.dd %50, %4, %3 imm 3\n"
                             "  %60:k16 = iconst 0xffff\n  %61:i64 = iconst 80\n  %62:ptr = ptradd %5, %61\n  vec.store store.d %62, %51, %60 imm 0\n  %63:v512 = vec.load load.d %5, %60 imm 0\n  store %0, %63 align 1 alias 0\n  ret\n}\n";
    static const struct
    {
        uint8_t what;
        uint8_t flags;
        bool index;
        bool mask;
        int32_t disp;
    } want[7] = {
        { WF_VEC_LOADD, 0u, true, true, 64 },     { WF_VEC_STORED, 0u, false, true, 128 },  { WF_VEC_GATHERDD, 0u, false, false, 16 }, { WF_VEC_SCATTERDD, BUSTER_WF_PMOP_F_MEM_FRAME, false, false, -184 },
        { WF_VEC_GATHERDD, 0u, false, false, 0 }, { WF_VEC_STORED, BUSTER_WF_PMOP_F_MEM_FRAME, false, false, -176 }, { WF_VEC_LOADD, BUSTER_WF_PMOP_F_MEM_FRAME, false, false, -256 },
    };
    B2xSuite s;
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, sizeof(ir) - 1u, NULL);
    uint32_t found = 0u;
    uint32_t sums = 0u;
    uint32_t constants = 0u;
    bool right = out != NULL;
    for (uint32_t k = 0u; right && k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const bool access = pm->op == WF_MOP2_VEC && (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
        sums += pm->op == WF_MOP2_LEA_SIB || pm->op == WF_MOP2_LEA_FRAME || (pm->op >= WF_MOP2_ADD_RR && pm->op <= WF_MOP2_XOR_RM) || pm->op == WF_MOP2_SHL_RI ? 1u : 0u;
        constants += pm->op == WF_MOP2_MOV_RI32 || pm->op == WF_MOP2_MOV_RI64 ? 1u : 0u;
        if (access)
        {
            const uint32_t what = wf_ir_vec_what((uint32_t)pm->imm32);
            const bool loads = found < 7u && what == WF_VEC_LOADD;
            const bool plain = loads || (found < 7u && what == WF_VEC_STORED);
            right = found < 7u && what == want[found].what && (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) == want[found].flags && pm->disp == want[found].disp &&
                    (!loads || (pm->src1_reg != BUSTER_WF_B2_REG_NONE) == want[found].index) && (!want[found].index || wf_b2_unpack_scale(pm->cc_scale) == 2u) &&
                    (!plain || (pm->idx_reg != BUSTER_WF_B2_REG_NONE) == want[found].mask);
            found += 1u;
        }
    }
    b2_mask_close(&s);
    return right && found == 7u && sums == 2u && constants == 0u;
}

// Whether a gather's mask goes to k7 without another register: from its slot, where eight masks live on behind it, or as a constant. A gather
// is three instructions, the one that makes its other lanes 0 among them.
static bool b2_access_masks(void)
{
    char ir[4096];
    B2xSuite s;
    WfOptEmitOut emit;
    size_t at = (size_t)snprintf(ir, sizeof(ir), "fn @masks(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:v512 = load %%0 align 1 alias 0\n");
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%%u:k16 = load %%0 align 1 alias 0\n", 10u + k);
    }
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%%u:v512 = vec.gather gather.dd %%0, %%1, %%%u imm 2\n  store %%0, %%%u align 1 alias 0\n", 20u + k, 10u + k, 20u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  %%2:k16 = iconst 0x1234\n  %%3:v512 = vec.gather gather.dd %%0, %%1, %%2 imm 2\n  store %%0, %%3 align 1 alias 0\n");
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  store %%0, %%%u align 1 alias 0\n", 10u + k);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "  ret\n}\n");
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, at, &emit);
    uint32_t from[3] = { 0u }; // a slot, a constant, a register
    uint32_t reloads = 0u;     // between the gathers
    uint32_t constants = 0u;   // in a register of their own
    uint32_t first = UINT32_MAX;
    uint32_t last = 0u;
    for (uint32_t k = 0u; out != NULL && k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        from[0] += pm->op == WF_MOP2_MASK_IN && (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? 1u : 0u;
        from[1] += pm->op == WF_MOP2_MASK_IN && (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u ? 1u : 0u;
        from[2] += pm->op == WF_MOP2_MASK_IN && pm->src1_reg != BUSTER_WF_B2_REG_NONE ? 1u : 0u;
        constants += pm->op == WF_MOP2_MOV_RI32 || pm->op == WF_MOP2_MOV_RI64 ? 1u : 0u;
        first = pm->op == WF_MOP2_MASK_IN && first == UINT32_MAX ? k : first;
        last = pm->op == WF_MOP2_MASK_IN ? k : last;
    }
    for (uint32_t k = first; k < last; k += 1u)
    {
        reloads += out->pmops[k].op == WF_MOP2_RELOAD_LOAD ? 1u : 0u;
    }
    uint32_t gathers = 0u;
    for (uint32_t k = 2u; out != NULL && k < emit.op_count; k += 1u)
    {
        const WfOptPhysMop* const m = &emit.ops[k];
        gathers += b2n_is_vector(m, WF_VI_GATHER_DD) && b2n_is_vector(m - 1, WF_VI_XOR_D) && m[-1].dst_reg == m->dst_reg && m[-2].dst_reg == BUSTER_WF_B2_KMASK_IN ? 1u : 0u;
    }
    b2_mask_close(&s);
    return out != NULL && from[0] == 2u && from[1] == 1u && from[2] == 6u && reloads == 0u && constants == 0u && gathers == 9u;
}

// Whether accesses under a mask cost no more registers and instructions than they need, where a run only shows that they are right.
static bool b2_run_access_choices(bool quiet)
{
    const char* bad = !b2_access_places() ? "an address isn't in the access, or a load or a store of every lane has a mask" : NULL;
    bad = !b2_access_masks() ? "a gather's mask takes a register on its way to k7, or a gather is more than three instructions" : bad;
    if (bad != NULL)
    {
        fprintf(stderr, "SELF-TEST FAIL [accesses]: %s\n", bad);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: accesses under a mask have their address in them, and a gather's mask goes to k7 from its slot, its register or as a constant\n");
    }
    return bad == NULL;
}

// How many operations of block B of function IR name a vector register, with the moves on the edges out of it, or UINT32_MAX without code. *WORD gets
// the last vector operation's, with the operand that it is written over.
static uint32_t b2_arith_operations(const char* ir, uint32_t b, uint32_t* word)
{
    B2xSuite s;
    const WfOptB2FuncOut* const out = b2_mask_compile(&s, ir, strlen(ir), NULL);
    const WfOptBlock* const blk = out != NULL ? &s.mod.funcs[0].blocks[b] : NULL;
    uint32_t count = 0u;
    *word = 0u;
    for (uint32_t list = 0u; out != NULL && list <= blk->succ_count; list += 1u)
    {
        const uint32_t e = blk->succ_off + list - 1u;
        const WfOptPhysMop* const ops = list == 0u ? &out->pmops[out->bb_pmop_off[b]] : &out->edge_mops[out->edge_mop_off[e]];
        const uint32_t n = list == 0u ? out->bb_pmop_cnt[b] : out->edge_mop_cnt[e];
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            const uint8_t regs[4] = { ops[k].dst_reg, ops[k].src0_reg, ops[k].src1_reg, ops[k].idx_reg };
            bool vector = false;
            for (uint32_t r = 0u; r < 4u; r += 1u)
            {
                vector = vector || (regs[r] < BUSTER_WF_B2_PHYS_REG_COUNT && wf_b2_reg_rclass(regs[r]) == WF_B2_RC_XMM);
            }
            count += vector ? 1u : 0u;
            *word = ops[k].op == WF_MOP2_VEC ? (uint32_t)ops[k].imm32 : *word;
        }
    }
    b2_mask_close(&s);
    return out != NULL ? count : UINT32_MAX;
}

// How many operations on vectors a loop takes on each turn that only computes H = WHAT of H, its operand OWN, and two vectors from in front of it.
// H is a phi or, with HOME, a variable. *WORD as above.
static uint32_t b2_arith_turn(uint32_t what, uint32_t own, bool home, uint32_t* word)
{
    char ir[2048];
    const char* const name = home ? "%h0" : "%8";
    const char* const operands[3] = { own == 0u ? name : "%30", own == 1u ? name : "%31", own == 2u ? name : own == 0u ? "%30" : "%31" };
    snprintf(ir, sizeof(ir), "fn @turn(ptr, i64) -> void [auto, x86-64-v4] {\n%sbb0:\n  %%0:ptr = param 0\n  %%2:i64 = param 1\n  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n"
             "  %%5:v512 = load %%0 align 1 alias 0\n  %%30:v512 = load %%0 align 1 alias 0\n  %%31:v512 = load %%0 align 1 alias 0\n%s  br bb1\nbb1:\n  %%6:i64 = phi2 %%3, %%7\n%s"
             "  %%12:v512 = vec.ter %s %s, %s, %s imm 0\n  %%7:i64 = add %%6, %%4\n  %%13:i1 = icmp ult %%7, %%2\n%s  cond_br %%13, bb1, bb2\nbb2:\n  store %%0, %s align 1 alias 0\n  ret\n}\n",
             home ? "homes [v512]\n" : "", home ? "  home_write %h0 = %5\n" : "", home ? "" : "  %8:v512 = phi2 %5, %12\n", wf_ir_vec_names[what], operands[0], operands[1], operands[2],
             home ? "  home_write %h0 = %12\n" : "", home ? "%h0" : "%12");
    return b2_arith_operations(ir, 1u, word);
}

// Whether a fused operation and a permute of two tables write over the operand that costs nothing, where a run only shows that they are right. A
// loop's sum and a polynomial are one instruction on every turn, without a copy, as a phi and in a variable's register, and wherever the
// polynomial's other operands come from. No permute writes over its second table: with constants for the other operands it takes a copy of one if
// both are needed again, and in a loop another move, for the variable that the second table is.
static bool b2_run_arith_choices(bool quiet)
{
#define BUSTER_B2_LOOP_START "  %0:ptr = param 0\n  %1:ptr = param 1\n  %2:i64 = param 2\n  %3:i64 = iconst 0\n  %4:i64 = iconst 64\n  %5:v512 = load %1 align 1 alias 0\n"
#define BUSTER_B2_LOOP_LOADS "  %9:ptr = ptradd %0, %6\n  %10:v512 = load %9 align 1 alias 0\n  %20:ptr = ptradd %1, %6\n  %11:v512 = load %20 align 1 alias 0\n"
#define BUSTER_B2_LOOP_END "  %7:i64 = add %6, %4\n  %13:i1 = icmp ult %7, %2\n"
#define BUSTER_B2_LOOP_REST(value) "  cond_br %13, bb1, bb2\nbb2:\n  store %0, " value " align 1 alias 0\n  ret\n}\n"
#define BUSTER_B2_LOOP(before, inside) \
    "fn @loop(ptr, ptr, i64) -> void [auto, x86-64-v4] {\nbb0:\n" BUSTER_B2_LOOP_START before "  br bb1\nbb1:\n  %6:i64 = phi2 %3, %7\n  %8:v512 = phi2 %5, %12\n" \
    inside BUSTER_B2_LOOP_END BUSTER_B2_LOOP_REST("%12")
    static const struct
    {
        const char* name;
        const char* ir;
        uint32_t block;
        uint32_t operations;
        uint8_t what;
        uint8_t over; // the operand that it is written over
    } cases[] = {
        { "a loop's sum of products", BUSTER_B2_LOOP("", BUSTER_B2_LOOP_LOADS "  %12:v512 = vec.ter madd.f32 %10, %11, %8 imm 0\n"), 1u, 3u, WF_VEC_MADDF32, 2u },
        { "one in a variable",
          "fn @loop(ptr, ptr, i64) -> void [auto, x86-64-v4] {\nhomes [v512]\nbb0:\n" BUSTER_B2_LOOP_START "  home_write %h0 = %5\n  br bb1\nbb1:\n  %6:i64 = phi2 %3, %7\n" BUSTER_B2_LOOP_LOADS
          "  %12:v512 = vec.ter madd.f32 %10, %11, %h0 imm 0\n" BUSTER_B2_LOOP_END "  home_write %h0 = %12\n" BUSTER_B2_LOOP_REST("%h0"),
          1u, 3u, WF_VEC_MADDF32, 2u },
        { "a polynomial with a number from memory", BUSTER_B2_LOOP("", BUSTER_B2_LOOP_LOADS "  %12:v512 = vec.ter madd.f64 %8, %5, %11 imm 0\n  store %0, %10 align 1 alias 0\n  store %0, %11 align 1 alias 0\n"), 1u, 5u,
          WF_VEC_MADDF64, 0u },
        { "one with numbers from in front of the loop", BUSTER_B2_LOOP("  %30:v512 = load %0 align 1 alias 0\n  %31:v512 = load %0 align 1 alias 0\n", "  %12:v512 = vec.ter madd.f64 %30, %8, %31 imm 0\n"), 1u, 1u,
          WF_VEC_MADDF64, 1u },
        { "one with a number from a variable",
          "fn @loop(ptr, ptr, i64) -> void [auto, x86-64-v4] {\nhomes [v512]\nbb0:\n" BUSTER_B2_LOOP_START "  %30:v512 = load %0 align 1 alias 0\n  home_write %h0 = %30\n  br bb1\nbb1:\n"
          "  %6:i64 = phi2 %3, %7\n  %8:v512 = phi2 %5, %12\n  %12:v512 = vec.ter madd.f64 %8, %30, %h0 imm 0\n" BUSTER_B2_LOOP_END BUSTER_B2_LOOP_REST("%12"),
          1u, 1u, WF_VEC_MADDF64, 0u },
        { "one with a constant", BUSTER_B2_LOOP("  %30:v512 = load %0 align 1 alias 0\n  %31:v512 = fconst 1 2 3 4\n", "  %12:v512 = vec.ter madd.f64 %8, %30, %31 imm 0\n"), 1u, 1u, WF_VEC_MADDF64, 0u },
        { "a product by a constant whose other operands are needed again",
          "fn @once(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = load %0 align 1 alias 0\n  %2:v512 = load %0 align 1 alias 0\n  %3:v512 = fconst 1 2 3 4\n"
          "  %4:v512 = vec.ter madd.f64 %1, %3, %2 imm 0\n  store %0, %4 align 1 alias 0\n  store %0, %1 align 1 alias 0\n  store %0, %2 align 1 alias 0\n  ret\n}\n",
          0u, 7u, WF_VEC_MADDF64, 1u },
        { "a permute in a loop", BUSTER_B2_LOOP("  %30:v512 = load %0 align 1 alias 0\n  %31:v512 = fconst 1 2 3 4\n", "  %12:v512 = vec.ter perm2.d %8, %31, %30 imm 0\n"), 1u, 1u, WF_VEC_PERM2D, 0u },
        { "a permute of a constant and a variable by a constant in a loop", BUSTER_B2_LOOP("  %30:v512 = fconst 5 6 7 8\n  %31:v512 = fconst 1 2 3 4\n", "  %12:v512 = vec.ter perm2.d %30, %31, %8 imm 0\n"), 1u, 3u,
          WF_VEC_PERM2D, 1u },
        { "one behind which nothing needs the constants",
          "fn @once(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = load %0 align 1 alias 0\n  %2:v512 = fconst 5 6 7 8\n  %3:v512 = fconst 1 2 3 4\n"
          "  %4:v512 = vec.ter perm2.d %2, %3, %1 imm 0\n  store %0, %4 align 1 alias 0\n  ret\n}\n",
          0u, 5u, WF_VEC_PERM2D, 1u },
        { "one behind which both are needed",
          "fn @again(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = load %0 align 1 alias 0\n  %2:v512 = fconst 5 6 7 8\n  %3:v512 = fconst 1 2 3 4\n"
          "  %4:v512 = vec.ter perm2.d %2, %3, %1 imm 0\n  store %0, %4 align 1 alias 0\n  store %0, %2 align 1 alias 0\n  store %0, %3 align 1 alias 0\n  ret\n}\n",
          0u, 8u, WF_VEC_PERM2D, 1u },
    };
#undef BUSTER_B2_LOOP
#undef BUSTER_B2_LOOP_REST
#undef BUSTER_B2_LOOP_END
#undef BUSTER_B2_LOOP_LOADS
#undef BUSTER_B2_LOOP_START
    bool ok = true;
    for (uint32_t k = 0u; k < 12u; k += 1u)
    {
        // The second table is the only one that a loop's value can't be written over: a copy of the index is, and what comes out moves back.
        const uint32_t what = k < 6u ? WF_VEC_MADDF32 : WF_VEC_PERM2D;
        const uint32_t own = k / 2u % 3u;
        const bool table = k >= 10u;
        uint32_t word = 0u;
        const uint32_t count = b2_arith_turn(what, own, k % 2u != 0u, &word);
        if (count != (table ? 3u : 1u) || word != wf_ir_vec_pack(what, table ? 1u : own))
        {
            fprintf(stderr, "SELF-TEST FAIL [arithmetic]: a loop's %s whose operand %u is its own result, %s, takes %u operations a turn and writes over operand %u\n", wf_ir_vec_names[what], own,
                    k % 2u != 0u ? "a variable" : "a phi", count, wf_ir_vec_imm(word));
            ok = false;
        }
    }
    for (uint32_t k = 0u; k < sizeof(cases) / sizeof(cases[0]); k += 1u)
    {
        uint32_t word = 0u;
        const uint32_t count = b2_arith_operations(cases[k].ir, cases[k].block, &word);
        if (count != cases[k].operations || word != wf_ir_vec_pack(cases[k].what, cases[k].over))
        {
            fprintf(stderr, "SELF-TEST FAIL [arithmetic]: %s takes %u operations on vectors, not %u, and writes over operand %u, not %u\n", cases[k].name, count, cases[k].operations,
                    wf_ir_vec_imm(word), cases[k].over);
            ok = false;
        }
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: a loop's sum of products and a polynomial are one instruction a turn, and a permute by a constant copies it only if it is needed again\n");
    }
    return ok;
}

// How many operands of OUT name symbol SYM, and in *ADDRESSES how often its address goes into a register.
static uint32_t b2_names_symbol(const WfOptB2FuncOut* out, uint32_t sym, uint32_t* addresses)
{
    uint32_t operands = 0u;
    *addresses = 0u;
    for (uint32_t k = 0u; k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const bool named = (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u && pm->op != WF_MOP2_LEA_BLOCK && (uint32_t)pm->imm32 == sym;
        *addresses += named && pm->op == WF_MOP2_LEA_RIP ? 1u : 0u;
        operands += named && pm->op != WF_MOP2_LEA_RIP ? 1u : 0u;
    }
    return operands;
}

// The fill byte is also the encoding of a 64-byte copy from the frame.
// Both members have several readers. Only a shared computed goto keeps two LEAs.
static bool b2_run_frame_places(bool quiet)
{
    static const char ir[] =
        "extern fn @take(agg 64) -> void\nfn @places(ptr) -> void [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:ptr = alloca size 160 align 16\n"
        "  %2:i64 = iconst 3\n  %3:i64 = iconst 83\n  %4:i64 = iconst 64\n  %5:i8 = iconst 128\n"
        "  %6:ptr = ptradd %1, %2\n  memset %6, %5, %4\n"
        "  %8:ptr = ptradd %1, %3\n  memcpy %8, %6, %4\n  br bb1\nbb1:\n"
        "  memcpy %0, %8, %4\n  %12:agg = agg.load %8 size 64 align 1 alias 0\n  call @take(%12) abi 64:2\n  ret\n}\n"
        "fn @twice(ptr, i1) -> void [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i1 = param 1\n  %2:ptr = alloca size 96 align 16\n  %3:i64 = iconst 19\n  %4:ptr = ptradd %2, %3\n"
        "  store %0, %4 align 8 alias 0\n  %6:ptr = blockaddr bb1\n  %7:ptr = blockaddr bb2\n"
        "  %8:ptr = select %1, %6, %7\n  indirect_br %8 [bb1, bb2]\n"
        "bb1:\n  store %0, %4 align 8 alias 0\n  ret\nbb2:\n  ret\n}\n"
        "fn @dispatch(ptr, i1) -> void [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i1 = param 1\n  %2:ptr = alloca size 96 align 16\n  %3:i64 = iconst 19\n  %4:ptr = ptradd %2, %3\n"
        "  store %0, %4 align 8 alias 0\n  cond_br %1, bb1, bb2\nbb1:\n  store %0, %4 align 8 alias 0\n  br bb2\n"
        "bb2:\n  %9:ptr = blockaddr bb3\n  %10:ptr = blockaddr bb4\n"
        "  %11:ptr = select %1, %9, %10\n  indirect_br %11 [bb3, bb4]\nbb3:\n  ret\nbb4:\n  ret\n}\n";
    char why[256] = "out of memory";
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && s.mod.func_count == 3u &&
              wf_opt_verify_module(&s.scratch, &s.mod).ok && b2x_compile(&s.code, &s.mod);
    const char* const reason = ok ? "unexpected frame addresses" : why;
    uint32_t copies = 0u;
    uint32_t addresses = 0u;
    uint32_t separate = 0u;
    int32_t first = 0;
    for (uint32_t f = 0u; ok && f < s.mod.func_count; f += 1u)
    {
        const WfOptB2FuncOut* const out = &s.code.outs[f];
        for (uint32_t j = 0u; ok && j < out->pmop_count; j += 1u)
        {
            const WfOptPhysMop m = out->pmops[j];
            const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
            if (m.op == WF_MOP2_FILL)
            {
                first = m.disp;
                ok = frame && m.cc_scale == 128u && m.imm32 == 64 && first < 0;
            }
            else if (f == 0u && m.op == WF_MOP2_COPY)
            {
                const bool outgoing = copies == 2u;
                ok = first < 0 && m.cc_scale == (outgoing ? 129u : 128u) && m.imm32 == first + (copies == 0u ? 0 : 80) &&
                     (copies == 0u ? frame && m.disp == first + 80 : !frame && m.disp == 0);
                copies += 1u;
            }
            else if (f == 2u && (m.op == WF_MOP2_LEA_FRAME || m.op == WF_MOP2_LEA_SIB))
            {
                ok = separate == 0u ? m.op == WF_MOP2_LEA_FRAME && frame && ((uint32_t)m.disp & 15u) == 0u
                                    : m.op == WF_MOP2_LEA_SIB && !frame && m.disp == 19;
                separate += 1u;
            }
            else if (m.op == WF_MOP2_LEA_FRAME || m.op == WF_MOP2_LEA_SIB)
            {
                ok = f == 1u && m.op == WF_MOP2_LEA_FRAME && frame && m.disp < 0 && ((uint32_t)m.disp & 15u) == 3u;
                addresses += 1u;
            }
        }
    }
    // At every site, move each frame operand by eight bytes and check the original again.
    ok = ok && copies == 3u && addresses == 1u && separate == 2u &&
         b2_run_faults(&s.mod, &s.code.soa, &s.code.work, &s.scratch, NULL, false, true, true);
    b2x_free(&s.code);
    wf_opt_ir_arena_destroy(&s.scratch);
    wf_opt_mod_destroy(&s.mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [frame places]: %s, %u copies, %u addresses, %u separate, first displacement %d\n", reason, copies, addresses, separate, first);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: a fill and both places of a copy in the frame, and one address for two uses\n");
    }
    return ok;
}

// Whether ACCESS at BY bytes from a local of 16 bytes, in a function that needs SAVED registers across a call, reaches that place:
// from rbp if it FOLDS and that takes 32 bits however many registers are saved, else from a register (#6565).
static bool b2_reaches(const char* access, bool folds, int32_t by, uint32_t saved, char* why, size_t room)
{
    char ir[2048];
    int at = snprintf(ir, sizeof(ir),
                      "extern fn @other() -> void\nfn @far(i64, i64, i64, i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n"
                      "  %%3:i64 = param 3\n  %%4:i64 = param 4\n  %%5:ptr = alloca size 16 align 16\n  %%6:i64 = iconst 0x%llx\n  %%7:i32 = trunc %%0\n  %%8:ptr = ptradd %%5, %%6\n"
                      "%s  %%30:i64 = sext %%20\n%s",
                      (unsigned long long)(int64_t)by, access, saved != 0u ? "  call @other()\n" : "");
    for (uint32_t k = 0u; k < saved; k += 1u)
    {
        at += snprintf(ir + at, sizeof(ir) - (size_t)at, "  %%%u:i64 = add %%%u, %%%u\n", 31u + k, 30u + k, k);
    }
    at += snprintf(ir + at, sizeof(ir) - (size_t)at, "  ret %%%u\n}\n", 30u + saved);
    B2xSuite s;
    WfOptEmitOut emit;
    const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, (size_t)at, &emit);
    const uint32_t bias = b2 != NULL ? (8u * wf_b2_pushes(b2->callee_saved_mask) + 15u) & ~15u : 0u;
    const bool near = folds && (int64_t)by - 16 >= (int64_t)INT32_MIN + 48;
    const int32_t want = near ? by - 16 - (int32_t)bias : by;
    uint32_t far = 0u;
    bool ok = b2 != NULL && (saved == 0u ? bias == 0u : saved < 5u || bias == 48u);
    for (uint32_t i = 0u; ok && i < emit.op_count; i += 1u)
    {
        const WfOptPhysMop m = emit.ops[i];
        const bool memory = (m.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u || m.op == WF_MOP2_LEA_SIB;
        const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
        const bool wrapped = m.disp > INT32_MAX / 2;
        far += memory && m.disp < INT32_MIN / 2 ? 1u : 0u;
        ok = !memory || (!wrapped && (m.disp >= INT32_MIN / 2 || (frame == near && m.disp == want)));
    }
    ok = ok && far != 0u;
    WfOptB2VerifyErr err = {
        .ok = true,
    };
    const bool opened = b2 != NULL && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20);
    const bool accepted = opened && b2x_accepted(&s, s.mod.func_count - 1u, &err);
    if (!ok || !accepted)
    {
        snprintf(why, room, "%d bytes from a local, %u registers saved, %u far accesses: %s\n%s", by, saved, far, opened && !accepted ? err.msg : "another place", access);
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&s.scratch);
    }
    b2_mask_close(&s);
    return ok && accepted;
}

static bool b2_run_far_places(bool quiet)
{
    // Each leaves its result in %20. An address with two readers, or a copy's, has a register anyway.
    static const struct
    {
        const char* rows;
        bool folds;
    } accesses[] = {
        { "  %20:i32 = load %8 align 1 alias 0\n", true },
        { "  store %8, %7 align 1 alias 0\n  %20:i32 = not %7\n", true },
        { "  %9:i32 = iconst 77\n  store %8, %9 align 1 alias 0\n  %20:i32 = not %7\n", true },
        { "  %9:i32 = load %8 align 1 alias 0\n  %20:i32 = xor %7, %9\n", true },
        { "  %9:i32 = load %8 align 1 alias 0\n  %10:i32 = add %9, %7\n  store %8, %10 align 1 alias 0\n  %20:i32 = not %7\n", false },
        { "  %9:i64 = iconst 16\n  memcpy %8, %5, %9\n  %20:i32 = not %7\n", false },
    };
    // From INT32_MIN on. The local is 16 bytes below the frame's top, which is up to 48 below rbp.
    static const int32_t from[] = { 0, 1, 15, 16, 17, 31, 32, 48, 63, 64, 65, 80 };
    static const uint32_t saved[] = { 0u, 1u, 5u };
    char why[512] = "";
    bool ok = true;
    uint32_t count = 0u;
    for (uint32_t a = 0u; a < sizeof(accesses) / sizeof(accesses[0]); a += 1u)
    {
        for (uint32_t d = 0u; d < sizeof(from) / sizeof(from[0]); d += 1u)
        {
            for (uint32_t r = 0u; ok && r < sizeof(saved) / sizeof(saved[0]); r += 1u)
            {
                ok = b2_reaches(accesses[a].rows, accesses[a].folds, INT32_MIN + from[d], saved[r], why, sizeof(why));
                count += 1u;
            }
        }
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [far places]: %s", why);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: %u accesses 2^31 bytes from a local, from rbp only where it reaches\n", count);
    }
    return ok;
}

// Rewrites every frame displacement in OUT belonging to one of the N allocas in OLD_OFF to NEW_OFF
// (keeping interior addends intact, including COPY's frame-source displacement in aux).
static void b2_remap_frame_ops(const WfOptB2FuncOut* out, const uint32_t* old_off, const uint32_t* new_off,
                               const uint32_t* sizes, uint32_t n)
{
    for (uint32_t i = 0u; i < out->vmop_count; i += 1u)
    {
        WfOptMop* const m = &out->vmops[i];
        if ((m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u)
        {
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const int64_t delta = (int64_t)m->disp + (int64_t)old_off[k];
                if (delta >= 0 && delta < (int64_t)sizes[k])
                {
                    m->disp = (int32_t)(delta - (int64_t)new_off[k]);
                    break;
                }
            }
        }
        if (m->op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(m->cc_scale) != 0u)
        {
            const int32_t src_d = (int32_t)m->aux;
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const int64_t delta = (int64_t)src_d + (int64_t)old_off[k];
                if (delta >= 0 && delta < (int64_t)sizes[k])
                {
                    m->aux = (uint32_t)(int32_t)(delta - (int64_t)new_off[k]);
                    break;
                }
            }
        }
    }
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        WfOptPhysMop* const ops = pass == 0u ? out->pmops : out->edge_mops;
        const uint32_t cnt = pass == 0u ? out->pmop_count : out->edge_mop_count;
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            WfOptPhysMop* const pm = &ops[i];
            if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && pm->op != WF_MOP2_SPILL_STORE && pm->op != WF_MOP2_RELOAD_LOAD &&
                (pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) == 0u)
            {
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    const int64_t delta = (int64_t)pm->disp + (int64_t)old_off[k];
                    if (delta >= 0 && delta < (int64_t)sizes[k])
                    {
                        pm->disp = (int32_t)(delta - (int64_t)new_off[k]);
                        break;
                    }
                }
            }
            if (pm->op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(pm->cc_scale) != 0u)
            {
                const int32_t src_d = pm->imm32;
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    const int64_t delta = (int64_t)src_d + (int64_t)old_off[k];
                    if (delta >= 0 && delta < (int64_t)sizes[k])
                    {
                        pm->imm32 = (int32_t)(delta - (int64_t)new_off[k]);
                        break;
                    }
                }
            }
        }
    }
}

// Verifies OUT against MATCH and RA independently, expecting WANT_OK and (when false) MSG_SUB in err.msg.
static bool b2_check_frame_verdict(WfOptIrArena* scratch, const WfOptFunc* fn, const WfOptB2FuncOut* out,
                                   bool want_ok, const char* msg_sub, bool check_ra, const char* label,
                                   char* why, size_t room)
{
    WfOptB2VerifyErr em = {
        .ok = true,
    };
    WfOptB2VerifyErr er = {
        .ok = true,
    };
    const bool m_ok = wf_b2_verify_match(scratch, fn, 0u, out, &em);
    const bool r_ok = !check_ra || wf_b2_verify_ra(scratch, fn, 0u, out, &er);
    bool ok = (m_ok == want_ok) && (!check_ra || r_ok == want_ok);
    if (ok && !want_ok && msg_sub != NULL)
    {
        ok = strstr(em.msg, msg_sub) != NULL && (!check_ra || strstr(er.msg, msg_sub) != NULL);
    }
    if (!ok)
    {
        snprintf(why, room, "%s: match=%d (%s), ra=%d (%s), wanted ok=%d sub='%s'", label, m_ok ? 1 : 0, em.msg,
                 r_ok ? 1 : 0, er.msg, want_ok ? 1 : 0, msg_sub != NULL ? msg_sub : "");
    }
    return ok;
}

// Compiles single-function IR with optional UNSHARED_SLOTS, runs full verification, and checks live static alloca
// offsets against WANT_OFF (when non-NULL) and WANT_BYTES (when nonzero).
static bool b2_frame_case(const char* label, const char* ir, size_t ir_len, bool unshared_slots,
                          const uint32_t* want_off, uint32_t want_n, uint32_t want_bytes, char* why, size_t room)
{
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    char pwhy[256] = "out of memory";
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, ir_len, &s.mod, pwhy, sizeof(pwhy)) && wf_opt_verify_module(&s.scratch, &s.mod).ok;
    if (ok)
    {
        s.code.soa_ok = wf_b2_soa_build_from_mod(&s.mod, &s.code.soa, UINT64_C(32) << 20);
        s.code.work_ok = s.code.soa_ok && wf_b2_work_init(&s.code.work, UINT64_C(32) << 20);
        s.code.work.syms = s.mod.syms;
        s.code.work.unshared_slots = unshared_slots;
        ok = s.code.work_ok;
    }
    WfOptB2FuncOut out;
    memset(&out, 0, sizeof(out));
    if (ok)
    {
        ok = wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &out);
    }
    WfOptB2VerifyErr err = {
        .ok = true,
    };
    if (ok)
    {
        const WfOptFunc* const fn = &s.mod.funcs[0];
        ok = wf_b2_verify_live_dce(&s.scratch, fn, 0u, &out, &err) &&
             wf_b2_verify_match(&s.scratch, fn, 0u, &out, &err) &&
             wf_b2_verify_ra(&s.scratch, fn, 0u, &out, &err);
        if (!ok)
        {
            snprintf(why, room, "%s: verifier rejected (%s): %s", label, err.stage, err.msg);
        }
        else if (want_bytes != 0u && out.static_alloca_bytes != want_bytes)
        {
            snprintf(why, room, "%s: static_alloca_bytes=%u expected %u", label, out.static_alloca_bytes, want_bytes);
            ok = false;
        }
        else if (want_off != NULL)
        {
            uint32_t seen = 0u;
            for (uint32_t i = 0u; i < fn->inst_count && ok; i += 1u)
            {
                if (fn->insts[i].op == WF_IR_OP_ALLOCA && fn->insts[i].op0 == BUSTER_WF_IR_VAL_NONE &&
                    wf_b2_bit_get(out.live_bits, i))
                {
                    if (seen < want_n && out.alloca_off[i] != want_off[seen])
                    {
                        snprintf(why, room, "%s: alloca #%u (row %u) off=%u expected %u", label, seen, i,
                                 out.alloca_off[i], want_off[seen]);
                        ok = false;
                    }
                    seen += 1u;
                }
            }
            if (ok && seen < want_n)
            {
                snprintf(why, room, "%s: saw only %u live static allocas, expected at least %u", label, seen, want_n);
                ok = false;
            }
        }
    }
    else
    {
        snprintf(why, room, "%s: setup/parse/B2 failed: %s", label, pwhy);
    }
    b2x_free(&s.code);
    wf_opt_ir_arena_destroy(&s.scratch);
    wf_opt_mod_destroy(&s.mod);
    return ok;
}

// Tests #6314 bounded static-local ranking (thresholds, density/ties, zero-size, >128B, 256-row window,
// growth rejection, gap preservation, skip conditions) and proves b2_verify.c checks the published frame map
// independently (accepts a legal alternate layout; refuses overlap, rounded-tail overlap, misalignment,
// out-of-range, NULL map, synthetic-object collision, and operand mismatches even when MOPs match the bad map).
static bool b2_run_frame_placement(bool quiet)
{
    char why[512] = "";
    bool ok = true;

    // 1. Small count (< 6 live static rows, > 80 B): stays strictly in IR order.
    {
        static const char ir[] =
            "fn @small_cnt(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 160 align 16\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 8 align 8\n"
            "  store %1, %0 align 8 alias 0\n  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  store %5, %0 align 8 alias 0\n"
            "  %6:i64 = load %5 align 8 alias 0\n  %7:i64 = load %5 align 8 alias 0\n  %8:i64 = load %5 align 8 alias 0\n"
            "  %9:i64 = load %1 align 8 alias 0\n  %10:i64 = add %6, %7\n  %11:i64 = add %10, %8\n  %12:i64 = xor %11, %9\n"
            "  ret %12\n}\n";
        static const uint32_t want[] = {
            160u,
            168u,
            176u,
            184u,
            192u,
        };
        ok = ok && b2_frame_case("small_cnt", ir, sizeof(ir) - 1u, false, want, 5u, 192u, why, sizeof(why));
    }

    // 2. Small frame (== 80 B, >= 6 live static rows): stays strictly in IR order.
    {
        static const char ir[] =
            "fn @small_bytes(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 8 align 8\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 8 align 8\n  %6:ptr = alloca size 8 align 8\n"
            "  %7:ptr = alloca size 8 align 8\n  %8:ptr = alloca size 8 align 8\n  %9:ptr = alloca size 8 align 8\n"
            "  %10:ptr = alloca size 8 align 8\n"
            "  store %1, %0 align 8 alias 0\n  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n"
            "  store %7, %0 align 8 alias 0\n  store %8, %0 align 8 alias 0\n  store %9, %0 align 8 alias 0\n"
            "  store %10, %0 align 8 alias 0\n"
            "  %11:i64 = load %10 align 8 alias 0\n  %12:i64 = load %10 align 8 alias 0\n  %13:i64 = load %10 align 8 alias 0\n"
            "  %14:i64 = add %11, %12\n  %15:i64 = add %14, %13\n  ret %15\n}\n";
        static const uint32_t want[] = {
            8u,
            16u,
            24u,
            32u,
            40u,
            48u,
            56u,
            64u,
            72u,
            80u,
        };
        ok = ok && b2_frame_case("small_bytes", ir, sizeof(ir) - 1u, false, want, 10u, 80u, why, sizeof(why));
    }

    // 3. Eligible frame: 160B cold local first, then zero-size, tie pair, hot 8B, hot 16B, oversized 129B.
    // Uses: a0(160B)=1(score 0), a1(0B->8B)=2(512), a2(8B)=2(512, loses tie to a1), a3(16B)=5(640),
    // a4(8B)=4(1024), a5(129B)=10(u=17->score 0).
    // Winner order: a4(8), a3(16->32), a1(8->40), a2(8->48); rest in IR order: a0(160->208), a5(129->344).
    // Original order: a0(160), a1(168), a2(176), a3(192), a4(200), a5(336). Wait: align a0=16, a3=16, a5=8 ->
    // orig: a0=160, a1=168, a2=176, a3=192, a4=200, a5=336 (old_prefix_end=336).
    // If a3 has align=8: orig a0=160, a1=168, a2=176, a3=192, a4=200, a5=336; new a4=8, a3=24, a1=32, a2=40, a0=208, a5=344 > 336!
    // Use align 8 on a0..a5 -> orig: 160, 168, 176, 192, 200, 336; new: a4=8, a3=24, a1=32, a2=40, a0=200, a5=336 (fits exactly!).
    {
        static const char ir[] =
            "fn @rank_rules(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 160 align 8\n"
            "  %2:ptr = alloca size 0 align 8\n"
            "  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 16 align 8\n"
            "  %5:ptr = alloca size 8 align 8\n"
            "  %6:ptr = alloca size 129 align 8\n"
            "  store %1, %0 align 8 alias 0\n"
            "  %7:i64 = ptrtoint %2\n  %8:i64 = ptrtoint %2\n"
            "  store %3, %0 align 8 alias 0\n  %9:i64 = load %3 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  %10:i64 = load %4 align 8 alias 0\n  %11:i64 = load %4 align 8 alias 0\n"
            "  %12:i64 = load %4 align 8 alias 0\n  %13:i64 = load %4 align 8 alias 0\n"
            "  store %5, %0 align 8 alias 0\n  %14:i64 = load %5 align 8 alias 0\n  %15:i64 = load %5 align 8 alias 0\n"
            "  %16:i64 = load %5 align 8 alias 0\n"
            "  store %6, %0 align 8 alias 0\n  %17:i64 = load %6 align 8 alias 0\n  %18:i64 = load %6 align 8 alias 0\n"
            "  %19:i64 = load %6 align 8 alias 0\n  %20:i64 = load %6 align 8 alias 0\n  %21:i64 = load %6 align 8 alias 0\n"
            "  %22:i64 = add %7, %8\n  %23:i64 = add %22, %9\n  %24:i64 = add %23, %10\n  %25:i64 = add %24, %11\n"
            "  %26:i64 = add %25, %12\n  %27:i64 = add %26, %13\n  %28:i64 = add %27, %14\n  %29:i64 = add %28, %15\n"
            "  %30:i64 = add %29, %16\n  %31:i64 = add %30, %17\n  %32:i64 = add %31, %18\n  %33:i64 = add %32, %19\n"
            "  %34:i64 = add %33, %20\n  %35:i64 = add %34, %21\n  ret %35\n}\n";
        // a4(u=1, uses=4, 1024)->8; a3(u=2, uses=5, 640)->24; a1(u=1, uses=2, 512)->32; a2(u=1, uses=2, 512)->40;
        // remaining: a0(160)->200; a5(129->136)->336.
        static const uint32_t want[] = {
            200u,
            32u,
            40u,
            24u,
            8u,
            336u,
        };
        ok = ok && b2_frame_case("rank_rules", ir, sizeof(ir) - 1u, false, want, 6u, 336u, why, sizeof(why));
    }

    // 4. Growth rejection (align 16 padding pushes cursor > old_prefix_end -> original order kept).
    {
        static const char ir[] =
            "fn @growth_reject(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 16 align 16\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 16 align 16\n  %5:ptr = alloca size 16 align 16\n  %6:ptr = alloca size 64 align 16\n"
            "  %7:ptr = alloca size 160 align 16\n"
            "  store %1, %0 align 8 alias 0\n  %10:i64 = load %1 align 8 alias 0\n  %11:i64 = load %1 align 8 alias 0\n"
            "  %12:i64 = load %1 align 8 alias 0\n  %13:i64 = load %1 align 8 alias 0\n"
            "  store %2, %0 align 8 alias 0\n  %14:i64 = load %2 align 8 alias 0\n  %15:i64 = load %2 align 8 alias 0\n"
            "  %16:i64 = load %2 align 8 alias 0\n  %17:i64 = load %2 align 8 alias 0\n  %18:i64 = load %2 align 8 alias 0\n"
            "  store %3, %0 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  %19:i64 = load %4 align 8 alias 0\n  %20:i64 = load %4 align 8 alias 0\n"
            "  %21:i64 = load %4 align 8 alias 0\n  %22:i64 = load %4 align 8 alias 0\n"
            "  store %5, %0 align 8 alias 0\n  %23:i64 = load %5 align 8 alias 0\n  %24:i64 = load %5 align 8 alias 0\n"
            "  %25:i64 = load %5 align 8 alias 0\n  %26:i64 = load %5 align 8 alias 0\n"
            "  store %6, %0 align 8 alias 0\n  %27:i64 = load %6 align 8 alias 0\n  %28:i64 = load %6 align 8 alias 0\n"
            "  %29:i64 = load %6 align 8 alias 0\n  %30:i64 = load %6 align 8 alias 0\n  %31:i64 = load %6 align 8 alias 0\n"
            "  %32:i64 = load %6 align 8 alias 0\n  %33:i64 = load %6 align 8 alias 0\n  %34:i64 = load %6 align 8 alias 0\n"
            "  %35:i64 = load %6 align 8 alias 0\n"
            "  store %7, %0 align 8 alias 0\n"
            "  %40:i64 = add %10, %11\n  %41:i64 = add %40, %12\n  %42:i64 = add %41, %13\n  %43:i64 = add %42, %14\n"
            "  %44:i64 = add %43, %15\n  %45:i64 = add %44, %16\n  %46:i64 = add %45, %17\n  %47:i64 = add %46, %18\n"
            "  %48:i64 = add %47, %19\n  %49:i64 = add %48, %20\n  %50:i64 = add %49, %21\n  %51:i64 = add %50, %22\n"
            "  %52:i64 = add %51, %23\n  %53:i64 = add %52, %24\n  %54:i64 = add %53, %25\n  %55:i64 = add %54, %26\n"
            "  %56:i64 = add %55, %27\n  %57:i64 = add %56, %28\n  %58:i64 = add %57, %29\n  %59:i64 = add %58, %30\n"
            "  %60:i64 = add %59, %31\n  %61:i64 = add %60, %32\n  %62:i64 = add %61, %33\n  %63:i64 = add %62, %34\n"
            "  %64:i64 = add %63, %35\n  ret %64\n}\n";
        static const uint32_t want[] = {
            16u,
            24u,
            32u,
            48u,
            64u,
            128u,
            288u,
        };
        ok = ok && b2_frame_case("growth_reject", ir, sizeof(ir) - 1u, false, want, 7u, 288u, why, sizeof(why));
    }

    // 5. Gap preservation: reordered static locals pack tighter (288 < 304), old static_alloca_bytes (304) stays intact.
    {
        static const char ir[] =
            "fn @gap_keep(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 8 align 8\n  %2:ptr = alloca size 16 align 16\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 16 align 16\n  %5:ptr = alloca size 16 align 16\n  %6:ptr = alloca size 64 align 16\n"
            "  %7:ptr = alloca size 160 align 16\n"
            "  store %1, %0 align 8 alias 0\n  %10:i64 = load %1 align 8 alias 0\n  %11:i64 = load %1 align 8 alias 0\n"
            "  store %2, %0 align 8 alias 0\n"
            "  store %3, %0 align 8 alias 0\n  %12:i64 = load %3 align 8 alias 0\n  %13:i64 = load %3 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n"
            "  store %7, %0 align 8 alias 0\n"
            "  %14:i64 = add %10, %11\n  %15:i64 = add %14, %12\n  %16:i64 = add %15, %13\n  ret %16\n}\n";
        // orig: 8, 32, 40, 64, 80, 144, 304. Winners: a1(768)->8, a3(768)->16, a2(128)->32, a4(128)->48, a5(128)->64, a6(32)->128.
        // Rest: a7(160)->288 <= 304, so static_alloca_bytes stays 304!
        static const uint32_t want[] = {
            8u,
            32u,
            16u,
            48u,
            64u,
            128u,
            288u,
        };
        ok = ok && b2_frame_case("gap_keep", ir, sizeof(ir) - 1u, false, want, 7u, 304u, why, sizeof(why));
    }

    // 6. Skip conditions: unshared_slots (setjmp), dynamic alloca, over-aligned raw IR (>16B), indirect_br.
    {
        static const char ir_base[] =
            "fn @skip_unshared(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 160 align 16\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 8 align 8\n  %6:ptr = alloca size 8 align 8\n"
            "  store %1, %0 align 8 alias 0\n  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n"
            "  %7:i64 = load %6 align 8 alias 0\n  %8:i64 = load %6 align 8 alias 0\n  %9:i64 = add %7, %8\n  ret %9\n}\n";
        static const uint32_t orig6[] = {
            160u,
            168u,
            176u,
            184u,
            192u,
            200u,
        };
        ok = ok && b2_frame_case("skip_unshared", ir_base, sizeof(ir_base) - 1u, true, orig6, 6u, 200u, why, sizeof(why));

        static const char ir_dyn[] =
            "fn @skip_dyn(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i64 = iconst 32\n  %2:ptr = alloca dyn %1 size 0 align 16\n"
            "  %3:ptr = alloca size 160 align 16\n  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 8 align 8\n"
            "  %6:ptr = alloca size 8 align 8\n  %7:ptr = alloca size 8 align 8\n  %8:ptr = alloca size 8 align 8\n"
            "  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n  store %4, %0 align 8 alias 0\n"
            "  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n  store %7, %0 align 8 alias 0\n"
            "  store %8, %0 align 8 alias 0\n  %9:i64 = load %8 align 8 alias 0\n  %10:i64 = load %8 align 8 alias 0\n"
            "  %11:i64 = add %9, %10\n  ret %11\n}\n";
        ok = ok && b2_frame_case("skip_dyn", ir_dyn, sizeof(ir_dyn) - 1u, false, orig6, 6u, 200u, why, sizeof(why));

        static const char ir_align[] =
            "fn @skip_align(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 160 align 32\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 8 align 8\n  %6:ptr = alloca size 8 align 8\n"
            "  store %1, %0 align 8 alias 0\n  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n"
            "  store %4, %0 align 8 alias 0\n  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n"
            "  %7:i64 = load %6 align 8 alias 0\n  %8:i64 = load %6 align 8 alias 0\n  %9:i64 = add %7, %8\n  ret %9\n}\n";
        ok = ok && b2_frame_case("skip_align", ir_align, sizeof(ir_align) - 1u, false, orig6, 6u, 200u, why, sizeof(why));

        static const char ir_ibr[] =
            "fn @skip_ibr(i64, i1) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i1 = param 1\n"
            "  %2:ptr = alloca size 160 align 16\n  %3:ptr = alloca size 8 align 8\n  %4:ptr = alloca size 8 align 8\n"
            "  %5:ptr = alloca size 8 align 8\n  %6:ptr = alloca size 8 align 8\n  %7:ptr = alloca size 8 align 8\n"
            "  store %2, %0 align 8 alias 0\n  store %3, %0 align 8 alias 0\n  store %4, %0 align 8 alias 0\n"
            "  store %5, %0 align 8 alias 0\n  store %6, %0 align 8 alias 0\n  store %7, %0 align 8 alias 0\n"
            "  %8:i64 = load %7 align 8 alias 0\n  %9:i64 = load %7 align 8 alias 0\n  %10:i64 = add %8, %9\n"
            "  %11:ptr = blockaddr bb1\n  %12:ptr = blockaddr bb2\n  %13:ptr = select %1, %11, %12\n"
            "  indirect_br %13 [bb1, bb2]\nbb1:\n  ret %10\nbb2:\n  ret %0\n}\n";
        ok = ok && b2_frame_case("skip_ibr", ir_ibr, sizeof(ir_ibr) - 1u, false, orig6, 6u, 200u, why, sizeof(why));
    }

    // 7. 256-row window: 270 live static allocas. Row 0 is 160B cold, row 255 is hot (inside window),
    // rows 256..269 are even hotter (outside window) and must keep their exact original depths.
    if (ok)
    {
        char* const buf = (char*)malloc(65536u);
        uint32_t want[270];
        if (buf == NULL)
        {
            snprintf(why, sizeof(why), "window_256: OOM");
            ok = false;
        }
        else
        {
            int pos = snprintf(buf, 65536u, "fn @win270(i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n");
            for (uint32_t i = 0u; i < 270u; i += 1u)
            {
                pos += snprintf(buf + pos, 65536u - (size_t)pos, "  %%%u:ptr = alloca size %u align 8\n", 1u + i,
                                i == 0u ? 160u : 8u);
            }
            for (uint32_t i = 0u; i < 270u; i += 1u)
            {
                pos += snprintf(buf + pos, 65536u - (size_t)pos, "  store %%%u, %%0 align 8 alias 0\n", 1u + i);
            }
            // Give row 255 (inst 256) 4 extra loads, and row 256 (inst 257) 8 extra loads.
            uint32_t acc = 0u;
            uint32_t next_id = 600u;
            for (uint32_t r = 0u; r < 4u; r += 1u)
            {
                pos += snprintf(buf + pos, 65536u - (size_t)pos, "  %%%u:i64 = load %%256 align 8 alias 0\n  %%%u:i64 = add %%%u, %%%u\n",
                                next_id, next_id + 1u, acc, next_id);
                acc = next_id + 1u;
                next_id += 2u;
            }
            for (uint32_t r = 0u; r < 8u; r += 1u)
            {
                pos += snprintf(buf + pos, 65536u - (size_t)pos, "  %%%u:i64 = load %%257 align 8 alias 0\n  %%%u:i64 = add %%%u, %%%u\n",
                                next_id, next_id + 1u, acc, next_id);
                acc = next_id + 1u;
                next_id += 2u;
            }
            pos += snprintf(buf + pos, 65536u - (size_t)pos, "  ret %%%u\n}\n", acc);
            // Winner 0: row 255 (8B, uses=5 -> depth 8). Next 15 winners (rows 1..15, uses=1, tie by IR order -> depths 16..128).
            // Remaining in window: row 0 (160B -> 288), rows 16..254 (8B each -> 296..2200).
            // Rows 256..269 keep original depths: 2208..2312!
            want[0] = 288u;
            for (uint32_t i = 1u; i <= 15u; i += 1u)
            {
                want[i] = (i + 1u) * 8u;
            }
            for (uint32_t i = 16u; i <= 254u; i += 1u)
            {
                want[i] = 288u + (i - 15u) * 8u;
            }
            want[255] = 8u;
            for (uint32_t i = 256u; i < 270u; i += 1u)
            {
                want[i] = 160u + i * 8u;
            }
            ok = b2_frame_case("window_256", buf, (size_t)pos, false, want, 270u, 160u + 269u * 8u, why, sizeof(why));
            free(buf);
        }
    }

    // 8. Independent checker proof: legal alternate layout accepted; planted wrong placements refused by their own rules
    // EVEN WHEN every MOP is rewritten to match the planted map.
    if (ok)
    {
        static const char ir[] =
            "fn @check_map(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:ptr = alloca size 16 align 16\n"
            "  %2:ptr = alloca size 9 align 8\n"
            "  %3:ptr = alloca size 8 align 8\n"
            "  %4:ptr = alloca size 160 align 16\n"
            "  store %1, %0 align 8 alias 0\n"
            "  store %2, %0 align 8 alias 0\n"
            "  store %3, %0 align 8 alias 0\n"
            "  %5:i64 = iconst 8\n  %6:ptr = ptradd %4, %5\n  store %6, %0 align 8 alias 0\n"
            "  memcpy %3, %6, %5\n"
            "  %7:agg = agg.load %1 size 16 align 8 alias 0\n"
            "  store %2, %0 align 8 alias 0\n"
            "  agg.store %4, %7 size 16 align 8 alias 0\n"
            "  %8:i64 = load %3 align 8 alias 0\n  %9:i64 = load %2 align 8 alias 0\n"
            "  %10:i64 = add %8, %9\n  ret %10\n}\n";
        B2xSuite s;
        memset(&s, 0, sizeof(s));
        char pwhy[256] = "out of memory";
        ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
             wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, pwhy, sizeof(pwhy)) &&
             wf_opt_verify_module(&s.scratch, &s.mod).ok && b2x_compile(&s.code, &s.mod);
        if (!ok)
        {
            snprintf(why, sizeof(why), "check_map setup failed: %s", pwhy);
        }
        else
        {
            const WfOptFunc* const fn = &s.mod.funcs[0];
            WfOptB2FuncOut* const base = &s.code.outs[0];
            // Original static allocas: row 1 (16B a16 -> 16), row 2 (9B a8 -> 32), row 3 (8B a8 -> 40), row 4 (160B a16 -> 208).
            // Plus 16B synthetic agg.load copy at 224 (static_alloca_bytes == 224).
            const uint32_t rows[4] = {
                1u,
                2u,
                3u,
                4u,
            };
            const uint32_t sizes[4] = {
                16u,
                9u,
                8u,
                160u,
            };
            const uint32_t orig_off[4] = {
                base->alloca_off[1],
                base->alloca_off[2],
                base->alloca_off[3],
                base->alloca_off[4],
            };
            // Save pristine vmops/pmops/edge_mops/alloca_off to restore between mutations.
            WfOptMop* const vm_bak = (WfOptMop*)malloc((size_t)base->vmop_count * sizeof(WfOptMop));
            WfOptPhysMop* const pm_bak = (WfOptPhysMop*)malloc((size_t)base->pmop_count * sizeof(WfOptPhysMop));
            WfOptPhysMop* const em_bak =
                base->edge_mop_count != 0u ? (WfOptPhysMop*)malloc((size_t)base->edge_mop_count * sizeof(WfOptPhysMop)) : NULL;
            uint32_t* const off_bak = (uint32_t*)malloc((size_t)fn->inst_count * sizeof(uint32_t));
            const uint32_t bytes_bak = base->static_alloca_bytes;
            ok = vm_bak != NULL && pm_bak != NULL && off_bak != NULL && (base->edge_mop_count == 0u || em_bak != NULL);
            if (ok)
            {
                memcpy(vm_bak, base->vmops, (size_t)base->vmop_count * sizeof(WfOptMop));
                memcpy(pm_bak, base->pmops, (size_t)base->pmop_count * sizeof(WfOptPhysMop));
                if (em_bak != NULL)
                {
                    memcpy(em_bak, base->edge_mops, (size_t)base->edge_mop_count * sizeof(WfOptPhysMop));
                }
                memcpy(off_bak, base->alloca_off, (size_t)fn->inst_count * sizeof(uint32_t));

                // 8a. Legal alternate layout (not IR order, not ranked): a3@8, a2@24(9B->[8,24)), a1@48(16B->[32,48)), a4@208(160B->[48,208)).
                const struct
                {
                    const char* name;
                    uint32_t off[4];
                    bool want_ok;
                    bool check_ra;
                    const char* msg;
                } maps[] = {
                    { "legal_alt", { 48u, 24u, 8u, 208u }, true, true, NULL },
                    { "direct_overlap", { 16u, 32u, 16u, 208u }, false, true, "static allocas overlap in frame" },
                    // Rounded-tail overlap: a2 is 9B (rounded 16B) at 24 -> [8,24), a3 is 8B at 16 -> [8,16).
                    { "rounded_tail_overlap", { 48u, 24u, 16u, 208u }, false, true, "static allocas overlap in frame" },
                    { "misaligned_8", { 16u, 32u, 44u, 208u }, false, true, "static alloca misaligned in frame" },
                    { "misaligned_16", { 24u, 40u, 48u, 208u }, false, true, "static alloca misaligned in frame" },
                    { "crosses_rbp", { 8u, 32u, 40u, 208u }, false, true, "static alloca outside frame" },
                    { "zero_depth", { 16u, 32u, 0u, 208u }, false, true, "static alloca outside frame" },
                    { "past_frame", { 16u, 32u, 40u, bytes_bak + 16u }, false, true, "static alloca outside frame" },
                    // Invades synthetic agg.load copy at [208, 224) (still <= static_alloca_bytes == 224, non-overlapping with other statics).
                    { "hits_synthetic", { 16u, 32u, 224u, 208u }, false, false, "selected operations do not compute their IR row" },
                };
                for (uint32_t t = 0u; t < sizeof(maps) / sizeof(maps[0]) && ok; t += 1u)
                {
                    memcpy(base->vmops, vm_bak, (size_t)base->vmop_count * sizeof(WfOptMop));
                    memcpy(base->pmops, pm_bak, (size_t)base->pmop_count * sizeof(WfOptPhysMop));
                    if (em_bak != NULL)
                    {
                        memcpy(base->edge_mops, em_bak, (size_t)base->edge_mop_count * sizeof(WfOptPhysMop));
                    }
                    memcpy(base->alloca_off, off_bak, (size_t)fn->inst_count * sizeof(uint32_t));
                    for (uint32_t k = 0u; k < 4u; k += 1u)
                    {
                        base->alloca_off[rows[k]] = maps[t].off[k];
                    }
                    b2_remap_frame_ops(base, orig_off, maps[t].off, sizes, 4u);
                    ok = b2_check_frame_verdict(&s.scratch, fn, base, maps[t].want_ok, maps[t].msg, maps[t].check_ra,
                                                maps[t].name, why, sizeof(why));
                }
                // Restore pristine state and test NULL map, unaligned static_alloca_bytes, and mismatched COPY src aux.
                memcpy(base->vmops, vm_bak, (size_t)base->vmop_count * sizeof(WfOptMop));
                memcpy(base->pmops, pm_bak, (size_t)base->pmop_count * sizeof(WfOptPhysMop));
                if (em_bak != NULL)
                {
                    memcpy(base->edge_mops, em_bak, (size_t)base->edge_mop_count * sizeof(WfOptPhysMop));
                }
                memcpy(base->alloca_off, off_bak, (size_t)fn->inst_count * sizeof(uint32_t));
                if (ok)
                {
                    uint32_t* const saved_map = base->alloca_off;
                    base->alloca_off = NULL;
                    ok = b2_check_frame_verdict(&s.scratch, fn, base, false, "missing static alloca frame map", true,
                                                "null_map", why, sizeof(why));
                    base->alloca_off = saved_map;
                }
                if (ok)
                {
                    base->static_alloca_bytes = bytes_bak + 4u;
                    ok = b2_check_frame_verdict(&s.scratch, fn, base, false, "static_alloca_bytes is not 8-byte aligned", true,
                                                "unaligned_static_bytes", why, sizeof(why));
                    base->static_alloca_bytes = bytes_bak;
                }
                if (ok)
                {
                    bool found_copy = false;
                    for (uint32_t i = 0u; i < base->vmop_count && !found_copy; i += 1u)
                    {
                        if (base->vmops[i].op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(base->vmops[i].cc_scale) != 0u)
                        {
                            found_copy = true;
                            base->vmops[i].aux += 8u;
                            ok = b2_check_frame_verdict(&s.scratch, fn, base, false, NULL, false, "copy_src_mismatch", why,
                                                        sizeof(why));
                            base->vmops[i].aux -= 8u;
                        }
                    }
                    ok = ok && found_copy;
                }
            }
            free(vm_bak);
            free(pm_bak);
            free(em_bak);
            free(off_bak);
        }
        b2x_free(&s.code);
        wf_opt_ir_arena_destroy(&s.scratch);
        wf_opt_mod_destroy(&s.mod);
    }

    // 9. Raw 32-byte alignment fault in checker (48 is 16-aligned but not 32-aligned).
    if (ok)
    {
        static const char ir32[] =
            "fn @align32(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:ptr = alloca size 32 align 32\n  %2:ptr = alloca size 32 align 32\n"
            "  store %1, %0 align 8 alias 0\n  store %2, %0 align 8 alias 0\n  %3:i64 = load %2 align 8 alias 0\n  ret %3\n}\n";
        B2xSuite s;
        memset(&s, 0, sizeof(s));
        char pwhy[256] = "out of memory";
        ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) &&
             wf_opt_parse_ir(ir32, sizeof(ir32) - 1u, &s.mod, pwhy, sizeof(pwhy)) && b2x_compile(&s.code, &s.mod);
        if (ok)
        {
            WfOptB2FuncOut* const out = &s.code.outs[0];
            const uint32_t old_o[1] = { out->alloca_off[2] };
            const uint32_t new_o[1] = { 48u };
            const uint32_t sz[1] = { 32u };
            out->alloca_off[2] = 48u;
            b2_remap_frame_ops(out, old_o, new_o, sz, 1u);
            ok = b2_check_frame_verdict(&s.scratch, &s.mod.funcs[0], out, false, "static alloca misaligned in frame", true,
                                        "misaligned_32", why, sizeof(why));
        }
        b2x_free(&s.code);
        wf_opt_ir_arena_destroy(&s.scratch);
        wf_opt_mod_destroy(&s.mod);
    }

    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [frame placement]: %s\n", why);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: frame placement ranking (thresholds, density, ties, 256-window, growth, gap, skips) and independent checker (alt layout accepted, 12 planted faults refused)\n");
    }
    return ok;
}

// Whether memory operands name a symbol, at its start and behind it, unless it has BUSTER_WF_IR_SYM_ADDRESS_FIRST (#6106). Of two symbols
// first none has it, then the first one, and then the workspace doesn't know the module's symbols, which leaves both in operands.
static bool b2_run_operand_symbols(bool quiet)
{
    static const char ir[] = "extern global @one\nextern global @other\nfn @f() -> i32 [auto] {\nbb0:\n  %0:i64 = iconst 8\n  %1:ptr = symaddr @one\n  %2:i32 = load %1 align 4 alias 0\n"
                             "  %3:ptr = symaddr @one\n  %4:ptr = ptradd %3, %0\n  store %4, %2 align 4 alias 0\n  %5:ptr = symaddr @other\n  %6:i32 = load %5 align 4 alias 0\n"
                             "  %7:ptr = symaddr @other\n  %8:ptr = ptradd %7, %0\n  store %8, %6 align 4 alias 0\n  %9:i32 = add %2, %6\n  ret %9\n}\n";
    char why[256] = "out of memory";
    B2xSuite s;
    memset(&s, 0, sizeof(s));
    bool ok = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
    uint32_t one = UINT32_MAX;
    uint32_t other = UINT32_MAX;
    for (uint32_t k = 0u; ok && k < s.mod.sym_count; k += 1u)
    {
        const char* const name = s.mod.str_pool + s.mod.syms[k].name_off;
        one = s.mod.syms[k].name_len == 3u && memcmp(name, "one", 3u) == 0 ? k : one;
        other = s.mod.syms[k].name_len == 5u && memcmp(name, "other", 5u) == 0 ? k : other;
    }
    ok = ok && one != UINT32_MAX && other != UINT32_MAX;
    for (uint32_t round = 0u; round < 3u && ok; round += 1u)
    {
        WfOptB2FuncOut out;
        uint32_t addresses[2] = { 0u, 0u };
        s.mod.syms[one].flags |= round != 0u ? BUSTER_WF_IR_SYM_ADDRESS_FIRST : 0u;
        s.code.work.syms = round == 2u ? NULL : s.mod.syms;
        ok = b2x_compile_func(&s.code, &s.mod, 0u, &out);
        const uint32_t of_one = ok ? b2_names_symbol(&out, one, &addresses[0]) : 0u;
        const uint32_t of_other = ok ? b2_names_symbol(&out, other, &addresses[1]) : 0u;
        ok = ok && of_other == 2u && addresses[1] == 0u && of_one == (round == 1u ? 0u : 2u) && (addresses[0] != 0u) == (round == 1u);
        if (!ok)
        {
            snprintf(why, sizeof(why), "round %u: %u operands and %u addresses of the first symbol, %u and %u of the second", round, of_one, addresses[0], of_other, addresses[1]);
        }
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [operand symbols]: %s\n", why);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: operand symbols: only one whose address comes first stays out of memory operands, at its start and behind it\n");
    }
    return ok;
}

// Every tail ends at the end of the array. NOP counts once, including a real NOP next to zeroed lanes.
static bool b2_emit_needs(void)
{
    const WfOptPhysMop tail[33] = {
        [32] = { .op = WF_MOP2_COPY, .cc_scale = (11u << 1) | BUSTER_WF_B2_OUTGOING, .disp = 24, .imm32 = -80 },
    };
    bool ok = true;
    for (uint32_t n = 0u; n <= 33u; n += 1u)
    {
        const WfEmitNeeds needs = wf_ke_needs(tail + (33u - n), n);
        ok = ok && needs.expansions == (n == 0u ? 0u : n + 2u) && needs.outgoing == (n == 0u ? 0u : 35u) && !needs.va_starts && !needs.pairs;
    }
    static const WfOptPhysMop ops[] = {
        { .op = WF_MOP2_WIDE }, { .op = WF_MOP2_MOV_RR }, { .op = WF_MOP2_PARAM_IN, .width = 8u },
        { .op = WF_MOP2_STK_ARG, .width = 1u, .disp = 16 }, { .op = WF_MOP2_VA_ARG },
        { .op = WF_MOP2_FILL, .disp = 100 }, { .op = WF_MOP2_COPY, .disp = 100, .imm32 = 8 },
        { .op = WF_MOP2_MEMCPY, .cc_scale = BUSTER_WF_B2_OUTGOING, .disp = 8, .imm32 = 72 },
        { .op = WF_MOP2_VA_START }, { .op = WF_MOP2_PARAM_IN, .width = 16u },
        { .op = WF_MOP2_STK_ARG, .width = 32u, .disp = 64 }, { .op = WF_MOP2_STK_ARG, .width = 8u, .disp = INT32_MAX },
    };
    static const uint32_t outgoing[] = { 16u, 16u, 16u, 24u, 24u, 24u, 24u, 80u, 80u, 80u, 96u, BUSTER_WF_B2_FRAME_MOST };
    static const uint32_t expansions[] = { 3u, 3u, 4u, 5u, 8u, 11u, 14u, 15u, 16u, 17u, 18u, 19u };
    for (uint32_t i = 0u; i < sizeof(ops) / sizeof(ops[0]); i += 1u)
    {
        const WfEmitNeeds needs = wf_ke_needs(ops, i + 1u);
        ok = ok && needs.expansions == expansions[i] && needs.outgoing == outgoing[i] && needs.va_starts == (i >= 8u) && needs.pairs == (i >= 9u);
    }
    return ok;
}

// A leading expansion, four plain ops, a short run before another expansion, then one last frame access.
static bool b2_emit_groups(void)
{
    const WfOptPhysMop move = { .op = WF_MOP2_MOV_RR, .width = 8u, .dst_reg = 1u, .src0_reg = 2u };
    const WfOptPhysMop slot = { .op = WF_MOP2_RELOAD_LOAD, .width = 8u, .dst_reg = 3u, .flags = BUSTER_WF_PMOP_F_MEM_FRAME, .disp = -8 };
    const WfOptPhysMop input[] = { { .op = WF_MOP2_NOP }, move, move, slot, move, move, { .op = WF_MOP2_MOV_UNDEF }, slot };
    WfOptPhysMop wanted[] = { move, move, slot, move, move, slot };
    wanted[2].disp = -24;
    wanted[5].disp = -24;
    WfOptPhysMop ops[12];
    WfEmit e = { .ops = ops, .op_cap = 12u, .bias = 16 };
    wf_ke_ops(&e, input, sizeof(input) / sizeof(input[0]));
    return e.refused == NULL && e.op_count == 6u && memcmp(ops, wanted, sizeof(wanted)) == 0;
}

// Check the actual block tail sent to the encoder, including counts which a C shift can't exercise (#7132).
// The first add writes eax. If the next op writes another register, its flags must not stand for that sum.
static bool b2_emit_zero_branch(WfOptPhysMop last, WfOptPhysMop test, uint8_t cc, bool reuse)
{
    WfOptPhysMop input[] = {
        wf_ke_mop(WF_MOP2_ADD_RR, 4u, 0u, 0u, 1u),
        last,
        test,
        { .op = WF_MOP2_JCC, .cc_scale = cc },
    };
    WfOptBlock blocks[3] = { { .succ_count = 2u } };
    uint32_t succs[] = { 1u, 2u };
    const WfOptFunc fn = { .blocks = blocks, .succs = succs };
    uint32_t off = 0u, count = 4u, label = 0u;
    const WfOptB2FuncOut b2 = { .pmops = input, .bb_pmop_off = &off, .bb_pmop_cnt = &count };
    WfOptEmitOut out = { .label_op = &label };
    WfOptPhysMop ops[8];
    WfEmit e = { .fn = &fn, .b2 = &b2, .out = &out, .ops = ops, .op_cap = 8u, .next_label = 2u, .isa = BUSTER_WF_B2_ISA_ALL };
    wf_ke_block(&e, NULL, 0u, 0u);
    const uint32_t j = reuse ? 2u : 3u;
    const bool ok = e.refused == NULL && e.op_count == j + 1u && memcmp(ops, input, j * sizeof(*ops)) == 0 &&
                    ops[j].op == WF_MOP2_JCC && ops[j].cc_scale == cc && ops[j].disp == 1;
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [K-Emit]: op %u width %u imm %d, test %u width %u, cc %u, expected %s\n",
                last.op, last.width, last.disp, test.op, test.width, cc, reuse ? "direct branch" : "explicit test");
    }
    return ok;
}

// A countdown and its test in consecutive blocks. A second entry or a copy into eax breaks the proof.
static bool b2_emit_zero_fallthrough(uint32_t preds, uint32_t flags, uint32_t moves, bool reuse)
{
    const uint8_t none = BUSTER_WF_B2_REG_NONE;
    WfOptPhysMop input[] = {
        wf_ke_mop(WF_MOP2_SUB_RR, 4u, 0u, 0u, 1u),
        { .op = WF_MOP2_JMP, .disp = 1 },
        wf_ke_mop(WF_MOP2_TEST_RR, 4u, none, 0u, 0u),
        { .op = WF_MOP2_JCC, .cc_scale = BUSTER_WF_EMIT_CC_NE },
    };
    WfOptBlock blocks[] = {
        { .succ_count = 1u },
        { .pred_count = preds, .flags = flags, .phi_count = moves, .succ_off = 1u, .succ_count = 2u },
        { .succ_off = 3u, .succ_count = preds - 1u },
    };
    uint32_t pred[] = { 0u, 2u }, succ[] = { 1u, 0u, 2u, 1u };
    const WfOptFunc fn = { .blocks = blocks, .preds = pred, .succs = succ };
    uint32_t off[] = { 0u, 2u }, count[] = { 2u, 2u }, labels[2];
    WfOptPhysMop move = wf_ke_mop(WF_MOP2_MOV_RR, 4u, 0u, 2u, none);
    uint32_t edge_off = 0u, edge_count[] = { moves, 0u, 0u };
    const WfOptB2FuncOut b2 = { .pmops = input, .bb_pmop_off = off, .bb_pmop_cnt = count, .edge_mops = &move,
                                .edge_mop_count = moves, .edge_mop_off = &edge_off, .edge_mop_cnt = edge_count };
    WfOptEmitOut out = { .label_op = labels };
    WfOptPhysMop ops[8];
    WfEmit e = { .fn = &fn, .b2 = &b2, .out = &out, .ops = ops, .op_cap = 8u, .next_label = 1u };
    wf_ke_block(&e, NULL, 0u, 0u);
    e.next_label = 2u;
    wf_ke_block(&e, NULL, 1u, 0u);
    const uint32_t j = (reuse ? 1u : 2u) + moves;
    return e.refused == NULL && e.op_count == j + 1u && labels[1] == 1u + moves && ops[0].op == WF_MOP2_SUB_RR &&
           (moves == 0u || ops[1].op == WF_MOP2_MOV_RR) && (reuse || ops[j - 1u].op == WF_MOP2_TEST_RR) && ops[j].op == WF_MOP2_JCC;
}

static bool b2_run_zero_branches(void)
{
    const uint8_t eq = BUSTER_WF_EMIT_CC_E, ne = BUSTER_WF_EMIT_CC_NE, none = BUSTER_WF_B2_REG_NONE;
    const WfOptPhysMop add = wf_ke_mop(WF_MOP2_ADD_RR, 4u, 0u, 0u, 1u);
    const WfOptPhysMop test = wf_ke_mop(WF_MOP2_TEST_RR, 4u, none, 0u, 0u);
    WfOptPhysMop cmp = wf_ke_mop(WF_MOP2_CMP_RI, 4u, none, 0u, none);
    cmp.flags = BUSTER_WF_PMOP_F_HAS_IMM;
    bool ok = b2_emit_zero_fallthrough(1u, 0u, 0u, true) && b2_emit_zero_fallthrough(2u, 0u, 0u, false) &&
              b2_emit_zero_fallthrough(1u, BUSTER_WF_BB_ADDR_TAKEN, 0u, false) && b2_emit_zero_fallthrough(1u, 0u, 1u, false) &&
              b2_emit_zero_branch(add, test, eq, true) && b2_emit_zero_branch(add, cmp, ne, true) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_SUB_RR, 4u, 0u, 0u, 1u), test, ne, true) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_AND_RR, 4u, 0u, 0u, 1u), test, eq, true) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_OR_RR, 4u, 0u, 0u, 1u), test, ne, true) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_NEG, 4u, 0u, 0u, none), test, eq, true) &&
              b2_emit_zero_branch(add, cmp, BUSTER_WF_EMIT_CC_L, false) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_SUB_RR, 4u, 1u, 1u, 2u), test, ne, false) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_MUL_RR, 4u, 0u, 0u, 1u), test, eq, false) &&
              b2_emit_zero_branch(wf_ke_mop(WF_MOP2_SHLX, 4u, 0u, 0u, 1u), test, eq, false) &&
              b2_emit_zero_branch(add, wf_ke_mop(WF_MOP2_TEST_RR, 4u, none, 0u, 1u), eq, false);
    WfOptPhysMop imm = wf_ke_mop(WF_MOP2_ADD_RI, 4u, 0u, 0u, none);
    imm.flags = BUSTER_WF_PMOP_F_HAS_IMM;
    imm.disp = 3;
    ok = ok && b2_emit_zero_branch(imm, test, eq, true);
    imm.op = WF_MOP2_MUL_RI;
    ok = ok && b2_emit_zero_branch(imm, test, eq, false);
    WfOptPhysMop load = wf_ke_mop(WF_MOP2_ADD_RM, 4u, 0u, 0u, 1u);
    load.flags = BUSTER_WF_PMOP_F_HAS_MEM;
    ok = ok && b2_emit_zero_branch(load, test, ne, true);
    cmp.disp = 1;
    ok = ok && b2_emit_zero_branch(add, cmp, ne, false);
    cmp.disp = 0;
    cmp.flags |= BUSTER_WF_PMOP_F_HAS_MEM;
    ok = ok && b2_emit_zero_branch(add, cmp, ne, false);
    for (uint8_t w = 1u; ok && w <= 8u; w *= 2u)
    {
        const WfOptPhysMop check = wf_ke_mop(WF_MOP2_TEST_RR, w, none, 0u, 0u);
        ok = b2_emit_zero_branch(add, check, ne, w == 4u) &&
             b2_emit_zero_branch(wf_ke_mop(WF_MOP2_XOR_RR, w, 0u, 0u, 1u), check, eq, w >= 4u);
        for (uint8_t op = WF_MOP2_SHL_RI; ok && op <= WF_MOP2_SAR_RI; op += 1u)
        {
            WfOptPhysMop shift = wf_ke_mop(op, w, 0u, 0u, none);
            shift.flags = BUSTER_WF_PMOP_F_HAS_IMM;
            ok = b2_emit_zero_branch(shift, check, eq, false);
            shift.disp = 32;
            ok = ok && b2_emit_zero_branch(shift, check, ne, w == 8u);
            shift.disp = 64;
            ok = ok && b2_emit_zero_branch(shift, check, ne, false);
            shift.disp = 3;
            ok = ok && b2_emit_zero_branch(shift, check, eq, w >= 4u || op != WF_MOP2_SHL_RI);
        }
    }
    return ok;
}

// An unused fixed local takes no frame space but its alignment still constrains K-Emit.
static bool b2_run_emit_needs(bool quiet)
{
    static const char ir[] = "fn @dead() -> void [auto] {\nbb0:\n  %0:ptr = alloca size 64 align 32\n  ret\n}\n";
    B2xSuite s;
    WfOptEmitOut emit;
    char why[256];
    memset(&s, 0, sizeof(s));
    const bool made = wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, sizeof(ir) - 1u, &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
    const bool refused = made && s.code.outs[0].static_alloca_bytes == 0u &&
                         !wf_opt_emit_func(&s.code.work.arena, &s.mod, &s.mod.funcs[0], &s.code.outs[0], s.code.work.isa, false, &emit) &&
                         emit.refused != NULL && strcmp(emit.refused, "a local aligned to more than 16 bytes") == 0;
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    const bool sizes = b2_emit_needs();
    const bool groups = b2_emit_groups();
    if (!refused || !sizes || !groups)
    {
        fprintf(stderr, "SELF-TEST FAIL [K-Emit]: %s\n", !refused ? "dead local's alignment or size" : !sizes ? "expansion or stack requirements" : "plain op groups");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: K-Emit sizes every tail, copies plain ops with frame bias and checks dead locals' alignment\n");
    }
    return refused && sizes && groups;
}

// Whether --dump-enc refuses values of 32 and 64 bytes, masks and an operation that baseline x86-64 lacks, each by name, and K-Emit takes
// all of them. Both take a value of 16 bytes.
static bool b2_run_wide_refusals(bool quiet)
{
    static const char* const types[6] = { "v128) -> void [auto]", "v256) -> void [auto, x86-64-v3]", "v512) -> void [auto, x86-64-v4]", "i64) -> void [auto, x86-64-v4]",
                                          "v128) -> void [auto, x86-64-v3]", "v128) -> void [auto, x86-64-v4]" };
    static const char* const rows[6] = { "", "", "", "  %2:k64 = vec.un mask.from.int %1 imm 0\n", "  %2:v128 = vec.bin pmulld %1, %1 imm 0\n",
                                         "  %3:k8 = iconst 5\n  %2:v128 = vec.gather gather.dd %0, %1, %3 imm 0\n" };
    static const char wide[] = "wide: values of more than 16 bytes in registers (machine op 0)";
    static const char lacks[] = "wide: a vector operation without a baseline instruction (machine op 127)";
    static const char mask[] = "wide: a gather's or a scatter's mask (machine op 101)";
    static const char* const why_not[6] = { "", wide, wide, lacks, lacks, mask };
    bool ok = true;
    for (uint32_t t = 0u; t < 6u; t += 1u)
    {
        char ir[256];
        char why[256] = "out of memory";
        const int name = (int)strcspn(types[t], ",)");
        WfFin fin;
        WfOptEmitOut emit;
        B2xSuite s;
        memset(&s, 0, sizeof(s));
        memset(&emit, 0, sizeof(emit));
        (void)snprintf(ir, sizeof(ir), "fn @wide(ptr, %s {\nbb0:\n  %%0:ptr = param 0\n  %%1:%.*s = param 1\n%s  store %%0, %%%u align 1 alias 0\n  ret\n}\n", types[t], name, types[t],
                       rows[t], t >= 3u ? 2u : 1u);
        const bool made = wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) && wf_opt_parse_ir(ir, strlen(ir), &s.mod, why, sizeof(why)) && b2x_compile(&s.code, &s.mod);
        wf_fin_begin(&fin, &s.mod);
        if (made)
        {
            wf_fin_func(&fin, &s.mod.funcs[0], &s.code.outs[0]);
            (void)wf_opt_emit_func(&s.code.work.arena, &s.mod, &s.mod.funcs[0], &s.code.outs[0], s.code.work.isa, false, &emit);
        }
        const bool finalizes = strcmp(fin.error, why_not[t]) == 0;
        const bool emits = emit.refused == NULL;
        if (!made || !finalizes || !emits)
        {
            fprintf(stderr, "SELF-TEST FAIL [wide refusals]: of a %.*s, --dump-enc says: %s; K-Emit says: %s\n", name, types[t], !made ? why : fin.error[0] != '\0' ? fin.error : "nothing",
                    emit.refused != NULL ? emit.refused : "nothing");
        }
        ok = ok && made && finalizes && emits;
        fin.error[0] = '\0';
        (void)wf_fin_finish(&fin, NULL);
        b2x_free(&s.code);
        wf_opt_mod_destroy(&s.mod);
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: --dump-enc refuses values of 32 and 64 bytes, masks, gathers and what baseline x86-64 lacks by name, and K-Emit takes them\n");
    }
    return ok;
}

static bool b2_run_float_conditions(bool quiet)
{
    static const char* const name[WF_IR_FCMP_COUNT] = {
        [WF_IR_FCMP_OEQ] = "oeq", [WF_IR_FCMP_ONE] = "one", [WF_IR_FCMP_OLT] = "olt", [WF_IR_FCMP_OLE] = "ole", [WF_IR_FCMP_OGT] = "ogt",
        [WF_IR_FCMP_OGE] = "oge", [WF_IR_FCMP_ORD] = "ord", [WF_IR_FCMP_UNO] = "uno", [WF_IR_FCMP_UEQ] = "ueq", [WF_IR_FCMP_UNE] = "une",
        [WF_IR_FCMP_ULT] = "ult", [WF_IR_FCMP_ULE] = "ule", [WF_IR_FCMP_UGT] = "ugt", [WF_IR_FCMP_UGE] = "uge",
    };
    const double nan = __builtin_nan("");
    const double pairs[][2] = {
        { 1.0, 2.0 }, { 2.0, 2.0 }, { -0.0, 0.0 }, { 3.0, 2.0 }, { nan, 2.0 }, { 2.0, nan }, { nan, nan }, { __builtin_inf(), nan },
    };
    bool ok = true;
    for (uint32_t p = 0u; p < WF_IR_FCMP_COUNT; p += 1u)
    {
        for (uint32_t k = 0u; k < sizeof(pairs) / sizeof(pairs[0]); k += 1u)
        {
            const double a = pairs[k][0];
            const double b = pairs[k][1];
            const bool want[WF_IR_FCMP_COUNT] = {
                [WF_IR_FCMP_OEQ] = a == b,          [WF_IR_FCMP_ONE] = a < b || a > b,       [WF_IR_FCMP_OLT] = a < b,
                [WF_IR_FCMP_OLE] = a <= b,          [WF_IR_FCMP_OGT] = a > b,                [WF_IR_FCMP_OGE] = a >= b,
                [WF_IR_FCMP_ORD] = a == a && b == b, [WF_IR_FCMP_UNO] = a != a || b != b,     [WF_IR_FCMP_UEQ] = !(a < b || a > b),
                [WF_IR_FCMP_UNE] = a != b,          [WF_IR_FCMP_ULT] = !(a >= b),            [WF_IR_FCMP_ULE] = !(a > b),
                [WF_IR_FCMP_UGT] = !(a <= b),       [WF_IR_FCMP_UGE] = !(a < b),
            };
            bool swap = false;
            const uint8_t cc = wf_b2_fcmp_to_x86_cc(p, &swap);
            bool swap_sig = false;
            const uint8_t cc_sig = wf_b2_fcmp_to_x86_cc(p | BUSTER_WF_IR_FCMP_SIGNAL, &swap_sig);
            bool right = b2_cc_after_ucomisd(cc, swap ? b : a, swap ? a : b) == want[p] && wf_b2v_float_cc(p, swap) == cc &&
                         cc_sig == cc && swap_sig == swap && wf_b2v_float_cc(p | BUSTER_WF_IR_FCMP_SIGNAL, swap) == cc;
            for (uint32_t s = 0u; s < 2u; s += 1u)
            {
                const uint8_t accepted = wf_b2v_float_cc(p, s != 0u);
                right = right && (accepted == BUSTER_WF_B2V_CC_BAD ||
                                  b2_cc_after_ucomisd(accepted, s != 0u ? b : a, s != 0u ? a : b) == want[p]);
            }
            if (!right)
            {
                fprintf(stderr, "SELF-TEST FAIL [float conditions]: %s of %g and %g\n", name[p], a, b);
                ok = false;
            }
        }
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: %u floating-point predicates over %zu operand pairs, against ucomisd's flags\n",
               (uint32_t)WF_IR_FCMP_COUNT, sizeof(pairs) / sizeof(pairs[0]));
    }
    return ok;
}

// Controls for FCMP -> COND_BR folding (#6796, #6581):
// 0) quiet non-.fenv fcmp across a store folds into cond_br (ucomisd) and passes wf_b2_verify_match,
// 1) .fenv signalling fcmp with no barrier stays unfolded (comisd, SIDE_EFFECT) and passes wf_b2_verify_match,
// 2) .fenv signalling fcmp across a store stays unfolded (comisd) and passes, while a planted fold is rejected,
// 3) .fenv quiet fcmp across a store stays unfolded (ucomisd) and passes wf_b2_verify_match.
static bool b2_run_fcmp_barrier_controls(bool quiet)
{
    static const char ir[] =
        "fn @quiet_bar(f64, f64, ptr) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = param 0\n"
        "  %1:f64 = param 1\n"
        "  %2:ptr = param 2\n"
        "  %3:i1 = fcmp olt %0, %1\n"
        "  %4:i64 = iconst 7\n"
        "  store %2, %4 align 8 alias 0\n"
        "  cond_br %3, bb1, bb2\n"
        "bb1:\n"
        "  %5:i64 = iconst 1\n"
        "  ret %5\n"
        "bb2:\n"
        "  %6:i64 = iconst 2\n"
        "  ret %6\n"
        "}\n"
        "fn @sig_nobar(f64, f64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = param 0\n"
        "  %1:f64 = param 1\n"
        "  %2:i1 = fcmp.fenv solt %0, %1\n"
        "  cond_br %2, bb1, bb2\n"
        "bb1:\n"
        "  %3:i64 = iconst 1\n"
        "  ret %3\n"
        "bb2:\n"
        "  %4:i64 = iconst 2\n"
        "  ret %4\n"
        "}\n"
        "fn @sig_bar(f64, f64, ptr) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = param 0\n"
        "  %1:f64 = param 1\n"
        "  %2:ptr = param 2\n"
        "  %3:i1 = fcmp.fenv solt %0, %1\n"
        "  %4:i64 = iconst 7\n"
        "  store %2, %4 align 8 alias 0\n"
        "  cond_br %3, bb1, bb2\n"
        "bb1:\n"
        "  %5:i64 = iconst 1\n"
        "  ret %5\n"
        "bb2:\n"
        "  %6:i64 = iconst 2\n"
        "  ret %6\n"
        "}\n"
        "fn @fenv_quiet_bar(f64, f64, ptr) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = param 0\n"
        "  %1:f64 = param 1\n"
        "  %2:ptr = param 2\n"
        "  %3:i1 = fcmp.fenv oeq %0, %1\n"
        "  %4:i64 = iconst 7\n"
        "  store %2, %4 align 8 alias 0\n"
        "  cond_br %3, bb1, bb2\n"
        "bb1:\n"
        "  %5:i64 = iconst 1\n"
        "  ret %5\n"
        "bb2:\n"
        "  %6:i64 = iconst 2\n"
        "  ret %6\n"
        "}\n";
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    WfOptVerifyResult vr = { 0 };
    vr.ok = true;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(4) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20) &&
              wf_b2_work_init(&work, UINT64_C(4) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &mod, why, sizeof(why)) && mod.func_count == 4u;
    if (ok)
    {
        vr = wf_opt_verify_module(&scratch, &mod);
        ok = vr.ok && wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(4) << 20);
    }
    const char* bad = ok ? NULL : (!vr.ok ? vr.msg : why);
    WfOptB2FuncOut quiet_out;
    memset(&quiet_out, 0, sizeof(quiet_out));
    WfOptMop saved_mops[64];
    uint8_t saved_folded[32];
    uint64_t saved_live[4];
    uint32_t saved_moff[4];
    uint32_t saved_mcnt[4];
    for (uint32_t fi = 0u; ok && fi < 4u; fi += 1u)
    {
        WfOptB2FuncOut out;
        memset(&out, 0, sizeof(out));
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
             wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_match(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_ra(&scratch, &mod.funcs[fi], fi, &out, &err);
        if (!ok)
        {
            bad = err.ok ? "B2 failed on fcmp barrier control" : err.msg;
            break;
        }
        const uint32_t fcmp_row = fi == 1u ? 2u : 3u;
        const bool want_folded = fi == 0u;
        if ((out.folded_away[fcmp_row] != 0u) != want_folded)
        {
            ok = false;
            bad = want_folded ? "expected quiet non-.fenv fcmp to fold into cond_br" : "fenv fcmp folded into cond_br";
            break;
        }
        uint32_t ucomis_cnt = 0u;
        uint8_t ucomis_sig = 0u;
        for (uint32_t k = 0u; k < out.vmop_count; k += 1u)
        {
            if (out.vmops[k].op == WF_MOP2_UCOMIS_RR)
            {
                ucomis_cnt += 1u;
                ucomis_sig = out.vmops[k].cc_scale;
            }
        }
        const uint8_t want_sig = (fi == 1u || fi == 2u) ? 1u : 0u;
        if (ucomis_cnt != 1u || ucomis_sig != want_sig)
        {
            ok = false;
            bad = "wrong ucomis*/comis* signalling flag";
            break;
        }
        if (fi == 0u && out.vmop_count <= 64u && mod.funcs[0].inst_count <= 32u && mod.funcs[0].block_count <= 4u)
        {
            quiet_out = out;
            memcpy(saved_mops, out.vmops, (size_t)out.vmop_count * sizeof(WfOptMop));
            memcpy(saved_folded, out.folded_away, mod.funcs[0].inst_count);
            memcpy(saved_live, out.live_bits, sizeof(saved_live));
            memcpy(saved_moff, out.bb_vmop_off, (size_t)mod.funcs[0].block_count * sizeof(uint32_t));
            memcpy(saved_mcnt, out.bb_vmop_cnt, (size_t)mod.funcs[0].block_count * sizeof(uint32_t));
            quiet_out.vmops = saved_mops;
            quiet_out.folded_away = saved_folded;
            quiet_out.live_bits = saved_live;
            quiet_out.bb_vmop_off = saved_moff;
            quiet_out.bb_vmop_cnt = saved_mcnt;
        }
    }
    if (ok)
    {
        // Planted fault: apply the folded-across-store MOP stream (switched to comisd) to @sig_bar; verifier must reject it.
        for (uint32_t k = 0u; k < quiet_out.vmop_count; k += 1u)
        {
            if (quiet_out.vmops[k].op == WF_MOP2_UCOMIS_RR)
            {
                quiet_out.vmops[k].cc_scale = 1u;
                quiet_out.vmops[k].flags |= BUSTER_WF_VMOP_F_SIDE_EFFECT;
            }
        }
        WfOptB2VerifyErr perr;
        memset(&perr, 0, sizeof(perr));
        perr.ok = true;
        wf_opt_ir_arena_reset(&scratch);
        const bool accepted = wf_b2_verify_match(&scratch, &mod.funcs[2], 2u, &quiet_out, &perr) && perr.ok;
        if (accepted || strstr(perr.msg, "illegally folded away") == NULL)
        {
            ok = false;
            bad = "verifier did not reject folded signalling fcmp";
        }
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [fcmp barrier controls]: %s\n", bad != NULL ? bad : "unknown");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: fcmp barrier controls (quiet fold across store, .fenv sig/quiet stay unfolded + planted reject)\n");
    }
    wf_b2_work_destroy(&work);
    wf_opt_ir_arena_destroy(&scratch);
    wf_b2_soa_destroy(&soa);
    wf_opt_mod_destroy(&mod);
    return ok;
}

// Round-trip both rows for every final SIMD width. End the input at the array boundary so ASan can see any overread.
static bool b2_run_columns(bool quiet)
{
    WfOptInst insts[65];
    WfOptInstAux aux[65];
    uint8_t homes[] = { WF_IR_TY_F32, WF_IR_TY_PTR };
    _Alignas(64) uint8_t bytes[128u * 16u];
    bool ok = true;
    for (uint32_t n = 0u; n <= 65u && ok; n += 1u)
    {
        const uint32_t nh = n > 0u && n % 2u == 0u ? 2u : 0u;
        WfOptBlock blk = { .inst_count = n, .hw_count = nh };
        WfOptFunc fn = {
            .inst_count = n, .insts = insts + (65u - n), .aux = aux + (65u - n), .block_count = 1u, .blocks = &blk,
            .home_count = nh, .home_tys = homes, .home_write_count = nh,
        };
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fn.insts[i] = (WfOptInst){ (uint8_t)(i + 1u), (uint8_t)(0x80u + i), (uint16_t)(0xabcdu - i),
                                       0x12345678u + i, 0x89abcdefu - i, 0x77777777u ^ i };
            fn.aux[i] = (WfOptInstAux){ UINT64_C(0xfedcba9876543210) + i, 0x65432100u + i, 0xaaffffffu - i };
        }
        // A branch reading a home across the writes needs an extra i64, taking 62 rows past the first 64 values.
        if (nh > 0u)
        {
            fn.insts[n - 1u].op = WF_IR_OP_COND_BR;
            fn.insts[n - 1u].op0 = n + 1u;
        }
        const uint32_t values = n + (nh > 0u ? 3u : 0u);
        const uint32_t pad = values <= 64u ? 64u : 128u;
        memset(bytes, 0xa5, sizeof(bytes));
        WfOptIrArena arena = { .base = bytes, .cap = sizeof(bytes), .high_water = sizeof(bytes) };
        WfOptSoAFunc sf;
        ok = wf_b2_soa_build_func(&arena, &fn, &sf) && sf.base_fn == &fn && sf.block_count == 1u && sf.aux == fn.aux &&
             sf.inst_count == n && sf.inst_pad == (n <= 64u ? 64u : 128u) && sf.home_count == nh &&
             sf.val_count == values && sf.val_pad == pad && arena.used == 16u * pad;
        for (uint32_t i = 0u; i < n && ok; i += 1u)
        {
            const WfOptInst row = { sf.op[i], sf.ty[i], sf.flags[i], sf.op0[i], sf.op1[i], sf.op2[i] };
            const WfOptInstAux extra = { sf.aux[i].imm_u64, sf.aux[i].alias_id, sf.aux[i].meta };
            ok = memcmp(&row, fn.insts + i, sizeof(row)) == 0 && memcmp(&extra, fn.aux + i, sizeof(extra)) == 0;
        }
        for (uint32_t i = n; i < pad && ok; i += 1u)
        {
            const uint8_t ty = i < n + nh ? homes[i - n] : i < values ? WF_IR_TY_I64 : 0u;
            ok = sf.op[i] == 0u && sf.ty[i] == ty && sf.flags[i] == 0u && sf.op0[i] == BUSTER_WF_IR_VAL_NONE &&
                 sf.op1[i] == BUSTER_WF_IR_VAL_NONE && sf.op2[i] == BUSTER_WF_IR_VAL_NONE;
        }
        arena.used = 0u;
        arena.cap = 16u * pad - 1u;
        ok = ok && !wf_b2_soa_build_func(&arena, &fn, &sf);
        if (!ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [B2 columns] rows=%u homes=%u\n", n, nh);
        }
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: column round-trip and padding for 0 through 65 rows\n");
    }
    return ok;
}

static bool b2_run_self_test(const char* dump_mop_path, bool quiet)
{
    bool ok = false;
    WfOptModule built;
    WfOptModule mod;
    WfOptSoAModule smod;
    WfOptB2Work work;
    WfOptIrArena v_arena;
    memset(&built, 0, sizeof(built));
    memset(&mod, 0, sizeof(mod));
    memset(&smod, 0, sizeof(smod));
    memset(&work, 0, sizeof(work));
    memset(&v_arena, 0, sizeof(v_arena));

    const bool b_ok = wf_opt_mod_init(&built, 16u * 1024u * 1024u);
    const bool m_ok = b_ok && wf_opt_mod_init(&mod, 16u * 1024u * 1024u);
    uint8_t* bin_buf = m_ok ? (uint8_t*)malloc(2u * 1024u * 1024u) : NULL;
    size_t bin_len = 0u;
    char why[160];
    bool smod_ok = false;
    bool w_ok = false;
    bool va_ok = false;

    if (bin_buf != NULL && b2_add_phi_t0_eq_t1_func(&built, "phi_t0_eq_t1_ord01", 2u, 0u, 1u) &&
        b2_add_phi_t0_eq_t1_func(&built, "phi_t0_eq_t1_ord10", 2u, 1u, 0u) &&
        b2_add_phi_t0_eq_t1_func(&built, "phi_t0_eq_t1_wide_ord10", 68u, 1u, 0u) &&
        wf_opt_dump_bin(&built, bin_buf, 2u * 1024u * 1024u, &bin_len) && wf_opt_load_bin(bin_buf, bin_len, &mod, why, sizeof(why)))
    {
        smod_ok = wf_b2_soa_build_from_mod(&mod, &smod, 16u * 1024u * 1024u);
        w_ok = smod_ok && wf_b2_work_init(&work, 32u * 1024u * 1024u);
        va_ok = w_ok && wf_opt_ir_arena_init(&v_arena, 32u * 1024u * 1024u);
    }

    if (va_ok)
    {
        WfOptMopDumpWriter wr_nv;
        WfOptMopDumpWriter wr_v;
        memset(&wr_nv, 0, sizeof(wr_nv));
        memset(&wr_v, 0, sizeof(wr_v));
        const bool wr_ok = wf_b2_mop_writer_begin(&wr_nv, &mod) && wf_b2_mop_writer_begin(&wr_v, &mod);
        bool all_ok = wr_ok;
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        if (!wr_ok)
        {
            fprintf(stderr, "wf_opt_b2_test: self-test WFMOP1 writer initialization failed\n");
        }

        // Saved edge-move streams for fn 0 (ord01) to assert exact ordinal swap against fn 1 (ord10).
        WfOptPhysMop fn0_e0[16];
        WfOptPhysMop fn0_e1[16];
        uint32_t fn0_cnt0 = 0u;
        uint32_t fn0_cnt1 = 0u;

        for (uint32_t fi = 0u; fi < mod.func_count && all_ok && err.ok; fi += 1u)
        {
            const WfOptFunc* const fn = &mod.funcs[fi];
            WfOptB2FuncOut out_nv;
            WfOptB2FuncOut out_v;
            memset(&out_nv, 0, sizeof(out_nv));
            memset(&out_v, 0, sizeof(out_v));

            all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, WF_B2_K_ALL, false, &out_nv);
            if (all_ok)
            {
                wf_b2_mop_writer_add_func(&wr_nv, fn, &out_nv);
                all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, WF_B2_K_ALL, true, &out_v);
            }
            if (!all_ok)
            {
                wf_b2v_fail(&err, fi, 0u, 0u, "SelfTest-Run", "wf_b2_soa_run_func returned false (arena/cap OOM)");
            }
            if (all_ok)
            {
                wf_b2_mop_writer_add_func(&wr_v, fn, &out_v);
                wf_b2_verify_live_dce(&v_arena, fn, fi, &out_v, &err);
            }
            if (all_ok && err.ok)
            {
                wf_b2_verify_match(&v_arena, fn, fi, &out_v, &err);
            }
            if (all_ok && err.ok)
            {
                wf_b2_verify_ra(&v_arena, fn, fi, &out_v, &err);
            }
            if (all_ok && err.ok)
            {
                const uint32_t e0 = fn->blocks[0].succ_off;
                const uint32_t e1 = e0 + 1u;
                const uint32_t c0 = out_v.edge_mop_cnt[e0];
                const uint32_t c1 = out_v.edge_mop_cnt[e1];
                const WfOptPhysMop* const m0 = out_v.edge_mops + out_v.edge_mop_off[e0];
                const WfOptPhysMop* const m1 = out_v.edge_mops + out_v.edge_mop_off[e1];
                if (fi == 0u)
                {
                    if (c0 + c1 == 0u || c0 > 16u || c1 > 16u || b2_edge_stream_eq(m0, c0, m1, c1))
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SelfTest-PhiEdge",
                                    "t0==t1 ord01 edges must be non-empty and distinct across slots");
                    }
                    else
                    {
                        fn0_cnt0 = c0;
                        fn0_cnt1 = c1;
                        if (c0 > 0u)
                        {
                            memcpy(fn0_e0, m0, (size_t)c0 * sizeof(WfOptPhysMop));
                        }
                        if (c1 > 0u)
                        {
                            memcpy(fn0_e1, m1, (size_t)c1 * sizeof(WfOptPhysMop));
                        }
                    }
                }
                else if (fi == 1u)
                {
                    if (!b2_edge_stream_eq(m0, c0, fn0_e1, fn0_cnt1) ||
                        !b2_edge_stream_eq(m1, c1, fn0_e0, fn0_cnt0) || b2_edge_stream_eq(m0, c0, m1, c1))
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SelfTest-PhiEdge",
                                    "t0==t1 ord10 must swap edge-move streams between slot 0 and slot 1");
                    }
                }
                else if (fi == 2u)
                {
                    if (out_v.spill_slot_count == 0u || c0 == 0u || c1 == 0u || b2_edge_stream_eq(m0, c0, m1, c1))
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SelfTest-PhiEdge",
                                    "t0==t1 wide (68-PHI) must spill and emit distinct non-empty edge streams");
                    }
                }
            }
        }

        if (all_ok && err.ok)
        {
            const bool wfmop_eq = wr_nv.ok && wr_v.ok && wr_nv.used == wr_v.used &&
                                  memcmp(wr_nv.buf, wr_v.buf, wr_nv.used) == 0;
            if (!wfmop_eq)
            {
                wf_b2v_fail(&err, 0u, 0u, 0u, "SelfTest-WFMOP1",
                            "WFMOP1 differs between record_certs=false and true");
            }
        }

        if (!err.ok)
        {
            const WfOptSymbol* const sym = &mod.syms[mod.funcs[err.func_idx].sym_id];
            fprintf(stderr, "SELF-TEST FAIL [%s] fn#%u (%.*s) bb=%u item=%u: %s\n", err.stage, err.func_idx,
                    (int)sym->name_len, mod.str_pool + sym->name_off, err.bb_idx, err.item_idx, err.msg);
            all_ok = false;
        }

        if (all_ok && dump_mop_path != NULL)
        {
            size_t wbytes = 0u;
            all_ok = wf_b2_mop_writer_finish(&wr_v, dump_mop_path, &wbytes);
            if (!all_ok)
            {
                fprintf(stderr, "wf_opt_b2_test: failed to write WFMOP1 '%s'\n", dump_mop_path);
            }
            else if (!quiet)
            {
                printf("dumped self-test WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
            }
            free(wr_nv.buf);
        }
        else
        {
            free(wr_nv.buf);
            free(wr_v.buf);
        }

        if (all_ok && !quiet)
        {
            printf("[SELF-TEST B2-SoA] PASS: t0==t1 PHI edge ordinals (ord01, ord10, 68-PHI wide) + WFMOP1 parity\n");
        }
        ok = all_ok;
    }
    else
    {
        fprintf(stderr, "wf_opt_b2_test: self-test initialization failed\n");
    }

    if (va_ok)
    {
        wf_opt_ir_arena_destroy(&v_arena);
    }
    if (w_ok)
    {
        wf_b2_work_destroy(&work);
    }
    if (smod_ok)
    {
        wf_b2_soa_destroy(&smod);
    }
    free(bin_buf);
    if (m_ok)
    {
        wf_opt_mod_destroy(&mod);
    }
    if (b_ok)
    {
        wf_opt_mod_destroy(&built);
    }
    return ok;
}


// Whether B2's checker finds its own seeded faults (tests/compiler/opt/b2_faults.c) in the functions with values of more than 16 bytes
// or masks: all that were written with them, and every eighth of the others' twins.
static bool b2_run_wide_faults(B2xSuite* s, bool every)
{
    uint8_t* const skipped = (uint8_t*)malloc((size_t)s->mod.func_count + 1u);
    bool ok = skipped != NULL;
    if (ok)
    {
        for (uint32_t fi = 0u; fi < s->mod.func_count; fi += 1u)
        {
            skipped[fi] = b2x_has_wide(&s->mod, &s->mod.funcs[fi]) ? 0u : 1u;
        }
        for (uint32_t c = 0u; c < s->gen.count; c += 1u)
        {
            const uint32_t fi = s->mod.syms[s->gen.cases[c].sym].func_idx;
            skipped[fi] = s->gen.cases[c].beside != 0u && c % 8u != 0u ? 1u : skipped[fi];
        }
        ok = b2_run_faults(&s->mod, &s->code.soa, &s->code.work, &s->scratch, skipped, false, every, false);
    }
    free(skipped);
    return ok;
}

// Makes the generated functions and runs them over INPUTS inputs at most, as operations and, in processes beside this one, as native code,
// with the checker's faults beside both. COVERED, if not NULL, is a module whose shapes of operation they must have. The usual number of inputs has the seeded
// faults with it, which fewer may miss, and a twin with wide values of every function. Fewer inputs are for a slow build, and have
// a quarter of the twins. With EVERY, the checker's faults and the native code's are at each place where they may be, and not at some.
static bool b2_run_exec(const WfOptModule* covered, uint32_t inputs, bool every)
{
    B2xSuite* const s = (B2xSuite*)calloc(1u, sizeof(B2xSuite));
    const uint64_t t0 = b2x_now_ns();
    const bool faults = inputs == BUSTER_B2X_RUN_CAP;
    const bool made = s != NULL && b2x_suite_make(s, faults ? 1u : 4u);
    bool ok = made;
    if (made)
    {
        // Whole lines, since two processes write them.
        (void)setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
        printf("[exec] made: %u functions (%.0f ms)\n", s->gen.count, (double)(b2x_now_ns() - t0) / 1e6);
        (void)fflush(NULL);
        const pid_t native = fork();
        if (native == 0)
        {
            exit(b2n_run_suite(s, inputs, faults, every) ? 0 : 1);
        }
        const pid_t checked = faults ? fork() : 0;
        if (faults && checked == 0)
        {
            exit(wf_opt_ir_arena_init(&s->scratch, UINT64_C(16) << 20) && b2_run_wide_faults(s, every) ? 0 : 1);
        }
        int status = 0;
        ok = b2x_run_suite(s, covered, inputs, faults);
        ok = b2_check_suite_prices(s) && ok;
        ok = (!faults || b2x_ended_well(checked, &status)) && ok;
        ok = b2x_ended_well(native, &status) && ok;
    }
    if (s != NULL)
    {
        b2x_suite_close(s);
    }
    free(s);
    return ok;
}

// Each of these branches reads a home across a write, so B2 reserves 18 more numbers on top of the 64 homes.
// Check the first cache line outside the arena even when a later allocation fails and the solver gives up.
static bool b2_run_branch_slots(bool quiet)
{
    char ir[4096];
    size_t at = (size_t)snprintf(ir, sizeof(ir), "fn @f(i1) -> void [auto] {\n  homes [i1");
    for (uint32_t h = 1u; h < 64u; h += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, ", i1");
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "]\nbb0:\n  %%0:i1 = param 0\n  home_write %%h0 = %%0\n  br bb1\n");
    for (uint32_t b = 1u; b <= 18u; b += 1u)
    {
        at += (size_t)snprintf(ir + at, sizeof(ir) - at, "bb%u:\n  home_write %%h0 = %%0\n  cond_br %%h0, bb%u, bb20\n", b, b + 1u);
    }
    at += (size_t)snprintf(ir + at, sizeof(ir) - at, "bb19:\n  ret\nbb20:\n  ret\n}\n");
    B2xSuite s;
    const WfOptB2FuncOut* const full = b2_mask_compile(&s, ir, at, NULL);
    bool ok = full != NULL && full->val_count == full->inst_count + 64u + 18u;
    WfOptIrArena* const work = &s.code.work.arena;
    const size_t cap = work->cap;
    bool solved = false;
    for (size_t limit = 64u; ok && !solved && limit + 64u <= cap; limit += 64u)
    {
        WfOptB2FuncOut out;
        memset(work->base + limit, 0xa5, 64u);
        work->cap = limit;
        solved = wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_LIVE, false, &out);
        for (size_t i = 0u; i < 64u && ok; i += 1u)
        {
            ok = work->base[limit + i] == 0xa5;
        }
        if (!ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [B2 branch copies] wrote past %zu bytes\n", limit);
        }
    }
    work->cap = cap;
    b2_mask_close(&s);
    if (ok && solved && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: 64 homes and 18 branch copies stay inside the arena\n");
    }
    return ok && solved;
}

#define BUSTER_B2_HOME_OP(opcode, fl, dst, s0, s1, s2, extra) \
    { .op = (uint8_t)(opcode), .width = 8u, .flags = (uint8_t)(fl), .v_dst = (dst), .v_src0 = (s0), .v_src1 = (s1), .v_src2 = (s2), .aux = (extra) }

typedef struct B2HomeCase B2HomeCase;
struct B2HomeCase
{
    const char* name;
    const WfOptHomeWrite* writes;
    uint32_t write_count;
    uint32_t body_count;
    uint32_t op_count;
    const WfOptMop* ops;
    const WfOptMop* want;
    uint32_t want_count;
    uint32_t hw_at[4];
    uint32_t term_used;
};

static const WfOptHomeWrite b2_home_w_ties[] = { { 0u, 1u }, { 1u, 2u }, { 2u, 3u } };
static const WfOptHomeWrite b2_home_w_calls[] = { { 0u, 1u }, { 1u, 2u } };
static const WfOptHomeWrite b2_home_w_mutual[] = { { 0u, 1u }, { 1u, 8u }, { 2u, 14u } };
static const WfOptHomeWrite b2_home_w_shared[] = { { 0u, 1u }, { 2u, 1u } };

static const WfOptMop b2_home_in_ties[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 4u, 8u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_VEC, BUSTER_WF_VMOP_F_TWO_ADDR, 2u, 5u, 9u, 6u, WF_VEC_MADDF64),
    BUSTER_B2_HOME_OP(WF_MOP2_SUB_RR, BUSTER_WF_VMOP_F_TWO_ADDR, 3u, 7u, 10u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_ties[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 8u, 8u, 4u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_VEC, BUSTER_WF_VMOP_F_TWO_ADDR, 9u, 9u, 5u, 6u, WF_VEC_MADDF64 | (1u << 8)),
    BUSTER_B2_HOME_OP(WF_MOP2_SUB_RR, BUSTER_WF_VMOP_F_TWO_ADDR, 3u, 7u, 10u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 10u, 3u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_calls[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 1u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 2u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 2u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_calls[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 1u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 9u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 9u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_snap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 4u, 5u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 2u, 6u, 7u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 2u, 8u, 8u, 0u),
};
static const WfOptMop b2_home_want_snap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 4u, 5u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 9u, 6u, 7u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_MOV_RR, 0u, 12u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 9u, 12u, 12u, 0u),
};

static const WfOptMop b2_home_in_slots[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 1u, 14u, 1u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_OR_RR, 0u, 5u, 2u, 1u, 9u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 1u, 9u, 14u, 0u),
};
static const WfOptMop b2_home_want_slots[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 8u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 8u, 14u, 8u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_OR_RR, 0u, 5u, 2u, 8u, 9u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 10u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 8u, 9u, 14u, 0u),
};

static const WfOptMop b2_home_in_mutual[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_mutual[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 9u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 10u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_next[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 8u, 5u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_next[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 8u, 5u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 14u, 14u, 14u, 0u),
};

static const WfOptHomeWrite b2_home_w_single_home[] = { { 0u, 9u } };

static const WfOptMop b2_home_in_s_defcall[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 1u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 1u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_defcall[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 8u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 8u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_s_latecall[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 4u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_latecall[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_CALL_REL, BUSTER_WF_VMOP_F_SIDE_EFFECT, 4u, 14u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_s_snap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 1u, 8u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_snap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_MOV_RR, 0u, 12u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 1u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 1u, 12u, 14u, 0u),
};

static const WfOptMop b2_home_in_s_remap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 8u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 5u, 1u, 1u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_remap[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 8u, 8u, 2u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 5u, 8u, 8u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_s_noread[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 5u, 6u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_noread[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 8u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_XOR_RR, 0u, 4u, 5u, 6u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 4u, 14u, 14u, 0u),
};

static const WfOptMop b2_home_in_s_hcopy[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 8u, 14u, 14u, 0u),
};
static const WfOptMop b2_home_want_s_hcopy[] = {
    BUSTER_B2_HOME_OP(WF_MOP2_ADD_RR, BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_COMMUT, 1u, 2u, 3u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_MOV_RR, 0u, 12u, 8u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_HOME_MOV, 0u, 8u, 9u, 14u, 14u, 0u),
    BUSTER_B2_HOME_OP(WF_MOP2_RET, BUSTER_WF_VMOP_F_SIDE_EFFECT, 14u, 12u, 14u, 14u, 0u),
};

static const B2HomeCase b2_home_cases[] = {
    { "a read right after the definition", b2_home_w_calls, 1u, 2u, 3u, b2_home_in_next, b2_home_want_next, 4u, { 2u }, 0u },
    { "single write: defining call reading home and term use", b2_home_w_calls, 1u, 1u, 2u, b2_home_in_s_defcall, b2_home_want_s_defcall, 2u, { 0u }, 0u },
    { "single write: later call blocks coalescing", b2_home_w_calls, 1u, 2u, 3u, b2_home_in_s_latecall, b2_home_want_s_latecall, 4u, { 2u }, 0u },
    { "single write: terminator snapshot blocks coalescing", b2_home_w_calls, 1u, 1u, 2u, b2_home_in_s_snap, b2_home_want_s_snap, 4u, { 2u }, 1u },
    { "single write: commutable tie and suffix remap", b2_home_w_calls, 1u, 2u, 3u, b2_home_in_s_remap, b2_home_want_s_remap, 3u, { 0u }, 0u },
    { "single write: coalesced with no later reader", b2_home_w_calls, 1u, 2u, 3u, b2_home_in_s_noread, b2_home_want_s_noread, 3u, { 0u }, 0u },
    { "single write: home-to-home copy with terminator snapshot", b2_home_w_single_home, 1u, 1u, 2u, b2_home_in_s_hcopy, b2_home_want_s_hcopy, 4u, { 2u }, 1u },
    { "ties: commutable, write_over, conflict", b2_home_w_ties, 3u, 3u, 4u, b2_home_in_ties, b2_home_want_ties, 5u, { 0u, 1u, 3u }, 0u },
    { "defining call vs later call", b2_home_w_calls, 2u, 2u, 3u, b2_home_in_calls, b2_home_want_calls, 4u, { 2u, 1u }, 0u },
    { "terminator snapshot and value use", b2_home_w_calls, 2u, 2u, 3u, b2_home_in_snap, b2_home_want_snap, 5u, { 3u, 1u }, 1u },
    { "all source slots and shared value", b2_home_w_shared, 2u, 3u, 4u, b2_home_in_slots, b2_home_want_slots, 5u, { 0u, 3u }, 0u },
    { "mutual writes, foreign home and sentinel values", b2_home_w_mutual, 3u, 1u, 2u, b2_home_in_mutual, b2_home_want_mutual, 5u, { 1u, 2u, 3u }, 0u },
};

static bool b2_home_eq(const WfOptMop* m, const WfOptMop* e)
{
    const bool eq = m->op == e->op && m->width == e->width && m->flags == e->flags && m->v_dst == e->v_dst &&
                    m->v_src0 == e->v_src0 && m->v_src1 == e->v_src1 && m->v_src2 == e->v_src2 && m->aux == e->aux;
    return eq;
}

// K-Match's home-write resolver on one hand-made block: values 0..7, homes h0..h3 at 8..11 (home_end 12),
// snapshot temps 12..13, and 14 as the non-instruction sentinel. Each row fixes the exact operation stream,
// hw_at offsets, snapshot use and alias cleanup; a reverse scan must keep all of them.
static bool b2_run_home_match(bool quiet)
{
    const uint32_t ni = 8u;
    const uint32_t nh = 4u;
    const uint32_t nval = 14u;
    bool ok = true;
    for (uint32_t c = 0u; c < sizeof(b2_home_cases) / sizeof(b2_home_cases[0]) && ok; c += 1u)
    {
        const B2HomeCase* const cs = &b2_home_cases[c];
        WfOptMop buf[32];
        WfOptMop* const origin = buf + 8u;
        WfOptMop* const term_m = origin + cs->body_count;
        WfOptMop* const end_m = origin + cs->op_count;
        for (uint32_t i = 0u; i < cs->op_count; i += 1u)
        {
            origin[i] = cs->ops[i];
        }
        WfOptHomeWrite writes[4];
        memcpy(writes, cs->writes, cs->write_count * sizeof(writes[0]));
        WfOptBlock block = { 0 };
        block.hw_count = cs->write_count;
        WfOptFunc fn = { 0 };
        fn.blocks = &block;
        fn.home_writes = writes;
        uint8_t sf_op[8];
        uint8_t sf_ty[14];
        uint32_t sf_op0[8] = { 0u };
        memset(sf_op, WF_IR_OP_ADD, sizeof(sf_op));
        memset(sf_ty, WF_IR_TY_I64, sizeof(sf_ty));
        WfOptSoAFunc sf = { 0 };
        sf.inst_count = ni;
        sf.home_count = nh;
        sf.val_count = nval;
        sf.op = sf_op;
        sf.ty = sf_ty;
        sf.op0 = sf_op0;
        uint32_t inst_bb[8] = { 0u };
        uint32_t use_cnt[14] = { 0u };
        uint8_t hw_live[4] = { 0u };
        uint8_t hw_written_bb[4] = { 0u };
        uint32_t hw_at[4] = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
        uint32_t tmp_at[4] = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
        for (uint32_t k = 0u; k < cs->write_count; k += 1u)
        {
            hw_live[k] = 1u;
            hw_written_bb[writes[k].home] = 1u;
        }
        uint64_t no_coal_bits[1] = { 0u };
        uint32_t home_last_read[4] = { 0u };
        uint32_t def_vmop[8] = { 0u };
        uint32_t coal_alias[8];
        uint32_t coal_list[8] = { 0u };
        memset(coal_alias, 0xFF, sizeof(coal_alias));
        WfB2SoaCtx ctx = { 0 };
        ctx.inst_bb = inst_bb;
        ctx.use_cnt = use_cnt;
        ctx.hw_live = hw_live;
        ctx.hw_at = hw_at;
        ctx.tmp_at = tmp_at;
        uint32_t term_tmp_used = 0u;
        WfOptMop* const got = wf_b2_soa_match_block_homes(&sf, &fn, &ctx, 0u, origin, term_m, end_m, no_coal_bits,
                                                          hw_written_bb, home_last_read, def_vmop, coal_alias, coal_list,
                                                          &term_tmp_used);
        const uint32_t added = cs->want_count - cs->op_count;
        bool case_ok = got == origin - added && term_tmp_used == cs->term_used;
        for (uint32_t i = 0u; i < cs->want_count && case_ok; i += 1u)
        {
            case_ok = b2_home_eq(&got[i], &cs->want[i]);
        }
        for (uint32_t k = 0u; k < cs->write_count && case_ok; k += 1u)
        {
            case_ok = hw_at[k] == cs->hw_at[k];
        }
        for (uint32_t v = 0u; v < ni && case_ok; v += 1u)
        {
            case_ok = coal_alias[v] == UINT32_MAX;
        }
        if (case_ok)
        {
            case_ok = cs->term_used != 0u ? tmp_at[0] == 0u && tmp_at[1] == cs->body_count
                                          : tmp_at[0] == UINT32_MAX && tmp_at[1] == UINT32_MAX;
        }
        if (!case_ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [home match]: %s\n", cs->name);
            ok = false;
        }
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: K-Match home writes keep ties, calls, snapshots, slots, foreign and shared values\n");
    }
    return ok;
}

// Whether each write of a variable gets its block, whatever the order of the blocks' writes and with some between them that no reachable block has.
static bool b2_run_write_blocks(bool quiet)
{
    // Blocks 0 to 5, of which 3 isn't reachable: its writes are 4 and 5. Block 4 has none, but says that they'd start inside block 2's.
    static const uint32_t froms[6] = { 6u, 0u, 1u, 4u, 2u, 8u };
    static const uint32_t counts[6] = { 2u, 1u, 3u, 2u, 0u, 1u };
    static const uint32_t order[5] = { 0u, 2u, 4u, 1u, 5u };
    static const uint32_t want[10] = { 1u, 2u, 2u, 2u, 6u, 6u, 0u, 0u, 5u, 6u };
    WfOptBlock blocks[6];
    WfOptFunc fn;
    WfOptB2FuncOut out;
    uint32_t rpo[5];
    uint32_t starts[12] = { 0u };
    uint32_t got[10] = { 0u };
    memset(blocks, 0, sizeof(blocks));
    memset(&fn, 0, sizeof(fn));
    memset(&out, 0, sizeof(out));
    for (uint32_t b = 0u; b < 6u; b += 1u)
    {
        blocks[b].hw_off = froms[b];
        blocks[b].hw_count = counts[b];
    }
    memcpy(rpo, order, sizeof(rpo));
    fn.blocks = blocks;
    fn.block_count = 6u;
    fn.home_write_count = 10u;
    out.rpo_order = rpo;
    out.rpo_count = 5u;
    wf_b2_soa_home_write_blocks(&fn, &out, starts, got);
    const bool right = memcmp(got, want, sizeof(got)) == 0;
    if (!right)
    {
        fprintf(stderr, "SELF-TEST FAIL [liveness]: a variable's write got another block than its own\n");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: ten writes of variables got their blocks, or none if only an unreachable one has them\n");
    }
    return right;
}

static bool b2_agg_memcpy_overlapped;

static void* b2_agg_copy_helper(void* dst, const void* src, size_t n)
{
    const uintptr_t da = (uintptr_t)dst;
    const uintptr_t sa = (uintptr_t)src;
    if (n != 0u && da < sa + n && sa < da + n)
    {
        b2_agg_memcpy_overlapped = true;
    }
    return memmove(dst, src, n);
}

// Indirect calls into freshly mmap'd JIT code pages bypass Clang UBSan's -fsanitize=function preamble check at [fn - 8].
static __attribute__((no_sanitize("function"))) void b2_call_agg_copy_jit(const void* code, uint8_t* buf)
{
    typedef void (*B2AggCopyFn)(uint8_t*);
    B2AggCopyFn fn_ptr = NULL;
    memcpy(&fn_ptr, &code, sizeof(fn_ptr));
    fn_ptr(buf);
}

// IR-interpreter vs native x86-64 differential for AGG_LOAD + AGG_STORE overlap, disjoint, cross-root dynamic-offset, and 16-byte single-piece controls.
static bool b2_run_agg_overlap_diff(bool quiet)
{
    static const struct
    {
        const char* name;
        const char* custom_body;
        uint32_t src_off;
        uint32_t dst_off;
        uint32_t size;
        uint32_t piece;
        uint32_t want_mops;
        uint8_t want_op;
    } cases[14] = {
        { "fwd16_p0", NULL, 0u, 8u, 16u, 0u, 2u, WF_MOP2_COPY },
        { "bwd16_p0", NULL, 8u, 0u, 16u, 0u, 2u, WF_MOP2_COPY },
        { "fwd24_p0", NULL, 0u, 8u, 24u, 0u, 2u, WF_MOP2_COPY },
        { "bwd24_p0", NULL, 8u, 0u, 24u, 0u, 2u, WF_MOP2_COPY },
        { "disj16_p0", NULL, 0u, 16u, 16u, 0u, 1u, WF_MOP2_COPY },
        { "fwd16_p16", NULL, 0u, 8u, 16u, 16u, 1u, WF_MOP2_COPY },
        { "bwd16_p16", NULL, 8u, 0u, 16u, 16u, 1u, WF_MOP2_COPY },
        { "fwd80_p0", NULL, 0u, 8u, 80u, 0u, 2u, WF_MOP2_MEMCPY },
        { "bwd80_p0", NULL, 8u, 0u, 80u, 0u, 2u, WF_MOP2_MEMCPY },
        { "self80_p0", NULL, 0u, 0u, 80u, 0u, 2u, WF_MOP2_MEMCPY },
        { "disj80_p0", NULL, 0u, 80u, 80u, 0u, 1u, WF_MOP2_MEMCPY },
        {
            "xalloca_dyn_fwd16",
            "  %0:ptr = param 0\n"
            "  %1:ptr = alloca size 16 align 8\n"
            "  %2:ptr = alloca size 24 align 8\n"
            "  %3:i64 = iconst 8\n"
            "  %4:i64 = iconst 16\n"
            "  %5:i64 = load %0 align 1 alias 0\n"
            "  store %2, %5 align 1 alias 0\n"
            "  %6:ptr = ptradd %0, %3\n"
            "  %7:ptr = ptradd %2, %3\n"
            "  %8:i64 = load %6 align 1 alias 0\n"
            "  store %7, %8 align 1 alias 0\n"
            "  %9:ptr = ptradd %0, %4\n"
            "  %10:ptr = ptradd %2, %4\n"
            "  %11:i64 = load %9 align 1 alias 0\n"
            "  store %10, %11 align 1 alias 0\n"
            "  %12:i64 = ptrtoint %1\n"
            "  %13:i64 = ptrtoint %2\n"
            "  %14:i64 = sub %13, %12\n"
            "  %15:i64 = add %14, %3\n"
            "  %16:ptr = ptradd %1, %15\n"
            "  %17:agg = agg.load %2 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %16, %17 size 16 piece 0 align 1 alias 0\n"
            "  %18:i64 = load %2 align 1 alias 0\n"
            "  store %0, %18 align 1 alias 0\n"
            "  %19:i64 = load %7 align 1 alias 0\n"
            "  store %6, %19 align 1 alias 0\n"
            "  %20:i64 = load %10 align 1 alias 0\n"
            "  store %9, %20 align 1 alias 0\n"
            "  ret\n",
            0u, 0u, 16u, 0u, 2u, WF_MOP2_COPY,
        },
        {
            "param_dyn_to_alloca16",
            "  %0:ptr = param 0\n"
            "  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = iconst 8\n"
            "  %3:i64 = iconst 16\n"
            "  %4:i64 = load %0 align 1 alias 0\n"
            "  store %1, %4 align 1 alias 0\n"
            "  %5:ptr = ptradd %0, %2\n"
            "  %6:ptr = ptradd %1, %2\n"
            "  %7:i64 = load %5 align 1 alias 0\n"
            "  store %6, %7 align 1 alias 0\n"
            "  %8:ptr = ptradd %0, %3\n"
            "  %9:ptr = ptradd %1, %3\n"
            "  %10:i64 = load %8 align 1 alias 0\n"
            "  store %9, %10 align 1 alias 0\n"
            "  %11:i64 = ptrtoint %0\n"
            "  %12:i64 = ptrtoint %1\n"
            "  %13:i64 = sub %12, %11\n"
            "  %14:i64 = add %13, %2\n"
            "  %15:ptr = ptradd %0, %14\n"
            "  %16:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %15, %16 size 16 piece 0 align 1 alias 0\n"
            "  %17:i64 = load %1 align 1 alias 0\n"
            "  store %0, %17 align 1 alias 0\n"
            "  %18:i64 = load %6 align 1 alias 0\n"
            "  store %5, %18 align 1 alias 0\n"
            "  %19:i64 = load %9 align 1 alias 0\n"
            "  store %8, %19 align 1 alias 0\n"
            "  ret\n",
            0u, 0u, 16u, 0u, 2u, WF_MOP2_COPY,
        },
        {
            "xalloca_inbounds_disj16",
            "  %0:ptr = param 0\n"
            "  %1:ptr = alloca size 32 align 8\n"
            "  %2:ptr = alloca size 32 align 8\n"
            "  %3:i64 = iconst 0\n"
            "  %4:i64 = iconst 8\n"
            "  %5:i64 = iconst 16\n"
            "  %6:i64 = iconst 24\n"
            "  %7:i64 = load %0 align 1 alias 0\n"
            "  store %2, %7 align 1 alias 0\n"
            "  %8:ptr = ptradd %0, %4\n"
            "  %9:ptr = ptradd %2, %4\n"
            "  %10:i64 = load %8 align 1 alias 0\n"
            "  store %9, %10 align 1 alias 0\n"
            "  %11:ptr = ptradd %0, %5\n"
            "  %12:ptr = ptradd %2, %5\n"
            "  %13:i64 = load %11 align 1 alias 0\n"
            "  store %12, %13 align 1 alias 0\n"
            "  %14:ptr = ptradd %0, %6\n"
            "  %15:ptr = ptradd %2, %6\n"
            "  %16:i64 = load %14 align 1 alias 0\n"
            "  store %15, %16 align 1 alias 0\n"
            "  store %1, %3 align 1 alias 0\n"
            "  %17:ptr = ptradd %1, %4\n"
            "  store %17, %3 align 1 alias 0\n"
            "  %18:ptr = ptradd %1, %5\n"
            "  store %18, %3 align 1 alias 0\n"
            "  %19:ptr = ptradd %1, %6\n"
            "  store %19, %3 align 1 alias 0\n"
            "  %20:agg = agg.load %9 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %17, %20 size 16 piece 0 align 1 alias 0\n"
            "  %21:i64 = load %1 align 1 alias 0\n"
            "  store %0, %21 align 1 alias 0\n"
            "  %22:i64 = load %17 align 1 alias 0\n"
            "  store %8, %22 align 1 alias 0\n"
            "  %23:i64 = load %18 align 1 alias 0\n"
            "  store %11, %23 align 1 alias 0\n"
            "  %24:i64 = load %19 align 1 alias 0\n"
            "  store %14, %24 align 1 alias 0\n"
            "  ret\n",
            0u, 0u, 16u, 0u, 1u, WF_MOP2_COPY,
        },
    };
    uint8_t init_buf[160];
    char hex_buf[321];
    for (uint32_t k = 0u; k < 160u; k += 1u)
    {
        init_buf[k] = (uint8_t)((k * 13u + 7u) & 0xFFu);
        snprintf(hex_buf + k * 2u, 3u, "%02x", (unsigned)init_buf[k]);
    }
    bool ok = true;
    uint8_t* const page = (uint8_t*)mmap(NULL, 4096u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    WfOptIrArena enc_arena;
    WfOptEncWork enc;
    memset(&enc_arena, 0, sizeof(enc_arena));
    memset(&enc, 0, sizeof(enc));
    const bool page_ok = page != MAP_FAILED && wf_opt_ir_arena_init(&enc_arena, UINT64_C(2) << 20) &&
                         wf_opt_enc_work_init(&enc, &enc_arena, 4096u);
    ok = page_ok;
    for (uint32_t ci = 0u; ci < 14u && ok; ci += 1u)
    {
        char ir[3072];
        char why[256] = "";
        int nlen = 0;
        if (cases[ci].custom_body != NULL)
        {
            nlen = snprintf(ir, sizeof(ir),
                            "global @buf data align 16 size 160 = hex \"%s\"\n"
                            "fn @copy(ptr) -> void [auto] {\nbb0:\n%s}\n",
                            hex_buf, cases[ci].custom_body);
        }
        else
        {
            nlen = snprintf(
                ir, sizeof(ir),
                "global @buf data align 16 size 160 = hex \"%s\"\n"
                "fn @copy(ptr) -> void [auto] {\n"
                "bb0:\n"
                "  %%0:ptr = param 0\n"
                "  %%1:i64 = iconst %u\n"
                "  %%2:ptr = ptradd %%0, %%1\n"
                "  %%3:i64 = iconst %u\n"
                "  %%4:ptr = ptradd %%0, %%3\n"
                "  %%5:agg = agg.load %%2 size %u piece %u align 1 alias 0\n"
                "  agg.store %%4, %%5 size %u piece %u align 1 alias 0\n"
                "  ret\n"
                "}\n",
                hex_buf, cases[ci].src_off, cases[ci].dst_off, cases[ci].size, cases[ci].piece, cases[ci].size, cases[ci].piece);
        }
        B2xSuite s;
        WfOptIrArena v_arena;
        WfOptEmitOut emit;
        memset(&s, 0, sizeof(s));
        memset(&v_arena, 0, sizeof(v_arena));
        memset(&emit, 0, sizeof(emit));
        const bool built = nlen > 0 && (size_t)nlen < sizeof(ir) && wf_opt_ir_arena_init(&v_arena, UINT64_C(2) << 20) &&
                           wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) &&
                           wf_opt_parse_ir(ir, (size_t)nlen, &s.mod, why, sizeof(why)) &&
                           wf_opt_verify_module(&v_arena, &s.mod).ok && b2x_compile(&s.code, &s.mod);
        if (!built)
        {
            fprintf(stderr, "SELF-TEST FAIL [agg_overlap] %s: IR build/verify/B2 failed (%s)\n", cases[ci].name,
                    why[0] != '\0' ? why : "init/verify/compile");
            ok = false;
        }
        else
        {
            // 1. Run IR interpreter on @buf via param 0.
            WfInterpState ist;
            WfOptInterpResult ires;
            wf_interp_open(&ist, &s.mod, BUSTER_WF_INTERP_VA_OBJ_BASE, 0u, &ires);
            const uint32_t copy_sym = wf_opt_mod_find_sym(&s.mod, "copy", 4u);
            uint8_t ir_buf[160];
            bool ir_ok = ires.ok && copy_sym != UINT32_MAX && ist.objs != NULL && ist.obj_count >= 1u &&
                         ist.objs[0].size == 160u && ist.objs[0].data != NULL;
            if (ir_ok)
            {
                const WfInterpVal arg = { .ty = WF_IR_TY_PTR, .v.u64 = ist.objs[0].base };
                wf_interp_call(&ist, copy_sym, &arg, 1u);
                const size_t ioff = (size_t)(ist.objs[0].base - ist.objs[0].page_base);
                ir_ok = ires.ok && ist.objs[0].size == 160u && ist.objs[0].data != NULL;
                if (ir_ok)
                {
                    memcpy(ir_buf, ist.objs[0].data + ioff, 160u);
                }
            }
            wf_interp_close(&ist);
            wf_opt_interp_result_destroy(&ires);

            // 2. Check emitted B2 MOP counts.
            uint32_t mops_seen = 0u;
            const WfOptB2FuncOut* const fout = &s.code.outs[0];
            for (uint32_t k = 0u; k < fout->pmop_count; k += 1u)
            {
                mops_seen += fout->pmops[k].op == cases[ci].want_op ? 1u : 0u;
            }

            // 3. Emit + encode real x86-64 machine code and execute natively on native_buf.
            const bool emitted = wf_opt_emit_func(&s.code.work.arena, &s.mod, &s.mod.funcs[0], fout, s.code.work.isa, false, &emit);
            uint32_t* const label_off = emitted ? (uint32_t*)wf_opt_ir_arena_alloc(&s.code.work.arena, (size_t)emit.label_count * sizeof(uint32_t), 4u) : NULL;
            WfOptEncReloc* const relocs = emitted ? (WfOptEncReloc*)wf_opt_ir_arena_alloc(&s.code.work.arena, ((size_t)emit.op_count + 1u) * sizeof(WfOptEncReloc), 8u) : NULL;
            const bool prot_rw = mprotect(page, 4096u, PROT_READ | PROT_WRITE) == 0;
            const WfOptEncJob job = {
                .ops = emit.ops,
                .op_count = emit.op_count,
                .label_count = emit.label_count,
                .label_op = emit.label_op,
                .label_off = label_off,
                .out = page,
                .out_cap = 3584u,
                .text_base = 0u,
                .relocs = relocs,
                .reloc_cap = emit.op_count + 1u,
                .isa = s.mod.funcs[0].isa,
            };
            const WfOptEncResult er = (emitted && prot_rw && label_off != NULL && relocs != NULL)
                                          ? wf_opt_enc_job(&job, &enc)
                                          : (WfOptEncResult){ .status = WF_ENC_ERR_OUT_CAP };
            bool reloc_ok = er.status == WF_ENC_OK;
            if (reloc_ok && er.reloc_count != 0u)
            {
                const uint32_t thunk_off = (er.bytes + 15u) & ~15u;
                const uint64_t helper_addr = (uint64_t)(uintptr_t)&b2_agg_copy_helper;
                page[thunk_off + 0u] = 0x48u;
                page[thunk_off + 1u] = 0xB8u;
                memcpy(page + thunk_off + 2u, &helper_addr, 8u);
                page[thunk_off + 10u] = 0xFFu;
                page[thunk_off + 11u] = 0xE0u;
                for (uint32_t rk = 0u; rk < er.reloc_count; rk += 1u)
                {
                    const int32_t disp = (int32_t)((int64_t)thunk_off + relocs[rk].addend - (int64_t)relocs[rk].offset);
                    memcpy(page + relocs[rk].offset, &disp, sizeof(disp));
                }
            }
            uint8_t native_buf[160];
            memcpy(native_buf, init_buf, 160u);
            b2_agg_memcpy_overlapped = false;
            const bool prot_rx = reloc_ok && mprotect(page, 4096u, PROT_READ | PROT_EXEC) == 0;
            if (prot_rx)
            {
                b2_call_agg_copy_jit(page, native_buf);
            }
            const bool bytes_match = ir_ok && prot_rx && !b2_agg_memcpy_overlapped && memcmp(native_buf, ir_buf, 160u) == 0;
            const bool mops_ok = mops_seen == cases[ci].want_mops;
            if (!bytes_match || !mops_ok)
            {
                fprintf(stderr, "SELF-TEST FAIL [agg_overlap] %s: ir_ok=%d prot_rx=%d memcpy_overlap=%d bytes_match=%d mops=%u (want %u)\n",
                        cases[ci].name, (int)ir_ok, (int)prot_rx, (int)b2_agg_memcpy_overlapped, (int)bytes_match, mops_seen, cases[ci].want_mops);
                ok = false;
            }
        }
        b2x_free(&s.code);
        wf_opt_mod_destroy(&s.mod);
        wf_opt_ir_arena_destroy(&v_arena);
    }
    if (page != MAP_FAILED)
    {
        (void)munmap(page, 4096u);
    }
    wf_opt_ir_arena_destroy(&enc_arena);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: 14 AGG_LOAD+AGG_STORE overlap/disjoint/cross-root/16B-piece/80B-memcpy IR-vs-native cases match\n");
    }
    return ok;
}

// Vector shifts by constants (fconst and vec.un from.int of iconst) fold to SSE2 immediate shifts without wrapping counts above 255 (#6150).
static bool b2_run_vec_shift_imm(bool quiet)
{
    static const char ir[] =
        "fn @shl_w(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x5 0x0\n  %2:v128 = vec.bin psllw %0, %1 imm 0\n  ret %2\n}\n"
        "fn @shl_d(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x3 0x0\n  %2:v128 = vec.bin pslld %0, %1 imm 0\n  ret %2\n}\n"
        "fn @shl_q(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0xb 0x0\n  %2:v128 = vec.bin psllq %0, %1 imm 0\n  ret %2\n}\n"
        "fn @shr_w(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x7 0x0\n  %2:v128 = vec.bin psrlw %0, %1 imm 0\n  ret %2\n}\n"
        "fn @shr_d(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0xf 0x0\n  %2:v128 = vec.bin psrld %0, %1 imm 0\n  ret %2\n}\n"
        "fn @shr_q(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x3f 0x0\n  %2:v128 = vec.bin psrlq %0, %1 imm 0\n  ret %2\n}\n"
        "fn @sar_w(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x10 0x0\n  %2:v128 = vec.bin psraw %0, %1 imm 0\n  ret %2\n}\n"
        "fn @sar_d(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x20 0x0\n  %2:v128 = vec.bin psrad %0, %1 imm 0\n  ret %2\n}\n"
        "fn @clamp_256(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x100 0x0\n  %2:v128 = vec.bin pslld %0, %1 imm 0\n  ret %2\n}\n"
        "fn @clamp_hi32(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x100000003 0x0\n  %2:v128 = vec.bin psrad %0, %1 imm 0\n  ret %2\n}\n"
        "fn @ignore_hi64(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x5 0xdeadbeefcafebabe\n  %2:v128 = vec.bin psllq %0, %1 imm 0\n  ret %2\n}\n"
        "fn @zero_cnt(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x0 0x0\n  %2:v128 = vec.bin psrld %0, %1 imm 0\n  ret %2\n}\n"
        "fn @from_i32(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:i32 = iconst 7\n  %2:v128 = vec.un from.int %1 imm 0\n  %3:v128 = vec.bin psllq %0, %2 imm 0\n  ret %3\n}\n"
        "fn @from_i32_neg(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:i32 = iconst 0xffffffff\n  %2:v128 = vec.un from.int %1 imm 0\n  %3:v128 = vec.bin psrlq %0, %2 imm 0\n  ret %3\n}\n"
        "fn @from_i64_hi(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:i64 = iconst 0x100000003\n  %2:v128 = vec.un from.int %1 imm 0\n  %3:v128 = vec.bin psllw %0, %2 imm 0\n  ret %3\n}\n"
        "fn @shared_const(v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = fconst 0x3 0x0\n  %2:v128 = vec.bin pslld %0, %1 imm 0\n  %3:v128 = vec.bin paddd %2, %1 imm 0\n  ret %3\n}\n"
        "fn @var_shift(v128, v128) -> v128 [auto] {\nbb0:\n"
        "  %0:v128 = param 0\n  %1:v128 = param 1\n  %2:v128 = vec.bin pslld %0, %1 imm 0\n  ret %2\n}\n";
    static const uint32_t want_imm[17] = { 5u, 3u, 11u, 7u, 15u, 63u, 16u, 32u, 255u, 255u, 5u, 0u, 7u, 255u, 255u, 3u, 0u };
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    WfOptVerifyResult vr = { 0 };
    vr.ok = true;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(8) << 20) &&
              wf_b2_work_init(&work, UINT64_C(8) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &mod, why, sizeof(why)) && mod.func_count == 17u;
    if (ok)
    {
        vr = wf_opt_verify_module(&scratch, &mod);
        ok = vr.ok && wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(8) << 20);
    }
    const char* bad = ok ? NULL : (!vr.ok ? vr.msg : why);
    for (uint32_t fi = 0u; ok && fi < mod.func_count; fi += 1u)
    {
        WfOptB2FuncOut out;
        memset(&out, 0, sizeof(out));
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
             wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_match(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_ra(&scratch, &mod.funcs[fi], fi, &out, &err);
        if (!ok)
        {
            bad = err.ok ? "B2 failed on vector shift case" : err.msg;
            break;
        }
        uint32_t shift_cnt = 0u;
        uint32_t fconst_cnt = 0u;
        uint32_t iconst_cnt = 0u;
        uint32_t from_int_cnt = 0u;
        WfOptPhysMop sh = { 0 };
        for (uint32_t k = 0u; k < out.pmop_count; k += 1u)
        {
            const WfOptPhysMop pm = out.pmops[k];
            if (pm.op == WF_MOP2_VEC && wf_ir_vec_shapes[wf_ir_vec_what((uint32_t)pm.imm32)] == WF_VEC_SHAPE_SHIFT)
            {
                sh = pm;
                shift_cnt += 1u;
            }
            fconst_cnt += pm.op == WF_MOP2_MOV_FCONST ? 1u : 0u;
            iconst_cnt += pm.op == WF_MOP2_MOV_RI32 || pm.op == WF_MOP2_MOV_RI64 ? 1u : 0u;
            from_int_cnt += pm.op == WF_MOP2_VEC && wf_ir_vec_what((uint32_t)pm.imm32) == WF_VEC_FROM_INT ? 1u : 0u;
        }
        const bool is_imm = (sh.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
        const bool want_fold = fi < 16u;
        if (shift_cnt != 1u)
        {
            ok = false;
            bad = "expected one vector shift pmop";
        }
        else if (want_fold)
        {
            const bool want_fconst = fi == 15u;
            ok = is_imm && sh.src1_reg == BUSTER_WF_B2_REG_NONE && sh.dst_reg == sh.src0_reg &&
                 wf_ir_vec_imm((uint32_t)sh.imm32) == want_imm[fi] && fconst_cnt == (want_fconst ? 1u : 0u) &&
                 iconst_cnt == 0u && from_int_cnt == 0u;
            bad = ok ? NULL : "constant vector shift did not select immediate form with expected count";
        }
        else
        {
            ok = !is_imm && sh.src1_reg != BUSTER_WF_B2_REG_NONE;
            bad = ok ? NULL : "variable vector shift was folded to immediate form";
        }
    }
    wf_b2_work_destroy(&work);
    wf_b2_soa_destroy(&soa);
    wf_opt_ir_arena_destroy(&scratch);
    wf_opt_mod_destroy(&mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [vec_shift_imm]: %s\n", bad != NULL ? bad : "failed");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: constant vector shifts fold to immediate forms and saturate counts above 255\n");
    }
    return ok;
}

// Independent B2 verifier test for AGG_STORE absorption: rejects planted one-copy folds on every overlapping / unknown-offset /
// out-of-bounds / cross-root-unproven / large-self-copy case, and accepts the real two-copy snapshots as well as legal single-piece,
// multi-hop disjoint, in-bounds distinct-alloca, and bare external-root folds.
static bool b2_run_agg_overlap_checker(bool quiet)
{
    static const struct
    {
        const char* name;
        const char* ir;
        bool plant_reject;
        uint32_t size;
        uint8_t copy_op;
    } cases[22] = {
        {
            "fwd16_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "bwd16_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %2 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %0, %3 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "fwd24_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 24 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 24u, WF_MOP2_COPY,
        },
        {
            "fwd80_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 80 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 80 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 80u, WF_MOP2_MEMCPY,
        },
        {
            "self80_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n"
            "  %1:agg = agg.load %0 size 80 piece 0 align 1 alias 0\n"
            "  agg.store %0, %1 size 80 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 80u, WF_MOP2_MEMCPY,
        },
        {
            "hops_ovl16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 4\n  %2:ptr = ptradd %0, %1\n  %3:ptr = ptradd %2, %1\n"
            "  %4:agg = agg.load %0 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "dyn_param16",
            "fn @f(ptr, i64) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = param 1\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "xalloca_dyn_fwd16",
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = alloca size 16 align 8\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = ptrtoint %0\n  %3:i64 = ptrtoint %1\n  %4:i64 = sub %3, %2\n"
            "  %5:i64 = iconst 8\n  %6:i64 = add %4, %5\n  %7:ptr = ptradd %0, %6\n"
            "  %8:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %7, %8 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "xalloca_oob_const16",
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = alloca size 24 align 8\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = iconst 16\n  %3:ptr = ptradd %0, %2\n"
            "  %4:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "xalloca_neg_const16",
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = alloca size 24 align 8\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = iconst -8\n  %3:ptr = ptradd %0, %2\n"
            "  %4:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "param_dyn_to_alloca16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = ptrtoint %0\n  %3:i64 = ptrtoint %1\n  %4:i64 = sub %3, %2\n"
            "  %5:i64 = iconst 8\n  %6:i64 = add %4, %5\n  %7:ptr = ptradd %0, %6\n"
            "  %8:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %7, %8 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "param_const_to_alloca16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = iconst 8192\n  %3:ptr = ptradd %0, %2\n"
            "  %4:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "sym_const_to_alloca16",
            "global @g bss align 8 size 24\n"
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = symaddr @g\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:i64 = iconst 8192\n  %3:ptr = ptradd %0, %2\n"
            "  %4:agg = agg.load %1 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            true, 16u, WF_MOP2_COPY,
        },
        {
            "disj16_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 16\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 16u, WF_MOP2_COPY,
        },
        {
            "fwd16_p16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 16 piece 16 align 1 alias 0\n"
            "  agg.store %2, %3 size 16 piece 16 align 1 alias 0\n  ret\n}\n",
            false, 16u, WF_MOP2_COPY,
        },
        {
            "bwd16_p16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %2 size 16 piece 16 align 1 alias 0\n"
            "  agg.store %0, %3 size 16 piece 16 align 1 alias 0\n  ret\n}\n",
            false, 16u, WF_MOP2_COPY,
        },
        {
            "disj80_p0",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 80\n  %2:ptr = ptradd %0, %1\n"
            "  %3:agg = agg.load %0 size 80 piece 0 align 1 alias 0\n"
            "  agg.store %2, %3 size 80 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 80u, WF_MOP2_MEMCPY,
        },
        {
            "hops_disj16",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n  %3:ptr = ptradd %2, %1\n"
            "  %4:agg = agg.load %0 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %4 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 16u, WF_MOP2_COPY,
        },
        {
            "two_allocas24",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:ptr = alloca size 24 align 8\n  %2:ptr = alloca size 24 align 8\n"
            "  %3:agg = agg.load %0 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %1, %3 size 24 piece 0 align 1 alias 0\n"
            "  %4:agg = agg.load %1 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %2, %4 size 24 piece 0 align 1 alias 0\n"
            "  %5:agg = agg.load %2 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %0, %5 size 24 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 24u, WF_MOP2_COPY,
        },
        {
            "param_to_alloca24",
            "fn @f(ptr) -> void [auto] {\nbb0:\n"
            "  %0:ptr = param 0\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:agg = agg.load %0 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %1, %2 size 24 piece 0 align 1 alias 0\n"
            "  %3:i64 = load %1 align 8 alias 0\n  store %0, %3 align 8 alias 0\n  ret\n}\n",
            false, 24u, WF_MOP2_COPY,
        },
        {
            "xalloca_inbounds_off16",
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = alloca size 32 align 8\n  %1:ptr = alloca size 32 align 8\n"
            "  %2:i64 = iconst 8\n  %3:ptr = ptradd %0, %2\n  %4:ptr = ptradd %1, %2\n"
            "  %5:agg = agg.load %4 size 16 piece 0 align 1 alias 0\n"
            "  agg.store %3, %5 size 16 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 16u, WF_MOP2_COPY,
        },
        {
            "sym_bare_to_alloca24",
            "global @g bss align 8 size 24\n"
            "fn @f() -> void [auto] {\nbb0:\n"
            "  %0:ptr = symaddr @g\n  %1:ptr = alloca size 24 align 8\n"
            "  %2:agg = agg.load %0 size 24 piece 0 align 1 alias 0\n"
            "  agg.store %1, %2 size 24 piece 0 align 1 alias 0\n  ret\n}\n",
            false, 24u, WF_MOP2_COPY,
        },
    };
    bool ok = true;
    for (uint32_t ci = 0u; ci < 22u && ok; ci += 1u)
    {
        char why[256] = "";
        B2xSuite s;
        WfOptIrArena v_arena;
        memset(&s, 0, sizeof(s));
        memset(&v_arena, 0, sizeof(v_arena));
        const bool built = wf_opt_ir_arena_init(&v_arena, UINT64_C(2) << 20) &&
                           wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) &&
                           wf_opt_parse_ir(cases[ci].ir, strlen(cases[ci].ir), &s.mod, why, sizeof(why)) &&
                           wf_opt_verify_module(&v_arena, &s.mod).ok && b2x_compile(&s.code, &s.mod);
        if (!built)
        {
            fprintf(stderr, "SELF-TEST FAIL [agg_overlap_checker] %s: build/B2 failed (%s)\n", cases[ci].name,
                    why[0] != '\0' ? why : "init/verify/compile");
            ok = false;
        }
        else
        {
            const WfOptFunc* const fn = &s.mod.funcs[0];
            const WfOptB2FuncOut* const real_out = &s.code.outs[0];
            WfOptB2VerifyErr real_err;
            memset(&real_err, 0, sizeof(real_err));
            real_err.ok = true;
            const bool real_ok = wf_b2_verify_match(&v_arena, fn, 0u, real_out, &real_err) && real_err.ok;
            uint32_t load_row = UINT32_MAX;
            uint32_t store_row = UINT32_MAX;
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                if (fn->insts[i].op == WF_IR_OP_AGG_LOAD && load_row == UINT32_MAX)
                {
                    load_row = i;
                }
                else if (fn->insts[i].op == WF_IR_OP_AGG_STORE && fn->insts[i].op1 == load_row && store_row == UINT32_MAX)
                {
                    store_row = i;
                }
            }
            if (!real_ok || load_row == UINT32_MAX || store_row == UINT32_MAX)
            {
                fprintf(stderr, "SELF-TEST FAIL [agg_overlap_checker] %s: real verify failed (%s)\n",
                        cases[ci].name, real_err.msg[0] != '\0' ? real_err.msg : "missing load/store");
                ok = false;
            }
            else if (cases[ci].plant_reject)
            {
                // Real lowering must keep the two-copy snapshot (not folded).
                const bool kept_load = real_out->folded_away[load_row] == 0u;
                WfOptMop load_copy;
                memset(&load_copy, 0, sizeof(load_copy));
                bool have_load_copy = false;
                for (uint32_t k = 0u; k < real_out->vmop_count; k += 1u)
                {
                    if (real_out->vmops[k].ir_id == load_row && real_out->vmops[k].op == cases[ci].copy_op)
                    {
                        load_copy = real_out->vmops[k];
                        have_load_copy = true;
                        break;
                    }
                }
                WfOptMop vmops_buf[64];
                uint8_t folded_buf[64];
                uint32_t blk_off[4] = { 0u, 0u, 0u, 0u };
                uint32_t blk_cnt[4] = { 0u, 0u, 0u, 0u };
                uint32_t w = 0u;
                bool mutated = false;
                for (uint32_t k = 0u; k < real_out->vmop_count && w < 64u; k += 1u)
                {
                    WfOptMop m = real_out->vmops[k];
                    if (m.ir_id == load_row)
                    {
                        continue;
                    }
                    if (m.ir_id == store_row && m.op == cases[ci].copy_op && have_load_copy)
                    {
                        m.v_src1 = load_copy.v_src1;
                        m.flags = (uint8_t)((m.flags & ~BUSTER_WF_VMOP_F_HAS_MEM) | (load_copy.flags & BUSTER_WF_VMOP_F_HAS_MEM));
                        m.cc_scale = load_copy.cc_scale;
                        m.aux = load_copy.aux;
                        mutated = true;
                    }
                    vmops_buf[w++] = m;
                }
                memcpy(folded_buf, real_out->folded_away, fn->inst_count);
                folded_buf[load_row] = 1u;
                blk_cnt[0] = w;
                WfOptB2FuncOut planted = *real_out;
                planted.vmops = vmops_buf;
                planted.vmop_count = w;
                planted.bb_vmop_off = blk_off;
                planted.bb_vmop_cnt = blk_cnt;
                planted.folded_away = folded_buf;
                WfOptB2VerifyErr perr;
                memset(&perr, 0, sizeof(perr));
                perr.ok = true;
                wf_opt_ir_arena_reset(&v_arena);
                const bool planted_accepted = wf_b2_verify_match(&v_arena, fn, 0u, &planted, &perr) && perr.ok;
                if (!kept_load || !mutated || planted_accepted || perr.item_idx != store_row)
                {
                    fprintf(stderr, "SELF-TEST FAIL [agg_overlap_checker] %s: kept=%d mut=%d accepted=%d err_item=%u (want store %u)\n",
                            cases[ci].name, (int)kept_load, (int)mutated, (int)planted_accepted, perr.item_idx, store_row);
                    ok = false;
                }
            }
            else
            {
                // Legal one-copy fold: every AGG_LOAD must be folded away and accepted by wf_b2_verify_match above.
                bool all_folded = true;
                for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
                {
                    if (fn->insts[i].op == WF_IR_OP_AGG_LOAD && real_out->folded_away[i] == 0u)
                    {
                        all_folded = false;
                    }
                }
                if (!all_folded)
                {
                    fprintf(stderr, "SELF-TEST FAIL [agg_overlap_checker] %s: legal fold did not absorb AGG_LOAD\n", cases[ci].name);
                    ok = false;
                }
            }
        }
        b2x_free(&s.code);
        wf_opt_mod_destroy(&s.mod);
        wf_opt_ir_arena_destroy(&v_arena);
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: independent checker rejects 13 planted unsafe folds and accepts 9 legal folds\n");
    }
    return ok;
}

// Aggregate return of UNDEF (fallthrough without return, #6215): accepted when the ABI class is present on the IR return,
// still refused when the class is missing, and K-Match / K-RA reject planted faults on the fallthrough WF_MOP2_RET.
static bool b2_run_agg_undef_ret_checker(bool quiet)
{
    static const struct
    {
        const char* name;
        const char* ir;
        const char* missing_cls_ir;
        int32_t bad_cls;
    } cases[2] = {
        {
            "in_memory",
            "fn @f(i32) -> agg 24 in_memory [auto] {\nbb0:\n"
            "  %0:i32 = param 0\n  %1:agg = undef\n  ret %1 abi 2\n}\n",
            "fn @f(i32) -> agg 24 in_memory [auto] {\nbb0:\n"
            "  %0:i32 = param 0\n  %1:agg = undef\n  ret %1\n}\n",
            WF_IR_ABI_INT,
        },
        {
            "in_regs",
            "fn @f(i32) -> agg 16 [auto] {\nbb0:\n"
            "  %0:i32 = param 0\n  %1:agg = undef\n  ret %1 abi 9\n}\n",
            "fn @f(i32) -> agg 16 [auto] {\nbb0:\n"
            "  %0:i32 = param 0\n  %1:agg = undef\n  ret %1\n}\n",
            WF_IR_ABI_SSE,
        },
    };
    bool ok = true;
    for (uint32_t ci = 0u; ci < 2u && ok; ci += 1u)
    {
        char why[256] = "";
        B2xSuite s;
        WfOptIrArena v_arena;
        memset(&s, 0, sizeof(s));
        memset(&v_arena, 0, sizeof(v_arena));
        const bool built = wf_opt_ir_arena_init(&v_arena, UINT64_C(2) << 20) &&
                           wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) &&
                           wf_opt_parse_ir(cases[ci].ir, strlen(cases[ci].ir), &s.mod, why, sizeof(why)) &&
                           wf_opt_verify_module(&v_arena, &s.mod).ok && b2x_compile(&s.code, &s.mod);
        if (!built)
        {
            fprintf(stderr, "SELF-TEST FAIL [agg_undef_ret] %s: build/B2 failed (%s)\n", cases[ci].name,
                    why[0] != '\0' ? why : "init/verify/compile");
            ok = false;
        }
        else
        {
            const WfOptFunc* const fn = &s.mod.funcs[0];
            const WfOptB2FuncOut* const real_out = &s.code.outs[0];
            WfOptB2VerifyErr err;
            memset(&err, 0, sizeof(err));
            err.ok = true;
            const bool real_ok = wf_b2_verify_live_dce(&v_arena, fn, 0u, real_out, &err) &&
                                 wf_b2_verify_match(&v_arena, fn, 0u, real_out, &err) &&
                                 wf_b2_verify_ra(&v_arena, fn, 0u, real_out, &err) && err.ok;
            uint32_t ret_row = UINT32_MAX;
            uint32_t ret_vmop = UINT32_MAX;
            uint32_t ret_pmop = UINT32_MAX;
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                if (fn->insts[i].op == WF_IR_OP_RET)
                {
                    ret_row = i;
                }
            }
            for (uint32_t k = 0u; k < real_out->vmop_count; k += 1u)
            {
                if (real_out->vmops[k].ir_id == ret_row && real_out->vmops[k].op == WF_MOP2_RET)
                {
                    ret_vmop = k;
                }
            }
            for (uint32_t k = 0u; k < real_out->pmop_count; k += 1u)
            {
                if (real_out->pcerts[k].vmop == ret_vmop && real_out->pmops[k].op == WF_MOP2_RET)
                {
                    ret_pmop = k;
                }
            }
            if (!real_ok || ret_row == UINT32_MAX || ret_vmop == UINT32_MAX || ret_pmop == UINT32_MAX ||
                real_out->vmop_count > 32u || real_out->pmop_count > 32u)
            {
                fprintf(stderr, "SELF-TEST FAIL [agg_undef_ret] %s: real verify failed (%s)\n", cases[ci].name,
                        err.msg[0] != '\0' ? err.msg : "missing RET");
                ok = false;
            }
            for (uint32_t fault = 0u; fault < 5u && ok; fault += 1u)
            {
                WfOptMop vmops_buf[32];
                WfOptPhysMop pmops_buf[32];
                memcpy(vmops_buf, real_out->vmops, (size_t)real_out->vmop_count * sizeof(vmops_buf[0]));
                memcpy(pmops_buf, real_out->pmops, (size_t)real_out->pmop_count * sizeof(pmops_buf[0]));
                WfOptB2FuncOut planted = *real_out;
                planted.vmops = vmops_buf;
                planted.pmops = pmops_buf;
                if (fault == 0u)
                {
                    vmops_buf[ret_vmop].disp = cases[ci].bad_cls;
                }
                else if (fault == 1u)
                {
                    vmops_buf[ret_vmop].aux += 8u;
                }
                else if (fault == 2u)
                {
                    vmops_buf[ret_vmop].v_src0 = 0u;
                }
                else if (fault == 3u)
                {
                    pmops_buf[ret_pmop].disp = cases[ci].bad_cls;
                }
                else
                {
                    pmops_buf[ret_pmop].imm32 += 8;
                }
                WfOptB2VerifyErr perr;
                memset(&perr, 0, sizeof(perr));
                perr.ok = true;
                wf_opt_ir_arena_reset(&v_arena);
                const bool accepted = fault < 3u ? (wf_b2_verify_match(&v_arena, fn, 0u, &planted, &perr) && perr.ok)
                                                 : (wf_b2_verify_ra(&v_arena, fn, 0u, &planted, &perr) && perr.ok);
                if (accepted || (fault < 2u && perr.item_idx != ret_row) ||
                    (fault == 2u && perr.item_idx != ret_row && perr.item_idx != ret_vmop))
                {
                    fprintf(stderr, "SELF-TEST FAIL [agg_undef_ret] %s fault %u: accepted=%d item=%u (want %u or %u)\n",
                            cases[ci].name, fault, (int)accepted, perr.item_idx, ret_row, ret_vmop);
                    ok = false;
                }
            }
        }
        b2x_free(&s.code);
        wf_opt_mod_destroy(&s.mod);
        wf_opt_ir_arena_destroy(&v_arena);
        if (ok)
        {
            // An undescribed aggregate return of UNDEF must still be refused by K-Match.
            B2xSuite bad;
            WfOptB2VerifyErr berr;
            memset(&bad, 0, sizeof(bad));
            memset(&berr, 0, sizeof(berr));
            const bool opened = wf_opt_mod_init(&bad.mod, UINT64_C(8) << 20) &&
                                wf_opt_ir_arena_init(&bad.scratch, UINT64_C(16) << 20) &&
                                wf_opt_parse_ir(cases[ci].missing_cls_ir, strlen(cases[ci].missing_cls_ir), &bad.mod, why, sizeof(why)) &&
                                wf_opt_verify_module(&bad.scratch, &bad.mod).ok;
            const bool accepted = opened && b2x_compile(&bad.code, &bad.mod) && b2x_accepted(&bad, 0u, &berr);
            if (!opened || accepted)
            {
                fprintf(stderr, "SELF-TEST FAIL [agg_undef_ret] %s: undescribed undef return was %s\n",
                        cases[ci].name, !opened ? "not parsed" : "accepted");
                ok = false;
            }
            b2x_free(&bad.code);
            wf_opt_ir_arena_destroy(&bad.scratch);
            wf_opt_mod_destroy(&bad.mod);
        }
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: agg_undef_ret_checker (2 cases: valid accepted, missing class and 10 planted faults rejected)\n");
    }
    return ok;
}

typedef struct B2AggUnpackExpect
{
    uint32_t reg_results;
    uint32_t frame_results;
    uint32_t unpacked_params;
    uint32_t frame_params;
    uint32_t lea_frames;
    uint32_t agg_loads;
} B2AggUnpackExpect;

static bool b2_check_agg_unpack_ir(const char* name, const char* ir, uint32_t target_fn,
                                   const B2AggUnpackExpect* expect)
{
    char why[256] = "";
    B2xSuite s;
    WfOptIrArena v_arena;
    memset(&s, 0, sizeof(s));
    memset(&v_arena, 0, sizeof(v_arena));
    bool ok = wf_opt_ir_arena_init(&v_arena, UINT64_C(8) << 20) && wf_opt_mod_init(&s.mod, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, strlen(ir), &s.mod, why, sizeof(why)) && wf_opt_verify_module(&v_arena, &s.mod).ok &&
              b2x_compile(&s.code, &s.mod) && target_fn < s.mod.func_count;
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [agg_unpack] %s: build/B2 failed (%s)\n", name,
                why[0] != '\0' ? why : "init/verify/compile");
    }
    for (uint32_t fi = 0u; fi < s.mod.func_count && ok; fi += 1u)
    {
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        wf_opt_ir_arena_reset(&v_arena);
        if (!wf_b2_verify_live_dce(&v_arena, &s.mod.funcs[fi], fi, &s.code.outs[fi], &err) ||
            !wf_b2_verify_match(&v_arena, &s.mod.funcs[fi], fi, &s.code.outs[fi], &err) ||
            !wf_b2_verify_ra(&v_arena, &s.mod.funcs[fi], fi, &s.code.outs[fi], &err) || !err.ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [agg_unpack] %s fn#%u verify failed [%s]: %s\n", name, fi, err.stage,
                    err.msg);
            ok = false;
        }
    }
    if (ok && expect != NULL)
    {
        const WfOptFunc* const fn = &s.mod.funcs[target_fn];
        const WfOptB2FuncOut* const out = &s.code.outs[target_fn];
        B2AggUnpackExpect got;
        memset(&got, 0, sizeof(got));
        for (uint32_t k = 0u; k < out->vmop_count; k += 1u)
        {
            const WfOptMop* const m = &out->vmops[k];
            if (m->op == WF_MOP2_RESULT)
            {
                if ((m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u)
                {
                    got.frame_results += 1u;
                }
                else
                {
                    got.reg_results += 1u;
                }
            }
            else if (m->op == WF_MOP2_PARAM_IN)
            {
                if (m->cc_scale != 0u)
                {
                    got.unpacked_params += 1u;
                }
                else if ((m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u)
                {
                    got.frame_params += 1u;
                }
            }
            else if (m->op == WF_MOP2_LEA_FRAME)
            {
                got.lea_frames += 1u;
            }
            else if (m->op == WF_MOP2_LOAD && m->ir_id < fn->inst_count && fn->insts[m->ir_id].op == WF_IR_OP_AGG_GET)
            {
                got.agg_loads += 1u;
            }
        }
        if (got.reg_results != expect->reg_results || got.frame_results != expect->frame_results ||
            got.unpacked_params != expect->unpacked_params || got.frame_params != expect->frame_params ||
            got.lea_frames != expect->lea_frames || got.agg_loads != expect->agg_loads)
        {
            fprintf(stderr,
                    "SELF-TEST FAIL [agg_unpack] %s: got(rr=%u fr=%u up=%u fp=%u lea=%u ld=%u) want(rr=%u fr=%u up=%u fp=%u lea=%u ld=%u)\n",
                    name, got.reg_results, got.frame_results, got.unpacked_params, got.frame_params, got.lea_frames,
                    got.agg_loads, expect->reg_results, expect->frame_results, expect->unpacked_params,
                    expect->frame_params, expect->lea_frames, expect->agg_loads);
            ok = false;
        }
    }
    b2x_free(&s.code);
    wf_opt_mod_destroy(&s.mod);
    wf_opt_ir_arena_destroy(&v_arena);
    return ok;
}

// Exhaustive old/new ABI predicate verification plus targeted matcher/RA controls for the B2 aggregate unpack cache,
// 64-parameter cutoff, mixed/padded/vector ABI classes, frame fallback, has_reg_result fixup, and RA pref overflow (#6523).
static bool b2_run_agg_unpack_and_tables(bool quiet)
{
    bool ok = true;
    // 1. Exhaustive check of wf_b2_abi_part_matches_ty over every 8-bit ABI class (all bases + alignment decorations),
    //    parts 0..3, and IR types 0..WF_IR_TY_COUNT against the original predicate and b2_verify's independent copy.
    for (uint32_t cls_u = 0u; cls_u < 256u && ok; cls_u += 1u)
    {
        const uint8_t cls = (uint8_t)cls_u;
        for (uint32_t part = 0u; part < 4u && ok; part += 1u)
        {
            for (uint32_t ty_u = 0u; ty_u <= WF_IR_TY_COUNT && ok; ty_u += 1u)
            {
                const uint8_t ty = (uint8_t)ty_u;
                const bool got = wf_b2_abi_part_matches_ty(cls, part, ty);
                bool expect = false;
                if (part < 2u && ty < WF_IR_TY_COUNT)
                {
                    const uint8_t kind = wf_ir_abi_part(cls, part);
                    const uint8_t rc = wf_b2_type_rclass(ty);
                    const uint8_t w = wf_b2_type_width(ty);
                    if (kind == 1u)
                    {
                        expect = rc == WF_B2_RC_GPR && ty != WF_IR_TY_I1 && w >= 1u && w <= 8u;
                    }
                    else if (kind == 2u)
                    {
                        expect = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
                    }
                    else if (kind == 3u)
                    {
                        expect = wf_ir_type_is_vec(ty) && w == wf_ir_abi_part_bytes(cls);
                    }
                }
                const bool ver = wf_b2v_abi_part_matches_ty(cls, part, ty);
                if (got != expect || (ty < WF_IR_TY_COUNT && got != ver))
                {
                    fprintf(stderr, "SELF-TEST FAIL [agg_unpack] abi_part_matches_ty(cls=%u part=%u ty=%u): got=%d expect=%d ver=%d\n",
                            cls_u, part, ty_u, (int)got, (int)expect, (int)ver);
                    ok = false;
                }
            }
        }
    }

    // 2. Non-aggregate call argument LUT coverage in wf_b2_soa_match_call_abi across every C-ABI scalar/wide/vector type
    //    (in registers and overflowing onto the stack).
    if (ok)
    {
        static const char all_arg_tys_ir[] =
            "extern fn @sink_all(i1, i8, i16, i32, i64, ptr, i128, f32, f64, f80, v128, v256, v512, i64, i128, f64, f80, v128, v256, v512) -> i64\n"
            "fn @f(i1, i8, i16, i32, i64, ptr, i128, f32, f64, f80, v128, v256, v512) -> i64 [auto, x86-64-v4] {\nbb0:\n"
            "  %0:i1 = param 0\n  %1:i8 = param 1\n  %2:i16 = param 2\n  %3:i32 = param 3\n"
            "  %4:i64 = param 4\n  %5:ptr = param 5\n  %6:i128 = param 6\n  %7:f32 = param 7\n"
            "  %8:f64 = param 8\n  %9:f80 = param 9\n  %10:v128 = param 10\n  %11:v256 = param 11\n"
            "  %12:v512 = param 12\n"
            "  %13:i64 = call @sink_all(%0, %1, %2, %3, %4, %5, %6, %7, %8, %9, %10, %11, %12, %4, %6, %8, %9, %10, %11, %12)\n"
            "  ret %13\n}\n";
        ok = b2_check_agg_unpack_ir("call_abi_all_scalar_types", all_arg_tys_ir, 0u, NULL);
    }

    // 3. Static call/param unpack, fallback, ABI-class, consecutive-call, and frame-materialization controls.
    static const struct
    {
        const char* name;
        const char* ir;
        B2AggUnpackExpect expect;
    } static_cases[] = {
        {
            "call_one_getter",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ii(%0) abi 16:5\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_two_int_int",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ii(%0) abi 16:5\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  %3:i64 = agg.get %1, 8\n"
            "  %4:i64 = add %2, %3\n"
            "  ret %4\n}\n",
            { 2u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_mixed_int_sse",
            "extern fn @mk_is(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_is(%0) abi 16:8\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  %3:f64 = agg.get %1, 8\n"
            "  %4:i64 = bitcast %3\n"
            "  %5:i64 = xor %2, %4\n"
            "  ret %5\n}\n",
            { 2u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_mixed_sse_int",
            "extern fn @mk_si(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_si(%0) abi 16:9\n"
            "  %2:f64 = agg.get %1, 0\n"
            "  %3:i64 = agg.get %1, 8\n"
            "  %4:i64 = bitcast %2\n"
            "  %5:i64 = add %3, %4\n"
            "  ret %5\n}\n",
            { 2u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_mixed_sse_sse",
            "extern fn @mk_ss(i64) -> agg\n"
            "fn @f(i64) -> f64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ss(%0) abi 16:7\n"
            "  %2:f64 = agg.get %1, 0\n"
            "  %3:f64 = agg.get %1, 8\n"
            "  %4:f64 = fadd %2, %3\n"
            "  ret %4\n}\n",
            { 2u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_pad_int",
            "extern fn @mk_pi(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_pi(%0) abi 16:10\n"
            "  %2:i64 = agg.get %1, 8\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_pad_sse",
            "extern fn @mk_ps(i64) -> agg\n"
            "fn @f(i64) -> f64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ps(%0) abi 16:11\n"
            "  %2:f64 = agg.get %1, 8\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_vec16",
            "extern fn @mk_v16(i64) -> agg\n"
            "fn @f(i64) -> v128 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_v16(%0) abi 16:12\n"
            "  %2:v128 = agg.get %1, 0\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_vec32",
            "extern fn @mk_v32(i64) -> agg\n"
            "fn @f(i64) -> v256 [auto, x86-64-v3] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_v32(%0) abi 32:16\n"
            "  %2:v256 = agg.get %1, 0\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_vec64",
            "extern fn @mk_v64(i64) -> agg\n"
            "fn @f(i64) -> v512 [auto, x86-64-v4] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_v64(%0) abi 64:17\n"
            "  %2:v512 = agg.get %1, 0\n"
            "  ret %2\n}\n",
            { 1u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_dead_intervening",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64, i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i64 = param 1\n"
            "  %2:agg = call @mk_ii(%0) abi 16:5\n"
            "  %3:i64 = add %0, %1\n"
            "  %4:i64 = agg.get %2, 0\n"
            "  %5:i64 = xor %0, %1\n"
            "  %6:i64 = agg.get %2, 8\n"
            "  %7:i64 = add %4, %6\n"
            "  ret %7\n}\n",
            { 2u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "call_dup_part",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ii(%0) abi 16:5\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  %3:i64 = agg.get %1, 0\n"
            "  %4:i64 = add %2, %3\n"
            "  ret %4\n}\n",
            { 0u, 1u, 0u, 0u, 1u, 2u },
        },
        {
            "call_cross_block_use",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64, i1) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i1 = param 1\n"
            "  %2:agg = call @mk_ii(%0) abi 16:5\n"
            "  %3:i64 = agg.get %2, 0\n"
            "  cond_br %1, bb1, bb2\n"
            "bb1:\n"
            "  %4:i64 = agg.get %2, 8\n"
            "  %5:i64 = add %3, %4\n"
            "  ret %5\n"
            "bb2:\n"
            "  ret %3\n}\n",
            { 0u, 1u, 0u, 0u, 1u, 2u },
        },
        {
            "call_intervening_live_op",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64, i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i64 = param 1\n"
            "  %2:agg = call @mk_ii(%0) abi 16:5\n"
            "  %3:i64 = add %0, %1\n"
            "  %4:i64 = agg.get %2, 0\n"
            "  %5:i64 = agg.get %2, 8\n"
            "  %6:i64 = add %3, %4\n"
            "  %7:i64 = xor %6, %5\n"
            "  ret %7\n}\n",
            { 0u, 1u, 0u, 0u, 1u, 2u },
        },
        {
            "two_calls_both_unpacked",
            "extern fn @mk_ii(i64) -> agg\n"
            "extern fn @mk_is(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ii(%0) abi 16:5\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  %3:i64 = agg.get %1, 8\n"
            "  %4:agg = call @mk_is(%2) abi 16:8\n"
            "  %5:i64 = agg.get %4, 0\n"
            "  %6:f64 = agg.get %4, 8\n"
            "  %7:i64 = bitcast %6\n"
            "  %8:i64 = add %3, %5\n"
            "  %9:i64 = xor %8, %7\n"
            "  ret %9\n}\n",
            { 4u, 0u, 0u, 0u, 0u, 0u },
        },
        {
            "two_calls_fallback_then_unpack",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64, i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i64 = param 1\n"
            "  %2:agg = call @mk_ii(%0) abi 16:5\n"
            "  %3:i64 = add %0, %1\n"
            "  %4:i64 = agg.get %2, 0\n"
            "  %5:i64 = agg.get %2, 8\n"
            "  %6:agg = call @mk_ii(%3) abi 16:5\n"
            "  %7:i64 = agg.get %6, 0\n"
            "  %8:i64 = agg.get %6, 8\n"
            "  %9:i64 = add %4, %5\n"
            "  %10:i64 = add %7, %8\n"
            "  %11:i64 = xor %9, %10\n"
            "  ret %11\n}\n",
            { 2u, 1u, 0u, 0u, 1u, 2u },
        },
        {
            "two_calls_unpack_then_fallback",
            "extern fn @mk_ii(i64) -> agg\n"
            "fn @f(i64) -> i64 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n"
            "  %1:agg = call @mk_ii(%0) abi 16:5\n"
            "  %2:i64 = agg.get %1, 0\n"
            "  %3:i64 = agg.get %1, 8\n"
            "  %4:agg = call @mk_ii(%2) abi 16:5\n"
            "  %5:i64 = agg.get %4, 0\n"
            "  %6:i64 = agg.get %4, 0\n"
            "  %7:i64 = add %3, %5\n"
            "  %8:i64 = xor %7, %6\n"
            "  ret %8\n}\n",
            { 2u, 1u, 0u, 0u, 1u, 2u },
        },
        {
            "param_dup_and_live_fallback",
            "fn @f(agg 16, agg 16, i64) -> i64 [auto] {\nbb0:\n"
            "  %0:agg = param 0 size 16 abi 5\n"
            "  %1:agg = param 1 size 16 abi 5\n"
            "  %2:i64 = param 2\n"
            "  %3:i64 = agg.get %0, 0\n"
            "  %4:i64 = agg.get %0, 0\n"
            "  %5:i64 = add %2, %3\n"
            "  %6:i64 = agg.get %1, 8\n"
            "  %7:i64 = add %4, %5\n"
            "  %8:i64 = xor %7, %6\n"
            "  ret %8\n}\n",
            { 0u, 0u, 0u, 2u, 2u, 3u },
        },
        {
            "param_cross_block_use",
            "fn @f(agg 16, i1) -> i64 [auto] {\nbb0:\n"
            "  %0:agg = param 0 size 16 abi 5\n"
            "  %1:i1 = param 1\n"
            "  %2:i64 = agg.get %0, 0\n"
            "  cond_br %1, bb1, bb2\n"
            "bb1:\n"
            "  %3:i64 = agg.get %0, 8\n"
            "  %4:i64 = add %2, %3\n"
            "  ret %4\n"
            "bb2:\n"
            "  ret %2\n}\n",
            { 0u, 0u, 0u, 1u, 1u, 2u },
        },
        {
            "agg_make_frame_and_ret_s1",
            "fn @f(i64, i64) -> agg 16 [auto] {\nbb0:\n"
            "  %0:i64 = param 0\n  %1:i64 = param 1\n"
            "  %2:agg = agg.make2 %0, %1 size 16\n"
            "  %3:i64 = agg.get %2, 8\n"
            "  %4:i64 = xor %0, %3\n"
            "  %5:agg = agg.make2 %4, %4 size 16\n"
            "  ret %5 abi 5\n}\n",
            { 0u, 0u, 0u, 0u, 1u, 1u },
        },
    };
    const uint32_t static_cnt = (uint32_t)(sizeof(static_cases) / sizeof(static_cases[0]));
    for (uint32_t ci = 0u; ci < static_cnt && ok; ci += 1u)
    {
        ok = b2_check_agg_unpack_ir(static_cases[ci].name, static_cases[ci].ir, 0u, &static_cases[ci].expect);
    }

    // 4. Parameter cutoff controls at exactly 64 parameters (unpacked) and 65 parameters (frame fallback, zero UB).
    for (uint32_t nparams = 64u; nparams <= 65u && ok; nparams += 1u)
    {
        char ir[8192];
        size_t pos = (size_t)snprintf(ir, sizeof(ir), "fn @p%u(agg 16", nparams);
        for (uint32_t k = 1u; k + 1u < nparams; k += 1u)
        {
            pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos, ", i64");
        }
        pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos, ", agg 16) -> i64 [auto] {\nbb0:\n");
        pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos, "  %%0:agg = param 0 size 16 abi 8\n");
        for (uint32_t k = 1u; k + 1u < nparams; k += 1u)
        {
            pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos, "  %%%u:i64 = param %u\n", k, k);
        }
        const uint32_t last = nparams - 1u;
        pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos, "  %%%u:agg = param %u size 16 abi 5\n", last, last);
        // Dead intervening instruction before param getters exercises dead-row skipping in scan_unpacked_params_cold.
        const uint32_t d = nparams;
        pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos,
                                "  %%%u:i64 = add %%1, %%2\n"
                                "  %%%u:i64 = agg.get %%0, 0\n"
                                "  %%%u:f64 = agg.get %%0, 8\n"
                                "  %%%u:i64 = agg.get %%%u, 0\n"
                                "  %%%u:i64 = agg.get %%%u, 8\n"
                                "  %%%u:i64 = bitcast %%%u\n"
                                "  %%%u:i64 = add %%%u, %%%u\n"
                                "  %%%u:i64 = xor %%%u, %%%u\n"
                                "  %%%u:i64 = add %%%u, %%%u\n"
                                "  ret %%%u\n}\n",
                                d, d + 1u, d + 2u, d + 3u, last, d + 4u, last, d + 5u, d + 2u, d + 6u, d + 1u, d + 3u,
                                d + 7u, d + 6u, d + 4u, d + 8u, d + 7u, d + 5u, d + 8u);
        const B2AggUnpackExpect expect64 = { 0u, 0u, 4u, 0u, 0u, 0u };
        const B2AggUnpackExpect expect65 = { 0u, 0u, 0u, 2u, 2u, 4u };
        ok = pos < sizeof(ir) &&
             b2_check_agg_unpack_ir(nparams == 64u ? "param_at_64_cutoff" : "param_over_64_cutoff", ir, 0u,
                                    nparams == 64u ? &expect64 : &expect65);
    }

    // 5. RA aggregate preference overflow (>32 recorded prefs) + coalesced remap (wf_b2_soa_remap_agg_prefs_cold) +
    //    unpacked PARAM + register RESULTs crossing calls (has_reg_result -> wf_b2_soa_fixup_result_moves_cold).
    if (ok)
    {
        char ir[16384];
        size_t pos = (size_t)snprintf(ir, sizeof(ir),
                                      "extern fn @mk_ii(i64) -> agg\n"
                                      "fn @pref_ovf(agg 16, i1) -> agg 16 [auto] {\nbb0:\n"
                                      "  %%0:agg = param 0 size 16 abi 5\n"
                                      "  %%1:i1 = param 1\n"
                                      "  %%2:i64 = agg.get %%0, 0\n"
                                      "  %%3:i64 = agg.get %%0, 8\n");
        uint32_t acc = 2u;
        uint32_t nxt = 10u;
        for (uint32_t c = 0u; c < 20u; c += 1u)
        {
            const uint32_t cid = nxt;
            const uint32_t g0 = nxt + 1u;
            const uint32_t g1 = nxt + 2u;
            const uint32_t s0 = nxt + 3u;
            const uint32_t s1 = nxt + 4u;
            pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos,
                                    "  %%%u:agg = call @mk_ii(%%%u) abi 16:5\n"
                                    "  %%%u:i64 = agg.get %%%u, 0\n"
                                    "  %%%u:i64 = agg.get %%%u, 8\n"
                                    "  %%%u:i64 = add %%%u, %%%u\n"
                                    "  %%%u:i64 = xor %%%u, %%%u\n",
                                    cid, acc, g0, cid, g1, cid, s0, acc, g0, s1, s0, g1);
            acc = s1;
            nxt += 5u;
        }
        pos += (size_t)snprintf(ir + pos, sizeof(ir) - pos,
                                "  cond_br %%1, bb1, bb2\n"
                                "bb1:\n"
                                "  %%%u:i64 = add %%%u, %%3\n"
                                "  br bb3\n"
                                "bb2:\n"
                                "  %%%u:i64 = xor %%%u, %%3\n"
                                "  br bb3\n"
                                "bb3:\n"
                                "  %%%u:i64 = phi2 %%%u, %%%u\n"
                                "  %%%u:agg = agg.make2 %%%u, %%3 size 16\n"
                                "  ret %%%u abi 5\n}\n",
                                nxt, acc, nxt + 1u, acc, nxt + 2u, nxt, nxt + 1u, nxt + 3u, nxt + 2u, nxt + 3u);
        const B2AggUnpackExpect expect_ovf = { 40u, 0u, 2u, 0u, 0u, 0u };
        ok = pos < sizeof(ir) && b2_check_agg_unpack_ir("ra_pref_overflow_and_remap", ir, 0u, &expect_ovf);
    }

    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: agg_unpack_and_tables (exhaustive 256x4x20 ABI LUT, all scalar arg LUTs, %u unpack/fallback controls, 64/65 param cutoff, RA pref overflow)\n",
               static_cnt);
    }
    return ok;
}


// Rotate selection (#6246): constant rotates at every width (|, ^, +, both directions, C-promoted 8/16-bit trunc,
// BMI2 rorx vs baseline rol/ror, operand with other uses), variable rotates (masked and unmasked), and non-rotates
// that must stay shifts.
// Floating-point operations marked .fenv under #pragma STDC FENV_ACCESS ON are live roots and barriers in B2 even when
// their results are discarded, emit SIDE_EFFECT vmops, are not folded into cond_br, and are enforced by b2_verify (#6581).
static bool b2_run_fenv_roots(bool quiet)
{
    static const char ir[] =
        "fn @dead_fdiv_fenv(f64, f64) -> i32 [auto] {\nbb0:\n"
        "  %0:f64 = param 0\n  %1:f64 = param 1\n  %2:f64 = fdiv.fenv %0, %1\n  %3:i32 = iconst 0\n  ret %3\n}\n"
        "fn @dead_fdiv_keep_src(f64, f64) -> f64 [auto] {\nbb0:\n"
        "  %0:f64 = param 0\n  %1:f64 = param 1\n  %2:f64 = fdiv.fenv %0, %1\n  ret %0\n}\n"
        "fn @dead_fdiv_pure(f64, f64) -> i32 [auto] {\nbb0:\n"
        "  %0:f64 = param 0\n  %1:f64 = param 1\n  %2:f64 = fdiv %0, %1\n  %3:i32 = iconst 0\n  ret %3\n}\n"
        "fn @dead_fp_all_fenv(f64, f32, i64) -> i32 [auto] {\nbb0:\n"
        "  %0:f64 = param 0\n  %1:f32 = param 1\n  %2:i64 = param 2\n"
        "  %3:f64 = fadd.fenv %0, %0\n"
        "  %4:f64 = fsub.fenv %0, %0\n"
        "  %5:f64 = fmul.fenv %0, %0\n"
        "  %6:f64 = fdiv.fenv %0, %0\n"
        "  %7:f64 = fma.fenv %0, %0, %0\n"
        "  %8:f64 = fneg.fenv %0\n"
        "  %9:f32 = fptrunc.fenv %0\n"
        "  %10:f64 = fpext.fenv %1\n"
        "  %11:f64 = sitofp.fenv %2\n"
        "  %12:i64 = fptosi.fenv %0\n"
        "  %13:i1 = fcmp.fenv olt %0, %0\n"
        "  %14:f80 = fpext.fenv %0\n"
        "  %15:f80 = fdiv.fenv %14, %14\n"
        "  %16:i32 = iconst 1\n"
        "  ret %16\n}\n"
        "fn @cond_br_fcmp_fenv(f64, f64) -> i32 [auto] {\nbb0:\n"
        "  %0:f64 = param 0\n  %1:f64 = param 1\n  %2:i1 = fcmp.fenv olt %0, %1\n  cond_br %2, bb1, bb2\n"
        "bb1:\n  %3:i32 = iconst 1\n  ret %3\n"
        "bb2:\n  %4:i32 = iconst 2\n  ret %4\n}\n"
        "fn @bar_load_fenv(ptr, ptr) -> f64 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:ptr = param 1\n"
        "  %2:f64 = load %0 align 8 alias 0\n"
        "  %3:f64 = fdiv.fenv %2, %2\n"
        "  %4:f64 = load %1 align 8 alias 0\n"
        "  %5:f64 = fadd.fenv %2, %4\n"
        "  ret %5\n}\n";
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(16) << 20) &&
              wf_b2_work_init(&work, UINT64_C(16) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &mod, why, sizeof(why)) &&
              wf_opt_verify_module(&scratch, &mod).ok &&
              wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(8) << 20) && mod.func_count == 6u;
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: setup failed: %s\n", why);
    }
    for (uint32_t fi = 0u; fi < 6u && ok; fi += 1u)
    {
        WfOptB2FuncOut out;
        WfOptB2VerifyErr err;
        memset(&out, 0, sizeof(out));
        memset(&err, 0, sizeof(err));
        err.ok = true;
        work.syms = mod.syms;
        ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
             wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_match(&scratch, &mod.funcs[fi], fi, &out, &err) &&
             wf_b2_verify_ra(&scratch, &mod.funcs[fi], fi, &out, &err) && err.ok;
        if (!ok)
        {
            fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: fn %u verify failed: %s\n", fi, err.ok ? "b2" : err.msg);
        }
        else if (fi == 0u || fi == 1u)
        {
            const bool live = wf_b2_bit_get(out.live_bits, 2u);
            bool saw_div = false;
            for (uint32_t m = 0u; m < out.vmop_count; m += 1u)
            {
                if (out.vmops[m].ir_id == 2u && out.vmops[m].op == WF_MOP2_FDIV_RR &&
                    (out.vmops[m].flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) != 0u)
                {
                    saw_div = true;
                }
            }
            if (!live || !saw_div)
            {
                fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: fn %u dropped fdiv.fenv (live=%u saw_div=%u)\n",
                        fi, (unsigned)live, (unsigned)saw_div);
                ok = false;
            }
            if (ok && fi == 0u)
            {
                // Negative check: verifier must reject dropping a .fenv root from live_bits.
                out.live_bits[0] &= ~(UINT64_C(1) << 2u);
                WfOptB2VerifyErr nerr;
                memset(&nerr, 0, sizeof(nerr));
                nerr.ok = true;
                if (wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &nerr) && nerr.ok)
                {
                    fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: verifier failed to reject dropped fdiv.fenv\n");
                    ok = false;
                }
                out.live_bits[0] |= (UINT64_C(1) << 2u);
            }
        }
        else if (fi == 2u)
        {
            if (wf_b2_bit_get(out.live_bits, 2u))
            {
                fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: dead pure fdiv without .fenv stayed live\n");
                ok = false;
            }
        }
        else if (fi == 3u)
        {
            for (uint32_t r = 3u; r <= 15u && ok; r += 1u)
            {
                if (!wf_b2_bit_get(out.live_bits, r))
                {
                    fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: dead_fp_all_fenv dropped row %u\n", r);
                    ok = false;
                }
            }
        }
        else if (fi == 4u)
        {
            if (out.folded_away[2] != 0u || !wf_b2_bit_get(out.live_bits, 2u))
            {
                fprintf(stderr, "SELF-TEST FAIL [fenv_roots]: cond_br illegally folded fcmp.fenv\n");
                ok = false;
            }
        }
    }
    wf_b2_work_destroy(&work);
    wf_b2_soa_destroy(&soa);
    wf_opt_ir_arena_destroy(&scratch);
    wf_opt_mod_destroy(&mod);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: .fenv FP roots stay live, ordered, side-effecting and verified (#6581)\n");
    }
    return ok;
}

static bool b2_run_rotates(bool quiet)
{
    static const char ir[] =
        "fn @rol32(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = iconst 7\n  %2:i32 = iconst 25\n"
        "  %3:i32 = shl %0, %1\n  %4:i32 = lshr %0, %2\n  %5:i32 = or %3, %4\n  ret %5\n}\n"
        "fn @ror32_xor(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = iconst 7\n  %2:i32 = iconst 25\n"
        "  %3:i32 = lshr %0, %1\n  %4:i32 = shl %0, %2\n  %5:i32 = xor %3, %4\n  ret %5\n}\n"
        "fn @rol64_add(i64) -> i64 [auto] {\nbb0:\n"
        "  %0:i64 = param 0\n  %1:i64 = iconst 13\n  %2:i64 = iconst 51\n"
        "  %3:i64 = shl %0, %1\n  %4:i64 = lshr %0, %2\n  %5:i64 = add %3, %4\n  ret %5\n}\n"
        "fn @rol32_live(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = iconst 7\n  %2:i32 = iconst 25\n"
        "  %3:i32 = shl %0, %1\n  %4:i32 = lshr %0, %2\n  %5:i32 = or %3, %4\n"
        "  %6:i32 = add %5, %0\n  ret %6\n}\n"
        "fn @rol16_c(i16) -> i16 [auto] {\nbb0:\n"
        "  %0:i16 = param 0\n  %1:i32 = zext %0\n  %2:i32 = iconst 5\n  %3:i32 = shl %1, %2\n"
        "  %4:i32 = zext %0\n  %5:i32 = iconst 11\n  %6:i32 = ashr %4, %5\n"
        "  %7:i32 = or %3, %6\n  %8:i16 = trunc %7\n  ret %8\n}\n"
        "fn @rol8_c(i8) -> i8 [auto] {\nbb0:\n"
        "  %0:i8 = param 0\n  %1:i32 = zext %0\n  %2:i32 = iconst 3\n  %3:i32 = shl %1, %2\n"
        "  %4:i32 = zext %0\n  %5:i32 = iconst 5\n  %6:i32 = ashr %4, %5\n"
        "  %7:i32 = xor %3, %6\n  %8:i8 = trunc %7\n  ret %8\n}\n"
        "fn @rol32_var(i32, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = param 1\n  %2:i32 = iconst 31\n"
        "  %3:i32 = and %1, %2\n  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n"
        "  %6:i32 = shl %0, %3\n  %7:i32 = lshr %0, %5\n  %8:i32 = or %6, %7\n  ret %8\n}\n"
        "fn @ror64_var(i64, i64) -> i64 [auto] {\nbb0:\n"
        "  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = iconst 63\n"
        "  %3:i64 = neg %1\n  %4:i64 = and %3, %2\n"
        "  %5:i64 = lshr %0, %1\n  %6:i64 = shl %0, %4\n  %7:i64 = or %5, %6\n  ret %7\n}\n"
        "fn @bad_sum(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = iconst 7\n  %2:i32 = iconst 24\n"
        "  %3:i32 = shl %0, %1\n  %4:i32 = lshr %0, %2\n  %5:i32 = or %3, %4\n  ret %5\n}\n"
        "fn @bad_var_xor(i32, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = param 1\n  %2:i32 = iconst 31\n"
        "  %3:i32 = and %1, %2\n  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n"
        "  %6:i32 = shl %0, %3\n  %7:i32 = lshr %0, %5\n  %8:i32 = xor %6, %7\n  ret %8\n}\n"
        "fn @bad_signed16(i16) -> i16 [auto] {\nbb0:\n"
        "  %0:i16 = param 0\n  %1:i32 = sext %0\n  %2:i32 = iconst 5\n  %3:i32 = shl %1, %2\n"
        "  %4:i32 = sext %0\n  %5:i32 = iconst 11\n  %6:i32 = ashr %4, %5\n"
        "  %7:i32 = or %3, %6\n  %8:i16 = trunc %7\n  ret %8\n}\n"
        "fn @bad_narrow_unmasked(i16, i32) -> i16 [auto] {\nbb0:\n"
        "  %0:i16 = param 0\n  %1:i32 = param 1\n  %2:i32 = zext %0\n  %3:i32 = shl %2, %1\n"
        "  %4:i32 = iconst 15\n  %5:i32 = neg %1\n  %6:i32 = and %5, %4\n"
        "  %7:i32 = zext %0\n  %8:i32 = ashr %7, %6\n  %9:i32 = or %3, %8\n  %10:i16 = trunc %9\n  ret %10\n}\n"
        "fn @bad_xbb_var(i32, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:i32 = param 1\n  %2:i32 = iconst 31\n"
        "  %3:i32 = and %1, %2\n  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n  br bb1\nbb1:\n"
        "  %6:i32 = shl %0, %3\n  %7:i32 = lshr %0, %5\n  %8:i32 = or %6, %7\n  ret %8\n}\n"
        "fn @bad_xbb_zext(i16) -> i16 [auto] {\nbb0:\n"
        "  %0:i16 = param 0\n  %1:i32 = zext %0\n  br bb1\nbb1:\n"
        "  %2:i32 = iconst 5\n  %3:i32 = shl %1, %2\n  %4:i32 = iconst 11\n"
        "  %5:i32 = ashr %1, %4\n  %6:i32 = or %3, %5\n  %7:i16 = trunc %6\n  ret %7\n}\n";
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    WfOptVerifyResult vr = { 0 };
    vr.ok = true;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(8) << 20) &&
              wf_b2_work_init(&work, UINT64_C(8) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &mod, why, sizeof(why)) && mod.func_count == 14u;
    if (ok)
    {
        vr = wf_opt_verify_module(&scratch, &mod);
        ok = vr.ok && wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(8) << 20);
    }
    const char* bad = ok ? NULL : (!vr.ok ? vr.msg : why);
    for (uint32_t isa_i = 0u; ok && isa_i < 2u; isa_i += 1u)
    {
        const bool bmi2 = isa_i == 1u;
        work.isa = bmi2 ? BUSTER_WF_B2_ISA_ALL : 0u;
        for (uint32_t fi = 0u; ok && fi < mod.func_count; fi += 1u)
        {
            WfOptB2FuncOut out;
            memset(&out, 0, sizeof(out));
            WfOptB2VerifyErr err;
            memset(&err, 0, sizeof(err));
            err.ok = true;
            ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
                 wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &err) &&
                 wf_b2_verify_match(&scratch, &mod.funcs[fi], fi, &out, &err) &&
                 wf_b2_verify_ra(&scratch, &mod.funcs[fi], fi, &out, &err);
            if (!ok)
            {
                bad = err.ok ? "B2 failed on rotate case" : err.msg;
                break;
            }
            uint32_t rot_cnt = 0u;
            uint32_t mov_cnt = 0u;
            WfOptPhysMop rot = { 0 };
            for (uint32_t k = 0u; k < out.pmop_count; k += 1u)
            {
                const WfOptPhysMop pm = out.pmops[k];
                if ((pm.op == WF_MOP2_SHLX || pm.op == WF_MOP2_SHRX) && (pm.cc_scale & 3u) != 0u)
                {
                    rot = pm;
                    rot_cnt += 1u;
                }
                mov_cnt += pm.op == WF_MOP2_MOV_RR ? 1u : 0u;
            }
            const bool want_rot = fi < 8u;
            if (rot_cnt != (want_rot ? 1u : 0u))
            {
                ok = false;
                bad = want_rot ? "rotate pattern was not selected" : "non-rotate was folded to a rotate";
            }
            else if (want_rot)
            {
                const bool want_rorx = bmi2 && fi < 4u;
                const bool is_imm = (rot.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
                if (want_rorx)
                {
                    ok = rot.op == WF_MOP2_SHRX && rot.cc_scale == BUSTER_WF_B2_ROT_RORX && is_imm &&
                         (fi != 3u || mov_cnt == 0u);
                    bad = ok ? NULL : "BMI2 constant rotate did not select copy-free rorx";
                }
                else if (fi < 6u)
                {
                    ok = rot.cc_scale == BUSTER_WF_B2_ROT_TW && is_imm && rot.dst_reg == rot.src0_reg;
                    bad = ok ? NULL : "baseline/narrow constant rotate did not select two-address rol/ror";
                }
                else
                {
                    ok = rot.cc_scale == BUSTER_WF_B2_ROT_TW && !is_imm && rot.dst_reg == rot.src0_reg &&
                         rot.op == (fi == 6u ? WF_MOP2_SHLX : WF_MOP2_SHRX);
                    bad = ok ? NULL : "variable rotate did not select two-address rol/ror by register";
                }
            }
        }
    }
    wf_b2_work_destroy(&work);
    wf_opt_ir_arena_destroy(&soa.arena);
    wf_opt_ir_arena_destroy(&scratch);
    wf_opt_mod_destroy(&mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [rotates]: %s\n", bad != NULL ? bad : "unknown");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: rotates select rorx/rol/ror at every width and reject non-rotates\n");
    }
    return ok;
}

// Chained constant-offset addressing and two-load rotations (#6958): single-instruction memory operands for
// (p + c1) + c2 across params, globals, locals, indexed members, i32 overflow / far-frame boundaries, and vector
// accesses; single-load rotates for repeated non-volatile loads of one pure address, keeping two loads across
// volatility, stores, calls, mismatches, extra uses, and block boundaries, plus verifier rejection of illegal folds.
static bool b2_run_chained_addr_and_rot2(bool quiet)
{
    static const char ir[] =
        "global @g bss align 16 size 512\n"
        "global @g2 bss align 16 size 512\n"
        "extern fn @side() -> void\n"
        // 0: param chained 2-hop load: (s + 264) + 16 -> disp 280, no index, no lea/imm
        "fn @addr_member(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 264\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  ret %5\n}\n"
        // 1: param chained 3-hop load: ((s + 8) + 264) + 16 -> disp 288
        "fn @addr_nested(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 264\n  %4:ptr = ptradd %2, %3\n"
        "  %5:i64 = iconst 16\n  %6:ptr = ptradd %4, %5\n  %7:i32 = load %6 align 4 alias 0\n  ret %7\n}\n"
        // 2: param chained 2-hop store -> disp 280, no index
        "fn @addr_store(ptr, i32) -> void [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = param 1\n  %2:i64 = iconst 264\n  %3:ptr = ptradd %0, %2\n"
        "  %4:i64 = iconst 16\n  %5:ptr = ptradd %3, %4\n  store %5, %1 align 4 alias 0\n  ret\n}\n"
        // 3: global chained 2-hop load -> MEM_RIP disp 280, 0 LEA_RIP
        "fn @addr_global() -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = symaddr @g\n  %1:i64 = iconst 264\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  ret %5\n}\n"
        // 4: local alloca chained 2-hop load -> MEM_FRAME, 0 LEA_FRAME
        "fn @addr_local(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:ptr = alloca size 320 align 16\n"
        "  %2:i64 = iconst 264\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 16\n  %5:ptr = ptradd %3, %4\n"
        "  store %5, %0 align 4 alias 0\n"
        "  %6:ptr = ptradd %1, %2\n  %7:ptr = ptradd %6, %4\n  %8:i32 = load %7 align 4 alias 0\n  ret %8\n}\n"
        // 5: variable index into member: (s + 8) + (i << 2) -> disp 8, scale 2, 0 LEA
        "fn @addr_idx_member(ptr, i64) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = param 1\n  %2:i64 = iconst 8\n  %3:ptr = ptradd %0, %2\n"
        "  %4:i64 = iconst 2\n  %5:i64 = shl %1, %4\n  %6:ptr = ptradd %3, %5\n"
        "  %7:i32 = load %6 align 4 alias 0\n  ret %7\n}\n"
        // 6: i32 overflow boundary: 0x7ffffff0 + 32 does not fit i32 -> must not wrap disp
        "fn @addr_i32_ovf(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 0x7ffffff0\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 32\n  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  ret %5\n}\n"
        // 7: far local chained boundary: alloca 16 + (INT32_MIN + 80) + (-32) = INT32_MIN + 48 -> minus 16 out of reach
        "fn @addr_far_local() -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = alloca size 16 align 16\n  %1:i64 = iconst 0xffffffff80000050\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 0xffffffffffffffe0\n  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  ret %5\n}\n"
        // 8: vector load/store on chained global -> no MEM_RIP on WF_MOP2_VEC, disp 80
        "fn @addr_vec_global() -> void [auto, x86-64-v4] {\nbb0:\n"
        "  %0:ptr = symaddr @g\n  %1:i64 = iconst 64\n  %2:ptr = ptradd %0, %1\n"
        "  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n  %5:k8 = iconst 15\n"
        "  %6:v128 = vec.load load.d %4, %5 imm 0\n"
        "  %7:ptr = symaddr @g2\n  %8:ptr = ptradd %7, %1\n  %9:ptr = ptradd %8, %3\n"
        "  vec.store store.d %9, %6, %5 imm 0\n  ret\n}\n"
        // 9: vector store on chained constant over indexed pointer -> no index on VEC_STORE, disp 32
        "fn @addr_vec_store_idx(ptr, i64, ptr) -> void [auto, x86-64-v4] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = param 1\n  %2:ptr = param 2\n  %3:k8 = iconst 15\n"
        "  %4:v128 = vec.load load.d %2, %3 imm 0\n"
        "  %5:ptr = ptradd %0, %1\n  %6:i64 = iconst 16\n  %7:ptr = ptradd %5, %6\n"
        "  %8:ptr = ptradd %7, %6\n  vec.store store.d %8, %4, %3 imm 0\n  ret\n}\n"
        // 10..21: positive two-load rotates (1 load, 1 rotate)
        // 10: bare deref twice
        "fn @rot2_bare(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:i32 = load %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  ret %7\n}\n"
        // 11: constant ptradd twice (distinct ptradd rows)
        "fn @rot2_disp(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 16\n  %2:ptr = ptradd %0, %1\n  %3:i32 = load %2 align 4 alias 0\n"
        "  %4:i32 = iconst 6\n  %5:i32 = lshr %3, %4\n"
        "  %6:i64 = iconst 16\n  %7:ptr = ptradd %0, %6\n  %8:i32 = load %7 align 4 alias 0\n"
        "  %9:i32 = iconst 26\n  %10:i32 = shl %8, %9\n  %11:i32 = or %5, %10\n  ret %11\n}\n"
        // 12: chained ptradd twice -> 1 load (disp 280), 1 rotate
        "fn @rot2_chained(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 264\n  %2:ptr = ptradd %0, %1\n  %3:i64 = iconst 16\n"
        "  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  %6:i32 = iconst 6\n  %7:i32 = lshr %5, %6\n"
        "  %8:i64 = iconst 264\n  %9:ptr = ptradd %0, %8\n  %10:i64 = iconst 16\n  %11:ptr = ptradd %9, %10\n"
        "  %12:i32 = load %11 align 4 alias 0\n  %13:i32 = iconst 26\n  %14:i32 = shl %12, %13\n"
        "  %15:i32 = or %7, %14\n  ret %15\n}\n"
        // 13: global chained twice -> 1 RIP load, 1 rotate, 0 LEA_RIP
        "fn @rot2_global() -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = symaddr @g\n  %1:i64 = iconst 264\n  %2:ptr = ptradd %0, %1\n  %3:i64 = iconst 16\n"
        "  %4:ptr = ptradd %2, %3\n  %5:i32 = load %4 align 4 alias 0\n  %6:i32 = iconst 6\n  %7:i32 = lshr %5, %6\n"
        "  %8:ptr = symaddr @g\n  %9:i64 = iconst 280\n  %10:ptr = ptradd %8, %9\n"
        "  %11:i32 = load %10 align 4 alias 0\n  %12:i32 = iconst 26\n  %13:i32 = shl %11, %12\n"
        "  %14:i32 = or %7, %13\n  ret %14\n}\n"
        // 14: local alloca twice -> 1 frame load, 1 rotate
        "fn @rot2_local(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:ptr = alloca size 64 align 16\n  %2:i64 = iconst 16\n  %3:ptr = ptradd %1, %2\n"
        "  store %3, %0 align 4 alias 0\n"
        "  %4:ptr = ptradd %1, %2\n  %5:i32 = load %4 align 4 alias 0\n  %6:i32 = iconst 6\n  %7:i32 = lshr %5, %6\n"
        "  %8:i64 = iconst 12\n  %9:ptr = ptradd %1, %8\n  %10:i64 = iconst 4\n  %11:ptr = ptradd %9, %10\n"
        "  %12:i32 = load %11 align 4 alias 0\n  %13:i32 = iconst 26\n  %14:i32 = shl %12, %13\n"
        "  %15:i32 = or %7, %14\n  ret %15\n}\n"
        // 15: variable-indexed s->W[(i - 15) & 15] twice -> 1 indexed load, 1 rotate
        "fn @rot2_indexed(ptr, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = param 1\n  %2:i32 = iconst 15\n  %3:i32 = sub %1, %2\n  %4:i32 = and %3, %2\n"
        "  %5:i64 = sext %4\n  %6:i64 = iconst 2\n  %7:i64 = shl %5, %6\n  %8:i64 = iconst 8\n  %9:ptr = ptradd %0, %8\n"
        "  %10:ptr = ptradd %9, %7\n  %11:i32 = load %10 align 4 alias 0\n  %12:i32 = iconst 7\n  %13:i32 = lshr %11, %12\n"
        "  %14:i32 = iconst 15\n  %15:i32 = sub %1, %14\n  %16:i32 = and %15, %14\n  %17:i64 = sext %16\n"
        "  %18:i64 = iconst 2\n  %19:i64 = shl %17, %18\n  %20:i64 = iconst 8\n  %21:ptr = ptradd %0, %20\n"
        "  %22:ptr = ptradd %21, %19\n  %23:i32 = load %22 align 4 alias 0\n  %24:i32 = iconst 25\n  %25:i32 = shl %23, %24\n"
        "  %26:i32 = or %13, %25\n  ret %26\n}\n"
        // 16: narrow 16-bit two-load rotate
        "fn @rot2_i16(ptr) -> i16 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n  %3:i16 = load %2 align 2 alias 0\n"
        "  %4:i32 = zext %3\n  %5:i32 = iconst 5\n  %6:i32 = shl %4, %5\n"
        "  %7:i64 = iconst 8\n  %8:ptr = ptradd %0, %7\n  %9:i16 = load %8 align 2 alias 0\n"
        "  %10:i32 = zext %9\n  %11:i32 = iconst 11\n  %12:i32 = ashr %10, %11\n"
        "  %13:i32 = or %6, %12\n  %14:i16 = trunc %13\n  ret %14\n}\n"
        // 17: narrow 8-bit two-load rotate
        "fn @rot2_i8(ptr) -> i8 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i8 = load %0 align 1 alias 0\n  %2:i32 = zext %1\n  %3:i32 = iconst 3\n"
        "  %4:i32 = shl %2, %3\n  %5:i8 = load %0 align 1 alias 0\n  %6:i32 = zext %5\n  %7:i32 = iconst 5\n"
        "  %8:i32 = lshr %6, %7\n  %9:i32 = xor %4, %8\n  %10:i8 = trunc %9\n  ret %10\n}\n"
        // 18: variable-count two-load rotate
        "fn @rot2_var(ptr, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = param 1\n  %2:i32 = iconst 31\n  %3:i32 = and %1, %2\n"
        "  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n  %6:i32 = load %0 align 4 alias 0\n  %7:i32 = shl %6, %3\n"
        "  %8:i32 = load %0 align 4 alias 0\n  %9:i32 = lshr %8, %5\n  %10:i32 = or %7, %9\n  ret %10\n}\n"
        // 19: store AFTER second load -> still 1 load (kept before store) and 1 rotate
        "fn @rot2_store_after(ptr, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = param 1\n  %2:i32 = load %0 align 4 alias 0\n"
        "  %3:i32 = load %0 align 4 alias 0\n  store %0, %1 align 4 alias 0\n"
        "  %4:i32 = iconst 6\n  %5:i32 = lshr %2, %4\n  %6:i32 = iconst 26\n  %7:i32 = shl %3, %6\n"
        "  %8:i32 = or %5, %7\n  ret %8\n}\n"
        // 20: first load also used later -> 1 load, 1 rotate
        "fn @rot2_first_live(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:i32 = load %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  %8:i32 = add %7, %1\n  ret %8\n}\n"
        // 21: reversed order (shl uses earlier load, lshr uses later load)
        "fn @rot2_rev(ptr) -> i64 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = load %0 align 8 alias 0\n  %2:i64 = iconst 13\n  %3:i64 = shl %1, %2\n"
        "  %4:i64 = load %0 align 8 alias 0\n  %5:i64 = iconst 51\n  %6:i64 = lshr %4, %5\n"
        "  %7:i64 = or %6, %3\n  ret %7\n}\n"
        // 22..31: negative two-load cases (0 rotates, 2 loads)
        // 22: volatile first load
        "fn @rot2_no_vol0(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load.volatile %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:i32 = load %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  ret %7\n}\n"
        // 23: volatile second load
        "fn @rot2_no_vol1(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:i32 = load.volatile %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  ret %7\n}\n"
        // 24: intervening store between loads
        "fn @rot2_no_store(ptr, ptr, i32) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:ptr = param 1\n  %2:i32 = param 2\n"
        "  %3:i32 = load %0 align 4 alias 0\n  %4:i32 = iconst 6\n  %5:i32 = lshr %3, %4\n"
        "  store %1, %2 align 4 alias 0\n"
        "  %6:i32 = load %0 align 4 alias 0\n  %7:i32 = iconst 26\n  %8:i32 = shl %6, %7\n"
        "  %9:i32 = or %5, %8\n  ret %9\n}\n"
        // 25: intervening call between loads
        "fn @rot2_no_call(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  call @side()\n"
        "  %4:i32 = load %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  ret %7\n}\n"
        // 26: different constant offsets
        "fn @rot2_no_off(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i64 = iconst 16\n  %2:ptr = ptradd %0, %1\n  %3:i32 = load %2 align 4 alias 0\n"
        "  %4:i32 = iconst 6\n  %5:i32 = lshr %3, %4\n"
        "  %6:i64 = iconst 20\n  %7:ptr = ptradd %0, %6\n  %8:i32 = load %7 align 4 alias 0\n"
        "  %9:i32 = iconst 26\n  %10:i32 = shl %8, %9\n  %11:i32 = or %5, %10\n  ret %11\n}\n"
        // 27: different base pointers
        "fn @rot2_no_base(ptr, ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:ptr = param 1\n  %2:i32 = load %0 align 4 alias 0\n  %3:i32 = iconst 6\n"
        "  %4:i32 = lshr %2, %3\n  %5:i32 = load %1 align 4 alias 0\n  %6:i32 = iconst 26\n  %7:i32 = shl %5, %6\n"
        "  %8:i32 = or %4, %7\n  ret %8\n}\n"
        // 28: different globals
        "fn @rot2_no_sym() -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = symaddr @g\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:ptr = symaddr @g2\n  %5:i32 = load %4 align 4 alias 0\n  %6:i32 = iconst 26\n  %7:i32 = shl %5, %6\n"
        "  %8:i32 = or %3, %7\n  ret %8\n}\n"
        // 29: different allocas
        "fn @rot2_no_alloca(i32) -> i32 [auto] {\nbb0:\n"
        "  %0:i32 = param 0\n  %1:ptr = alloca size 16 align 8\n  %2:ptr = alloca size 16 align 8\n"
        "  store %1, %0 align 4 alias 0\n  store %2, %0 align 4 alias 0\n"
        "  %3:i32 = load %1 align 4 alias 0\n  %4:i32 = iconst 6\n  %5:i32 = lshr %3, %4\n"
        "  %6:i32 = load %2 align 4 alias 0\n  %7:i32 = iconst 26\n  %8:i32 = shl %6, %7\n"
        "  %9:i32 = or %5, %8\n  ret %9\n}\n"
        // 30: second load has a second use
        "fn @rot2_no_second_use(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
        "  %4:i32 = load %0 align 4 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
        "  %7:i32 = or %3, %6\n  %8:i32 = add %7, %4\n  ret %8\n}\n"
        // 31: cross-block loads
        "fn @rot2_no_xbb(ptr) -> i32 [auto] {\nbb0:\n"
        "  %0:ptr = param 0\n  %1:i32 = load %0 align 4 alias 0\n  br bb1\nbb1:\n"
        "  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n  %4:i32 = load %0 align 4 alias 0\n"
        "  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n  %7:i32 = or %3, %6\n  ret %7\n}\n";
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    WfOptVerifyResult vr = { 0 };
    vr.ok = true;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(8) << 20) &&
              wf_b2_work_init(&work, UINT64_C(8) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1u, &mod, why, sizeof(why)) && mod.func_count == 32u;
    if (ok)
    {
        vr = wf_opt_verify_module(&scratch, &mod);
        ok = vr.ok && wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(8) << 20);
    }
    const char* bad = ok ? NULL : (!vr.ok ? vr.msg : why);
    for (uint32_t isa_i = 0u; ok && isa_i < 2u; isa_i += 1u)
    {
        const bool bmi2 = isa_i == 1u;
        work.isa = bmi2 ? BUSTER_WF_B2_ISA_ALL : 0u;
        work.syms = mod.syms;
        for (uint32_t fi = 0u; ok && fi < mod.func_count; fi += 1u)
        {
            if ((fi == 8u || fi == 9u) && !bmi2)
            {
                continue;
            }
            WfOptB2FuncOut out;
            memset(&out, 0, sizeof(out));
            WfOptB2VerifyErr err;
            memset(&err, 0, sizeof(err));
            err.ok = true;
            ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
                 wf_b2_verify_live_dce(&scratch, &mod.funcs[fi], fi, &out, &err) &&
                 wf_b2_verify_match(&scratch, &mod.funcs[fi], fi, &out, &err) &&
                 wf_b2_verify_ra(&scratch, &mod.funcs[fi], fi, &out, &err);
            if (!ok)
            {
                bad = err.ok ? "B2 failed on chained-addr / rot2 case" : err.msg;
                break;
            }
            uint32_t load_cnt = 0u;
            uint32_t store_cnt = 0u;
            uint32_t rot_cnt = 0u;
            uint32_t lea_cnt = 0u;
            uint32_t lea_rip_cnt = 0u;
            uint32_t lea_frame_cnt = 0u;
            uint32_t mov_imm_cnt = 0u;
            uint32_t vec_rip_cnt = 0u;
            uint32_t vec_disp80_cnt = 0u;
            uint32_t vec_disp32_cnt = 0u;
            WfOptPhysMop first_load = { 0 };
            WfOptPhysMop first_store = { 0 };
            for (uint32_t k = 0u; k < out.pmop_count; k += 1u)
            {
                const WfOptPhysMop pm = out.pmops[k];
                if (pm.op == WF_MOP2_LOAD)
                {
                    if (load_cnt == 0u)
                    {
                        first_load = pm;
                    }
                    load_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_STORE)
                {
                    if (store_cnt == 0u)
                    {
                        first_store = pm;
                    }
                    store_cnt += 1u;
                }
                else if ((pm.op == WF_MOP2_SHLX || pm.op == WF_MOP2_SHRX) && (pm.cc_scale & 3u) != 0u)
                {
                    rot_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_LEA_SIB)
                {
                    lea_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_LEA_RIP)
                {
                    lea_rip_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_LEA_FRAME)
                {
                    lea_frame_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_MOV_RI32 || pm.op == WF_MOP2_MOV_RI64)
                {
                    mov_imm_cnt += 1u;
                }
                else if (pm.op == WF_MOP2_VEC)
                {
                    vec_rip_cnt += (pm.flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u ? 1u : 0u;
                    vec_disp80_cnt += pm.disp == 80 ? 1u : 0u;
                    vec_disp32_cnt += pm.disp == 32 ? 1u : 0u;
                }
            }
            if (fi == 0u)
            {
                ok = load_cnt == 1u && first_load.disp == 280 && first_load.src1_reg == BUSTER_WF_B2_REG_NONE &&
                     lea_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_member did not fold (p + 264) + 16 into disp 280";
            }
            else if (fi == 1u)
            {
                ok = load_cnt == 1u && first_load.disp == 288 && first_load.src1_reg == BUSTER_WF_B2_REG_NONE &&
                     lea_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_nested did not fold 3-hop constant ptradd into disp 288";
            }
            else if (fi == 2u)
            {
                ok = store_cnt == 1u && first_store.disp == 280 && first_store.src1_reg == BUSTER_WF_B2_REG_NONE &&
                     lea_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_store did not fold (p + 264) + 16 into store disp 280";
            }
            else if (fi == 3u)
            {
                ok = load_cnt == 1u && (first_load.flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u && first_load.disp == 280 &&
                     lea_rip_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_global did not fold chained global into MEM_RIP disp 280";
            }
            else if (fi == 4u)
            {
                ok = load_cnt == 1u && store_cnt == 1u && (first_load.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u &&
                     (first_store.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && first_load.disp == first_store.disp &&
                     lea_frame_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_local did not fold chained alloca into MEM_FRAME";
            }
            else if (fi == 5u)
            {
                ok = load_cnt == 1u && first_load.disp == 8 && first_load.src1_reg != BUSTER_WF_B2_REG_NONE &&
                     wf_b2_unpack_scale(first_load.cc_scale) == 2u && lea_cnt == 0u && mov_imm_cnt == 0u;
                bad = ok ? NULL : "addr_idx_member did not fold (s + 8) + (i << 2) into SIB disp 8";
            }
            else if (fi == 6u)
            {
                ok = load_cnt == 1u && first_load.disp >= 0;
                bad = ok ? NULL : "addr_i32_ovf wrapped displacement across i32 boundary";
            }
            else if (fi == 7u)
            {
                ok = load_cnt == 1u && (first_load.flags & BUSTER_WF_PMOP_F_MEM_FRAME) == 0u;
                bad = ok ? NULL : "addr_far_local illegally folded out-of-reach chained alloca into MEM_FRAME";
            }
            else if (fi == 8u)
            {
                ok = vec_rip_cnt == 0u && vec_disp80_cnt == 2u;
                bad = ok ? NULL : "addr_vec_global leaked MEM_RIP or failed to fold disp 80";
            }
            else if (fi == 9u)
            {
                ok = vec_rip_cnt == 0u && vec_disp32_cnt == 1u;
                bad = ok ? NULL : "addr_vec_store_idx failed to fold disp 32 without index";
            }
            else if (fi >= 10u && fi <= 21u)
            {
                ok = rot_cnt == 1u && load_cnt == 1u;
                if (ok && fi == 12u)
                {
                    ok = first_load.disp == 280 && first_load.src1_reg == BUSTER_WF_B2_REG_NONE && mov_imm_cnt == 0u;
                }
                else if (ok && fi == 13u)
                {
                    ok = (first_load.flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u && first_load.disp == 280 &&
                         lea_rip_cnt == 0u;
                }
                else if (ok && fi == 14u)
                {
                    ok = (first_load.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && lea_frame_cnt == 0u;
                }
                else if (ok && fi == 15u)
                {
                    ok = first_load.disp == 8 && first_load.src1_reg != BUSTER_WF_B2_REG_NONE &&
                         wf_b2_unpack_scale(first_load.cc_scale) == 2u && lea_cnt == 0u;
                }
                bad = ok ? NULL : "two-load rotate did not collapse to one load and one rotate";
            }
            else
            {
                ok = rot_cnt == 0u && load_cnt == 2u;
                bad = ok ? NULL : "negative two-load rotate illegally collapsed loads or selected rotate";
            }
            // Negative verifier checks: synthesize an illegal two-load rotate vmop on volatile, intervening-store,
            // different-offset, and cross-block functions and confirm b2_verify rejects each one.
            if (ok && bmi2 && (fi == 22u || fi == 24u || fi == 26u || fi == 31u))
            {
                const WfOptFunc* const fn = &mod.funcs[fi];
                const uint32_t or_row = fn->inst_count - 2u;
                const uint32_t load0_row = fi == 22u ? 1u : fi == 24u ? 3u : fi == 26u ? 3u : 1u;
                for (uint32_t m = 0u; m < out.vmop_count; m += 1u)
                {
                    if (out.vmops[m].ir_id == or_row)
                    {
                        WfOptMop saved = out.vmops[m];
                        out.vmops[m].op = WF_MOP2_SHRX;
                        out.vmops[m].cc_scale = BUSTER_WF_B2_ROT_RORX;
                        out.vmops[m].flags = BUSTER_WF_VMOP_F_HAS_IMM;
                        out.vmops[m].v_src0 = load0_row;
                        out.vmops[m].v_src1 = fn->inst_count;
                        out.vmops[m].v_src2 = fn->inst_count;
                        out.vmops[m].disp = 6;
                        out.vmops[m].aux = 0u;
                        WfOptB2VerifyErr nerr;
                        memset(&nerr, 0, sizeof(nerr));
                        nerr.ok = true;
                        if (wf_b2_verify_match(&scratch, fn, fi, &out, &nerr) && nerr.ok)
                        {
                            ok = false;
                            bad = "b2_verify accepted an illegal two-load rotate";
                        }
                        out.vmops[m] = saved;
                        break;
                    }
                }
            }
        }
    }
    wf_b2_work_destroy(&work);
    wf_opt_ir_arena_destroy(&soa.arena);
    wf_opt_ir_arena_destroy(&scratch);
    wf_opt_mod_destroy(&mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [chained_addr_and_rot2]: %s\n", bad != NULL ? bad : "unknown");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: chained constant offsets and two-load rotates select, guard and verify (#6958)\n");
    }
    return ok;
}

typedef struct B2LeaConstCase B2LeaConstCase;
struct B2LeaConstCase
{
    const char* name;
    uint8_t scale;
    int32_t disp;
    uint32_t src;
    uint32_t alt_src;
    bool check_alt_factor;
    uint8_t alt_scale;
};

// K-Match LEA verification when both MUL operands are constants, e.g. after a dead branch (#7260):
// confirms the valid LEA is selected and accepted, while wrong scales, wrong displacements and mixed
// operands are still rejected by wf_b2_verify_match.
static bool b2_run_lea_const_mul_checker(bool quiet)
{
    static const char ir[] =
        // 0: exact #7260 shape: base = 3; if (0) { base + 1; } return base * 3 + 2;
        "fn @dead_if_3x3_p2() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 3\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 3\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 2\n  %8:i32 = add %6, %7\n  ret %8\n}\n"
        // 1: distinct {3, 5, 9} pair: 3 * 5 + 2 (both factorizations 5 + 5*2 + 2 and 3 + 3*4 + 2 are valid)
        "fn @const_3x5_p2() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 3\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 5\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 2\n  %8:i32 = add %6, %7\n  ret %8\n}\n"
        // 2: distinct pair with subtraction: 5 * 3 - 2
        "fn @const_5x3_m2() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 5\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 3\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 2\n  %8:i32 = sub %6, %7\n  ret %8\n}\n"
        // 3: scale 3 (x9) with disp outside signed i8: 9 * 5 + 200
        "fn @const_9x5_p200() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 9\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 5\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 200\n  %8:i32 = add %6, %7\n  ret %8\n}\n"
        // 4: one {3,5,9} constant with non-{3,5,9} constant: 3 * 7 + 2
        "fn @const_3x7_p2() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 3\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 7\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 2\n  %8:i32 = add %6, %7\n  ret %8\n}\n"
        // 5: zero operand: wrong scale must still be rejected even when runtime value is 0
        "fn @const_3x0_p2() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 3\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 0\n  %6:i32 = mul %0, %5\n  %7:i32 = iconst 2\n  %8:i32 = add %6, %7\n  ret %8\n}\n"
        // 6: 64-bit standalone mul with >32-bit second constant: 3 * 0x100000003
        "fn @const_3xbig64() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 3\n  br bb2#0\n"
        "bb1:\n  %2:i64 = iconst 1\n  %3:i64 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i64 = iconst 4294967299\n  %6:i64 = mul %0, %5\n  ret %6\n}\n"
        // 7: standalone mul picking op0 as base/index: 7 * 3
        "fn @const_7x3_nodisp() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 7\n  br bb2#0\n"
        "bb1:\n  %2:i32 = iconst 1\n  %3:i32 = add %0, %2\n  br bb2#1\n"
        "bb2:\n  %5:i32 = iconst 3\n  %6:i32 = mul %0, %5\n  ret %6\n}\n";
    static const B2LeaConstCase cases[8] = {
        { "dead_if_3x3_p2", 1, 2, 5, 0, false, 0 },
        { "const_3x5_p2", 1, 2, 5, 0, true, 2 },
        { "const_5x3_m2", 2, -2, 5, 0, true, 1 },
        { "const_9x5_p200", 3, 200, 5, 0, true, 2 },
        { "const_3x7_p2", 1, 2, 5, 0, false, 0 },
        { "const_3x0_p2", 1, 2, 5, 0, false, 0 },
        { "const_3xbig64", 1, 0, 5, 0, false, 0 },
        { "const_7x3_nodisp", 1, 0, 0, 5, false, 0 },
    };
    char why[256] = "out of memory";
    WfOptModule mod;
    WfOptSoAModule soa;
    WfOptIrArena scratch;
    WfOptB2Work work;
    memset(&mod, 0, sizeof(mod));
    memset(&soa, 0, sizeof(soa));
    memset(&scratch, 0, sizeof(scratch));
    memset(&work, 0, sizeof(work));
    WfOptVerifyResult vr = { 0 };
    vr.ok = true;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(8) << 20) &&
              wf_b2_work_init(&work, UINT64_C(8) << 20) &&
              wf_opt_parse_ir(ir, sizeof(ir) - 1, &mod, why, sizeof(why)) && mod.func_count == 8;
    if (ok)
    {
        vr = wf_opt_verify_module(&scratch, &mod);
        ok = vr.ok && wf_b2_soa_build_from_mod(&mod, &soa, UINT64_C(8) << 20);
    }
    const char* bad = ok ? NULL : (!vr.ok ? vr.msg : why);
    uint32_t bad_fi = 0;
    for (uint32_t fi = 0; ok && fi < mod.func_count; fi += 1)
    {
        const WfOptFunc* const fn = &mod.funcs[fi];
        const B2LeaConstCase tc = cases[fi];
        const uint32_t lea_row = fn->inst_count - 2;
        WfOptB2FuncOut out;
        memset(&out, 0, sizeof(out));
        WfOptB2VerifyErr err;
        memset(&err, 0, sizeof(err));
        err.ok = true;
        wf_opt_ir_arena_reset(&scratch);
        ok = wf_b2_soa_run_func(&work, &soa.funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
             wf_b2_verify_live_dce(&scratch, fn, fi, &out, &err) &&
             wf_b2_verify_match(&scratch, fn, fi, &out, &err) &&
             wf_b2_verify_ra(&scratch, fn, fi, &out, &err);
        uint32_t lea_mi = UINT32_MAX;
        for (uint32_t m = 0; ok && m < out.vmop_count; m += 1)
        {
            if (out.vmops[m].ir_id == lea_row && out.vmops[m].op == WF_MOP2_LEA_SIB)
            {
                lea_mi = m;
            }
        }
        if (!ok || lea_mi == UINT32_MAX)
        {
            if (!err.ok && err.msg[0] != '\0')
            {
                snprintf(why, sizeof(why), "%s", err.msg);
                bad = why;
            }
            else
            {
                bad = "valid constant-mul LEA was not selected or failed verification";
            }
            bad_fi = fi;
            ok = false;
        }
        if (ok)
        {
            const WfOptMop orig = out.vmops[lea_mi];
            const uint8_t got_scale = wf_b2_unpack_scale(orig.cc_scale);
            if (got_scale != tc.scale || orig.disp != tc.disp || orig.v_src0 != tc.src || orig.v_src1 != tc.src)
            {
                bad = "selected LEA_SIB scale, disp or operands differed from expected";
                bad_fi = fi;
                ok = false;
            }
            // Every wrong scale in 0..3 must be rejected by K-Match.
            for (uint8_t s = 0; ok && s < 4; s += 1)
            {
                if (s == tc.scale)
                {
                    continue;
                }
                out.vmops[lea_mi] = orig;
                out.vmops[lea_mi].cc_scale = wf_b2_pack_cc_scale(0, s, wf_b2_fits_i8(orig.disp));
                WfOptB2VerifyErr nerr;
                memset(&nerr, 0, sizeof(nerr));
                nerr.ok = true;
                wf_opt_ir_arena_reset(&scratch);
                if (wf_b2_verify_match(&scratch, fn, fi, &out, &nerr) && nerr.ok)
                {
                    bad = "K-Match accepted a wrong LEA scale";
                    bad_fi = fi;
                    ok = false;
                }
                else if (nerr.item_idx != lea_row)
                {
                    bad = "wrong LEA scale failed on unexpected IR item";
                    bad_fi = fi;
                    ok = false;
                }
            }
            // Every wrong displacement (with matching fits_i8 bit) must be rejected by K-Match.
            const int32_t bad_disps[3] = { orig.disp + 1, orig.disp - 1, orig.disp ^ 8 };
            for (uint32_t di = 0; ok && di < 3; di += 1)
            {
                out.vmops[lea_mi] = orig;
                out.vmops[lea_mi].disp = bad_disps[di];
                out.vmops[lea_mi].cc_scale = wf_b2_pack_cc_scale(0, tc.scale, wf_b2_fits_i8(bad_disps[di]));
                WfOptB2VerifyErr nerr;
                memset(&nerr, 0, sizeof(nerr));
                nerr.ok = true;
                wf_opt_ir_arena_reset(&scratch);
                if (wf_b2_verify_match(&scratch, fn, fi, &out, &nerr) && nerr.ok)
                {
                    bad = "K-Match accepted a wrong LEA displacement";
                    bad_fi = fi;
                    ok = false;
                }
                else if (nerr.item_idx != lea_row)
                {
                    bad = "wrong LEA displacement failed on unexpected IR item";
                    bad_fi = fi;
                    ok = false;
                }
            }
            // Mixing the two distinct constant operands (v_src0 != v_src1) must be rejected by K-Match.
            if (ok)
            {
                out.vmops[lea_mi] = orig;
                out.vmops[lea_mi].v_src0 = tc.alt_src;
                WfOptB2VerifyErr nerr;
                memset(&nerr, 0, sizeof(nerr));
                nerr.ok = true;
                wf_opt_ir_arena_reset(&scratch);
                if (wf_b2_verify_match(&scratch, fn, fi, &out, &nerr) && nerr.ok)
                {
                    bad = "K-Match accepted mixed constant operands on LEA_SIB";
                    bad_fi = fi;
                    ok = false;
                }
            }
            // When both operands are {3,5,9}, the alternate valid factorization must pass while its wrong scale/disp fail.
            if (ok && tc.check_alt_factor)
            {
                out.vmops[lea_mi] = orig;
                out.vmops[lea_mi].v_src0 = tc.alt_src;
                out.vmops[lea_mi].v_src1 = tc.alt_src;
                out.vmops[lea_mi].cc_scale = wf_b2_pack_cc_scale(0, tc.alt_scale, wf_b2_fits_i8(orig.disp));
                WfOptB2VerifyErr aerr;
                memset(&aerr, 0, sizeof(aerr));
                aerr.ok = true;
                wf_opt_ir_arena_reset(&scratch);
                if (!wf_b2_verify_match(&scratch, fn, fi, &out, &aerr) || !aerr.ok)
                {
                    if (!aerr.ok && aerr.msg[0] != '\0')
                    {
                        snprintf(why, sizeof(why), "%s", aerr.msg);
                        bad = why;
                    }
                    else
                    {
                        bad = "K-Match rejected valid alternate constant-mul LEA";
                    }
                    bad_fi = fi;
                    ok = false;
                }
                for (uint8_t s = 0; ok && s < 4; s += 1)
                {
                    if (s == tc.alt_scale)
                    {
                        continue;
                    }
                    out.vmops[lea_mi].cc_scale = wf_b2_pack_cc_scale(0, s, wf_b2_fits_i8(orig.disp));
                    memset(&aerr, 0, sizeof(aerr));
                    aerr.ok = true;
                    wf_opt_ir_arena_reset(&scratch);
                    if (wf_b2_verify_match(&scratch, fn, fi, &out, &aerr) && aerr.ok)
                    {
                        bad = "K-Match accepted wrong scale on alternate constant-mul LEA";
                        bad_fi = fi;
                        ok = false;
                    }
                }
                if (ok)
                {
                    out.vmops[lea_mi].cc_scale = wf_b2_pack_cc_scale(0, tc.alt_scale, wf_b2_fits_i8(orig.disp + 1));
                    out.vmops[lea_mi].disp = orig.disp + 1;
                    memset(&aerr, 0, sizeof(aerr));
                    aerr.ok = true;
                    wf_opt_ir_arena_reset(&scratch);
                    if (wf_b2_verify_match(&scratch, fn, fi, &out, &aerr) && aerr.ok)
                    {
                        bad = "K-Match accepted wrong displacement on alternate constant-mul LEA";
                        bad_fi = fi;
                        ok = false;
                    }
                }
            }
            out.vmops[lea_mi] = orig;
            if (ok)
            {
                WfOptB2VerifyErr rerr;
                memset(&rerr, 0, sizeof(rerr));
                rerr.ok = true;
                wf_opt_ir_arena_reset(&scratch);
                if (!wf_b2_verify_match(&scratch, fn, fi, &out, &rerr) || !rerr.ok)
                {
                    if (!rerr.ok && rerr.msg[0] != '\0')
                    {
                        snprintf(why, sizeof(why), "%s", rerr.msg);
                        bad = why;
                    }
                    else
                    {
                        bad = "restored LEA_SIB failed K-Match re-verification";
                    }
                    bad_fi = fi;
                    ok = false;
                }
            }
        }
    }
    wf_b2_work_destroy(&work);
    wf_opt_ir_arena_destroy(&soa.arena);
    wf_opt_ir_arena_destroy(&scratch);
    wf_opt_mod_destroy(&mod);
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [lea_const_mul_checker] (%s): %s\n", cases[bad_fi].name,
                bad != NULL ? bad : "unknown");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: constant-mul LEA verification accepts valid forms and rejects wrong scale/disp (#7260)\n");
    }
    return ok;
}

// Direct jump-chain threading and redundant jump-to-next cleanup (#7057): checks chain threading, empty jump cycles,
// address-taken forwarding blocks (static blockaddr distinctness), PHI edge-move preservation, and .eh_frame trailing ret.
static bool b2_run_jump_cleanup(bool quiet)
{
    bool ok = true;
    const char* bad = NULL;

    // 1. Multi-hop direct jump chain + redundant jump-to-next: no emitted JMP/JCC may target a JMP or the next live op.
    {
        static const char ir[] =
            "fn @chain(i1, i64) -> i64 [auto] {\n"
            "bb0:\n  %0:i1 = param 0\n  %1:i64 = param 1\n  cond_br %0, bb1, bb2\n"
            "bb1:\n  br bb3\n"
            "bb2:\n  br bb3\n"
            "bb3:\n  br bb4\n"
            "bb4:\n  %2:i64 = iconst 9\n  %3:i64 = add %1, %2\n  ret %3\n}\n";
        B2xSuite s;
        WfOptEmitOut emit;
        const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, sizeof(ir) - 1, &emit);
        bool c_ok = b2 != NULL && emit.refused == NULL;
        uint32_t live_branches = 0;
        for (uint32_t i = 0; c_ok && i < emit.op_count; i += 1)
        {
            const uint8_t op = emit.ops[i].op;
            if (op == WF_MOP2_JMP || op == WF_MOP2_JCC)
            {
                live_branches += 1;
                const uint32_t lbl = (uint32_t)emit.ops[i].disp;
                uint32_t tgt = lbl < emit.label_count ? emit.label_op[lbl] : emit.op_count;
                while (tgt < emit.op_count && emit.ops[tgt].op == WF_MOP2_NOP)
                {
                    tgt += 1;
                }
                uint32_t nxt = i + 1;
                while (nxt < emit.op_count && emit.ops[nxt].op == WF_MOP2_NOP)
                {
                    nxt += 1;
                }
                c_ok = tgt < emit.op_count && emit.ops[tgt].op != WF_MOP2_JMP && tgt != nxt;
            }
        }
        c_ok = c_ok && live_branches == 0;
        b2_mask_close(&s);
        if (!c_ok)
        {
            bad = "multi-hop chain left a jump or branch";
            ok = false;
        }
    }

    // 2. Empty infinite jump cycle (bb1 <-> bb2) and self-loop (bb3 -> bb3): compiler must terminate and keep live loop JMPs.
    if (ok)
    {
        static const char ir[] =
            "fn @cycle(i1) -> i64 [auto] {\n"
            "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1, bb3\n"
            "bb1:\n  br bb2\n"
            "bb2:\n  br bb1\n"
            "bb3:\n  br bb3\n}\n";
        B2xSuite s;
        WfOptEmitOut emit;
        const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, sizeof(ir) - 1, &emit);
        bool c_ok = b2 != NULL && emit.refused == NULL;
        uint32_t live_jmps = 0;
        for (uint32_t i = 0; c_ok && i < emit.op_count; i += 1)
        {
            live_jmps += emit.ops[i].op == WF_MOP2_JMP ? 1 : 0;
        }
        if (c_ok)
        {
            uint8_t bytes[1024];
            WfOptEncReloc relocs[64];
            WfOptEncWork enc;
            const WfOptEncJob job = {
                .ops = emit.ops, .op_count = emit.op_count, .label_count = emit.label_count, .label_op = emit.label_op,
                .out = bytes, .out_cap = sizeof(bytes), .relocs = relocs, .reloc_cap = 64, .isa = s.mod.funcs[0].isa,
            };
            c_ok = live_jmps >= 2 && wf_opt_enc_work_init(&enc, &s.code.work.arena, emit.op_count) &&
                   wf_opt_enc_job(&job, &enc).status == WF_ENC_OK;
        }
        b2_mask_close(&s);
        if (!c_ok)
        {
            bad = "empty infinite jump cycle failed to emit or encode with live self-loops";
            ok = false;
        }
    }

    // 3. Address-taken forwarding block with static blockaddr table: distinct addresses preserved while direct branch threads past it.
    if (ok)
    {
        static const char ir[] =
            "global @jtbl data align 8 size 16 = hex \"00000000000000000000000000000000\""
            " reloc 0:blockaddr @addr_fwd bb2 reloc 8:blockaddr @addr_fwd bb4\n"
            "fn @addr_fwd(i1, i64) -> i64 [auto] {\n"
            "bb0:\n  %0:i1 = param 0\n  %1:i64 = param 1\n  cond_br %0, bb2, bb1\n"
            "bb1:\n  %2:ptr = symaddr @jtbl\n  %3:ptr = load %2 align 8 alias 0\n  indirect_br %3 [bb2, bb3, bb4]\n"
            "bb2 [addr_taken]:\n  br bb4\n"
            "bb3 [addr_taken]:\n  %4:i64 = iconst 7\n  %5:i64 = add %1, %4\n  ret %5\n"
            "bb4 [addr_taken]:\n  ret %1\n}\n";
        B2xSuite s;
        WfOptEmitOut emit;
        const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, sizeof(ir) - 1, &emit);
        bool c_ok = b2 != NULL && emit.refused == NULL && s.mod.reloc_count == 2;
        if (c_ok)
        {
            const WfOptFunc* const fn = s.mod.funcs;
            uint32_t* const offsets = emit.label_op;
            uint8_t bytes[1024];
            WfOptEncReloc relocs[64];
            WfOptEncWork enc;
            const WfOptBlockSites sites = { fn, b2, &emit, offsets, 64 };
            const WfOptEncJob job = {
                .ops = emit.ops, .op_count = emit.op_count, .label_count = emit.label_count, .label_op = emit.label_op,
                .label_off = offsets, .out = bytes, .out_cap = sizeof(bytes), .text_base = sites.start,
                .relocs = relocs, .reloc_cap = 64, .isa = fn->isa,
            };
            const uint32_t op2 = emit.label_op[emit.block_label[2]];
            const uint32_t op3 = emit.label_op[emit.block_label[3]];
            uint32_t a2 = 0;
            uint32_t a4 = 0;
            bool threaded_jcc = false;
            for (uint32_t i = 0; i < emit.op_count; i += 1)
            {
                if (emit.ops[i].op == WF_MOP2_JCC)
                {
                    threaded_jcc = (uint32_t)emit.ops[i].disp == 4;
                }
            }
            c_ok = op2 < emit.op_count && emit.ops[op2].op == WF_MOP2_JMP && op2 != op3 && threaded_jcc &&
                   wf_opt_enc_work_init(&enc, &s.code.work.arena, emit.op_count) &&
                   wf_opt_enc_job(&job, &enc).status == WF_ENC_OK &&
                   wf_opt_emit_block_address(&sites, &s.mod.relocs[0], &a2) &&
                   wf_opt_emit_block_address(&sites, &s.mod.relocs[1], &a4) && a2 != a4;
        }
        b2_mask_close(&s);
        if (!c_ok)
        {
            bad = "address-taken forwarding block collapsed or lost its landing jump";
            ok = false;
        }
    }

    // 4. Trailing ret followed by dead trailing jump (erased to WF_MOP2_NOP): no_end_ret stays false and single-ret EH collapses.
    if (ok)
    {
        static const char ir[] =
            "fn @tail_eh(i1, i64) -> i64 [auto] {\n"
            "bb0:\n  %0:i1 = param 0\n  %1:i64 = param 1\n  cond_br %0, bb1, bb2\n"
            "bb1:\n  %2:i64 = iconst 1\n  %3:i64 = add %1, %2\n  br bb3\n"
            "bb2:\n  br bb4\n"
            "bb3:\n  %4:i64 = phi2 %3, %1\n  ret %4\n"
            "bb4:\n  br bb3\n}\n";
        B2xSuite s;
        WfOptEmitOut emit;
        const WfOptB2FuncOut* const b2 = b2_mask_compile(&s, ir, sizeof(ir) - 1, &emit);
        bool c_ok = b2 != NULL && emit.refused == NULL && !emit.no_end_ret && emit.eh_event_count == 0;
        b2_mask_close(&s);
        if (!c_ok)
        {
            bad = "trailing ret after erased trailing jump did not keep compact .eh_frame state";
            ok = false;
        }
    }

    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [jump_cleanup]: %s\n", bad != NULL ? bad : "unknown");
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: K-Emit jump-chain threading preserves cycles, addr_taken labels, PHIs and .eh_frame (#7057)\n");
    }
    return ok;
}

int main(int argc, char** argv)
{
    int rc = 1;
    const char* dump_path = NULL;
    const char* dump_mop_path = NULL;
    const char* dump_enc_path = NULL;
    const char* only_fn = NULL;
    uint32_t kernel_mask = WF_B2_K_ALL;
    uint32_t iters = 1u;
    bool do_verify = false;
    bool do_self_test = false;
    bool load_only = false;
    bool quiet = false;
    bool do_faults = false;
    bool do_exec = false;
    uint32_t exec_inputs = BUSTER_B2X_RUN_CAP;
    bool every_fault = false;
    bool arg_ok = true;

    for (int i = 1; i < argc && arg_ok; i += 1)
    {
        if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
        {
            dump_path = argv[++i];
        }
        else if (strcmp(argv[i], "--kernel") == 0 && i + 1 < argc)
        {
            const char* const ks = argv[++i];
            if (strcmp(ks, "live") == 0)
            {
                kernel_mask = WF_B2_K_LIVE;
            }
            else if (strcmp(ks, "match") == 0)
            {
                kernel_mask = WF_B2_K_LIVE | WF_B2_K_MATCH;
            }
            else if (strcmp(ks, "all") == 0 || strcmp(ks, "ra") == 0)
            {
                kernel_mask = WF_B2_K_ALL;
            }
            else
            {
                fprintf(stderr, "wf_opt_b2_test: unknown --kernel '%s'\n", ks);
                arg_ok = false;
            }
        }
        else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc)
        {
            const char* const is = argv[++i];
            char* end = NULL;
            const unsigned long v = strtoul(is, &end, 10);
            if (is[0] == '\0' || end == NULL || *end != '\0' || v == 0ul || v > 1000000ul)
            {
                fprintf(stderr, "wf_opt_b2_test: invalid --iters '%s' (expected 1..1000000)\n", is);
                arg_ok = false;
            }
            else
            {
                iters = (uint32_t)v;
            }
        }
        else if (strcmp(argv[i], "--only-fn") == 0 && i + 1 < argc)
        {
            only_fn = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-mop") == 0 && i + 1 < argc)
        {
            dump_mop_path = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-enc") == 0 && i + 1 < argc)
        {
            dump_enc_path = argv[++i];
        }
        else if (strcmp(argv[i], "--verify") == 0)
        {
            do_verify = true;
        }
        else if (strcmp(argv[i], "--self-test") == 0)
        {
            do_self_test = true;
        }
        else if (strcmp(argv[i], "--faults") == 0)
        {
            do_faults = true;
        }
        else if (strcmp(argv[i], "--exec") == 0)
        {
            do_exec = true;
        }
        else if (strcmp(argv[i], "--inputs") == 0 && i + 1 < argc)
        {
            exec_inputs = (uint32_t)strtoul(argv[++i], NULL, 10);
            arg_ok = exec_inputs != 0u && exec_inputs <= BUSTER_B2X_RUN_CAP;
        }
        else if (strcmp(argv[i], "--every-fault") == 0)
        {
            do_faults = true;
            every_fault = true;
        }
        else if (strcmp(argv[i], "--load-only") == 0)
        {
            load_only = true;
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: unknown option '%s'\n", argv[i]);
            arg_ok = false;
        }
    }

    if (arg_ok && do_faults && !(do_exec && every_fault) && (do_self_test || do_verify || load_only || only_fn != NULL || dump_mop_path != NULL ||
                                iters != 1u || kernel_mask != WF_B2_K_ALL))
    {
        fprintf(stderr, "wf_opt_b2_test: --faults and --every-fault take only --dump and --quiet\n");
        arg_ok = false;
    }
    if (arg_ok && do_exec && every_fault && (dump_path != NULL || only_fn != NULL || exec_inputs != BUSTER_B2X_RUN_CAP))
    {
        fprintf(stderr, "wf_opt_b2_test: --exec --every-fault takes no --dump, --only-fn or --inputs\n");
        arg_ok = false;
    }
    if (arg_ok && do_exec && ((do_faults && !every_fault) || do_self_test || do_verify || load_only || (only_fn != NULL && dump_path != NULL) || dump_mop_path != NULL ||
                              iters != 1u || kernel_mask != WF_B2_K_ALL))
    {
        fprintf(stderr, "wf_opt_b2_test: --exec takes only --dump or --only-fn, --inputs and --quiet\n");
        arg_ok = false;
    }
    if (arg_ok && !do_exec && exec_inputs != BUSTER_B2X_RUN_CAP)
    {
        fprintf(stderr, "wf_opt_b2_test: --inputs is --exec's\n");
        arg_ok = false;
    }
    if (arg_ok && do_self_test)
    {
        if (dump_path != NULL || load_only || only_fn != NULL || iters != 1u || kernel_mask != WF_B2_K_ALL)
        {
            fprintf(stderr, "wf_opt_b2_test: --self-test is incompatible with --dump, --load-only, --only-fn, "
                            "--iters != 1, or partial --kernel\n");
            arg_ok = false;
        }
        else if (dump_mop_path != NULL && dump_mop_path[0] == '\0')
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop requires a non-empty output path\n");
            arg_ok = false;
        }
    }
    if (arg_ok && !do_self_test && !do_exec && dump_path == NULL)
    {
        fprintf(stderr, "usage: wf_opt_b2_test --dump <file.wfir> [--kernel live|match|all|ra] "
                        "[--verify] [--load-only] [--iters N] [--only-fn NAME] [--dump-mop OUT.wfmop] "
                        "[--dump-enc OUT.wfenc] [--quiet]\n"
                        "       wf_opt_b2_test --dump <file.wfir> --faults|--every-fault [--quiet]\n"
                        "       wf_opt_b2_test --self-test [--dump-mop OUT.wfmop] [--quiet]\n"
                        "       wf_opt_b2_test --exec [--dump <file.wfir>] [--inputs 1..1000]\n"
                        "       wf_opt_b2_test --exec --only-fn NAME\n"
                        "       wf_opt_b2_test --exec --every-fault\n");
        arg_ok = false;
    }
    if (arg_ok && only_fn != NULL && only_fn[0] == '\0')
    {
        fprintf(stderr, "wf_opt_b2_test: --only-fn requires a non-empty function name\n");
        arg_ok = false;
    }
    if (arg_ok && dump_enc_path != NULL && (!do_verify || do_self_test || (kernel_mask & WF_B2_K_RA) == 0u || dump_enc_path[0] == '\0'))
    {
        // The certificates that --verify checks say which values an op takes, which the stream needs.
        fprintf(stderr, "wf_opt_b2_test: --dump-enc requires --verify, --kernel all or ra, and an output path\n");
        arg_ok = false;
    }
    if (arg_ok && dump_mop_path != NULL)
    {
        if (dump_mop_path[0] == '\0')
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop requires a non-empty output path\n");
            arg_ok = false;
        }
        else if (load_only)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop is incompatible with --load-only\n");
            arg_ok = false;
        }
        else if ((kernel_mask & WF_B2_K_RA) == 0u)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop requires --kernel all or ra\n");
            arg_ok = false;
        }
        else if (iters != 1u)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop is incompatible with --iters %u (requires --iters 1)\n", iters);
            arg_ok = false;
        }
    }

    size_t bin_len = 0u;
    uint8_t* bin_buf = (arg_ok && !do_self_test && dump_path != NULL) ? b2_read_file(dump_path, &bin_len) : NULL;
    WfOptModule mod;
    memset(&mod, 0, sizeof(mod));
    WfOptSoAModule smod;
    memset(&smod, 0, sizeof(smod));
    bool mod_inited = false;
    bool smod_inited = false;

    if (arg_ok && do_self_test)
    {
        rc = (b2_run_columns(quiet) && b2_run_self_test(dump_mop_path, quiet) && b2_run_tie_fixture(quiet) && b2_static_labels(quiet) &&
              b2_run_float_conditions(quiet) && b2_run_fcmp_barrier_controls(quiet) && b2_run_described(quiet) && b2_run_graphs(quiet) && b2_run_loop_order(quiet) &&
              b2_run_register_numbers(quiet) && b2_run_wide_choices(quiet) && b2_run_mask_choices(quiet) &&
              b2_run_access_choices(quiet) && b2_run_arith_choices(quiet) && b2_run_frame_places(quiet) && b2_run_far_places(quiet) && b2_run_frame_placement(quiet) && b2_run_operand_symbols(quiet) &&
              b2_run_emit_needs(quiet) && b2_run_zero_branches() && b2_run_wide_refusals(quiet) && b2_run_call_prices(quiet) && b2_run_call_choices(quiet) &&
              b2_run_price_memory(quiet) && b2_run_many_prices(quiet) && b2_run_write_blocks(quiet) && b2_run_branch_slots(quiet) && b2_run_home_match(quiet) && b2_run_vec_shift_imm(quiet) &&
              b2_run_fenv_roots(quiet) && b2_run_rotates(quiet) && b2_run_chained_addr_and_rot2(quiet) && b2_run_unused_results(quiet) && b2_run_short_stores(quiet) &&
              b2_run_agg_overlap_diff(quiet) && b2_run_agg_overlap_checker(quiet) && b2_run_agg_undef_ret_checker(quiet) &&
              b2_run_agg_unpack_and_tables(quiet) && b2_run_lea_const_mul_checker(quiet) && b2_run_jump_cleanup(quiet)) ? 0 : 1;
    }
    else if (arg_ok && do_exec && only_fn != NULL)
    {
        const bool interpreted = b2x_show(only_fn);
        rc = b2n_show(only_fn) && interpreted ? 0 : 1;
    }
    else if (arg_ok && do_exec && dump_path == NULL)
    {
        rc = b2_run_exec(NULL, exec_inputs, every_fault) ? 0 : 1;
    }
    else if (bin_buf != NULL)
    {
        char why[160] = "no memory";
        if (wf_opt_mod_init_ex(&mod, 512u * 1024u * 1024u, 65536u, 16384u, 131072u, 4u * 1024u * 1024u,
                               32u * 1024u * 1024u, 131072u) &&
            wf_opt_load_bin(bin_buf, bin_len, &mod, why, sizeof(why)))
        {
            mod_inited = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: cannot load '%s': %s\n", dump_path, why);
        }
    }
    else if (arg_ok)
    {
        fprintf(stderr, "wf_opt_b2_test: cannot read '%s'\n", dump_path);
    }

    if (mod_inited && do_exec)
    {
        rc = b2_run_exec(&mod, exec_inputs, false) ? 0 : 1;
    }
    else if (mod_inited)
    {
        if (wf_b2_soa_build_from_mod(&mod, &smod, 512u * 1024u * 1024u))
        {
            smod_inited = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: failed to build native SoA module\n");
        }
    }

    if (mod_inited && smod_inited)
    {
        if (load_only)
        {
            rc = 0;
        }
        else
        {
            WfOptB2Work work;
            WfOptIrArena v_arena;
            memset(&work, 0, sizeof(work));
            memset(&v_arena, 0, sizeof(v_arena));

            const bool w_ok = wf_b2_work_init(&work, 512u * 1024u * 1024u);
            work.syms = mod.syms;
            const bool va_ok = wf_opt_ir_arena_init(&v_arena, 512u * 1024u * 1024u);
            bool all_ok = w_ok && va_ok;

            if (all_ok && do_faults)
            {
                all_ok = b2_run_faults(&mod, &smod, &work, &v_arena, NULL, every_fault, false, quiet);
            }
            else if (all_ok && do_verify)
            {
                WfOptB2Stats stats;
                memset(&stats, 0, sizeof(stats));
                WfOptB2VerifyErr err;
                memset(&err, 0, sizeof(err));
                err.ok = true;

                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }
                WfFin fin;
                wf_fin_begin(&fin, &mod);

                uint32_t matched_fns = 0u;
                uint32_t priced_fns = 0u;
                for (uint32_t fi = 0u; fi < mod.func_count && all_ok && err.ok; fi += 1u)
                {
                    const WfOptFunc* const fn = &mod.funcs[fi];
                    if (!b2_func_name_eq(&mod, fn, only_fn))
                    {
                        continue;
                    }
                    matched_fns += 1u;
                    WfOptB2FuncOut out;
                    memset(&out, 0, sizeof(out));

                    uint64_t hash_nocert = 0u;
                    if ((kernel_mask & WF_B2_K_RA) != 0u)
                    {
                        all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, false, &out);
                        hash_nocert = all_ok ? b2_hash_pmops(&out) : 0u;
                    }
                    if (all_ok)
                    {
                        all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, true, &out);
                    }
                    if (!all_ok)
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SoA-Run", "wf_b2_soa_run_func returned false (arena/cap OOM)");
                    }
                    if (all_ok && (kernel_mask & WF_B2_K_RA) != 0u && b2_hash_pmops(&out) != hash_nocert)
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SoA-CertDet",
                                    "PhysMop stream differs between record_certs=false and true");
                    }
                    if (all_ok && err.ok)
                    {
                        wf_b2_verify_live_dce(&v_arena, fn, fi, &out, &err);
                    }
                    uint32_t header = 0u;
                    uint32_t loops = 0u;
                    if (all_ok && err.ok && !b2x_loops_together(fn, &out, &header, &loops))
                    {
                        wf_b2v_fail(&err, fi, header, loops, "SoA-LoopOrder", "the blocks of the loop at this header are apart");
                    }
                    if (all_ok && err.ok && (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u && !b2g_agree(&v_arena, fn))
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SoA-LoopSweep", "the sweep over the blocks gives another order or depth than the dominators");
                    }
                    if (all_ok && err.ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
                    {
                        wf_b2_verify_match(&v_arena, fn, fi, &out, &err);
                    }
                    if (all_ok && err.ok && (kernel_mask & WF_B2_K_RA) != 0u)
                    {
                        (void)(wf_b2_verify_ra(&v_arena, fn, fi, &out, &err) && b2_check_prices(&v_arena, fn, fi, &out, &err));
                        priced_fns += out.prices != NULL ? 1u : 0u;
                    }
                    if (all_ok && err.ok)
                    {
                        wf_b2_accum_stats(&v_arena, fn, &out, &stats);
                        if (writing_mop)
                        {
                            wf_b2_mop_writer_add_func(&mop_wr, fn, &out);
                        }
                        if (dump_enc_path != NULL)
                        {
                            wf_fin_func(&fin, fn, &out);
                        }
                    }
                }

                if (!err.ok)
                {
                    const WfOptSymbol* const sym = &mod.syms[mod.funcs[err.func_idx].sym_id];
                    fprintf(stderr, "VERIFY FAIL [%s] fn#%u (%.*s) bb=%u item=%u: %s\n", err.stage, err.func_idx,
                            (int)sym->name_len, mod.str_pool + sym->name_off, err.bb_idx, err.item_idx, err.msg);
                    all_ok = false;
                }
                else if (all_ok && only_fn != NULL && matched_fns == 0u)
                {
                    fprintf(stderr, "wf_opt_b2_test: --only-fn '%s' matched no function in '%s'\n", only_fn, dump_path);
                    all_ok = false;
                }

                if (all_ok)
                {
                    if (!quiet)
                    {
                        b2_print_stats("VERIFY B2-SoA", &stats, 0.0);
                        printf("  prices of values over calls: checked in %u functions, %u have none\n", priced_fns, matched_fns - priced_fns);
                    }
                    if (writing_mop)
                    {
                        size_t wbytes = 0u;
                        all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                        if (!all_ok)
                        {
                            fprintf(stderr, "wf_opt_b2_test: failed to write WFMOP1 '%s'\n", dump_mop_path);
                        }
                        else if (!quiet)
                        {
                            printf("dumped WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
                        }
                    }
                }
                else if (writing_mop)
                {
                    free(mop_wr.buf);
                }
                all_ok = wf_fin_finish(&fin, all_ok ? dump_enc_path : NULL) && all_ok;
            }
            else if (all_ok)
            {
                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }

                if (all_ok)
                {
                    uint64_t sink = 0u;
                    uint32_t matched_fns = 0u;
                    const uint64_t t0 = b2_now_ns();
                    for (uint32_t it = 0u; it < iters && all_ok; it += 1u)
                    {
                        for (uint32_t fi = 0u; fi < smod.func_count && all_ok; fi += 1u)
                        {
                            const WfOptFunc* const fn = &mod.funcs[fi];
                            if (only_fn != NULL && !b2_func_name_eq(&mod, fn, only_fn))
                            {
                                continue;
                            }
                            if (it == 0u)
                            {
                                matched_fns += 1u;
                            }
                            WfOptB2FuncOut out;
                            all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, false, &out);
                            sink += out.pmop_count + out.edge_mop_count + out.live_inst_count;
                            if (all_ok && writing_mop && it == 0u)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out);
                            }
                        }
                    }
                    if (all_ok && only_fn != NULL && matched_fns == 0u)
                    {
                        fprintf(stderr, "wf_opt_b2_test: --only-fn '%s' matched no function in '%s'\n", only_fn,
                                dump_path);
                        all_ok = false;
                    }
                    const double ms = (double)(b2_now_ns() - t0) / 1e6 / (double)iters;
                    if (!quiet && all_ok)
                    {
                        printf("[BENCH B2-SoA] k=%u iters=%u avg=%.3fms sink=%lu\n", kernel_mask, iters, ms,
                               (unsigned long)sink);
                    }
                }

                if (writing_mop && all_ok)
                {
                    size_t wbytes = 0u;
                    all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                    if (!all_ok)
                    {
                        fprintf(stderr, "wf_opt_b2_test: failed to write WFMOP1 '%s'\n", dump_mop_path);
                    }
                    else if (!quiet)
                    {
                        printf("dumped WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
                    }
                }
                else if (writing_mop)
                {
                    free(mop_wr.buf);
                }
            }

            if (w_ok)
            {
                wf_b2_work_destroy(&work);
            }
            if (va_ok)
            {
                wf_opt_ir_arena_destroy(&v_arena);
            }
            rc = all_ok ? 0 : 1;
        }
    }

    if (smod_inited)
    {
        wf_b2_soa_destroy(&smod);
    }
    if (mod_inited)
    {
        wf_opt_mod_destroy(&mod);
    }
    free(bin_buf);
    return rc;
}
