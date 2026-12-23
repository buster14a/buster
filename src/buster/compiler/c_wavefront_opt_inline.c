// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path: calls that take their callee's body (#6090, #5520 Opt-4).
//
// Order: a function is lowered before the first function that it goes into, its own callees first (wf_inl_prepare). Its finished
// rows stay in the module, for its callers and, if the object needs it, for its own code. wf_inl_judge decides once, from the
// rows, whether they may stand inside another function; wf_inl_body decides for each call whether the arguments fit.
//
// The copy (wf_inl_take): names, labels, types and modes are resolved in the rows. What changes is where a value is: a table has
// the place in the caller of each row of the callee, and rows go over four at a time with their operands looked up in it. A
// parameter's place is the argument. The rows that need more than that have a bit in the callee's mask (wf_inl_note_rows): they go
// through the builder's own functions, which keep its counts and lists. So do rows that a constant argument reaches, which B1 may
// fold, and a vector made of lanes is made again, since a constant or a repeated lane has cheaper instructions.
//
// Included by c_wavefront_opt_b1_sink.c.
#pragma once

// What the tables hold: a body with more stays where it is. As in clang and GCC, no size is too large to be worth it.
#define BUSTER_WF_INL_ROWS 131072u
#define BUSTER_WF_INL_DEPTH 64u
#define BUSTER_WF_INL_BLOCKS 8192u
#define BUSTER_WF_INL_FOLDS 256u // the constants whose users are looked for in one body: each one is a scan of its rows

// Makes room for the unit's functions, if one of them is always_inline. False without memory. Of the tables only the start is used:
// they get small pages.
BUSTER_WF_COLD
static bool wf_inl_begin(WfB1ModuleCtx* mc)
{
    const WfOptCtx* const opt = mc->eng->opt;
    WfInline* const inl = &mc->inl;
    memset(inl, 0, sizeof(*inl));
    bool ok = true;
    if (opt != NULL && opt->store.always_inline)
    {
        const uint32_t count = opt->store.fn_count;
        inl->special_cap = 1u << 17;
        inl->list_cap = 1u << 16;
        inl->lane_cap = 1u << 20;
        const size_t map = BUSTER_WF_INL_ROWS * 2u + 64u;
        const size_t bytes = (size_t)count * sizeof(WfInlFn) + (size_t)inl->special_cap * sizeof(uint64_t) + (size_t)inl->list_cap * sizeof(WfInlList) +
                             (size_t)inl->lane_cap * sizeof(uint32_t) + map * sizeof(uint32_t) * 3u + BUSTER_WF_INL_BLOCKS * sizeof(uint32_t) +
                             BUSTER_WF_INL_ROWS / 8u + 4096u;
        ok = wf_opt_ir_arena_init_ex(&inl->arena, bytes, false);
        WfInlFn* const fns = ok ? (WfInlFn*)wf_opt_ir_arena_zalloc(&inl->arena, (size_t)count * sizeof(WfInlFn), 64u) : NULL;
        inl->special = ok ? (uint64_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->special_cap * sizeof(uint64_t), 64u) : NULL;
        inl->lists = ok ? (WfInlList*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->list_cap * sizeof(WfInlList), 64u) : NULL;
        inl->lanes = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->lane_cap * sizeof(uint32_t), 64u) : NULL;
        inl->map = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, map * sizeof(uint32_t), 64u) : NULL;
        inl->homes = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, map * sizeof(uint32_t), 64u) : NULL;
        inl->reads = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, map * sizeof(uint32_t), 64u) : NULL;
        inl->blocks = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, BUSTER_WF_INL_BLOCKS * sizeof(uint32_t), 64u) : NULL;
        inl->todo = ok ? (uint64_t*)wf_opt_ir_arena_alloc(&inl->arena, BUSTER_WF_INL_ROWS / 8u + 64u, 64u) : NULL;
        ok = fns != NULL && inl->special != NULL && inl->lists != NULL && inl->lanes != NULL && inl->map != NULL && inl->homes != NULL &&
             inl->reads != NULL && inl->blocks != NULL && inl->todo != NULL;
        inl->fns = ok ? fns : NULL;
        inl->last = UINT32_MAX;
    }
    return ok;
}

