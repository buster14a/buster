// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Replace an ordered unit-stride stream with one operation. Read B2's columns as they stand, before DCE.
// For i = 0; i < n; ++i, the original test remains the zero-trip guard (including signed n < 0).
// The store does all n iterations in address order. The latch writes i = n, so that either
// the header fails on the next visit, or we can go directly to the exit with that value.
// Only B2 and its verifiers see the change. Restore B1's rows for the inliner's later use.
#pragma once

typedef struct WfForwardEdit WfForwardEdit;
struct WfForwardEdit
{
    WfForwardEdit* prev;
    uint32_t store;
    uint32_t cmp;
    uint32_t term;
    uint32_t hw;
    uint32_t step;
    WfOptInst old;
    WfOptInstAux aux;
};

typedef struct WfForward WfForward;
struct WfForward
{
    const WfOptSoAFunc* sf;
    const WfOptBlock* body;
    uint32_t iv;
    uint32_t bound;
    uint32_t term;
    uint32_t load;
    uint32_t store;
    bool sign;
};

static bool wf_forward_here(const WfForward* p, uint32_t v)
{
    return v - p->body->inst_off < p->body->inst_count;
}

// In the body only literals, symbols, and values from outside it can be bases or the word to repeat.
// No other home changes. The test only computes constants and the comparison.
static bool wf_forward_fixed(const WfForward* p, uint32_t v)
{
    return v != p->iv && (!wf_forward_here(p, v) || p->sf->op[v] == WF_IR_OP_ICONST || p->sf->op[v] == WF_IR_OP_SYMADDR);
}

// Match the scale after widening. Widening a wrapped 32-bit offset or sign extending a full unsigned index would differ.
static uint32_t wf_forward_base(const WfForward* p, uint32_t ptr, uint32_t shift)
{
    const WfOptSoAFunc* const sf = p->sf;
    uint32_t base = BUSTER_WF_IR_VAL_NONE;
    if (wf_forward_here(p, ptr) && sf->op[ptr] == WF_IR_OP_PTRADD && wf_forward_fixed(p, sf->op0[ptr]))
    {
        uint32_t i = sf->op1[ptr];
        bool ok = true;
        if (shift != 0u)
        {
            ok = wf_forward_here(p, i) && sf->op[i] == WF_IR_OP_SHL && sf->op[sf->op1[i]] == WF_IR_OP_ICONST &&
                 sf->imm_u64[sf->op1[i]] == shift;
            i = ok ? sf->op0[i] : i;
        }
        if (sf->ty[p->iv] == WF_IR_TY_I32)
        {
            ok = ok && wf_forward_here(p, i) && (sf->op[i] == WF_IR_OP_ZEXT || (p->sign && sf->op[i] == WF_IR_OP_SEXT));
            i = ok ? sf->op0[i] : i;
        }
        if (ok && i == p->iv)
        {
            base = sf->op0[ptr];
        }
    }
    return base;
}

// All other effects, including volatile and atomic accesses, refuse the rewrite.
static bool wf_forward_body(WfForward* p, const WfOptBlock* b)
{
    const WfOptSoAFunc* const sf = p->sf;
    const uint32_t end = b->inst_off + b->inst_count - 1u;
    bool ok = b->phi_count == 0u && sf->op[end] == WF_IR_OP_BR;
    for (uint32_t i = b->inst_off; ok && i < end; i += 1u)
    {
        const uint8_t op = sf->op[i];
        if (op == WF_IR_OP_LOAD)
        {
            ok = b == p->body && p->load == BUSTER_WF_IR_VAL_NONE && sf->ty[i] == WF_IR_TY_I8 && sf->flags[i] == 0u;
            p->load = i;
        }
        else if (op == WF_IR_OP_STORE)
        {
            ok = b == p->body && p->store == BUSTER_WF_IR_VAL_NONE && sf->flags[i] == 0u;
            p->store = i;
        }
        else
        {
            ok = op == WF_IR_OP_PTRADD || op == WF_IR_OP_SYMADDR || op == WF_IR_OP_ICONST || op == WF_IR_OP_ADD ||
                 op == WF_IR_OP_SHL || op == WF_IR_OP_ZEXT || op == WF_IR_OP_SEXT;
        }
    }
    return ok;
}