// Finds out what the declarations of function FI say about its calls.
BUSTER_WF_COLD
static void wf_inl_look(WfB1ModuleCtx* mc, uint32_t fi)
{
    const WfOptCtx* const opt = mc->eng->opt;
    const WfOptFnDesc* const fn = &opt->store.fns[fi];
    WfInlFn* const f = &mc->inl.fns[fi];
    const WfBind b = mc->eng->binds[fn->name_id];
    const uint32_t attrs = fn->attr_flags | (fn->name_id < opt->ident_meta_cap ? opt->ident_meta[fn->name_id].attr_flags : 0u);
    const bool always = (b & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u;
    const bool needed = always && (fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) != 0u && !wf_bind_fn_needs_extdef(b);
    const bool may = always && (fn->flags & (BUSTER_WF_OPT_FN_VARIADIC | BUSTER_WF_OPT_FN_WEAK)) == 0u && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u &&
                     (attrs & (BUSTER_WF_OPT_ATTR_NOINLINE | BUSTER_WF_OPT_ATTR_RETURNS_TWICE)) == 0u;
    f->func = UINT32_MAX;
    f->flags = (uint8_t)(WF_INL_SEEN | (may ? WF_INL_MAY : 0u) | (needed ? WF_INL_NEEDED : 0u));
}

// The function that a call of ID calls, if it is always_inline and defined in the unit. Else UINT32_MAX.
static inline uint32_t wf_inl_callee(WfB1ModuleCtx* mc, uint32_t id)
{
    const bool always = id < mc->ident_cap && (mc->eng->binds[id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u;
    const uint32_t fi = always ? mc->ident_to_fn_desc[id] - 1u : UINT32_MAX;
    if (fi != UINT32_MAX && (mc->inl.fns[fi].flags & WF_INL_SEEN) == 0u)
    {
        wf_inl_look(mc, fi);
    }
    return fi;
}

// The next one behind token *AT of function FI that it calls, or UINT32_MAX.
static uint32_t wf_inl_next_callee(WfB1ModuleCtx* mc, uint32_t fi, uint32_t* at)
{
    const WfOptUnitStore* const s = &mc->eng->opt->store;
    const WfOptFnDesc* const fn = &s->fns[fi];
    const uint8_t* const kinds = s->tok_kind + fn->tok_off;
    const uint32_t* const datas = s->tok_data + fn->data_off;
    const __m512i names = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i parens = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    uint32_t result = UINT32_MAX;
    uint32_t i = *at;
    while (i < fn->tok_count && result == UINT32_MAX)
    {
        // A `(` in the last of the 64 is the next step's first token.
        const uint32_t left = fn->tok_count - i;
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
        uint64_t calls = _mm512_cmpeq_epi8_mask(k, names) & (_mm512_cmpeq_epi8_mask(k, parens) >> 1);
        calls = left < 64u ? _bzhi_u64(calls, left) : calls;
        const uint32_t from = i;
        i += 63u;
        while (calls != 0u && result == UINT32_MAX)
        {
            const uint32_t t = from + (uint32_t)_tzcnt_u64(calls);
            result = wf_inl_callee(mc, datas[t]);
            i = result != UINT32_MAX ? t + 1u : i;
            calls = _blsr_u64(calls);
        }
    }
    *at = i;
    return result;
}

// Whether G calls a function that can return twice, as clang's returns_twice list has them. Each symbol of the module is looked
// at once, and G's rows only where the unit has such a function.
static bool wf_inl_returns_twice(WfB1ModuleCtx* mc, const WfOptFunc* g)
{
    static const char names[7][12] = { "setjmp", "_setjmp", "sigsetjmp", "__sigsetjmp", "savectx", "vfork", "getcontext" };
    const WfOptModule* const mod = mc->mod;
    WfInline* const inl = &mc->inl;
    for (uint32_t i = inl->twice_seen; i < mod->sym_count; i += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[i];
        const bool may = s->name_len >= 5u && s->name_len <= 11u;
        for (uint32_t k = 0u; k < 7u && may; k += 1u)
        {
            if (s->name_len == strlen(names[k]) && memcmp(mod->str_pool + s->name_off, names[k], s->name_len) == 0 && inl->twice_count < 8u)
            {
                inl->twice[inl->twice_count] = i;
                inl->twice_count += 1u;
            }
        }
    }
    inl->twice_seen = mod->sym_count;
    bool result = false;
    for (uint32_t i = 0u; i < g->inst_count && inl->twice_count != 0u && !result; i += 1u)
    {
        for (uint32_t k = 0u; k < inl->twice_count; k += 1u)
        {
            result = result || (g->insts[i].op == WF_IR_OP_CALL && g->aux[i].alias_id == inl->twice[k]);
        }
    }
    return result;
}

// Notes which rows of G need more than a copy.
BUSTER_WF_COLD
static void wf_inl_note_rows(WfB1ModuleCtx* mc, WfInlFn* f, const WfOptFunc* g)
{
    WfInline* const inl = &mc->inl;
    const uint32_t words = (g->inst_count + 63u) / 64u;
    f->special = inl->special_used;
    if (inl->special_used + words > inl->special_cap)
    {
        f->state = WF_INL_CALLED;
    }
    else
    {
        uint64_t* const bits = inl->special + f->special;
        memset(bits, 0, words * sizeof(uint64_t));
        inl->special_used += words;
        for (uint32_t i = 0u; i < g->inst_count; i += 1u)
        {
            const WfOptInst* const in = &g->insts[i];
            const bool pooled = in->op == WF_IR_OP_FCONST && in->ty != WF_IR_TY_F32 && in->ty != WF_IR_TY_F64;
            const bool more = in->op == WF_IR_OP_ALLOCA || in->op == WF_IR_OP_PHI2 || in->op == WF_IR_OP_CALL || in->op == WF_IR_OP_CALL_IND ||
                              in->op == WF_IR_OP_CALL_HELPER || (in->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u || pooled;
            bits[i / 64u] |= more ? UINT64_C(1) << (i % 64u) : 0u;
        }
        for (uint32_t l = 0u; l < f->list_count; l += 1u)
        {
            const uint32_t first = inl->lists[f->lists + l].first;
            bits[first / 64u] |= UINT64_C(1) << (first % 64u);
        }
    }
}

// Marks the rows of G behind row I that have it as an operand.
static void wf_inl_mark_users(const WfOptFunc* g, uint32_t i, uint64_t* todo)
{
    const __m512i v = _mm512_set1_epi32((int)i);
    for (uint32_t r = i & ~UINT32_C(3); r < g->inst_count; r += 4u)
    {
        const uint32_t lanes = _mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_loadu_si512((const void*)(g->insts + r)), v);
        const uint64_t rows = _pext_u32((lanes >> 1) | (lanes >> 2) | (lanes >> 3), 0x1111u);
        todo[r / 64u] |= rows << (r % 64u);
    }
}

// The first row from I on that has its bit in TODO, or LAST.
static inline uint32_t wf_inl_next_row(const uint64_t* todo, uint32_t i, uint32_t last)
{
    uint32_t w = i / 64u;
    uint64_t bits = todo[w] & (UINT64_MAX << (i % 64u));
    while (bits == 0u && (w + 1u) * 64u < last)
    {
        w += 1u;
        bits = todo[w];
    }
    const uint32_t at = bits != 0u ? w * 64u + (uint32_t)_tzcnt_u64(bits) : last;
    return at < last ? at : last;
}

// What operand OP of G is in the caller. A home of G is a variable there, and the current block reads it here first.
static uint32_t wf_inl_value(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t op)
{
    WfInline* const inl = &fc->mc->inl;
    uint32_t id = op;
    if (op != BUSTER_WF_IR_VAL_NONE)
    {
        if (op >= g->inst_count && inl->map[op] == BUSTER_WF_IR_VAL_NONE)
        {
            inl->map[op] = wf_opt_ssa_read_var(fc->ssa, inl->homes[op - g->inst_count], 0u, 0u);
            inl->reads[inl->read_count] = op;
            inl->read_count += 1u;
        }
        id = inl->map[op];
    }
    return id;
}

// Copies the rows [FROM, TO) of G behind the caller's last row.
static void wf_inl_copy_plain(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t from, uint32_t to)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    uint32_t* const map = fc->mc->inl.map;
    const __m512i none = _mm512_set1_epi32(-1);
    const uint32_t count = to - from;
    if (g->home_count != 0u)
    {
        // The reads come before the rows that use them.
        const __m512i first_home = _mm512_set1_epi32((int)g->inst_count);
        for (uint32_t i = 0u; i < count; i += 4u)
        {
            const uint32_t rows = _bzhi_u32(0xFFFFu, (count - i) * 4u < 16u ? (count - i) * 4u : 16u);
            const __m512i in = _mm512_loadu_si512((const void*)(g->insts + from + i));
            uint32_t reads = _mm512_mask_cmpge_epu32_mask((__mmask16)(rows & 0xEEEEu), in, first_home) & _mm512_cmpneq_epi32_mask(in, none);
            while (reads != 0u)
            {
                const uint32_t lane = _tzcnt_u32(reads);
                (void)wf_inl_value(fc, g, ((const uint32_t*)(const void*)(g->insts + from + i))[lane]);
                reads = _blsr_u32(reads);
            }
        }
    }
    const uint32_t at = ssa->draft_count;
    if (at + count + 4u > ssa->draft_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body");
    }
    else
    {
        __m512i places = _mm512_add_epi32(_mm512_set1_epi32((int)at), _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
        for (uint32_t i = 0u; i < count; i += 16u)
        {
            const uint32_t left = count - i;
            _mm512_mask_storeu_epi32((void*)(map + from + i), (__mmask16)_bzhi_u32(0xFFFFu, left < 16u ? left : 16u), places);
            places = _mm512_add_epi32(places, _mm512_set1_epi32(16));
        }
        for (uint32_t i = 0u; i < count; i += 4u)
        {
            // Lanes 1 to 3 of a row are its operands. The rows behind the last may be of another function.
            const uint32_t rows = _bzhi_u32(0xEEEEu, (count - i) * 4u < 16u ? (count - i) * 4u : 16u);
            const __m512i in = _mm512_loadu_si512((const void*)(g->insts + from + i));
            const __mmask16 operands = _mm512_mask_cmpneq_epi32_mask((__mmask16)rows, in, none);
            _mm512_storeu_si512((void*)(ssa->draft_inst + at + i), _mm512_mask_i32gather_epi32(in, operands, in, (const void*)map, 4));
            _mm512_storeu_si512((void*)(ssa->draft_aux + at + i), _mm512_loadu_si512((const void*)(g->aux + from + i)));
        }
        ssa->draft_count = at + count;
        for (uint32_t i = 0u; i < count && BUSTER_UNLIKELY(!ssa->cur_bb_contig); i += 1u)
        {
            wf_opt_ssa_emit_link_cold(ssa, ssa->cur_bb, at + i);
        }
    }
}

// Copies COUNT entries of G's constant pool from FROM on. Returns where they are.
static uint32_t wf_inl_copy_pool(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t from, uint32_t count)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t at = ssa->const_pool_count;
    if (at + count > ssa->const_pool_cap || at + count > (UINT32_C(1) << (32u - BUSTER_WF_IR_CALL_ABI_SHIFT)) - 2u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many constants in inlined bodies");
    }
    else
    {
        memcpy(ssa->const_pool + at, g->const_pool + from, (size_t)count * sizeof(WfOptConst128));
        ssa->const_pool_count = at + count;
    }
    return at;
}

// Copies the call in row I of G, with its arguments and the descriptors of the aggregates that it passes and returns.
BUSTER_WF_COLD
static uint32_t wf_inl_copy_call(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t i)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptInst in = g->insts[i];
    WfOptInstAux ax = g->aux[i];
    const uint32_t from = wf_ir_aux_lo(ax.imm_u64);
    const uint32_t count = wf_ir_aux_hi(ax.imm_u64);
    const uint32_t callee = wf_inl_value(fc, g, in.op0);
    const uint32_t at = ssa->call_arg_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (at + count > ssa->call_arg_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many arguments in inlined bodies");
    }
    else
    {
        uint32_t aggregates = in.ty == WF_IR_TY_AGG ? 1u : 0u;
        for (uint32_t a = 0u; a < count; a += 1u)
        {
            const uint32_t v = wf_inl_value(fc, g, g->call_args[from + a]);
            ssa->call_args[at + a] = v;
            aggregates += wf_opt_ssa_val_ty(ssa, v) == WF_IR_TY_AGG ? 1u : 0u;
        }
        ssa->call_arg_count = at + count;
        const uint32_t described = in.op != WF_IR_OP_CALL_HELPER ? ax.meta >> BUSTER_WF_IR_CALL_ABI_SHIFT : 0u;
        if (described != 0u)
        {
            const uint32_t pool = wf_inl_copy_pool(fc, g, described - 1u, aggregates);
            ax.meta = _bzhi_u32(ax.meta, BUSTER_WF_IR_CALL_ABI_SHIFT) | ((pool + 1u) << BUSTER_WF_IR_CALL_ABI_SHIFT);
        }
        id = wf_b1_emit_checked(fc, in.op, in.ty, in.flags, callee, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(at, count), ax.alias_id, ax.meta);
    }
    return id;
}

// Copies row I of G through the function that emits such rows, in block K.
BUSTER_WF_COLD
static uint32_t wf_inl_copy_row(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t i, uint32_t k)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t* const blocks = fc->mc->inl.blocks;
    const WfOptInst in = g->insts[i];
    const WfOptInstAux ax = g->aux[i];
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND || in.op == WF_IR_OP_CALL_HELPER)
    {
        id = wf_inl_copy_call(fc, g, i);
    }
    else if (in.op == WF_IR_OP_ALLOCA)
    {
        id = wf_opt_ssa_emit_stack(ssa, wf_ir_aux_lo(ax.imm_u64), (uint16_t)wf_ir_aux_hi(ax.imm_u64));
    }
    else if (in.op == WF_IR_OP_PHI2)
    {
        const uint32_t* const preds = g->preds + g->blocks[k].pred_off;
        id = wf_opt_ssa_emit_direct_phi2(ssa, in.ty, blocks[preds[0]], wf_inl_value(fc, g, in.op0), blocks[preds[1]], wf_inl_value(fc, g, in.op1));
    }
    else if (in.op == WF_IR_OP_FCONST)
    {
        const uint32_t from = wf_ir_aux_lo(ax.imm_u64);
        id = in.ty == WF_IR_TY_V128 ? wf_b1_vec_const(fc, g->const_pool[from].lo, g->const_pool[from].hi)
                                    : wf_b1_emit_checked(fc, in.op, in.ty, in.flags, in.op0, in.op1, in.op2,
                                                         wf_ir_aux_pack(wf_inl_copy_pool(fc, g, from, 1u), wf_ir_aux_hi(ax.imm_u64)), ax.alias_id, ax.meta);
    }
    else
    {
        const uint32_t a = wf_inl_value(fc, g, in.op0);
        const uint32_t b = wf_inl_value(fc, g, in.op1);
        const uint32_t c = wf_inl_value(fc, g, in.op2);
        const bool binary = in.op >= WF_IR_OP_ADD && in.op <= WF_IR_OP_ASHR;
        const bool unary = in.op == WF_IR_OP_NEG || in.op == WF_IR_OP_NOT || (in.op >= WF_IR_OP_TRUNC && in.op <= WF_IR_OP_SEXT);
        id = (in.flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) == 0u && (binary || unary) ? wf_b1_emit_int(fc, in.op, in.ty, in.flags, a, b)
             : in.op == WF_IR_OP_ICMP ? wf_b1_emit_icmp(fc, (uint8_t)ax.imm_u64, a, b)
                                      : wf_b1_emit_checked(fc, in.op, in.ty, in.flags, a, b, c, ax.imm_u64, ax.alias_id, ax.meta);
    }
    if (id == BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body");
    }
    return id;
}

// Copies the last row of block K of G. A `return` writes the value to variable RET, or the object at it, and goes to EXIT.
BUSTER_WF_COLD
static void wf_inl_copy_branch(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t k, uint32_t ret, uint32_t exit)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    const uint32_t* const blocks = inl->blocks;
    const WfOptBlock* const b = &g->blocks[k];
    const WfOptInst in = g->insts[b->inst_off + b->inst_count - 1u];
    const uint64_t imm = g->aux[b->inst_off + b->inst_count - 1u].imm_u64;
    uint32_t v = in.op == WF_IR_OP_RET || in.op == WF_IR_OP_COND_BR || in.op == WF_IR_OP_BR_TABLE ? wf_inl_value(fc, g, in.op0) : BUSTER_WF_IR_VAL_NONE;
    // A block writes its homes together, behind its last read: one may take another's old value.
    const WfOptHomeWrite* const writes = g->home_writes + b->hw_off;
    uint32_t* const values = inl->homes + BUSTER_WF_INL_ROWS;
    for (uint32_t w = 0u; w < b->hw_count; w += 1u)
    {
        values[w] = wf_inl_value(fc, g, writes[w].val);
    }
    for (uint32_t w = 0u; w < b->hw_count && wf_b1_ok(fc); w += 1u)
    {
        if (!wf_opt_ssa_write_var(ssa, inl->homes[writes[w].home], values[w], 0u, 0u))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
        }
    }
    if (in.op == WF_IR_OP_RET)
    {
        if (in.op0 != BUSTER_WF_IR_VAL_NONE && g->ret_ty == WF_IR_TY_AGG)
        {
            // Where the body's end is reached without a `return`, there's nothing to copy, not even an address.
            if (g->ret_agg_size != 0u && g->insts[in.op0].op != WF_IR_OP_UNDEF)
            {
                (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, ret, v, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(g->ret_agg_size, 0u), 0u,
                                         wf_ir_meta_pack(1u, 0u));
            }
        }
        else if (in.op0 != BUSTER_WF_IR_VAL_NONE && !wf_opt_ssa_write_var(ssa, ret, v, 0u, 0u))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's result");
        }
        wf_b1_emit_br(fc, exit);
    }
    else if (in.op == WF_IR_OP_BR)
    {
        wf_b1_emit_br(fc, blocks[wf_ir_aux_lo(imm)]);
    }
    else if (in.op == WF_IR_OP_COND_BR)
    {
        wf_b1_emit_cond_br(fc, v, blocks[in.op1], blocks[in.op2]);
    }
    else if (in.op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t from = wf_ir_aux_lo(imm);
        const uint32_t count = wf_ir_aux_hi(imm);
        const uint32_t at = ssa->switch_case_count;
        if (at + count > ssa->switch_case_cap)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case table cap");
        }
        else
        {
            for (uint32_t c = 0u; c < count; c += 1u)
            {
                ssa->switch_cases[at + c] = (WfOptSwitchCase){
                    .value = g->switch_cases[from + c].value,
                    .target_bb = blocks[g->switch_cases[from + c].target_bb],
                    .edge_ord = 0u,
                };
            }
            ssa->switch_case_count = at + count;
            wf_opt_ssa_ensure_late_stack(ssa);
            v = wf_opt_ssa_freeze_clobbered_read(ssa, v);
            (void)wf_b1_emit_checked(fc, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u, v, blocks[in.op1], 0u, wf_ir_aux_pack(at, count), 0u, 0u);
            fc->cur_terminated = true;
        }
    }
    else
    {
        (void)wf_b1_emit_checked(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        fc->cur_terminated = true;
    }
}