// Prove a single straight path from a two-input header to the latch. A separate latch may only do pure arithmetic.
static bool wf_forward_shape(WfForward* p, uint32_t ci, uint32_t* hw)
{
    const WfOptSoAFunc* const sf = p->sf;
    const WfOptFunc* const fn = sf->base_fn;
    const WfOptBlock* const bb = fn->blocks;
    const uint32_t bid = sf->op1[ci + 1u];
    const WfOptBlock* const body = &bb[bid];
    p->body = body;
    bool ok = body->pred_count == 1u && body->succ_count == 1u && sf->op0[ci + 1u] == ci && bid != 0u &&
              (body->flags & BUSTER_WF_BB_IN_CYCLE) != 0u;
    if (ok)
    {
        const uint32_t h = fn->preds[body->pred_off];
        const WfOptBlock* const head = &bb[h];
        const uint32_t next = fn->succs[body->succ_off];
        const uint32_t l = next == h ? bid : next;
        const WfOptBlock* const latch = &bb[l];
        ok = h != 0u && l != 0u && head->pred_count == 2u && head->hw_count == 0u && head->inst_off + head->inst_count == ci + 2u &&
             head->phi_count == 0u && latch->hw_count == 1u && latch->pred_count == 1u && latch->succ_count == 1u &&
             fn->succs[latch->succ_off] == h && (bid == l || body->hw_count == 0u);
        for (uint32_t i = head->inst_off; ok && i < ci; i += 1u)
        {
            ok = sf->op[i] == WF_IR_OP_ICONST;
        }
        if (ok)
        {
            *hw = latch->hw_off;
            p->term = latch->inst_off + latch->inst_count - 1u;
            const WfOptHomeWrite w = fn->home_writes[*hw];
            const uint32_t v = w.val;
            ok = w.home + sf->inst_count == p->iv && v - latch->inst_off < latch->inst_count && sf->op[v] == WF_IR_OP_ADD &&
                 sf->op0[v] == p->iv && sf->op[sf->op1[v]] == WF_IR_OP_ICONST && sf->imm_u64[sf->op1[v]] == 1u;
            const uint32_t a = fn->preds[head->pred_off];
            const WfOptBlock* const pre = &bb[a == l ? fn->preds[head->pred_off + 1u] : a];
            bool zero = false;
            for (uint32_t k = 0u; ok && k < pre->hw_count; k += 1u)
            {
                const WfOptHomeWrite init = fn->home_writes[pre->hw_off + k];
                if (init.home == w.home)
                {
                    zero = sf->op[init.val] == WF_IR_OP_ICONST && sf->imm_u64[init.val] == 0u;
                }
            }
            ok = ok && zero && wf_forward_body(p, body) && (body == latch || wf_forward_body(p, latch));
        }
    }
    return ok && p->store != BUSTER_WF_IR_VAL_NONE;
}