// Makes the caller's variables and blocks for a body G of several blocks, whose first one goes on in the caller's. EXITS is
// 1 for one more, which its returns go to, or 0.
BUSTER_WF_COLD
static void wf_inl_copy_begin_blocks(WfB1FnCtx* fc, const WfOptFunc* g, uint32_t exits)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    WfB1SinkCtx* const sink = (WfB1SinkCtx*)fc->opt->b1_sink;
    // What waits for the call's end, and the arguments, are read in this block and used in others.
    const uint32_t depth = sink->expr_depth;
    wf_sink_freeze_all_live(sink, ssa, depth != 0u ? sink->vstk_sb[depth - 1u] : 0u, depth != 0u ? sink->vstk_vsp[depth - 1u] : 0u);
    for (uint32_t i = 0u; i < g->param_count; i += 1u)
    {
        inl->map[i] = wf_opt_ssa_freeze_read(ssa, inl->map[i]);
    }
    bool ok = true;
    for (uint32_t h = 0u; h < g->home_count && ok; h += 1u)
    {
        inl->homes[h] = wf_opt_ssa_decl_local(ssa, g->home_tys[h], false, false, 0u, 0u);
        ok = inl->homes[h] != UINT32_MAX;
    }
    inl->blocks[0] = ssa->cur_bb;
    for (uint32_t k = 1u; k < g->block_count + exits && ok; k += 1u)
    {
        inl->blocks[k] = wf_opt_ssa_new_block(ssa);
        ok = inl->blocks[k] != BUSTER_WF_IR_BB_NONE;
    }
    if (!ok)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's blocks");
    }
}

// The value of a call of function FI with ARGS: the function's rows, copied into the caller's current block and new ones.
static WfB1Val wf_inl_take(WfB1FnCtx* fc, uint32_t fi, const uint32_t* args, uint32_t nargs, uint32_t ret_wty, uint32_t ret_opt_ty)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    const WfInlFn* const f = &inl->fns[fi];
    const WfOptFunc* const g = &fc->mc->mod->funcs[f->func];
    const uint32_t n = g->inst_count;
    const bool one = (f->flags & WF_INL_ONE_BLOCK) != 0u;
    const bool falls_out = (f->flags & WF_INL_LAST_RET) != 0u;
    const bool aggregate = g->ret_ty == WF_IR_TY_AGG;
    uint32_t* const map = inl->map;
    uint64_t* const todo = inl->todo;
    memcpy(map, args, (size_t)nargs * sizeof(uint32_t));
    if (!one)
    {
        wf_inl_copy_begin_blocks(fc, g, falls_out ? 0u : 1u);
        ssa->has_goto = ssa->has_goto || (f->flags & WF_INL_GOTO) != 0u;
    }
    // The value of the only return, at the body's end, is the call's: an aggregate too, whose value no store changes. Others go
    // into a variable, or an object that only the copies here reach.
    const uint32_t returned = g->insts[n - 1u].op0;
    const bool copied = aggregate && (!falls_out || returned == BUSTER_WF_IR_VAL_NONE || g->insts[returned].op == WF_IR_OP_UNDEF);
    const uint32_t size = g->ret_agg_size != 0u ? g->ret_agg_size : 1u; // an empty one has a byte, as elsewhere in B1
    uint32_t ret = BUSTER_WF_IR_VAL_NONE;
    if (copied)
    {
        ret = wf_opt_ssa_emit_stack(ssa, size, 16u);
    }
    else if (!aggregate && !falls_out && g->ret_ty != WF_IR_TY_VOID)
    {
        ret = wf_opt_ssa_decl_local(ssa, g->ret_ty, false, false, 0u, 0u);
        if (ret == UINT32_MAX)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's result");
        }
    }
    memcpy(todo, inl->special + f->special, (size_t)((n + 63u) / 64u) * sizeof(uint64_t));
    uint32_t folds = 0u;
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        if (wf_b1_is_iconst(ssa, map[a]))
        {
            wf_inl_mark_users(g, a, todo);
            folds += 1u;
        }
    }
    memset(map + n, 0xFF, (size_t)g->home_count * sizeof(uint32_t));
    inl->read_count = 0u;
    const WfInlList* list = inl->lists + f->lists;
    const WfInlList* const lists_end = list + f->list_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    for (uint32_t k = 0u; k < g->block_count && wf_b1_ok(fc); k += 1u)
    {
        const WfOptBlock* const b = &g->blocks[k];
        const uint32_t last = b->inst_off + b->inst_count - 1u;
        uint32_t i = k == 0u ? nargs : b->inst_off;
        if (k != 0u)
        {
            wf_opt_ssa_set_block(ssa, inl->blocks[k]);
            fc->cur_terminated = false;
        }
        // Each block reads the variables anew.
        for (uint32_t r = 0u; r < inl->read_count; r += 1u)
        {
            map[inl->reads[r]] = BUSTER_WF_IR_VAL_NONE;
        }
        inl->read_count = 0u;
        while (i < last && wf_b1_ok(fc))
        {
            const uint32_t t = wf_inl_next_row(todo, i, last);
            if (t != i)
            {
                wf_inl_copy_plain(fc, g, i, t);
            }
            i = t;
            if (i < last && list != lists_end && list->first == i)
            {
                const WfB1VecTy vector = wf_b1_vec_ty(fc, list->wty);
                uint32_t lanes[128];
                for (uint32_t l = 0u; l < vector.size / vector.lane; l += 1u)
                {
                    lanes[l] = wf_inl_value(fc, g, inl->lanes[list->lanes + l]);
                }
                map[list->result] = wf_b1_vec_fill(fc, &vector, lanes, wf_inl_value(fc, g, list->ptr));
                i = list->end;
                list += 1u;
            }
            else if (i < last)
            {
                // What comes to one of its operands may be a variable's value here, which another block can use after the variable changes.
                const uint32_t copy = wf_inl_copy_row(fc, g, i, k);
                map[i] = one ? copy : wf_opt_ssa_freeze_read(ssa, copy);
                if (folds < BUSTER_WF_INL_FOLDS && wf_b1_is_iconst(ssa, map[i]))
                {
                    wf_inl_mark_users(g, i, todo);
                    folds += 1u;
                }
                i += 1u;
            }
        }
        if (k + 1u == g->block_count && falls_out && wf_b1_ok(fc))
        {
            id = wf_inl_value(fc, g, g->insts[last].op0);
        }
        else if (wf_b1_ok(fc))
        {
            wf_inl_copy_branch(fc, g, k, ret, inl->blocks[g->block_count]);
        }
    }
    if (wf_b1_ok(fc))
    {
        if (!falls_out)
        {
            wf_opt_ssa_set_block(ssa, inl->blocks[g->block_count]);
            fc->cur_terminated = false;
            id = ret != BUSTER_WF_IR_VAL_NONE && !aggregate ? wf_opt_ssa_read_var(ssa, ret, 0u, 0u) : id;
        }
        if (copied)
        {
            id = wf_b1_emit_checked(fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG, 0u, ret, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(size, 0u), 0u, wf_ir_meta_pack(1u, 0u));
        }
    }
    return g->ret_ty == WF_IR_TY_VOID ? wf_b1_make_imm_i(0, wf_ty_void()) : wf_b1_make_rval(id, ret_wty, ret_opt_ty);
}