static WfForwardEdit* wf_forward_try(WfOptIrArena* arena, WfOptFunc* fn, WfOptSoAFunc* sf, WfForwardEdit* prev, uint32_t ci)
{
    WfForwardEdit* top = prev;
    const uint32_t pred = wf_ir_aux_lo(sf->imm_u64[ci]);
    WfForward p = {
        .sf = sf,
        .iv = sf->op0[ci],
        .bound = sf->op1[ci],
        .load = BUSTER_WF_IR_VAL_NONE,
        .store = BUSTER_WF_IR_VAL_NONE,
        .sign = pred == WF_IR_ICMP_SLT,
    };
    uint32_t hw = 0u;
    if (p.iv >= sf->inst_count && p.iv != p.bound && (sf->ty[p.iv] == WF_IR_TY_I32 || sf->ty[p.iv] == WF_IR_TY_I64) &&
        (p.sign || pred == WF_IR_ICMP_ULT) && wf_forward_shape(&p, ci, &hw))
    {
        const uint32_t s = p.store;
        const uint32_t v = sf->op1[s];
        const uint8_t ty = sf->ty[v];
        const bool copy = p.load != BUSTER_WF_IR_VAL_NONE;
        const bool ok = copy ? v == p.load : (ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I64 && wf_forward_fixed(&p, v));
        const uint32_t dst = wf_forward_base(&p, sf->op0[s], (uint32_t)ty - WF_IR_TY_I8);
        const uint32_t src = copy ? wf_forward_base(&p, sf->op0[p.load], 0u) : v;
        if (ok && dst != BUSTER_WF_IR_VAL_NONE && src != BUSTER_WF_IR_VAL_NONE)
        {
            WfForwardEdit* const e = wf_opt_ir_arena_alloc(arena, sizeof(*e), 8u);
            if (e != NULL)
            {
                *e = (WfForwardEdit){
                    .prev = prev,
                    .cmp = ci,
                    .term = p.term,
                    .store = s,
                    .hw = hw,
                    .step = fn->home_writes[hw].val,
                    .old = fn->insts[s],
                    .aux = fn->aux[s],
                };
                top = e;
                sf->op[s] = copy ? WF_IR_OP_COPY_FWD : WF_IR_OP_FILL_FWD;
                sf->op0[s] = dst;
                sf->op1[s] = src;
                sf->op2[s] = p.bound;
                sf->imm_u64[s] = 0u;
                sf->alias_id[s] = 0u;
                sf->meta[s] = 0u;
                fn->insts[s] = (WfOptInst){
                    .op = sf->op[s],
                    .ty = WF_IR_TY_VOID,
                    .op0 = dst,
                    .op1 = src,
                    .op2 = p.bound,
                };
                fn->aux[s] = (WfOptInstAux){ 0 };
                fn->home_writes[hw].val = p.bound;
            }
        }
    }
    return top;
}

// A byte per instruction, already padded to a multiple of 64. Check only a comparison immediately before a branch.
static WfForwardEdit* wf_forward_find(WfOptIrArena* arena, WfOptFunc* fn, WfOptSoAFunc* sf)
{
    WfForwardEdit* top = NULL;
    if (fn->loop_count != 0u && fn->home_write_count >= 2u &&
        (fn->flags & (BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB | BUSTER_WF_IR_FN_HAS_INDIRECT_BR)) == 0u)
    {
        for (uint32_t i = 0u; i < sf->inst_count; i += 64u)
        {
            const __m512i op = _mm512_load_si512(sf->op + i);
            const uint64_t cmp = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_IR_OP_ICMP));
            const uint64_t br = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_IR_OP_COND_BR));
            const bool next = i + 64u < sf->inst_count && sf->op[i + 64u] == WF_IR_OP_COND_BR;
            uint64_t both = cmp & ((br >> 1) | ((uint64_t)next << 63));
            while (both != 0u)
            {
                const uint32_t ci = i + (uint32_t)__builtin_ctzll(both);
                both &= both - 1u;
                top = wf_forward_try(arena, fn, sf, top, ci);
            }
        }
    }
    return top;
}

static void wf_forward_restore(WfOptFunc* fn, const WfForwardEdit* top)
{
    for (const WfForwardEdit* e = top; e != NULL; e = e->prev)
    {
        fn->insts[e->store] = e->old;
        fn->aux[e->store] = e->aux;
        fn->home_writes[e->hw].val = e->step;
    }
}