// Whether the rows of G, which F's lowering just made, may stand inside another function. A body with several blocks does so only
// where a call has nothing to call, until what it uncovers is cleaned up (#6090's third step).
BUSTER_WF_COLD
static bool wf_inl_judge(WfB1ModuleCtx* mc, WfInlFn* f, const WfOptFunc* g)
{
    const bool needed = (f->flags & WF_INL_NEEDED) != 0u;
    const bool one = g->block_count == 1u;
    const uint32_t n = g->inst_count;
    bool ok = (f->flags & WF_INL_OWN_DATA) == 0u && (one || needed) && g->block_count < BUSTER_WF_INL_BLOCKS - 1u && n + g->home_count < BUSTER_WF_INL_ROWS;
    uint32_t returns = 0u;
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        const WfOptInst* const in = &g->insts[i];
        const bool param = in->op == WF_IR_OP_PARAM;
        returns += in->op == WF_IR_OP_RET ? 1u : 0u;
        ok = in->op != WF_IR_OP_BLOCKADDR && in->op != WF_IR_OP_INDIRECT_BR && in->op != WF_IR_OP_PHI && in->op != WF_IR_OP_VA_START &&
             (in->op != WF_IR_OP_ALLOCA || in->op0 == BUSTER_WF_IR_VAL_NONE) && param == (i < g->param_count) &&
             (!param || wf_ir_aux_lo(g->aux[i].imm_u64) == i);
    }
    ok = ok && returns != 0u && !wf_inl_returns_twice(mc, g);
    f->flags |= (one ? WF_INL_ONE_BLOCK : 0u) | (returns == 1u && n != 0u && g->insts[n - 1u].op == WF_IR_OP_RET ? WF_INL_LAST_RET : 0u);
    return ok;
}

// Lowers function FI, whose callees have been, and says what its calls become. Its rows are kept either way.
static void wf_inl_lower(WfB1ModuleCtx* mc, uint32_t fi)
{
    WfInline* const inl = &mc->inl;
    WfInlFn* const f = &inl->fns[fi];
    const uint32_t lists = inl->list_count;
    const uint32_t lanes = inl->lane_count;
    const uint32_t funcs = mc->mod->func_count;
    inl->fn_flags = 0u;
    bool built = wf_b1_sink_lower_fn(mc, fi);
    if (!built && mc->last_refused == WF_B1_REFUSE_CAP_EXCEEDED && !mc->eng->failed)
    {
        inl->list_count = lists;
        inl->lane_count = lanes;
        inl->fn_flags = 0u;
        wf_b1_drop_rows(mc);
        mc->roomy = true;
        built = wf_b1_sink_lower_fn(mc, fi);
        mc->roomy = false;
    }
    built = built && mc->mod->func_count == funcs + 1u;
    inl->last = fi;
    const WfOptFunc* const g = &mc->mod->funcs[funcs];
    // Rows that were moved when the function was finished have other numbers than its lists.
    const bool moved = built && g->insts != mc->ssa->draft_inst;
    f->func = built ? funcs : UINT32_MAX;
    f->flags = (uint8_t)((f->flags & (WF_INL_MAY | WF_INL_NEEDED | WF_INL_SEEN)) | inl->fn_flags | (built && mc->ssa->has_goto ? WF_INL_GOTO : 0u));
    f->lists = lists;
    f->list_count = moved ? 0u : inl->list_count - lists;
    f->state = built && (f->flags & WF_INL_MAY) != 0u && wf_inl_judge(mc, f, g) ? WF_INL_TAKEN : WF_INL_CALLED;
    if (f->state == WF_INL_TAKEN)
    {
        wf_inl_note_rows(mc, f, g);
    }
    else
    {
        inl->list_count = lists;
        inl->lane_count = lanes;
    }
}