// A final header visit changes the comparison to false. Omit it only when the guard
// is the sole reader. Check all candidates in one scan, screening 16 operands at a
// time. A non-value field with the same number can only keep the extra visit.
static void wf_forward_observed(const WfOptFunc* fn, const WfOptSoAFunc* sf, const WfForwardEdit* top, uint8_t* used)
{
    uint32_t lo = top->cmp;
    for (const WfForwardEdit* e = top; e != NULL; e = e->prev)
    {
        lo = e->cmp;
    }
    const uint32_t hi = top->cmp;
    const __m512i first = _mm512_set1_epi32((int)lo);
    const __m512i span = _mm512_set1_epi32((int)(hi - lo));
    const uint32_t* const cols[] = { sf->op0, sf->op1, sf->op2 };
    for (uint32_t c = 0u; c < 3u; c += 1u)
    {
        for (uint32_t i = 0u; i < sf->inst_count; i += 16u)
        {
            const __m512i v = _mm512_load_si512(cols[c] + i);
            uint32_t hits = _mm512_cmple_epu32_mask(_mm512_sub_epi32(v, first), span);
            while (hits != 0u)
            {
                const uint32_t j = i + (uint32_t)__builtin_ctz(hits);
                const uint32_t id = cols[c][j];
                hits &= hits - 1u;
                used[id] |= (uint8_t)(c != 0u || id + 1u != j || sf->op[j] != WF_IR_OP_COND_BR);
            }
        }
    }
    for (uint32_t i = 0u; i < fn->home_write_count; i += 1u)
    {
        const uint32_t id = fn->home_writes[i].val;
        if (id < sf->inst_count)
        {
            used[id] = 1u;
        }
    }
    const uint32_t* const side[] = { fn->call_args, fn->phi_args };
    const uint32_t counts[] = { fn->call_arg_count, fn->phi_arg_count };
    for (uint32_t c = 0u; c < 2u; c += 1u)
    {
        for (uint32_t i = 0u; i < counts[c]; i += 1u)
        {
            const uint32_t id = side[c][i];
            if (id < sf->inst_count)
            {
                used[id] = 1u;
            }
        }
    }
}

// Rebuild once for all redirected edges. Keep B1's edge ordinals, predecessor arrays
// and cycle flags intact. A table would also modify its case rows and default ordinal.
static WfOptFunc* wf_forward_exits(WfOptIrArena* arena, WfOptFunc* fn, WfOptSoAFunc* sf, const WfForwardEdit* top)
{
    const size_t mark = arena->used;
    WfOptFunc* saved = NULL;
    bool change = fn->switch_case_count == 0u;
    for (uint32_t b = 0u; change && b < fn->block_count; b += 1u)
    {
        const WfOptBlock* const bb = &fn->blocks[b];
        change = sf->op[bb->inst_off + bb->inst_count - 1u] != WF_IR_OP_BR_TABLE;
    }
    uint8_t* const used = change ? wf_opt_ir_arena_zalloc(arena, fn->inst_count, 64u) : NULL;
    if (used != NULL)
    {
        wf_forward_observed(fn, sf, top, used);
    }
    WfOptFunc next = *fn;
    next.blocks = used != NULL ? wf_opt_ir_arena_alloc(arena, (size_t)fn->block_count * sizeof(*fn->blocks), 64u) : NULL;
    next.aux = used != NULL ? wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_count * sizeof(*fn->aux), 64u) : NULL;
    if (next.blocks != NULL && next.aux != NULL)
    {
        memcpy(next.blocks, fn->blocks, (size_t)fn->block_count * sizeof(*fn->blocks));
        memcpy(next.aux, fn->aux, (size_t)fn->inst_count * sizeof(*fn->aux));
        change = false;
        for (const WfForwardEdit* e = top; e != NULL; e = e->prev)
        {
            const uint32_t exit_bb = sf->op2[e->cmp + 1u];
            if (used[e->cmp] == 0u && fn->blocks[exit_bb].phi_count == 0u)
            {
                next.aux[e->term].imm_u64 = exit_bb;
                change = true;
            }
        }
        if (change && wf_opt_func_rebuild_cfg(arena, &next) && wf_opt_analyze_cfg_fastpath(arena, &next))
        {
            for (uint32_t b = 0u; change && b < fn->block_count; b += 1u)
            {
                const WfOptBlock* const bb = &fn->blocks[b];
                const WfOptBlock* const nb = &next.blocks[b];
                change = bb->phi_count == 0u || (nb->pred_count == bb->pred_count &&
                         memcmp(next.preds + nb->pred_off, fn->preds + bb->pred_off, (size_t)bb->pred_count * sizeof(uint32_t)) == 0);
            }
            saved = change ? wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64u) : NULL;
            if (saved != NULL)
            {
                for (uint32_t b = 0u; b < fn->block_count; b += 1u)
                {
                    const WfOptBlock* const bb = &fn->blocks[b];
                    const uint32_t t = bb->inst_off + bb->inst_count - 1u;
                    sf->imm_u64[t] = next.aux[t].imm_u64;
                }
                *saved = *fn;
                *fn = next;
            }
        }
    }
    if (saved == NULL)
    {
        arena->used = mark;
    }
    return saved;
}