// Whether the calls of ID may take its body, or must.
static bool wf_inl_may_take(WfB1ModuleCtx* mc, uint32_t id)
{
    const uint32_t fi = mc->inl.fns != NULL ? wf_inl_callee(mc, id) : UINT32_MAX;
    return fi != UINT32_MAX && (mc->inl.fns[fi].state == WF_INL_TAKEN || (mc->inl.fns[fi].flags & WF_INL_NEEDED) != 0u);
}

static void wf_inl_no_check(void* data, uint32_t fi)
{
    BUSTER_UNUSED(data);
    BUSTER_UNUSED(fi);
}

// Adds what a call of function FI may bring to ROOM.
static inline void wf_inl_add_room(const WfB1ModuleCtx* mc, uint32_t fi, WfInlRoom* room)
{
    const WfInlFn* const f = &mc->inl.fns[fi];
    if (f->state == WF_INL_TAKEN)
    {
        const WfOptFunc* const g = &mc->mod->funcs[f->func];
        room->insts += g->inst_count + 32u;
        room->blocks += g->block_count + 1u;
        room->vars += g->home_count + g->param_count + 2u;
    }
}

// Lowers function ROOT if it hasn't been, after every function that may go into it, each one's callees first. CHECK is called
// for each of them before.
static void wf_inl_prepare(WfB1ModuleCtx* mc, uint32_t root, WfInlCheck* check, void* data)
{
    WfInline* const inl = &mc->inl;
    uint32_t fns[BUSTER_WF_INL_DEPTH];
    uint32_t ats[BUSTER_WF_INL_DEPTH];
    WfInlRoom rooms[BUSTER_WF_INL_DEPTH];
    if ((inl->fns[root].flags & WF_INL_SEEN) == 0u)
    {
        wf_inl_look(mc, root);
    }
    uint32_t depth = inl->fns[root].state == WF_INL_NEW ? 1u : 0u;
    fns[0] = root;
    ats[0] = 0u;
    rooms[0] = (WfInlRoom){ 0 };
    inl->fns[root].state = depth != 0u ? WF_INL_OPEN : inl->fns[root].state;
    while (depth != 0u && !mc->eng->failed)
    {
        const uint32_t callee = wf_inl_next_callee(mc, fns[depth - 1u], &ats[depth - 1u]);
        if (callee == UINT32_MAX)
        {
            depth -= 1u;
            inl->room = rooms[depth];
            wf_inl_lower(mc, fns[depth]);
            inl->room = (WfInlRoom){ 0 };
            if (depth != 0u)
            {
                wf_inl_add_room(mc, fns[depth], &rooms[depth - 1u]);
            }
        }
        else if (inl->fns[callee].state == WF_INL_NEW && depth < BUSTER_WF_INL_DEPTH)
        {
            inl->fns[callee].state = WF_INL_OPEN;
            check(data, callee);
            fns[depth] = callee;
            ats[depth] = 0u;
            rooms[depth] = (WfInlRoom){ 0 };
            depth += 1u;
        }
        else
        {
            wf_inl_add_room(mc, callee, &rooms[depth - 1u]);
        }
    }
}

// The function whose body the call of ID with these NARGS arguments, of types WTYS, takes, or UINT32_MAX. RET is the IR type of
// the call's value.
static uint32_t wf_inl_body(WfB1FnCtx* fc, uint32_t id, const uint32_t* args, const uint32_t* wtys, uint32_t nargs, uint8_t ret)
{
    WfB1ModuleCtx* const mc = fc->mc;
    const WfOptFnDesc* const fns = mc->eng->opt->store.fns;
    const uint32_t fi = wf_inl_callee(mc, id);
    uint32_t result = UINT32_MAX;
    if (fi != UINT32_MAX && mc->inl.fns[fi].state == WF_INL_TAKEN && fns[fi].fenv_access == fc->fn_desc->fenv_access)
    {
        const WfOptFunc* const g = &mc->mod->funcs[mc->inl.fns[fi].func];
        bool fits = g->param_count == nargs && g->ret_ty == ret;
        for (uint32_t i = 0u; i < nargs && fits; i += 1u)
        {
            const uint8_t ty = mc->mod->param_tys[g->param_off + i];
            fits = wf_opt_ssa_val_ty(fc->ssa, args[i]) == ty &&
                   (ty != WF_IR_TY_AGG || mc->mod->param_agg_sizes[g->param_off + i] == wf_type_byte_size(mc->eng, wf_ty_strip_bitfield(wtys[i])));
        }
        result = fits ? fi : UINT32_MAX;
    }
    if (fi != UINT32_MAX && result == UINT32_MAX && (mc->inl.fns[fi].flags & WF_INL_NEEDED) != 0u)
    {
        // -O0's code expands the call.
        snprintf(mc->refusal, sizeof(mc->refusal), "it calls '%.*s', which has only an inline definition",
                 (int)(mc->eng->ident_str_len[id] < 32u ? mc->eng->ident_str_len[id] : 32u), (const char*)wf_ident_ptr(mc->eng, id));
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, mc->refusal);
    }
    return result;
}
