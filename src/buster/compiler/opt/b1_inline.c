// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path: calls that take their callee's body (#6090, #5520 Opt-4).
//
// Order: a function is lowered before the first function that it goes into, its own callees first (wf_inl_prepare). Its finished
// rows stay in the module, for its callers and, if the object needs it, for its own code. wf_inl_judge decides once, from the
// rows, whether they may stand inside another function; wf_inl_body decides for each call whether the arguments fit.
//
// Which functions: every always_inline one, and an ordinary one where it is worth the code that it adds (wf_inl_worth): by its rows, by how
// many calls of it the unit has, and in loops.
//
// The copy (wf_inl_take): names, labels, types and modes are resolved in the rows. What changes is where a value is: a table has
// the place in the caller of each row of the callee, and rows go over four at a time with their operands looked up in it. A
// parameter's place is the argument. The rows that need more than that have a bit in the callee's masks (wf_inl_note_rows): they go
// through the builder's own functions, which keep its counts and lists. So do rows that a constant argument reaches, which B1 may
// fold, and a vector made of lanes is made again, since a constant or a repeated lane has cheaper instructions.
//
// Several blocks: before the copy, wf_inl_look_ahead follows what the arguments say through the body. The copy leaves out the
// blocks that can't run with them and the values that are constants, and lets a block go on where the only one before it ends. A
// call through a pointer that is one function's address is a call of that function, or takes its body as well. So the bodies that
// are being copied are a stack, each in the one below: no function here calls itself.
//
// Included by compiler/opt/b1_sink.c.
#pragma once

// What the tables hold: a body with more stays where it is. As in clang and GCC, no size is too large to be worth it.
#define BUSTER_WF_INL_ROWS 131072u
#define BUSTER_WF_INL_DEPTH 64u
#define BUSTER_WF_INL_BLOCKS 8192u
#define BUSTER_WF_INL_FOLDS 256u // the constants whose users are looked for in one body: each one is a scan of its rows
#define BUSTER_WF_INL_OBJECTS 256u // the most rows that a function's entry reserves for objects of bodies
#define BUSTER_WF_INL_ROOM (UINT32_C(1) << 22) // the tables of the bodies on the stack, in 8 bytes
#define BUSTER_WF_INL_STATES (UINT32_C(1) << 18) // the most homes times blocks that a look ahead follows
#define BUSTER_WF_INL_KEPT 64u // the most objects that wait for the next body
#define BUSTER_WF_INL_FRAME 1024u // the most bytes of the frame that an ordinary function may bring, and a quarter of what all of them may
#define BUSTER_WF_INL_UNROLL_ITERS 16u // max body iterations unrolled per loop instance (16 header visits for bottom-tested loops; 17th exit-only for top-tested)
#define BUSTER_WF_INL_UNROLL_ROWS 128u // strict max kept rows across all visited states of one unrolled loop instance (including final iteration)
#define BUSTER_WF_INL_UNROLL_RAW 512u // strict max raw rows across all visited states of one unrolled loop instance (including final iteration)
#define BUSTER_WF_INL_UNROLL_EXTRA 1024u // max extra cloned states in one body beyond g->block_count
#define BUSTER_WF_INL_UNROLL_CALL_WEIGHT 8u // extra kept-row weight per call inside an unrolled loop

// What can follow a state (WfInlAhead.next), but for one state.
#define BUSTER_WF_INL_WAYS UINT32_MAX
#define BUSTER_WF_INL_STOP (UINT32_MAX - 1u)

// Keep loop-unrolling helpers out of .text.wf_opt_b1_cold so wf_inl_take..wf_inl_copy_call stay contiguous, while compiling at full -O3.
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_INL_UNROLL __attribute__((noinline, section(".text.wf_cold_end")))
#define BUSTER_WF_INL_UNROLL_INLINE __attribute__((section(".text.wf_cold_end")))
#else
#define BUSTER_WF_INL_UNROLL __attribute__((noinline))
#define BUSTER_WF_INL_UNROLL_INLINE
#endif

// The code gets no larger with the first rule, which is for -O1, -Os and -Oz, and for cold functions. The second one's numbers were timed
// (docs/commands/wavefront-inlining.md).
static const WfInlRule wf_inl_even = { .call = 0u, .rows = 8u, .loop = 8u, .few = 96u, .cost = 0 };
static const WfInlRule wf_inl_fast = { .call = 12u, .rows = 24u, .loop = 56u, .few = 96u, .cost = 100 };

// The identifiers among the 64 tokens of FN from token I on that have a `(` behind them, or, without CALLED, those that don't. What stands
// behind the last of the 64 isn't known: it is the next step's first token.
static inline uint64_t wf_inl_names(const WfOptUnitStore* s, const WfOptFnDesc* fn, uint32_t i, bool called)
{
    const uint32_t left = fn->tok_count - i;
    const __m512i k = _mm512_loadu_si512((const void*)(s->tok_kind + fn->tok_off + i));
    const uint64_t before = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LPAREN)) >> 1;
    const uint64_t names = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_IDENT)) & (called ? before : ~before & (UINT64_MAX >> 1));
    return left < 64u ? _bzhi_u64(names, left) : names;
}

// Records wrapped always_inline calls `(f)(x)`, `(*f)(x)`, `(&f)(x)` whose closing `)` sits at each set bit of WRAPPED
// right before the call's `(` (#6151).
BUSTER_WF_COLD_END
static uint32_t wf_inl_collect_wrapped_cold(
    const WfB1ModuleCtx* mc, const uint8_t* kinds, const uint32_t* datas, uint32_t i, uint64_t wrapped, uint32_t* calls, uint32_t found)
{
    const WfBind* const binds = mc->eng->binds;
    while (wrapped != 0u)
    {
        uint32_t b = i + (uint32_t)_tzcnt_u64(wrapped);
        wrapped = _blsr_u64(wrapped);
        while (b > 0u && kinds[b] == WF_TOK_RPAREN)
        {
            b -= 1u;
        }
        if (kinds[b] == WF_TOK_IDENT)
        {
            const uint32_t id = datas[b];
            const uint32_t callee = id < mc->ident_cap ? mc->ident_to_fn_desc[id] : 0u;
            if (callee != 0u && (binds[id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u)
            {
                calls[found++] = b;
            }
        }
    }
    return found;
}

// Variant of wf_inl_note_calls for units that declare an always_inline function: alongside `IDENT (`, also detects
// `)(` boundaries preceded by `IDENT` or `)` so wrapped calls `(f)(x)`, `(*f)(x)`, `(&f)(x)` lower their callee first (#6151).
BUSTER_WF_OPT_B1_WARM
static void wf_inl_note_calls_ai_cold(WfB1ModuleCtx* mc)
{
    const WfOptUnitStore* const s = &mc->eng->opt->store;
    WfInline* const inl = &mc->inl;
    WfInlFn* const fns = inl->fns;
    const __m512i v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    const __m512i v_id = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i iota = _mm512_load_si512((const void*)wf_iota64);
    for (uint32_t left = s->fn_count; left != 0u; left -= 1u)
    {
        const WfOptFnDesc* const fn = &s->fns[left - 1u];
        const uint8_t* const kinds = s->tok_kind + fn->tok_off;
        const uint32_t* const datas = s->tok_data + fn->data_off;
        const bool always = (mc->eng->binds[fn->name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u;
        const uint32_t times = always && fns[left - 1u].uses > 1u ? fns[left - 1u].uses : 1u;
        uint32_t* const calls = inl->calls + inl->call_used;
        uint32_t found = 0u;
        for (uint32_t i = 0u; i < fn->tok_count; i += 63u)
        {
            const uint32_t rem = fn->tok_count - i;
            const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
            uint64_t before = _mm512_cmpeq_epi8_mask(k, v_lp) >> 1;
            const uint64_t id = _mm512_cmpeq_epi8_mask(k, v_id);
            const uint64_t rp = _mm512_cmpeq_epi8_mask(k, v_rp);
            if (rem < 64u)
            {
                before = _bzhi_u64(before, rem);
            }
            const uint64_t names = id & before;
            const uint64_t wrapped = rp & before & (((id | rp) << 1) | 1u);
            const __m512i at = _mm512_maskz_compress_epi8(names, iota);
            const uint32_t here = (uint32_t)_mm_popcnt_u64(names);
            _mm512_storeu_si512((void*)(calls + found), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(at)), _mm512_set1_epi32((int)i)));
            if (BUSTER_UNLIKELY(here > 16u))
            {
                _mm512_storeu_si512((void*)(calls + found + 16u), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(at, 1)), _mm512_set1_epi32((int)i)));
            }
            found += here;
            if (BUSTER_UNLIKELY(wrapped != 0u))
            {
                found = wf_inl_collect_wrapped_cold(mc, kinds, datas, i, wrapped, calls, found);
            }
        }
        uint32_t count = 0u;
        for (uint32_t c = 0u; c < found; c += 1u)
        {
            const uint32_t id = datas[calls[c]];
            const uint32_t callee = id < mc->ident_cap ? mc->ident_to_fn_desc[id] : 0u;
            calls[count] = callee - 1u;
            count += callee != 0u ? 1u : 0u;
        }
        for (uint32_t c = 0u; c < count; c += 1u)
        {
            const uint32_t uses = fns[calls[c]].uses + times;
            fns[calls[c]].uses = uses < UINT16_MAX ? uses : UINT16_MAX;
        }
        fns[left - 1u].calls = inl->call_used;
        fns[left - 1u].call_count = count;
        inl->call_used += count;
    }
}

// Notes which functions of the unit each one calls by their names, and counts these calls. One in an always_inline function counts as often as
// that function is called. The unit is gone through backwards for that, since what a function calls is mostly defined before it.
BUSTER_WF_OPT_B1_WARM
static void wf_inl_note_calls(WfB1ModuleCtx* mc)
{
    const WfOptUnitStore* const s = &mc->eng->opt->store;
    if (BUSTER_UNLIKELY(s->always_inline))
    {
        wf_inl_note_calls_ai_cold(mc);
    }
    else
    {
        WfInline* const inl = &mc->inl;
        WfInlFn* const fns = inl->fns;
        for (uint32_t left = s->fn_count; left != 0u; left -= 1u)
        {
            const WfOptFnDesc* const fn = &s->fns[left - 1u];
            const uint32_t* const datas = s->tok_data + fn->data_off;
            // First where the names are, then, of these, the ones that name a function of the unit.
            uint32_t* const calls = inl->calls + inl->call_used;
            uint32_t found = 0u;
            for (uint32_t i = 0u; i < fn->tok_count; i += 63u)
            {
                // Of 64 tokens at most 32 are such names, and hardly ever more than 16.
                const uint64_t names = wf_inl_names(s, fn, i, true);
                const __m512i at = _mm512_maskz_compress_epi8(names, _mm512_load_si512((const void*)wf_iota64));
                const uint32_t here = (uint32_t)_mm_popcnt_u64(names);
                _mm512_storeu_si512((void*)(calls + found), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(at)), _mm512_set1_epi32((int)i)));
                if (BUSTER_UNLIKELY(here > 16u))
                {
                    _mm512_storeu_si512((void*)(calls + found + 16u), _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(at, 1)), _mm512_set1_epi32((int)i)));
                }
                found += here;
            }
            uint32_t count = 0u;
            for (uint32_t c = 0u; c < found; c += 1u)
            {
                const uint32_t id = datas[calls[c]];
                const uint32_t callee = id < mc->ident_cap ? mc->ident_to_fn_desc[id] : 0u;
                calls[count] = callee - 1u;
                count += callee != 0u ? 1u : 0u;
            }
            for (uint32_t c = 0u; c < count; c += 1u)
            {
                const uint32_t uses = fns[calls[c]].uses + 1u;
                fns[calls[c]].uses = uses < UINT16_MAX ? uses : UINT16_MAX;
            }
            fns[left - 1u].calls = inl->call_used;
            fns[left - 1u].call_count = count;
            inl->call_used += count;
        }
    }
}

// The rule for function FI if it is an ordinary one that may go into its callers, else NULL. A program that has the definition of an `inline`
// function without `static` may mean the external one with a call, and another definition can take the place of a weak function. Where a
// function's own `target` differs, so may what its body relies on.
static const WfInlRule* wf_inl_rule_of(WfB1ModuleCtx* mc, uint32_t fi)
{
    const WfEngine* const eng = mc->eng;
    const WfOptCfg* const cfg = &eng->opt->cfg;
    const WfOptFnDesc* const fn = &eng->opt->store.fns[fi];
    bool weak = (wf_ident_link(eng, fn->name_id) & BUSTER_WF_LINK_LOG_WEAK) != 0u ||
                (eng->opt->store.weak_in_body && (fn->flags & BUSTER_WF_OPT_FN_STATIC) == 0u);
    for (uint32_t i = 0u; i < eng->pragma_weak_count && !weak; i += 1u)
    {
        weak = eng->pragma_weak_ids[i] == fn->name_id;
    }
    const bool hinted = !cfg->inline_hinted || (fn->flags & BUSTER_WF_OPT_FN_INLINE) != 0u;
    const bool stays = weak || !hinted || (fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) != 0u ||
                       (eng->opt->ident_meta[fn->name_id].attr_flags & BUSTER_WF_LINK_TARGET) != 0u || wf_fn_target_of(eng, fn->name_id) != 0u ||
                       (eng->binds[fn->name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u;
    return stays || mc->inl.rule == NULL ? NULL : (eng->opt->ident_meta[fn->name_id].attr_flags & BUSTER_WF_LINK_COLD) != 0u ? &wf_inl_even : mc->inl.rule;
}

// Finds out what the declarations of function FI say about its calls.
static void wf_inl_look(WfB1ModuleCtx* mc, uint32_t fi)
{
    const WfOptCtx* const opt = mc->eng->opt;
    const WfOptFnDesc* const fn = &opt->store.fns[fi];
    WfInlFn* const f = &mc->inl.fns[fi];
    const WfBind b = mc->eng->binds[fn->name_id];
    const uint32_t attrs = opt->ident_meta[fn->name_id].attr_flags;
    const bool always = (b & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u;
    const bool needed = always && (fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) != 0u && !wf_bind_fn_needs_extdef(b);
    // An ordinary function with far more tokens than its rows may be isn't lowered early only to find that out.
    const WfInlRule* const rule = wf_inl_rule_of(mc, fi);
    const bool ordinary = rule != NULL && fn->tok_count <= 3u * rule->few + 64u;
    const bool may = fn->spmd == NULL && (always || ordinary) && (fn->flags & (BUSTER_WF_OPT_FN_VARIADIC | BUSTER_WF_OPT_FN_WEAK)) == 0u && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u &&
                     (attrs & (BUSTER_WF_LINK_NOINLINE | BUSTER_WF_LINK_RETURNS_TWICE)) == 0u;
    f->func = UINT32_MAX;
    f->flags = (uint16_t)((may ? WF_INL_MAY : 0u) | (needed ? WF_INL_NEEDED : 0u) | (always ? WF_INL_ALWAYS : 0u));
}

// Makes room for the unit's functions, if some may go into others. False without memory. Of the tables only the start is used: they get small
// pages.
BUSTER_WF_COLD
static bool wf_inl_begin(WfB1ModuleCtx* mc)
{
    const WfOptCtx* const opt = mc->eng->opt;
    WfInline* const inl = &mc->inl;
    WfOptIrArena reused = inl->arena;
    memset(inl, 0, sizeof(*inl));
    bool ok = true;
    const bool fast = opt != NULL && (opt->cfg.opt_level == WF_OPT_O2 || opt->cfg.opt_level == WF_OPT_O3);
    inl->rule = opt == NULL || opt->cfg.no_inline || opt->cfg.opt_level == WF_OPT_O0 ? NULL : fast ? &wf_inl_fast : &wf_inl_even;
    if (opt != NULL && opt->store.fn_count != 0u && (opt->store.always_inline || inl->rule != NULL))
    {
        const uint32_t count = opt->store.fn_count;
        inl->mask_cap = 1u << 18;
        inl->list_cap = 1u << 16;
        inl->lane_cap = 1u << 20;
        inl->call_cap = opt->store.tok_kind_used / 2u + 64u; // each has a name and a `(`, and two vectors may lie behind the last
        const size_t bytes = (size_t)count * sizeof(WfInlFn) + (size_t)inl->mask_cap * sizeof(uint64_t) + (size_t)inl->list_cap * sizeof(WfInlList) +
                             ((size_t)inl->lane_cap + mc->mod->sym_cap + inl->call_cap) * sizeof(uint32_t) + BUSTER_WF_INL_DEPTH * sizeof(WfInlBody) +
                             2u * BUSTER_WF_INL_KEPT * sizeof(WfInlObject) + (size_t)BUSTER_WF_INL_ROOM * sizeof(uint64_t) + 4096u;
        if (reused.owned && reused.raw_base != NULL && reused.cap >= bytes)
        {
            inl->arena = reused;
            wf_opt_ir_arena_reset(&inl->arena);
        }
        else
        {
            wf_opt_ir_arena_destroy(&reused);
            ok = wf_opt_ir_arena_init_ex(&inl->arena, bytes, false);
        }
        WfInlFn* const fns = ok ? (WfInlFn*)wf_opt_ir_arena_zalloc(&inl->arena, (size_t)count * sizeof(WfInlFn), 64u) : NULL;
        inl->masks = ok ? (uint64_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->mask_cap * sizeof(uint64_t), 64u) : NULL;
        inl->lists = ok ? (WfInlList*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->list_cap * sizeof(WfInlList), 64u) : NULL;
        inl->lanes = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->lane_cap * sizeof(uint32_t), 64u) : NULL;
        inl->fn_of_sym = ok ? (uint32_t*)wf_opt_ir_arena_zalloc(&inl->arena, (size_t)mc->mod->sym_cap * sizeof(uint32_t), 64u) : NULL;
        inl->sym_cap = mc->mod->sym_cap;
        inl->calls = ok ? (uint32_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)inl->call_cap * sizeof(uint32_t), 64u) : NULL;
        inl->bodies = ok ? (WfInlBody*)wf_opt_ir_arena_alloc(&inl->arena, BUSTER_WF_INL_DEPTH * sizeof(WfInlBody), 64u) : NULL;
        inl->used = ok ? (WfInlObject*)wf_opt_ir_arena_alloc(&inl->arena, 2u * BUSTER_WF_INL_KEPT * sizeof(WfInlObject), 64u) : NULL;
        inl->room = ok ? (uint64_t*)wf_opt_ir_arena_alloc(&inl->arena, (size_t)BUSTER_WF_INL_ROOM * sizeof(uint64_t), 64u) : NULL;
        ok = fns != NULL && inl->masks != NULL && inl->lists != NULL && inl->lanes != NULL && inl->fn_of_sym != NULL && inl->calls != NULL && inl->bodies != NULL && inl->used != NULL &&
             inl->room != NULL;
        inl->left = ok ? inl->used + BUSTER_WF_INL_KEPT : NULL;
        inl->fns = ok ? fns : NULL;
        inl->last = UINT32_MAX;
        if (ok)
        {
            wf_inl_note_calls(mc);
        }
        for (uint32_t fi = 0u; fi < count && ok; fi += 1u)
        {
            wf_inl_look(mc, fi);
        }
    }
    else
    {
        inl->arena = reused;
    }
    return ok;
}

// The function that a call of ID calls, if it is defined in the unit and its body may or must go into the caller. Else UINT32_MAX.
static inline uint32_t wf_inl_callee(const WfB1ModuleCtx* mc, uint32_t id)
{
    const uint32_t fi = id < mc->ident_cap ? mc->ident_to_fn_desc[id] - 1u : UINT32_MAX;
    return fi != UINT32_MAX && (mc->inl.fns[fi].flags & (WF_INL_MAY | WF_INL_NEEDED)) != 0u ? fi : UINT32_MAX;
}

// Whether a call where the caller is being lowered now may take the body of function FI: a call by its NAME, or one through a pointer.
static inline bool wf_inl_here(const WfB1FnCtx* fc, uint32_t fi, bool name)
{
    const uint8_t flags = fc->mc->inl.fns[fi].flags;
    return (flags & (WF_INL_FEW | WF_INL_LOOPS)) == 0u || (name && (flags & WF_INL_FEW) != 0u) ||
           ((flags & WF_INL_LOOPS) != 0u && ((const WfB1SinkCtx*)fc->opt->b1_sink)->loops != 0u);
}

// Whether the function that is being lowered may grow by the body of function FI, which it takes then.
static inline bool wf_inl_grows(const WfB1ModuleCtx* mc, WfInline* inl, uint32_t fi)
{
    const WfInlFn* const f = &inl->fns[fi];
    const bool always = (f->flags & WF_INL_ALWAYS) != 0u;
    const uint32_t rows = always ? 0u : mc->mod->funcs[f->func].inst_count;
    const bool grows = always || (inl->grown + rows <= inl->most && inl->frame + f->bytes <= 4u * BUSTER_WF_INL_FRAME);
    inl->grown += grows ? rows : 0u;
    return grows;
}

// The next one from *AT on of the functions that function FI calls, or UINT32_MAX.
static uint32_t wf_inl_next_call(const WfInline* inl, uint32_t fi, uint32_t* at)
{
    const WfInlFn* const f = &inl->fns[fi];
    uint32_t result = UINT32_MAX;
    while (*at < f->call_count && result == UINT32_MAX)
    {
        const uint32_t callee = inl->calls[f->calls + *at];
        result = (inl->fns[callee].flags & (WF_INL_MAY | WF_INL_NEEDED)) != 0u ? callee : UINT32_MAX;
        *at += 1u;
    }
    return result;
}

// The next one behind token *AT of function FI that it names without a call, or UINT32_MAX.
static uint32_t wf_inl_next_name(const WfB1ModuleCtx* mc, uint32_t fi, uint32_t* at)
{
    const WfOptUnitStore* const s = &mc->eng->opt->store;
    const WfOptFnDesc* const fn = &s->fns[fi];
    const uint32_t* const datas = s->tok_data + fn->data_off;
    uint32_t result = UINT32_MAX;
    uint32_t i = *at;
    while (i < fn->tok_count && result == UINT32_MAX)
    {
        uint64_t found = wf_inl_names(s, fn, i, false);
        const uint32_t from = i;
        i += 63u;
        while (found != 0u && result == UINT32_MAX)
        {
            const uint32_t t = from + (uint32_t)_tzcnt_u64(found);
            result = wf_inl_callee(mc, datas[t]);
            i = result != UINT32_MAX ? t + 1u : i;
            found = _blsr_u64(found);
        }
    }
    *at = i;
    return result;
}

// Whether G calls a function that can return twice.
static bool wf_inl_returns_twice(const WfB1ModuleCtx* mc, const WfOptFunc* g)
{
    bool result = false;
    for (uint32_t i = 0u; i < g->inst_count && mc->has_returns_twice && !result; i += 1u)
    {
        result = g->insts[i].op == WF_IR_OP_CALL && (mc->mod->syms[g->aux[i].alias_id].flags & BUSTER_WF_IR_SYM_RETURNS_TWICE) != 0u;
    }
    return result;
}

static inline bool wf_inl_has(const uint64_t* mask, uint32_t i)
{
    return ((mask[i / 64u] >> (i % 64u)) & 1u) != 0u;
}

static inline void wf_inl_set(uint64_t* mask, uint32_t i, bool on)
{
    const uint64_t bit = UINT64_C(1) << (i % 64u);
    mask[i / 64u] = on ? mask[i / 64u] | bit : mask[i / 64u] & ~bit;
}

// The first bit from I on that is set in MASK, or END. A mask has a word to spare behind its last.
static inline uint32_t wf_inl_next_bit(const uint64_t* mask, uint32_t i, uint32_t end)
{
    uint32_t w = i / 64u;
    uint64_t bits = mask[w] & (UINT64_MAX << (i % 64u));
    while (bits == 0u && (w + 1u) * 64u < end)
    {
        w += 1u;
        bits = mask[w];
    }
    const uint32_t at = bits != 0u ? w * 64u + (uint32_t)_tzcnt_u64(bits) : end;
    return at < end ? at : end;
}

static inline uint8_t wf_inl_type(const WfOptFunc* g, uint32_t op)
{
    return op < g->inst_count ? g->insts[op].ty : g->home_tys[op - g->inst_count];
}

// How wide the values are that a look ahead knows, by their type; 0 for the types that it doesn't follow.
static const uint8_t wf_inl_bits[WF_IR_TY_COUNT] = {
    [WF_IR_TY_I1] = 1u,   [WF_IR_TY_I8] = 8u,   [WF_IR_TY_I16] = 16u,
    [WF_IR_TY_I32] = 32u, [WF_IR_TY_I64] = 64u, [WF_IR_TY_PTR] = 64u,
};

// An address that a look ahead knows is a function's, by its symbol, or a place in the frame: an offset from row BASE of the caller, or
// from an object that is row BASE of the body itself, whose own value is where it lies in the caller's frame (wf_inl_plan).
#define BUSTER_WF_INL_PLACE (UINT64_C(1) << 63)
#define BUSTER_WF_INL_OWN (UINT64_C(1) << 62)

static inline uint64_t wf_inl_place_at(uint64_t place, int64_t by)
{
    return (place & ~(uint64_t)UINT32_MAX) | (uint32_t)((int32_t)(uint32_t)place + by);
}

static inline bool wf_inl_place_fits(uint64_t place, int64_t by)
{
    const bool near = by >= INT32_MIN && by <= INT32_MAX;
    const int64_t to = (int64_t)(int32_t)(uint32_t)place + (near ? by : 0);
    return near && to >= INT32_MIN && to <= INT32_MAX;
}

// What is asked of a row by its operation alone, a bit for each question.
enum
{
    WF_INL_OP_STAYS = 1u,  // no body that has one goes into another function
    WF_INL_OP_PARAM = 2u,
    WF_INL_OP_RET = 4u,
    WF_INL_OP_OBJECT = 8u,
    WF_INL_OP_MORE = 16u,  // it needs more than a copy
    WF_INL_OP_FOLDS = 32u, // its value may follow from its operands' (wf_inl_row_value)
    WF_INL_OP_CONSTANT = 64u,
    WF_INL_OP_LOOK = 128u, // it depends on more than the operation
};

static const uint8_t wf_inl_ops[128] __attribute__((aligned(64))) = {
    [WF_IR_OP_PARAM] = WF_INL_OP_PARAM,
    [WF_IR_OP_ICONST] = WF_INL_OP_CONSTANT,
    [WF_IR_OP_FCONST] = WF_INL_OP_LOOK,
    [WF_IR_OP_SYMADDR] = WF_INL_OP_LOOK,
    [WF_IR_OP_BLOCKADDR] = WF_INL_OP_STAYS,
    [WF_IR_OP_ALLOCA] = WF_INL_OP_OBJECT | WF_INL_OP_MORE,
    [WF_IR_OP_PHI2] = WF_INL_OP_LOOK | WF_INL_OP_MORE | WF_INL_OP_FOLDS,
    [WF_IR_OP_PHI] = WF_INL_OP_STAYS,
    [WF_IR_OP_ADD ... WF_IR_OP_NOT] = WF_INL_OP_FOLDS,
    [WF_IR_OP_ICMP] = WF_INL_OP_FOLDS,
    [WF_IR_OP_SELECT] = WF_INL_OP_FOLDS,
    [WF_IR_OP_TRUNC ... WF_IR_OP_SEXT] = WF_INL_OP_FOLDS,
    [WF_IR_OP_PTRTOINT] = WF_INL_OP_FOLDS,
    [WF_IR_OP_INTTOPTR] = WF_INL_OP_FOLDS,
    [WF_IR_OP_BITCAST] = WF_INL_OP_FOLDS,
    [WF_IR_OP_PTRADD] = WF_INL_OP_FOLDS,
    [WF_IR_OP_CALL] = WF_INL_OP_LOOK | WF_INL_OP_MORE,
    [WF_IR_OP_CALL_IND] = WF_INL_OP_LOOK | WF_INL_OP_MORE,
    [WF_IR_OP_SYSCALL] = WF_INL_OP_LOOK | WF_INL_OP_MORE,
    [WF_IR_OP_AGG_GET] = WF_INL_OP_MORE,
    [WF_IR_OP_INDIRECT_BR] = WF_INL_OP_STAYS,
    [WF_IR_OP_RET] = WF_INL_OP_RET,
};
_Static_assert(WF_IR_OP_COUNT <= 128u, "wf_inl_ops has a place for each operation");

// The answers for the 16 rows of G from I on, a byte for each row, 0 for those behind the last. *HEADS is their operations, types and flags.
static inline __m512i wf_ir_heads16(const WfOptFunc* g, uint32_t i)
{
    const uint32_t left = g->inst_count - i;
    const uint64_t dwords = left < 16u ? _bzhi_u64(UINT64_MAX, 4u * left) : UINT64_MAX;
    const __m512i firsts = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 0, 4, 8, 12, 16, 20, 24, 28);
    const WfOptInst* const in = g->insts + i;
    const __m512i low = _mm512_permutex2var_epi32(_mm512_maskz_loadu_epi32((__mmask16)dwords, (const void*)in), firsts,
                                                  _mm512_maskz_loadu_epi32((__mmask16)(dwords >> 16), (const void*)(in + 4u)));
    const __m512i high = _mm512_permutex2var_epi32(_mm512_maskz_loadu_epi32((__mmask16)(dwords >> 32), (const void*)(in + 8u)), firsts,
                                                   _mm512_maskz_loadu_epi32((__mmask16)(dwords >> 48), (const void*)(in + 12u)));
    const __m512i all = _mm512_mask_mov_epi64(low, 0xF0u, high);
    return all;
}

static inline __m128i wf_inl_ask(const WfOptFunc* g, uint32_t i, __m512i* heads)
{
    *heads = wf_ir_heads16(g, i);
    const __m512i ops = _mm512_castsi128_si512(_mm512_cvtepi32_epi8(*heads));
    return _mm512_castsi512_si128(_mm512_permutex2var_epi8(_mm512_load_si512((const void*)wf_inl_ops), ops, _mm512_load_si512((const void*)(wf_inl_ops + 64))));
}

// Notes which operands of G's rows other blocks and two-way phis have, once something is known of a row: the last two of its MASKS, which have
// WORDS each.
static void wf_inl_note_uses(const WfOptFunc* g, uint64_t* masks, uint32_t words)
{
    const uint32_t n = g->inst_count;
    const uint64_t* const folds = masks + WF_INL_FOLDS * words;
    memset(masks + WF_INL_SHARED * words, 0, 2u * words * sizeof(uint64_t));
    for (uint32_t k = 0u; k < g->block_count; k += 1u)
    {
        const WfOptBlock* const b = &g->blocks[k];
        const uint32_t end = b->inst_off + b->inst_count - 1u;
        for (uint32_t i = wf_inl_next_bit(folds, b->inst_off, end); i <= end; i = i < end ? wf_inl_next_bit(folds, i + 1u, end) : end + 1u)
        {
            // A branch has blocks where others have their second and third operand.
            const WfOptInst in = g->insts[i];
            const uint32_t uses[3] = { in.op0, i != end ? in.op1 : BUSTER_WF_IR_VAL_NONE, i != end ? in.op2 : BUSTER_WF_IR_VAL_NONE };
            for (uint32_t u = 0u; u < 3u; u += 1u)
            {
                if (uses[u] < n && (uses[u] < b->inst_off || uses[u] > end))
                {
                    wf_inl_set(masks + WF_INL_SHARED * words, uses[u], true);
                }
                if (uses[u] < n && in.op == WF_IR_OP_PHI2)
                {
                    wf_inl_set(masks + WF_INL_PINNED * words, uses[u], true);
                }
            }
        }
        for (uint32_t w = 0u; w < b->hw_count; w += 1u)
        {
            const uint32_t v = g->home_writes[b->hw_off + w].val;
            if (v < n && (v < b->inst_off || v > end))
            {
                wf_inl_set(masks + WF_INL_SHARED * words, v, true);
            }
        }
    }
}

// How many words the ways of G's blocks take: what follows each block, which blocks are joined, which are heads, and the homes that are written
// often (WfInlBody).
static inline uint32_t wf_inl_ways_words(const WfOptFunc* g)
{
    return (g->block_count + 1u) / 2u + 2u * ((g->block_count + 63u) / 64u) + (g->home_count + 63u) / 64u;
}

// Notes in WAYS, all zero, how G's blocks follow each other if nothing is known: all of them run, and the last row of each says what comes next.
static void wf_inl_note_ways(WfInlFn* f, const WfOptFunc* g, uint64_t* ways)
{
    const uint32_t blocks = g->block_count;
    const uint32_t bits = (blocks + 63u) / 64u;
    uint32_t* const next = (uint32_t*)(void*)ways;
    uint64_t* const joined = ways + (blocks + 1u) / 2u;
    uint64_t* const heads = joined + bits;
    uint64_t* const often = heads + bits;
    uint32_t returning = 0u;
    uint32_t returns = 0u;
    bool has_back = false;
    for (uint32_t k = 0u; k < blocks; k += 1u)
    {
        const WfOptBlock* const blk = &g->blocks[k];
        const uint32_t end = blk->inst_off + blk->inst_count - 1u;
        const uint8_t op = g->insts[end].op;
        const bool on = op == WF_IR_OP_BR;
        const uint32_t to = on ? wf_ir_aux_lo(g->aux[end].imm_u64) : 0u;
        next[k] = on ? to : op == WF_IR_OP_COND_BR || op == WF_IR_OP_BR_TABLE ? BUSTER_WF_INL_WAYS : BUSTER_WF_INL_STOP;
        joined[to / 64u] |= (uint64_t)(on && g->blocks[to].pred_count == 1u) << (to % 64u);
        returns += op == WF_IR_OP_RET ? 1u : 0u;
        returning = op == WF_IR_OP_RET ? k : returning;
        for (uint32_t w = 0u; w < blk->succ_count && !has_back; w += 1u)
        {
            has_back = g->succs[blk->succ_off + w] <= k;
        }
    }
    f->flags |= has_back ? WF_INL_HAS_BACK : 0u;
    for (uint32_t w = 0u; w < bits; w += 1u)
    {
        heads[w] = _bzhi_u64(UINT64_MAX, blocks - w * 64u < 64u ? blocks - w * 64u : 64u) & ~joined[w];
    }
    wf_inl_set(heads, 0u, false);
    // A home is written often if a write isn't the first one. The words behind OFTEN are for the next function's masks, and are free yet.
    uint64_t* const written = often + (g->home_count + 63u) / 64u;
    memset(written, 0, (g->home_count + 63u) / 64u * sizeof(uint64_t));
    for (uint32_t w = 0u; w < g->home_write_count; w += 1u)
    {
        const uint32_t h = g->home_writes[w].home;
        const uint64_t bit = UINT64_C(1) << (h % 64u);
        often[h / 64u] |= written[h / 64u] & bit;
        written[h / 64u] |= bit;
    }
    f->returning = returns == 1u ? returning : UINT32_MAX;
    f->tail = f->returning;
    while (f->tail != UINT32_MAX && wf_inl_has(joined, f->tail))
    {
        f->tail = g->preds[g->blocks[f->tail].pred_off];
    }
}

// Notes which rows of G need more than a copy, and what can be known of them.
BUSTER_WF_OPT_B1_WARM
static void wf_inl_note_rows(WfB1ModuleCtx* mc, WfInlFn* f, const WfOptFunc* g)
{
    WfInline* const inl = &mc->inl;
    const uint32_t words = (g->inst_count + 63u) / 64u;
    const uint32_t masks = words * (g->block_count == 1u ? 1u : WF_INL_MASKS);
    const uint32_t all = masks + (g->block_count == 1u ? 0u : wf_inl_ways_words(g));
    f->masks = inl->mask_used;
    f->through = 0u;
    f->objects = g->ret_ty == WF_IR_TY_AGG ? 1u : 0u;
    if (inl->mask_used + all + 1u + (g->home_count + 63u) / 64u > inl->mask_cap)
    {
        f->state = WF_INL_CALLED;
    }
    else
    {
        // A mask has 16 rows in each of its quarters. One block needs only the first mask, and the others lie in a row that isn't kept.
        uint64_t* const more = inl->masks + f->masks;
        const bool blocks = g->block_count != 1u;
        const __m128i folding = _mm_setr_epi8(0, -1, -1, -1, -1, -1, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0); // the types that wf_inl_bits has
        inl->mask_used += all + 1u;
        memset(more, 0, (all + 1u) * sizeof(uint64_t));
        for (uint32_t i = 0u; i < g->inst_count; i += 16u)
        {
            __m512i heads;
            const __m128i answers = wf_inl_ask(g, i, &heads);
            const __m128i types = _mm512_cvtepi32_epi8(_mm512_srli_epi32(heads, 8));
            const uint32_t helpers = (uint32_t)_mm512_movepi32_mask(heads);
            const uint32_t integers = (uint32_t)_mm_movepi8_mask(_mm_shuffle_epi8(folding, types)) & (uint32_t)_mm_cmplt_epu8_mask(types, _mm_set1_epi8(16));
            const uint32_t objects = (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_OBJECT));
            uint32_t needs = helpers | (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_MORE));
            uint32_t constants = (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_CONSTANT));
            uint32_t addresses = 0u;
            for (uint32_t look = (uint32_t)_mm_movepi8_mask(answers); look != 0u; look = _blsr_u32(look))
            {
                const uint32_t bit = _blsi_u32(look);
                const uint32_t r = i + (uint32_t)_tzcnt_u32(look);
                const WfOptInst* const in = &g->insts[r];
                const uint64_t imm = g->aux[r].imm_u64;
                const uint32_t sym = wf_ir_aux_lo(imm);
                const bool address = in->op == WF_IR_OP_SYMADDR && wf_ir_aux_hi(imm) == 0u && sym < mc->mod->sym_count &&
                                     (mc->mod->syms[sym].kind == WF_IR_SYM_FUNC_DEF || mc->mod->syms[sym].kind == WF_IR_SYM_FUNC_EXTERN);
                addresses |= address ? bit : 0u;
                needs |= in->op == WF_IR_OP_FCONST && in->ty != WF_IR_TY_F32 && in->ty != WF_IR_TY_F64 ? bit : 0u;
                f->through += in->op == WF_IR_OP_CALL_IND ? 1u : 0u;
            }
            constants |= addresses;
            f->objects += _mm_popcnt_u32(objects);
            ((uint16_t*)(void*)more)[i / 16u] = (uint16_t)needs;
            if (blocks)
            {
                const uint32_t folds = (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_FOLDS)) & integers & ~helpers;
                ((uint16_t*)(void*)(more + WF_INL_FOLDS * words))[i / 16u] = (uint16_t)folds;
                ((uint16_t*)(void*)(more + WF_INL_CONSTANT * words))[i / 16u] = (uint16_t)constants;
                ((uint16_t*)(void*)(more + WF_INL_ADDRESS * words))[i / 16u] = (uint16_t)addresses;
                ((uint16_t*)(void*)(more + WF_INL_OBJECT * words))[i / 16u] = (uint16_t)objects;
            }
        }
        for (uint32_t l = 0u; l < f->list_count; l += 1u)
        {
            wf_inl_set(more, inl->lists[f->lists + l].first, true);
        }
        if (blocks)
        {
            wf_inl_note_ways(f, g, more + masks);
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

// ---------------------------------------------------------------------------
// What a call's arguments say of a body of several blocks
// ---------------------------------------------------------------------------

// The most room that the tables of a body G take, in 8 bytes.
static size_t wf_inl_room(const WfOptFunc* g)
{
    const size_t small = (size_t)g->inst_count + 512u;
    return g->block_count == 1u ? small
                                : small * 6u + (size_t)g->home_count * 6u + (size_t)g->block_count * 26u + (size_t)g->succ_count + BUSTER_WF_INL_STATES + 32768u;
}

// BYTES of the room for these tables, with 64 to spare behind them.
static inline void* wf_inl_alloc(WfInline* inl, size_t bytes)
{
    void* const at = inl->room + inl->room_used;
    inl->room_used += (uint32_t)((bytes + 127u) / 64u) * 8u;
    return at;
}

// Fills a table of BYTES with VALUE, and up to 64 bytes more. Most have less than 64, for which a call of memset takes longer.
static inline void wf_inl_fill(void* table, size_t bytes, int value)
{
    __m512i v = _mm512_set1_epi32(value);
    BUSTER_HOST_ISA_BARRIER_512(v); // or clang makes that call of it
    size_t i = 0u;
    do
    {
        _mm512_storeu_si512((void*)((uint8_t*)table + i), v);
        i += 64u;
    }
    while (i < bytes);
}

// Whether operand OP of B has one value in block K (1-state-per-block mode; zero spec checks).
static inline __attribute__((always_inline)) bool wf_inl_known_plain(const WfInlBody* b, uint32_t k, uint32_t op, uint64_t* value, bool* address)
{
    const WfInlAhead* const s = &b->ahead;
    const uint32_t n = b->g->inst_count;
    const bool row = op < n;
    const bool home = !row && op != BUSTER_WF_IR_VAL_NONE && s->words != 0u;
    const uint32_t at = row ? op : home ? op - n : 0u;
    const uint64_t* const known = home ? s->home_known + (size_t)k * s->words : s->known;
    const uint64_t* const addresses = home ? s->home_address + (size_t)k * s->words : s->address;
    const uint64_t* const values = home ? s->home_values + (size_t)k * s->lanes : s->values;
    const bool result = (row || home) && wf_inl_has(known, at);
    *address = result && wf_inl_has(addresses, at);
    *value = result ? _bzhi_u64(values != NULL ? values[at] : b->g->aux[at].imm_u64, wf_inl_bits[wf_inl_type(b->g, op)]) : 0u;
    return result;
}

// Whether operand OP of B has one value in specialized state U (checking per-state cur_* tables before s->known/homes).
static inline __attribute__((always_inline)) bool wf_inl_known_spec_inline(const WfInlBody* b, uint32_t u, uint32_t op, uint64_t* value, bool* address)
{
    const WfInlAhead* const s = &b->ahead;
    const WfInlSpec* const sp = s->spec;
    const uint32_t n = b->g->inst_count;
    const bool row = op < n;
    const bool home = !row && op != BUSTER_WF_IR_VAL_NONE && s->words != 0u;
    const bool local = row && op >= sp->cur_off && op < sp->cur_end && wf_inl_has(b->masks + WF_INL_FOLDS * b->mask_words, op);
    const uint32_t at = local ? op - sp->cur_off : row ? op : home ? op - n : 0u;
    const uint64_t* const known = local ? sp->cur_known : home ? s->home_known + (size_t)u * s->words : s->known;
    const uint64_t* const addresses = local ? sp->cur_address : home ? s->home_address + (size_t)u * s->words : s->address;
    const uint64_t* const values = local ? sp->cur_values : home ? s->home_values + (size_t)u * s->lanes : s->values;
    const bool result = (row || home) && wf_inl_has(known, at);
    *address = result && wf_inl_has(addresses, at);
    *value = result ? _bzhi_u64(values != NULL ? values[at] : b->g->aux[at].imm_u64, wf_inl_bits[wf_inl_type(b->g, op)]) : 0u;
    return result;
}

BUSTER_WF_INL_UNROLL
static bool wf_inl_known_spec(const WfInlBody* b, uint32_t u, uint32_t op, uint64_t* value, bool* address)
{
    return wf_inl_known_spec_inline(b, u, op, value, address);
}

// Whether operand OP of B has one value in state U. *VALUE is that, zero-extended, or what it is the *ADDRESS of: a function's symbol or a
// place in the frame.
static inline bool wf_inl_known(const WfInlBody* b, uint32_t u, uint32_t op, uint64_t* value, bool* address)
{
    return BUSTER_UNLIKELY(b->ahead.spec != NULL) ? wf_inl_known_spec(b, u, op, value, address) : wf_inl_known_plain(b, u, op, value, address);
}

// Whether block P has been looked at, or needn't be, and K can follow it (used only in 1-state-per-block mode).
static inline bool wf_inl_goes(const WfInlAhead* s, uint32_t p, uint32_t k)
{
    return (s->looked == NULL || wf_inl_has(s->looked, p)) && (s->next[p] == k || s->next[p] == BUSTER_WF_INL_WAYS);
}

// Whether row I in state U of B, which may fold, has one value, and which. SPEC is a compile-time constant selecting plain vs specialized lookup.
static inline __attribute__((always_inline)) bool wf_inl_row_value_core(const WfInlBody* b, uint32_t u, uint32_t i, bool spec, uint64_t* value, bool* address, bool* partly)
{
    const WfOptFunc* const g = b->g;
    const uint64_t* const constants = b->masks + WF_INL_CONSTANT * b->mask_words;
    const WfOptInst in = g->insts[i];
    uint64_t x = 0u;
    uint64_t y = 0u;
    bool ax = false;
    bool ay = false;
    const uint32_t bits = wf_inl_bits[in.ty];
    const uint32_t from = wf_inl_bits[wf_inl_type(g, in.op0)];
    const bool kx = spec ? wf_inl_known_spec_inline(b, u, in.op0, &x, &ax) : wf_inl_known_plain(b, u, in.op0, &x, &ax);
    const bool ky = spec ? wf_inl_known_spec_inline(b, u, in.op1, &y, &ay) : wf_inl_known_plain(b, u, in.op1, &y, &ay);
    bool known = false;
    uint64_t v = x;
    bool av = false;
    if (in.op == WF_IR_OP_BITCAST || in.op == WF_IR_OP_PTRTOINT || in.op == WF_IR_OP_INTTOPTR)
    {
        known = kx && (!ax || in.op == WF_IR_OP_BITCAST);
        av = ax;
    }
    else if (in.op == WF_IR_OP_PHI2)
    {
        const WfInlSpec* const sp = spec ? b->ahead.spec : NULL;
        const uint32_t k = spec ? sp->state_block[u] : u;
        const uint32_t* const preds = g->preds + g->blocks[k].pred_off;
        const bool from_x = spec ? (sp->phi_from[u] & 1u) != 0u : wf_inl_goes(&b->ahead, preds[0], k);
        const bool from_y = spec ? (sp->phi_from[u] & 2u) != 0u : wf_inl_goes(&b->ahead, preds[1], k);
        known = from_x && from_y ? kx && ky && x == y && ax == ay : from_x ? kx : from_y && ky;
        v = from_x ? x : y;
        av = from_x ? ax : ay;
    }
    else if (in.op == WF_IR_OP_SELECT)
    {
        uint64_t z = 0u;
        bool az = false;
        const bool kz = spec ? wf_inl_known_spec_inline(b, u, in.op2, &z, &az) : wf_inl_known_plain(b, u, in.op2, &z, &az);
        known = kx && (x != 0u ? ky : kz);
        v = x != 0u ? y : z;
        av = x != 0u ? ay : az;
    }
    else if (in.op == WF_IR_OP_PTRADD)
    {
        known = kx && ky && !ay && (!ax || ((x & BUSTER_WF_INL_PLACE) != 0u && wf_inl_place_fits(x, (int64_t)y)));
        v = !known ? 0u : ax ? wf_inl_place_at(x, (int64_t)y) : x + y;
        av = ax;
        *partly = !known && ky && !ay;
    }
    else if (in.op == WF_IR_OP_ICMP)
    {
        // Two places of one object compare as their offsets do, and none is null.
        const bool places = ax && ay && (x & BUSTER_WF_INL_PLACE) != 0u && (x >> 32) == (y >> 32);
        const bool null = ax && !ay && y == 0u && (x & BUSTER_WF_INL_PLACE) != 0u;
        const uint8_t pred = (uint8_t)g->aux[i].imm_u64;
        x = places ? (uint64_t)(int64_t)(int32_t)(uint32_t)x : null ? 1u : x;
        y = places ? (uint64_t)(int64_t)(int32_t)(uint32_t)y : y;
        known = kx && ky && ((!ax && !ay) || places || (null && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE)));
        v = known && wf_b1_fold_icmp(pred, x, y, wf_b1_sext(x, from), wf_b1_sext(y, from)) ? 1u : 0u;
    }
    else
    {
        known = kx && !ax && (in.op1 == BUSTER_WF_IR_VAL_NONE || (ky && !ay)) && wf_b1_fold_const(in.op, bits, from, x, y, &v);
        *partly = !known && in.op1 != BUSTER_WF_IR_VAL_NONE &&
                  ((kx && !(in.op0 < g->inst_count && wf_inl_has(constants, in.op0))) || (ky && !(in.op1 < g->inst_count && wf_inl_has(constants, in.op1))));
    }
    *value = _bzhi_u64(v, bits);
    *address = known && av;
    return known;
}

static inline __attribute__((always_inline)) bool wf_inl_row_value(const WfInlBody* b, uint32_t k, uint32_t i, uint64_t* value, bool* address, bool* partly)
{
    return wf_inl_row_value_core(b, k, i, false, value, address, partly);
}

BUSTER_WF_INL_UNROLL
static bool wf_inl_row_value_spec_slow(const WfInlBody* b, uint32_t u, uint32_t i, uint64_t* value, bool* address, bool* partly)
{
    return wf_inl_row_value_core(b, u, i, true, value, address, partly);
}

static inline bool wf_inl_row_value_spec(const WfInlBody* b, uint32_t u, uint32_t i, uint64_t* value, bool* address, bool* partly)
{
    const WfOptInst in = b->g->insts[i];
    uint64_t t = 0u;
    bool at = false;
    bool known = false;
    if (wf_inl_known_spec_inline(b, u, in.op0, &t, &at) || wf_inl_known_spec_inline(b, u, in.op1, &t, &at))
    {
        known = wf_inl_row_value_spec_slow(b, u, i, value, address, partly);
    }
    return known;
}

// Copies what is known of the homes. The values of the others don't matter.
static inline __attribute__((always_inline)) void wf_inl_copy_homes(const WfInlAhead* s, uint64_t* to_known, uint64_t* to_address, uint64_t* to_values, const uint64_t* known, const uint64_t* address, const uint64_t* values)
{
    for (uint32_t w = 0u; w < s->words; w += 1u)
    {
        to_known[w] = known[w];
        to_address[w] = address[w];
        for (uint32_t l = w * 64u; l < s->lanes && l < (w + 1u) * 64u && known[w] != 0u; l += 8u)
        {
            _mm512_storeu_si512((void*)(to_values + l), _mm512_loadu_si512((const void*)(values + l)));
        }
    }
}

// A way leads into state T with the homes as KNOWN, ADDRESS and VALUES have them. What they aren't alike in on all ways isn't known there.
static inline __attribute__((always_inline)) void wf_inl_flow_core(WfInlAhead* s, uint32_t t, const uint64_t* known, const uint64_t* address, const uint64_t* values, bool fresh)
{
    uint64_t* const to_known = s->home_known + (size_t)t * s->words;
    uint64_t* const to_address = s->home_address + (size_t)t * s->words;
    uint64_t* const to_values = s->home_values + (size_t)t * s->lanes;
    bool changed = fresh;
    if (!wf_inl_has(s->reached, t))
    {
        wf_inl_copy_homes(s, to_known, to_address, to_values, known, address, values);
        wf_inl_set(s->reached, t, true);
        changed = true;
    }
    else
    {
        for (uint32_t w = 0u; w < s->words; w += 1u)
        {
            const uint64_t both = to_known[w] & known[w] & ~(to_address[w] ^ address[w]);
            uint64_t same = 0u;
            for (uint32_t l = w * 64u; l < s->lanes && l < (w + 1u) * 64u && both != 0u; l += 8u)
            {
                const __mmask8 equal = _mm512_cmpeq_epi64_mask(_mm512_loadu_si512((const void*)(to_values + l)), _mm512_loadu_si512((const void*)(values + l)));
                same |= (uint64_t)equal << (l % 64u);
            }
            changed = changed || (both & same) != to_known[w];
            to_known[w] = both & same;
        }
    }
    if (changed)
    {
        wf_inl_set(s->again, t, true);
    }
}

static inline __attribute__((always_inline)) void wf_inl_flow(WfInlAhead* s, uint32_t t, const uint64_t* known, const uint64_t* address, const uint64_t* values, bool fresh)
{
    wf_inl_flow_core(s, t, known, address, values, fresh);
}

BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_flow_spec(WfInlAhead* s, uint32_t t, const uint64_t* known, const uint64_t* address, const uint64_t* values, bool fresh)
{
    wf_inl_flow_core(s, t, known, address, values, fresh);
}

// The only original block that can follow state U, BUSTER_WF_INL_WAYS for more than one, or BUSTER_WF_INL_STOP.
static inline __attribute__((always_inline)) uint32_t wf_inl_follows_core(const WfInlBody* b, uint32_t u, bool spec)
{
    const WfOptFunc* const g = b->g;
    const uint32_t k = spec ? b->ahead.spec->state_block[u] : u;
    const uint32_t end = g->blocks[k].inst_off + g->blocks[k].inst_count - 1u;
    const WfOptInst in = g->insts[end];
    const uint64_t imm = g->aux[end].imm_u64;
    uint32_t next = BUSTER_WF_INL_STOP;
    if (in.op == WF_IR_OP_BR)
    {
        next = wf_ir_aux_lo(imm);
    }
    else if (in.op == WF_IR_OP_COND_BR || in.op == WF_IR_OP_BR_TABLE)
    {
        uint64_t v = 0u;
        bool address = false;
        const bool known = (spec ? wf_inl_known_spec_inline(b, u, in.op0, &v, &address) : wf_inl_known_plain(b, u, in.op0, &v, &address)) && !address;
        next = !known ? BUSTER_WF_INL_WAYS : in.op == WF_IR_OP_BR_TABLE || v != 0u ? in.op1 : in.op2;
        const uint32_t count = known && in.op == WF_IR_OP_BR_TABLE ? wf_ir_aux_hi(imm) : 0u;
        for (uint32_t c = count; c > 0u; c -= 1u)
        {
            const WfOptSwitchCase* const one = &g->switch_cases[wf_ir_aux_lo(imm) + c - 1u];
            next = _bzhi_u64((uint64_t)one->value, wf_inl_bits[wf_inl_type(g, in.op0)]) == v ? one->target_bb : next;
        }
    }
    return next;
}

static inline __attribute__((always_inline)) uint32_t wf_inl_follows(const WfInlBody* b, uint32_t k)
{
    return wf_inl_follows_core(b, k, false);
}

BUSTER_WF_INL_UNROLL_INLINE
static uint32_t wf_inl_follows_spec(const WfInlBody* b, uint32_t u)
{
    return wf_inl_follows_core(b, u, true);
}

// Finds out what the rows of block K are with the homes as they are at its beginning, and tells the blocks that can follow (1-state-per-block mode).
// Records K's first-visit target in the idle s->into[k] slot (masking post-widening WAYS to STOP) and sets *WIDENED if K widened from a known target.
static inline __attribute__((always_inline)) void wf_inl_look_at(WfInlBody* b, uint32_t k, bool* widened)
{
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const WfOptBlock* const block = &g->blocks[k];
    const uint32_t off = block->inst_off;
    const uint32_t end = off + block->inst_count - 1u;
    const uint64_t* const folds = b->masks + WF_INL_FOLDS * b->mask_words;
    const bool first = !wf_inl_has(s->looked, k);
    bool shared = false;
    for (uint32_t i = s->blind ? end : wf_inl_next_bit(folds, off, end); i < end; i = wf_inl_next_bit(folds, i + 1u, end))
    {
        uint64_t value = 0u;
        bool address = false;
        bool partly = false;
        const bool known = wf_inl_row_value(b, k, i, &value, &address, &partly);
        if (first)
        {
            wf_inl_set(s->known, i, known);
            wf_inl_set(s->address, i, address);
            s->values[i] = value;
        }
        else if (wf_inl_has(s->known, i) && !(known && value == s->values[i] && address == wf_inl_has(s->address, i)))
        {
            wf_inl_set(s->known, i, false);
            shared = shared || wf_inl_has(b->masks + WF_INL_SHARED * b->mask_words, i);
        }
        if (partly)
        {
            wf_inl_set(b->todo, i, true);
        }
    }
    const uint32_t next = wf_inl_follows(b, k);
    const bool fresh = first || s->next[k] != next;
    const bool wid = !first && fresh && s->next[k] < BUSTER_WF_INL_STOP;
    if (first)
    {
        s->into[k] = *widened && next == BUSTER_WF_INL_WAYS ? BUSTER_WF_INL_STOP : next;
    }
    *widened = *widened || wid;
    wf_inl_set(s->looked, k, true);
    s->next[k] = first || !fresh ? next : BUSTER_WF_INL_WAYS;
    const uint64_t* known = s->home_known + (size_t)k * s->words;
    const uint64_t* address = s->home_address + (size_t)k * s->words;
    const uint64_t* values = s->home_values + (size_t)k * s->lanes;
    if (s->words != 0u && block->hw_count != 0u && s->next[k] != BUSTER_WF_INL_STOP)
    {
        uint64_t* const out_known = s->out;
        uint64_t* const out_address = s->out + s->words;
        uint64_t* const out_values = s->out + 2u * s->words;
        wf_inl_copy_homes(s, out_known, out_address, out_values, known, address, values);
        for (uint32_t w = 0u; w < block->hw_count; w += 1u)
        {
            const WfOptHomeWrite write = g->home_writes[block->hw_off + w];
            uint64_t value = 0u;
            bool of_function = false;
            wf_inl_set(out_known, write.home, wf_inl_known_plain(b, k, write.val, &value, &of_function));
            wf_inl_set(out_address, write.home, of_function);
            out_values[write.home] = value;
        }
        known = out_known;
        address = out_address;
        values = out_values;
    }
    const uint32_t count = s->next[k] == BUSTER_WF_INL_WAYS ? block->succ_count : s->next[k] == BUSTER_WF_INL_STOP ? 0u : 1u;
    for (uint32_t w = 0u; w < count; w += 1u)
    {
        wf_inl_flow(s, s->next[k] == BUSTER_WF_INL_WAYS ? g->succs[block->succ_off + w] : s->next[k], known, address, values, fresh);
    }
    for (uint32_t w = 0u; w < (g->block_count + 63u) / 64u && shared; w += 1u)
    {
        s->again[w] |= s->reached[w];
    }
}

// Whether row ID of the caller is a constant, a null pointer, a function's address or a place in the frame. *VALUE is that then, as a look
// ahead has it, and *ADDRESS says whether it is one of the last two.
static inline __attribute__((always_inline)) bool wf_inl_argument(const WfB1FnCtx* fc, uint32_t id, uint64_t* value, bool* address)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptModule* const mod = fc->mc->mod;
    const bool row = id < ssa->draft_count;
    const uint8_t op = row ? ssa->draft_inst[id].op : WF_IR_OP_INVALID;
    const uint32_t sym = op == WF_IR_OP_SYMADDR ? wf_ir_aux_lo(ssa->draft_aux[id].imm_u64) : UINT32_MAX;
    const bool function = sym < mod->sym_count && wf_ir_aux_hi(ssa->draft_aux[id].imm_u64) == 0u &&
                          (mod->syms[sym].kind == WF_IR_SYM_FUNC_DEF || mod->syms[sym].kind == WF_IR_SYM_FUNC_EXTERN);
    uint64_t by = 0u;
    const uint32_t base = op == WF_IR_OP_PTRADD ? ssa->draft_inst[id].op0 : id;
    const bool object = row && base < ssa->draft_count && ssa->draft_inst[base].op == WF_IR_OP_ALLOCA && ssa->draft_inst[base].op0 == BUSTER_WF_IR_VAL_NONE;
    const uint64_t start = BUSTER_WF_INL_PLACE | (uint64_t)base << 32;
    const bool place = object && (op == WF_IR_OP_ALLOCA || (wf_b1_const_int(ssa, ssa->draft_inst[id].op1, &by) && wf_inl_place_fits(start, (int64_t)by)));
    *address = function || place;
    *value = place ? wf_inl_place_at(start, (int64_t)by) : sym;
    return function || place || wf_b1_const_int(ssa, op == WF_IR_OP_INTTOPTR ? ssa->draft_inst[id].op0 : id, value);
}

// Whether something is known of one of the COUNT arguments ARGS.
static bool wf_inl_tells(const WfB1FnCtx* fc, const uint32_t* args, uint32_t count)
{
    bool tells = false;
    for (uint32_t a = 0u; a < count && !tells; a += 1u)
    {
        uint64_t value = 0u;
        bool address = false;
        tells = wf_inl_argument(fc, args[a], &value, &address);
    }
    return tells;
}

// Makes the tables of what is known of B's rows, whatever the call: its constants and its objects.
static void wf_inl_know_rows(WfInline* inl, WfInlBody* b)
{
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const uint32_t n = g->inst_count;
    const uint64_t* const objects = b->masks + WF_INL_OBJECT * b->mask_words;
    WfInlFn* const f = &inl->fns[b->fi];
    if ((f->flags & WF_INL_NOTED) == 0u)
    {
        wf_inl_note_uses(g, inl->masks + f->masks, b->mask_words);
        f->flags |= WF_INL_NOTED;
    }
    if (s->known == NULL)
    {
        s->known = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
        s->address = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
        s->values = (uint64_t*)wf_inl_alloc(inl, (size_t)n * sizeof(uint64_t));
    }
    // A constant's value, or a function's symbol, is the first half of its second row.
    const __m512i firsts = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    for (uint32_t i = 0u; i < n; i += 8u)
    {
        const __m512i low = _mm512_loadu_si512((const void*)(g->aux + i));
        const __m512i high = _mm512_loadu_si512((const void*)(g->aux + i + 4u));
        _mm512_storeu_si512((void*)(s->values + i), _mm512_permutex2var_epi64(low, firsts, high));
    }
    for (uint32_t i = wf_inl_next_bit(objects, 0u, n); i < n; i = wf_inl_next_bit(objects, i + 1u, n))
    {
        s->values[i] = BUSTER_WF_INL_PLACE | BUSTER_WF_INL_OWN | (uint64_t)i << 32;
    }
    for (uint32_t w = 0u; w < b->mask_words; w += 1u)
    {
        s->known[w] = b->masks[WF_INL_CONSTANT * b->mask_words + w] | objects[w];
        s->address[w] = b->masks[WF_INL_ADDRESS * b->mask_words + w] | objects[w];
    }
}

// Whether every home known at state U is also known with the same address flag and value in KNOWN, ADDRESS and VALUES.
BUSTER_WF_INL_UNROLL_INLINE
static bool wf_inl_subsumes_homes(const WfInlAhead* s, uint32_t u, const uint64_t* known, const uint64_t* address, const uint64_t* values)
{
    const uint64_t* const u_known = s->home_known + (size_t)u * s->words;
    const uint64_t* const u_address = s->home_address + (size_t)u * s->words;
    const uint64_t* const u_values = s->home_values + (size_t)u * s->lanes;
    bool same = true;
    for (uint32_t w = 0u; w < s->words && same; w += 1u)
    {
        const uint64_t k = u_known[w];
        same = (known[w] & k) == k && ((u_address[w] ^ address[w]) & k) == 0u;
        for (uint32_t l = w * 64u; l < s->lanes && l < (w + 1u) * 64u && k != 0u && same; l += 8u)
        {
            const uint64_t need = (k >> (l % 64u)) & 0xFFu;
            const uint64_t eq = (uint64_t)_mm512_cmpeq_epi64_mask(_mm512_loadu_si512((const void*)(u_values + l)), _mm512_loadu_si512((const void*)(values + l)));
            same = (eq & need) == need;
        }
    }
    return same;
}

// Whether block K lies inside reducible loop H (by walking parent_hdr).
static inline bool wf_inl_block_in_loop(const WfInlSpec* sp, uint32_t k, uint32_t h)
{
    uint32_t cur = sp->loop_hdr[k];
    while (cur != UINT32_MAX && cur != h)
    {
        cur = sp->parent_hdr[cur];
    }
    return cur == h;
}

// Binds SP's loop-tree pointers to the compact cached layout stored at BASE in WfInline.masks.
static inline void wf_inl_bind_loops(WfInlSpec* sp, uint64_t* base, uint32_t blocks)
{
    const uint32_t hwords = (blocks + 1u) / 2u;
    const uint32_t bbits = (blocks + 63u) / 64u;
    sp->loop_hdr = (uint32_t*)(void*)base;
    sp->parent_hdr = (uint32_t*)(void*)(base + hwords);
    sp->is_header = base + 2u * hwords;
    sp->hdr_exits = sp->is_header + bbits;
}

// Finds reducible natural loops in G and builds loop_hdr[], parent_hdr[], is_header[], hdr_exits[], caching them in WfInline.masks
// when space allows. Returns true iff at least one reducible loop exists and no cross-block WF_IR_TY_AGG operand prevents unrolling.
BUSTER_WF_INL_UNROLL_INLINE
static bool wf_inl_find_loops(WfInline* inl, WfInlFn* f, WfInlSpec* sp, const WfOptFunc* g)
{
    const uint32_t blocks = g->block_count;
    bool agg_ok = true;
    for (uint32_t k = 0u; k < blocks && agg_ok; k += 1u)
    {
        const WfOptBlock* const blk = &g->blocks[k];
        const uint32_t off = blk->inst_off;
        const uint32_t end = off + blk->inst_count - 1u;
        for (uint32_t i = off; i <= end && agg_ok; i += 1u)
        {
            const WfOptInst in = g->insts[i];
            const uint32_t uses[3] = { in.op0, i != end ? in.op1 : BUSTER_WF_IR_VAL_NONE, i != end ? in.op2 : BUSTER_WF_IR_VAL_NONE };
            for (uint32_t u = 0u; u < 3u && agg_ok; u += 1u)
            {
                const uint32_t op = uses[u];
                agg_ok = !(op < g->inst_count && (op < off || op > end) && g->insts[op].ty == WF_IR_TY_AGG);
            }
            if (agg_ok && (in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND || in.op == WF_IR_OP_SYSCALL))
            {
                const uint32_t aoff = wf_ir_aux_lo(g->aux[i].imm_u64);
                const uint32_t acnt = wf_ir_aux_hi(g->aux[i].imm_u64);
                for (uint32_t a = 0u; a < acnt && agg_ok; a += 1u)
                {
                    const uint32_t op = g->call_args[aoff + a];
                    agg_ok = !(op < g->inst_count && (op < off || op > end) && g->insts[op].ty == WF_IR_TY_AGG);
                }
            }
        }
    }
    bool found = false;
    bool irred = false;
    if (agg_ok)
    {
        const uint32_t bbits = (blocks + 63u) / 64u;
        const uint32_t keep_mark = inl->room_used;
        sp->loop_hdr = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        sp->parent_hdr = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        sp->is_header = (uint64_t*)wf_inl_alloc(inl, (bbits + 1u) * sizeof(uint64_t));
        sp->hdr_exits = (uint64_t*)wf_inl_alloc(inl, (bbits + 1u) * sizeof(uint64_t));
        wf_inl_fill(sp->loop_hdr, blocks * sizeof(uint32_t), -1);
        wf_inl_fill(sp->parent_hdr, blocks * sizeof(uint32_t), -1);
        memset(sp->is_header, 0, (bbits + 1u) * sizeof(uint64_t));
        memset(sp->hdr_exits, 0, (bbits + 1u) * sizeof(uint64_t));
        const uint32_t scratch_mark = inl->room_used;
        uint32_t* const tin = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint32_t* const tout = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint32_t* const order = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint32_t* const stk_bb = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint32_t* const stk_e = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint32_t* const wl = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
        uint64_t* const in_loop = (uint64_t*)wf_inl_alloc(inl, bbits * sizeof(uint64_t));
        memset(tin, 0, blocks * sizeof(uint32_t));
        memset(tout, 0, blocks * sizeof(uint32_t));
        uint32_t timer = 1u;
        uint32_t order_cnt = 1u;
        uint32_t top = 1u;
        tin[0] = 1u;
        order[0] = 0u;
        stk_bb[0] = 0u;
        stk_e[0] = 0u;
        while (top != 0u)
        {
            const uint32_t u = stk_bb[top - 1u];
            const uint32_t e = stk_e[top - 1u];
            const WfOptBlock* const blk = &g->blocks[u];
            if (e < blk->succ_count)
            {
                stk_e[top - 1u] = e + 1u;
                const uint32_t v = g->succs[blk->succ_off + e];
                if (tin[v] == 0u)
                {
                    timer += 1u;
                    tin[v] = timer;
                    order[order_cnt] = v;
                    order_cnt += 1u;
                    stk_bb[top] = v;
                    stk_e[top] = 0u;
                    top += 1u;
                }
            }
            else
            {
                tout[u] = timer;
                top -= 1u;
            }
        }
        for (uint32_t idx = order_cnt; idx > 1u; idx -= 1u)
        {
            const uint32_t h = order[idx - 1u];
            const WfOptBlock* const hblk = &g->blocks[h];
            bool back_target = false;
            for (uint32_t w = 0u; w < hblk->pred_count && !back_target; w += 1u)
            {
                const uint32_t p = g->preds[hblk->pred_off + w];
                back_target = tin[p] >= tin[h] && tin[p] <= tout[h];
            }
            if (back_target)
            {
                memset(in_loop, 0, bbits * sizeof(uint64_t));
                wf_inl_set(in_loop, h, true);
                uint32_t wl_cnt = 0u;
                for (uint32_t w = 0u; w < hblk->pred_count; w += 1u)
                {
                    const uint32_t p = g->preds[hblk->pred_off + w];
                    if (tin[p] >= tin[h] && tin[p] <= tout[h] && !wf_inl_has(in_loop, p))
                    {
                        wf_inl_set(in_loop, p, true);
                        wl[wl_cnt] = p;
                        wl_cnt += 1u;
                    }
                }
                bool reducible = true;
                for (uint32_t wi = 0u; wi < wl_cnt && reducible; wi += 1u)
                {
                    const uint32_t x = wl[wi];
                    const WfOptBlock* const xblk = &g->blocks[x];
                    for (uint32_t w = 0u; w < xblk->pred_count && reducible; w += 1u)
                    {
                        const uint32_t q = g->preds[xblk->pred_off + w];
                        if (tin[q] != 0u && !wf_inl_has(in_loop, q))
                        {
                            if (tin[q] >= tin[h] && tin[q] <= tout[h])
                            {
                                wf_inl_set(in_loop, q, true);
                                wl[wl_cnt] = q;
                                wl_cnt += 1u;
                            }
                            else
                            {
                                reducible = false;
                            }
                        }
                    }
                }
                if (reducible)
                {
                    found = true;
                    wf_inl_set(sp->is_header, h, true);
                    sp->loop_hdr[h] = h;
                    for (uint32_t wi = 0u; wi < wl_cnt; wi += 1u)
                    {
                        const uint32_t x = wl[wi];
                        if (sp->loop_hdr[x] == UINT32_MAX)
                        {
                            sp->loop_hdr[x] = h;
                        }
                        else
                        {
                            uint32_t c = sp->loop_hdr[x];
                            while (sp->parent_hdr[c] != UINT32_MAX && sp->parent_hdr[c] != h)
                            {
                                c = sp->parent_hdr[c];
                            }
                            if (c != h && sp->parent_hdr[c] == UINT32_MAX)
                            {
                                sp->parent_hdr[c] = h;
                            }
                        }
                    }
                }
                else
                {
                    irred = true;
                }
            }
        }
        if (found)
        {
            for (uint32_t k = 0u; k < blocks; k += 1u)
            {
                const uint32_t h = sp->loop_hdr[k];
                if (h != UINT32_MAX)
                {
                    const WfOptBlock* const blk = &g->blocks[k];
                    bool back_or_hdr = k == h;
                    bool has_exit = false;
                    for (uint32_t w = 0u; w < blk->succ_count; w += 1u)
                    {
                        const uint32_t t = g->succs[blk->succ_off + w];
                        back_or_hdr = back_or_hdr || t == h;
                        has_exit = has_exit || !wf_inl_block_in_loop(sp, t, h);
                    }
                    if (back_or_hdr && has_exit)
                    {
                        wf_inl_set(sp->hdr_exits, k, true);
                    }
                }
            }
            const uint32_t hwords = (blocks + 1u) / 2u;
            const uint32_t need = 2u * hwords + 2u * bbits + 1u;
            if (inl->mask_used + need <= (inl->mask_cap * 7u) / 8u)
            {
                uint64_t* const dst = inl->masks + inl->mask_used;
                f->loops = inl->mask_used;
                inl->mask_used += need;
                memcpy(dst, sp->loop_hdr, blocks * sizeof(uint32_t));
                memcpy(dst + hwords, sp->parent_hdr, blocks * sizeof(uint32_t));
                memcpy(dst + 2u * hwords, sp->is_header, bbits * sizeof(uint64_t));
                memcpy(dst + 2u * hwords + bbits, sp->hdr_exits, bbits * sizeof(uint64_t));
                dst[need - 1u] = 0u;
                wf_inl_bind_loops(sp, dst, blocks);
                inl->room_used = keep_mark;
            }
            else
            {
                inl->room_used = scratch_mark;
            }
        }
        else
        {
            inl->room_used = keep_mark;
        }
    }
    f->flags |= irred ? WF_INL_IRRED : 0u;
    return found;
}

// Allocates a new state for original block K in generation GEN.
BUSTER_WF_INL_UNROLL_INLINE
static uint32_t wf_inl_new_state(WfInlAhead* s, WfInlSpec* sp, uint32_t k, uint32_t gen)
{
    const uint32_t u = sp->state_count;
    sp->state_count += 1u;
    sp->state_block[u] = k;
    sp->state_gen[u] = gen;
    sp->state_next[u] = sp->block_first[k];
    sp->block_first[k] = u;
    sp->hdr_next[u] = UINT32_MAX;
    s->next[u] = BUSTER_WF_INL_STOP;
    sp->phi_from[u] = 0u;
    return u;
}

// Notes that live edge P -> DST exists and merges OUT into DST.
BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_flow_edge(WfInlAhead* s, WfInlSpec* sp, const WfOptFunc* g, uint32_t p, uint32_t dst, const uint64_t* known, const uint64_t* address, const uint64_t* values, bool fresh)
{
    const uint32_t dk = sp->state_block[dst];
    bool phi_fresh = fresh;
    if (g->blocks[dk].pred_count == 2u)
    {
        const uint8_t bit = sp->state_block[p] == g->preds[g->blocks[dk].pred_off] ? 1u : 2u;
        phi_fresh = phi_fresh || (sp->phi_from[dst] & bit) == 0u;
        sp->phi_from[dst] |= bit;
    }
    wf_inl_flow_spec(s, dst, known, address, values, phi_fresh);
}

// Collapses loop instance LID back to its first iteration state, abandoning iterations >= 1 and redirecting live back-edges to FIRST_STATE.
BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_collapse(WfInlAhead* s, WfInlSpec* sp, const WfOptFunc* g, uint32_t lid, const uint64_t* extra_known, const uint64_t* extra_addr, const uint64_t* extra_vals)
{
    WfInlLoopInst* const L = &sp->loops[lid];
    const uint32_t u0 = L->first_state;
    const bool already = L->merged;
    L->merged = true;
    sp->gen_next_hdr[L->first_gen] = u0;
    if (extra_known != NULL)
    {
        wf_inl_flow_spec(s, u0, extra_known, extra_addr, extra_vals, false);
    }
    if (!already && L->iters > 1u)
    {
        for (uint32_t v = sp->hdr_next[u0]; v != UINT32_MAX; v = sp->hdr_next[v])
        {
            if (wf_inl_has(s->reached, v))
            {
                wf_inl_flow_spec(s, u0, s->home_known + (size_t)v * s->words, s->home_address + (size_t)v * s->words, s->home_values + (size_t)v * s->lanes, false);
            }
        }
        for (uint32_t gi = L->first_gen + 1u; gi < sp->gen_count; gi += 1u)
        {
            uint32_t cur = gi;
            while (cur != 0u && sp->gen_loop[cur] != lid)
            {
                cur = sp->gen_parent[cur];
            }
            if (cur != 0u && cur != L->first_gen)
            {
                wf_inl_set(sp->gen_dead, gi, true);
            }
        }
        const WfOptBlock* const hblk = &g->blocks[L->hdr];
        for (uint32_t p = u0; p < sp->state_count; p += 1u)
        {
            if (wf_inl_has(sp->gen_dead, sp->state_gen[p]))
            {
                wf_inl_set(sp->dead, p, true);
                wf_inl_set(s->again, p, false);
            }
            else if (wf_inl_has(s->looked, p))
            {
                bool redirected = false;
                if (s->next[p] < BUSTER_WF_INL_STOP)
                {
                    const uint32_t dst = s->next[p];
                    if (wf_inl_has(sp->gen_dead, sp->state_gen[dst]) && sp->state_block[dst] == L->hdr)
                    {
                        s->next[p] = u0;
                        redirected = true;
                    }
                }
                else if (s->next[p] == BUSTER_WF_INL_WAYS)
                {
                    const uint32_t cnt = g->blocks[sp->state_block[p]].succ_count;
                    uint32_t* const pe = sp->edges + sp->edge_off[p];
                    for (uint32_t w = 0u; w < cnt; w += 1u)
                    {
                        if (pe[w] != UINT32_MAX && wf_inl_has(sp->gen_dead, sp->state_gen[pe[w]]) && sp->state_block[pe[w]] == L->hdr)
                        {
                            pe[w] = u0;
                            redirected = true;
                        }
                    }
                }
                if (redirected && hblk->pred_count == 2u)
                {
                    const uint8_t bit = sp->state_block[p] == g->preds[hblk->pred_off] ? 1u : 2u;
                    if ((sp->phi_from[u0] & bit) == 0u)
                    {
                        sp->phi_from[u0] |= bit;
                        wf_inl_set(s->again, u0, true);
                    }
                }
            }
        }
    }
}

// Resolves (or creates) the target state for an edge from state P to original block T with output home state OUT.
BUSTER_WF_INL_UNROLL_INLINE
static uint32_t wf_inl_resolve_target(WfInlAhead* s, WfInlSpec* sp, const WfOptFunc* g, uint32_t p, uint32_t t, const uint64_t* known, const uint64_t* address, const uint64_t* values)
{
    uint32_t dst = 0u;
    const uint32_t g_src = sp->state_gen[p];
    if (t == 0u)
    {
        dst = 0u;
    }
    else if (wf_inl_has(sp->is_header, t))
    {
        uint32_t cur = g_src;
        const uint32_t ph = sp->parent_hdr[t];
        while (cur != 0u && sp->gen_hdr[cur] != t && sp->gen_hdr[cur] != ph)
        {
            cur = sp->gen_parent[cur];
        }
        if (cur != 0u && sp->gen_hdr[cur] == t)
        {
            // Back-edge inside an active loop instance.
            const uint32_t lid = sp->gen_loop[cur];
            WfInlLoopInst* const L = &sp->loops[lid];
            if (L->merged)
            {
                dst = L->first_state;
            }
            else if (sp->gen_next_hdr[cur] != UINT32_MAX)
            {
                dst = sp->gen_next_hdr[cur];
            }
            else
            {
                uint32_t match = UINT32_MAX;
                for (uint32_t v = L->first_state; v != UINT32_MAX && match == UINT32_MAX; v = sp->hdr_next[v])
                {
                    if (wf_inl_has(s->reached, v) && wf_inl_subsumes_homes(s, v, known, address, values))
                    {
                        match = v;
                    }
                }
                const uint32_t max_hdrs = L->top_exit ? BUSTER_WF_INL_UNROLL_ITERS + 1u : BUSTER_WF_INL_UNROLL_ITERS;
                if (match != UINT32_MAX)
                {
                    sp->gen_next_hdr[cur] = match;
                    dst = match;
                }
                else if (L->iters < max_hdrs && L->kept_rows <= BUSTER_WF_INL_UNROLL_ROWS &&
                         L->raw_rows <= BUSTER_WF_INL_UNROLL_RAW && sp->state_count < sp->state_cap && sp->gen_count < sp->state_cap)
                {
                    const uint32_t g_new = sp->gen_count;
                    sp->gen_count += 1u;
                    sp->gen_hdr[g_new] = t;
                    sp->gen_parent[g_new] = L->parent_gen;
                    sp->gen_loop[g_new] = lid;
                    sp->gen_next_hdr[g_new] = UINT32_MAX;
                    const uint32_t v = wf_inl_new_state(s, sp, t, g_new);
                    sp->hdr_next[v] = sp->hdr_next[L->first_state];
                    sp->hdr_next[L->first_state] = v;
                    L->iters += 1u;
                    sp->gen_next_hdr[cur] = v;
                    dst = v;
                }
                else
                {
                    wf_inl_collapse(s, sp, g, lid, known, address, values);
                    dst = L->first_state;
                }
            }
        }
        else
        {
            // Entry into loop header T from outside T (parent_gen == cur).
            uint32_t found = UINT32_MAX;
            for (uint32_t lid = sp->block_loops[t]; lid != UINT32_MAX && found == UINT32_MAX; lid = sp->loops[lid].next_for_hdr)
            {
                if (sp->loops[lid].parent_gen == cur)
                {
                    found = lid;
                }
            }
            if (found != UINT32_MAX)
            {
                dst = sp->loops[found].first_state;
            }
            else if (sp->state_count < sp->state_cap && sp->gen_count < sp->state_cap && sp->loop_count < sp->state_cap)
            {
                const uint32_t lid = sp->loop_count;
                const uint32_t g_new = sp->gen_count;
                sp->loop_count += 1u;
                sp->gen_count += 1u;
                sp->gen_hdr[g_new] = t;
                sp->gen_parent[g_new] = cur;
                sp->gen_loop[g_new] = lid;
                sp->gen_next_hdr[g_new] = UINT32_MAX;
                bool self_loop = false;
                for (uint32_t w = 0u; w < g->blocks[t].succ_count; w += 1u)
                {
                    self_loop = self_loop || g->succs[g->blocks[t].succ_off + w] == t;
                }
                const uint32_t v = wf_inl_new_state(s, sp, t, g_new);
                sp->loops[lid] = (WfInlLoopInst){
                    .hdr = t,
                    .parent_gen = cur,
                    .first_state = v,
                    .first_gen = g_new,
                    .next_for_hdr = sp->block_loops[t],
                    .iters = 1u,
                    .kept_rows = 0u,
                    .raw_rows = 0u,
                    .merged = false,
                    .top_exit = !self_loop && wf_inl_has(sp->hdr_exits, t),
                };
                sp->block_loops[t] = lid;
                dst = v;
            }
            else
            {
                sp->overflow = true;
            }
        }
    }
    else
    {
        // Non-header block T: map to its enclosing loop's generation.
        const uint32_t ht = sp->loop_hdr[t];
        uint32_t cur = g_src;
        while (cur != 0u && sp->gen_hdr[cur] != ht)
        {
            cur = sp->gen_parent[cur];
        }
        uint32_t found = UINT32_MAX;
        for (uint32_t v = sp->block_first[t]; v != UINT32_MAX && found == UINT32_MAX; v = sp->state_next[v])
        {
            if (sp->state_gen[v] == cur)
            {
                found = v;
            }
        }
        if (found != UINT32_MAX)
        {
            dst = found;
        }
        else if (sp->state_count < sp->state_cap)
        {
            dst = wf_inl_new_state(s, sp, t, cur);
        }
        else
        {
            sp->overflow = true;
        }
    }
    return dst;
}

// Finds out what the rows of specialized state U are with its incoming homes, and updates/creates successor states.
BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_look_at_spec(WfInlBody* b, uint32_t u)
{
    WfInlAhead* const s = &b->ahead;
    WfInlSpec* const sp = s->spec;
    const WfOptFunc* const g = b->g;
    if (!wf_inl_has(sp->dead, u))
    {
        const uint32_t k = sp->state_block[u];
        const WfOptBlock* const block = &g->blocks[k];
        const uint32_t off = block->inst_off;
        const uint32_t end = off + block->inst_count - 1u;
        const uint64_t* const folds = b->masks + WF_INL_FOLDS * b->mask_words;
        const bool first = !wf_inl_has(s->looked, u);
        const bool blk_first = !wf_inl_has(sp->block_looked, k);
        bool shared = false;
        uint32_t known_cnt = 0u;
        sp->cur_off = off;
        sp->cur_end = end + 1u;
        const uint32_t cwords = (block->inst_count + 63u) / 64u;
        for (uint32_t w = 0u; w < cwords; w += 1u)
        {
            sp->cur_known[w] = 0u;
        }
        for (uint32_t i = wf_inl_next_bit(folds, off, end); i < end; i = wf_inl_next_bit(folds, i + 1u, end))
        {
            uint64_t value = 0u;
            bool address = false;
            bool partly = false;
            const bool known = wf_inl_row_value_spec(b, u, i, &value, &address, &partly);
            known_cnt += known ? 1u : 0u;
            wf_inl_set(sp->cur_known, i - off, known);
            wf_inl_set(sp->cur_address, i - off, address);
            sp->cur_values[i - off] = value;
            if (blk_first)
            {
                wf_inl_set(s->known, i, known);
                wf_inl_set(s->address, i, address);
                s->values[i] = value;
            }
            else if (wf_inl_has(s->known, i) && !(known && value == s->values[i] && address == wf_inl_has(s->address, i)))
            {
                wf_inl_set(s->known, i, false);
                shared = shared || wf_inl_has(b->masks + WF_INL_SHARED * b->mask_words, i);
            }
            if (partly)
            {
                wf_inl_set(b->todo, i, true);
            }
        }
        const uint32_t next_bb = wf_inl_follows_spec(b, u);
        const uint64_t* known = s->home_known + (size_t)u * s->words;
        const uint64_t* address = s->home_address + (size_t)u * s->words;
        const uint64_t* values = s->home_values + (size_t)u * s->lanes;
        if (block->hw_count != 0u && next_bb != BUSTER_WF_INL_STOP)
        {
            uint64_t* const out_known = s->out;
            uint64_t* const out_address = s->out + s->words;
            uint64_t* const out_values = s->out + 2u * s->words;
            wf_inl_copy_homes(s, out_known, out_address, out_values, known, address, values);
            for (uint32_t w = 0u; w < block->hw_count; w += 1u)
            {
                const WfOptHomeWrite write = g->home_writes[block->hw_off + w];
                uint64_t value = 0u;
                bool of_function = false;
                wf_inl_set(out_known, write.home, wf_inl_known_spec_inline(b, u, write.val, &value, &of_function));
                wf_inl_set(out_address, write.home, of_function);
                out_values[write.home] = value;
            }
            known = out_known;
            address = out_address;
            values = out_values;
        }
        sp->cur_end = 0u;
        wf_inl_set(s->looked, u, true);
        wf_inl_set(sp->block_looked, k, true);
        if (first && sp->state_gen[u] != 0u)
        {
            uint32_t call_w = 0u;
            for (uint32_t i = wf_inl_next_bit(b->masks, off, end); i < end; i = wf_inl_next_bit(b->masks, i + 1u, end))
            {
                const uint8_t op = g->insts[i].op;
                call_w += op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL ? BUSTER_WF_INL_UNROLL_CALL_WEIGHT : 0u;
            }
            const uint32_t raw = block->inst_count;
            const uint32_t kept = (raw > known_cnt ? raw - known_cnt : 0u) + call_w;
            for (uint32_t gi = sp->state_gen[u]; gi != 0u && !wf_inl_has(sp->dead, u); gi = sp->gen_parent[gi])
            {
                const uint32_t lid = sp->gen_loop[gi];
                WfInlLoopInst* const L = &sp->loops[lid];
                L->kept_rows += kept;
                L->raw_rows += raw;
                if (!L->merged && (L->kept_rows > BUSTER_WF_INL_UNROLL_ROWS || L->raw_rows > BUSTER_WF_INL_UNROLL_RAW))
                {
                    wf_inl_collapse(s, sp, g, lid, NULL, NULL, NULL);
                }
            }
        }
        const bool is_ways = first ? next_bb == BUSTER_WF_INL_WAYS
                                   : s->next[u] == BUSTER_WF_INL_WAYS || (s->next[u] < BUSTER_WF_INL_STOP && next_bb != sp->state_block[s->next[u]]);
        if (!wf_inl_has(sp->dead, u) && sp->state_gen[u] != 0u)
        {
            const uint32_t lid = sp->gen_loop[sp->state_gen[u]];
            const WfInlLoopInst* const L = &sp->loops[lid];
            const bool over_iter = !L->merged && k == L->hdr && L->iters > BUSTER_WF_INL_UNROLL_ITERS &&
                                   (is_ways || (next_bb < BUSTER_WF_INL_STOP && wf_inl_block_in_loop(sp, next_bb, k)));
            const bool unknown_exit = is_ways && wf_inl_has(sp->hdr_exits, k) && !L->merged;
            if (over_iter)
            {
                wf_inl_collapse(s, sp, g, lid, NULL, NULL, NULL);
            }
            else if (unknown_exit)
            {
                const bool at_hdr = k == L->hdr;
                wf_inl_collapse(s, sp, g, lid, at_hdr ? NULL : known, at_hdr ? NULL : address, at_hdr ? NULL : values);
            }
        }
        if (!wf_inl_has(sp->dead, u) && !wf_inl_has(s->again, u) && !sp->overflow)
        {
            if (is_ways)
            {
                if (first || s->next[u] != BUSTER_WF_INL_WAYS)
                {
                    const uint32_t v_old = !first && s->next[u] < BUSTER_WF_INL_STOP ? s->next[u] : UINT32_MAX;
                    if (sp->edge_used + block->succ_count > sp->edge_cap)
                    {
                        sp->overflow = true;
                    }
                    else
                    {
                        const uint32_t eoff = sp->edge_used;
                        sp->edge_off[u] = eoff;
                        sp->edge_used += block->succ_count;
                        for (uint32_t w = 0u; w < block->succ_count; w += 1u)
                        {
                            sp->edges[eoff + w] = UINT32_MAX;
                        }
                        s->next[u] = BUSTER_WF_INL_WAYS;
                        for (uint32_t w = 0u; w < block->succ_count && !sp->overflow && !wf_inl_has(sp->dead, u); w += 1u)
                        {
                            const uint32_t t = g->succs[block->succ_off + w];
                            const bool keep_old = v_old != UINT32_MAX && sp->state_block[v_old] == t && !wf_inl_has(sp->dead, v_old);
                            const uint32_t dst = keep_old ? v_old : wf_inl_resolve_target(s, sp, g, u, t, known, address, values);
                            sp->edges[eoff + w] = dst;
                            if (!sp->overflow && !wf_inl_has(sp->dead, u))
                            {
                                wf_inl_flow_edge(s, sp, g, u, dst, known, address, values, !keep_old);
                            }
                        }
                    }
                }
                else
                {
                    for (uint32_t w = 0u; w < block->succ_count && !sp->overflow && !wf_inl_has(sp->dead, u); w += 1u)
                    {
                        wf_inl_flow_edge(s, sp, g, u, sp->edges[sp->edge_off[u] + w], known, address, values, false);
                    }
                }
            }
            else if (next_bb < BUSTER_WF_INL_STOP)
            {
                if (first || wf_inl_has(sp->dead, s->next[u]))
                {
                    const uint32_t dst = wf_inl_resolve_target(s, sp, g, u, next_bb, known, address, values);
                    s->next[u] = dst;
                    if (!sp->overflow && !wf_inl_has(sp->dead, u))
                    {
                        wf_inl_flow_edge(s, sp, g, u, dst, known, address, values, true);
                    }
                }
                else
                {
                    wf_inl_flow_edge(s, sp, g, u, s->next[u], known, address, values, false);
                }
            }
            else
            {
                s->next[u] = BUSTER_WF_INL_STOP;
            }
        }
        if (shared)
        {
            uint32_t min_s = 0u;
            if (sp->state_gen[u] != 0u)
            {
                uint32_t gi = sp->state_gen[u];
                while (sp->gen_parent[gi] != 0u)
                {
                    gi = sp->gen_parent[gi];
                }
                min_s = sp->loops[sp->gen_loop[gi]].first_state;
            }
            const uint32_t sbits = (sp->state_count + 63u) / 64u;
            const uint32_t w0 = min_s / 64u;
            for (uint32_t w = w0; w < sbits; w += 1u)
            {
                const uint64_t mask = w == w0 ? (UINT64_MAX << (min_s & 63u)) : UINT64_MAX;
                s->again[w] |= s->reached[w] & ~sp->dead[w] & mask;
            }
        }
    }
}

// Returns true iff at least one reducible loop H widened inside H without having an iter-0 unknown exit on its own header/latch
// before any block widened (using the first-visit targets recorded in s->into[k]).
BUSTER_WF_INL_UNROLL_INLINE
static bool wf_inl_has_unroll_candidate(const WfInlSpec* sp, const WfInlAhead* s, uint32_t blocks, bool settled, bool irred)
{
    bool candidate = !settled;
    for (uint32_t k = candidate ? blocks : wf_inl_next_bit(s->looked, 0u, blocks); k < blocks && !candidate; k = k + 1u < blocks ? wf_inl_next_bit(s->looked, k + 1u, blocks) : blocks)
    {
        if (s->into[k] < BUSTER_WF_INL_STOP && s->next[k] == BUSTER_WF_INL_WAYS)
        {
            for (uint32_t h = sp->loop_hdr[k]; h != UINT32_MAX && !candidate; h = sp->parent_hdr[h])
            {
                bool blocked = false;
                if (!irred)
                {
                    for (uint32_t e = wf_inl_next_bit(sp->hdr_exits, 0u, blocks); e < blocks && !blocked; e = e + 1u < blocks ? wf_inl_next_bit(sp->hdr_exits, e + 1u, blocks) : blocks)
                    {
                        blocked = sp->loop_hdr[e] == h && wf_inl_has(s->looked, e) && s->into[e] == BUSTER_WF_INL_WAYS;
                    }
                }
                candidate = !blocked;
            }
        }
    }
    return candidate;
}

// Attempts loop-unrolling look-ahead for a body with back-edges whose 1-state-per-block pass widened a branch or did not settle.
// Returns true iff specialization settled and actually unrolled at least one live loop; otherwise restores *s and room_used in O(1).
BUSTER_WF_INL_UNROLL
static bool wf_inl_look_ahead_unroll(const WfB1FnCtx* fc, WfInlBody* b, uint32_t words, uint32_t lanes, bool settled)
{
    WfInline* const inl = &fc->mc->inl;
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const uint32_t blocks = g->block_count;
    const uint32_t stride = 2u * words + lanes;
    const WfInlAhead saved = *s;
    const uint32_t unroll_mark = inl->room_used;
    const size_t used_states = (size_t)blocks * stride;
    const size_t avail_states = BUSTER_WF_INL_STATES > used_states ? BUSTER_WF_INL_STATES - used_states : 0u;
    const uint32_t by_mem = (uint32_t)(avail_states / stride);
    bool keep = false;
    if (by_mem > blocks)
    {
        WfInlFn* const f = &inl->fns[b->fi];
        WfInlSpec tmp = { 0 };
        bool has_loops = false;
        if (f->loops != 0u)
        {
            wf_inl_bind_loops(&tmp, inl->masks + f->loops, blocks);
            has_loops = true;
        }
        else
        {
            has_loops = wf_inl_find_loops(inl, f, &tmp, g);
            if (!has_loops)
            {
                f->flags |= WF_INL_NO_UNROLL;
            }
        }
        const uint32_t bbits = (blocks + 63u) / 64u;
        if (has_loops && wf_inl_has_unroll_candidate(&tmp, s, blocks, settled, (f->flags & WF_INL_IRRED) != 0u))
        {
            WfInlSpec* const sp = (WfInlSpec*)wf_inl_alloc(inl, sizeof(WfInlSpec));
            memset(sp, 0, sizeof(*sp));
            sp->loop_hdr = tmp.loop_hdr;
            sp->parent_hdr = tmp.parent_hdr;
            sp->is_header = tmp.is_header;
            sp->hdr_exits = tmp.hdr_exits;
            uint32_t max_blk_insts = 0u;
            for (uint32_t k = 0u; k < blocks; k += 1u)
            {
                max_blk_insts = g->blocks[k].inst_count > max_blk_insts ? g->blocks[k].inst_count : max_blk_insts;
            }
            const uint32_t per_blk = 2u * BUSTER_WF_INL_UNROLL_ITERS;
            const uint32_t extra = blocks * per_blk < BUSTER_WF_INL_UNROLL_EXTRA ? blocks * per_blk : BUSTER_WF_INL_UNROLL_EXTRA;
            const uint32_t want = blocks + extra < BUSTER_WF_INL_BLOCKS ? blocks + extra : BUSTER_WF_INL_BLOCKS;
            uint32_t cap = by_mem < want ? by_mem : want;
            cap = cap < blocks ? blocks : cap;
            const uint32_t sbits = (cap + 63u) / 64u;
            const uint32_t cbits = (max_blk_insts + 63u) / 64u;
            const uint32_t edge_extra = extra * 4u + 64u < 4096u ? extra * 4u + 64u : 4096u;
            s->known = NULL;
            s->address = NULL;
            s->values = NULL;
            wf_inl_know_rows(inl, b);
            for (uint32_t a = 0u; a < g->param_count; a += 1u)
            {
                uint64_t value = 0u;
                bool address = false;
                if (wf_inl_argument(fc, b->map[a], &value, &address))
                {
                    wf_inl_set(s->known, a, true);
                    wf_inl_set(s->address, a, address);
                    s->values[a] = value;
                }
            }
            s->spec = sp;
            s->words = words;
            s->lanes = lanes;
            sp->state_cap = cap;
            sp->edge_cap = g->succ_count + edge_extra;
            s->reached = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
            s->again = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
            s->looked = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
            sp->dead = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
            sp->gen_dead = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
            sp->block_looked = (uint64_t*)wf_inl_alloc(inl, bbits * sizeof(uint64_t));
            sp->cur_known = (uint64_t*)wf_inl_alloc(inl, cbits * sizeof(uint64_t));
            sp->cur_address = (uint64_t*)wf_inl_alloc(inl, cbits * sizeof(uint64_t));
            sp->cur_values = (uint64_t*)wf_inl_alloc(inl, max_blk_insts * sizeof(uint64_t));
            sp->block_first = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
            sp->block_copies = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
            sp->block_loops = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
            s->out = (uint64_t*)wf_inl_alloc(inl, (size_t)stride * sizeof(uint64_t));
            s->next = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            s->into = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->state_block = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->state_gen = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->state_next = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->hdr_next = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->edge_off = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->phi_from = (uint8_t*)wf_inl_alloc(inl, cap * sizeof(uint8_t));
            sp->pred0_state = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->pred1_state = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->gen_hdr = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->gen_parent = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->gen_loop = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            sp->gen_next_hdr = (uint32_t*)wf_inl_alloc(inl, cap * sizeof(uint32_t));
            // Keep large partially-used tables at the tail so small loops stay hot in L1D.
            s->home_known = (uint64_t*)wf_inl_alloc(inl, (size_t)cap * words * sizeof(uint64_t));
            s->home_address = (uint64_t*)wf_inl_alloc(inl, (size_t)cap * words * sizeof(uint64_t));
            s->home_values = (uint64_t*)wf_inl_alloc(inl, (size_t)cap * lanes * sizeof(uint64_t));
            sp->edges = (uint32_t*)wf_inl_alloc(inl, sp->edge_cap * sizeof(uint32_t));
            sp->loops = (WfInlLoopInst*)wf_inl_alloc(inl, cap * sizeof(WfInlLoopInst));
            memset(s->reached, 0, sbits * sizeof(uint64_t));
            memset(s->again, 0, sbits * sizeof(uint64_t));
            memset(s->looked, 0, sbits * sizeof(uint64_t));
            memset(sp->dead, 0, sbits * sizeof(uint64_t));
            memset(sp->gen_dead, 0, sbits * sizeof(uint64_t));
            memset(sp->block_looked, 0, bbits * sizeof(uint64_t));
            wf_inl_fill(sp->block_first, blocks * sizeof(uint32_t), -1);
            wf_inl_fill(sp->block_loops, blocks * sizeof(uint32_t), -1);
            sp->gen_count = 1u;
            sp->gen_hdr[0] = UINT32_MAX;
            sp->gen_parent[0] = 0u;
            sp->gen_loop[0] = UINT32_MAX;
            sp->gen_next_hdr[0] = UINT32_MAX;
            (void)wf_inl_new_state(s, sp, 0u, 0u);
            memset(s->home_known, 0, words * sizeof(uint64_t));
            memset(s->home_address, 0, words * sizeof(uint64_t));
            wf_inl_set(s->reached, 0u, true);
            wf_inl_set(s->again, 0u, true);
            uint32_t left = 8u * cap + 64u;
            uint32_t u = 0u;
            while (u < sp->state_count && left != 0u && !sp->overflow)
            {
                wf_inl_set(s->again, u, false);
                wf_inl_look_at_spec(b, u);
                u = wf_inl_next_bit(s->again, 0u, sp->state_count);
                left -= 1u;
            }
            if (u == sp->state_count && !sp->overflow)
            {
                for (uint32_t lid = 0u; lid < sp->loop_count && !keep; lid += 1u)
                {
                    const WfInlLoopInst* const L = &sp->loops[lid];
                    keep = !L->merged && L->iters > 1u && !wf_inl_has(sp->dead, L->first_state);
                }
            }
        }
    }
    if (!keep)
    {
        *s = saved;
        inl->room_used = unroll_mark;
    }
    return keep;
}

// Finds out for B, whose map has the arguments, which states can run, and which rows and homes have one value. Loops with known trip
// counts in always_inline bodies unroll up to their budget; on overflow or slow convergence it retries without unrolling, then blind.
static void wf_inl_look_ahead(const WfB1FnCtx* fc, WfInlBody* b)
{
    WfInline* const inl = &fc->mc->inl;
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const uint32_t blocks = g->block_count;
    const uint32_t bits = (blocks + 63u) / 64u;
    const uint32_t words = (g->home_count + 63u) / 64u;
    const uint32_t lanes = (g->home_count + 7u) & ~UINT32_C(7);
    const bool follows = (size_t)blocks * (2u * words + lanes) <= BUSTER_WF_INL_STATES;
    s->reached = (uint64_t*)wf_inl_alloc(inl, bits * sizeof(uint64_t));
    s->again = (uint64_t*)wf_inl_alloc(inl, bits * sizeof(uint64_t));
    s->looked = (uint64_t*)wf_inl_alloc(inl, bits * sizeof(uint64_t));
    s->next = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
    s->into = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
    s->home_known = (uint64_t*)wf_inl_alloc(inl, follows ? (size_t)blocks * words * sizeof(uint64_t) : 0u);
    s->home_address = (uint64_t*)wf_inl_alloc(inl, follows ? (size_t)blocks * words * sizeof(uint64_t) : 0u);
    s->home_values = (uint64_t*)wf_inl_alloc(inl, follows ? (size_t)blocks * lanes * sizeof(uint64_t) : 0u);
    s->out = (uint64_t*)wf_inl_alloc(inl, (size_t)(2u * words + lanes) * sizeof(uint64_t));
    s->blind = false;
    bool settled = false;
    while (!settled)
    {
        s->words = follows && !s->blind ? words : 0u;
        s->lanes = follows && !s->blind ? lanes : 0u;
        memset(s->reached, 0, bits * sizeof(uint64_t));
        memset(s->again, 0, bits * sizeof(uint64_t));
        memset(s->looked, 0, bits * sizeof(uint64_t));
        wf_inl_know_rows(inl, b);
        for (uint32_t a = 0u; a < g->param_count && !s->blind; a += 1u)
        {
            uint64_t value = 0u;
            bool address = false;
            if (wf_inl_argument(fc, b->map[a], &value, &address))
            {
                wf_inl_set(s->known, a, true);
                wf_inl_set(s->address, a, address);
                s->values[a] = value;
            }
        }
        memset(s->home_known, 0, s->words * sizeof(uint64_t));
        memset(s->home_address, 0, s->words * sizeof(uint64_t));
        wf_inl_set(s->reached, 0u, true);
        wf_inl_set(s->again, 0u, true);
        // A block is looked at again when something changes. A body where that goes on for long is copied as if nothing were known.
        uint32_t left = s->blind ? UINT32_MAX : 8u * blocks + 64u;
        uint32_t k = 0u;
        bool widened = false;
        while (k < blocks && left != 0u)
        {
            wf_inl_set(s->again, k, false);
            wf_inl_look_at(b, k, &widened);
            k = wf_inl_next_bit(s->again, 0u, blocks);
            left -= 1u;
        }
        settled = k == blocks;
        if (BUSTER_UNLIKELY((widened || !settled) && !s->blind && s->words != 0u &&
                            (inl->fns[b->fi].flags & (WF_INL_ALWAYS | WF_INL_HAS_BACK | WF_INL_NO_UNROLL)) == (WF_INL_ALWAYS | WF_INL_HAS_BACK)))
        {
            if (wf_inl_look_ahead_unroll(fc, b, words, lanes, settled))
            {
                settled = true;
            }
        }
        s->blind = !settled;
    }
}

// ---------------------------------------------------------------------------
// The copy
// ---------------------------------------------------------------------------

// SIZE bytes of the frame, at a multiple of ALIGN, for B, the body on top of the stack: an object that an ended body has left, if one fits.
// Returns the address in the caller that the object lies *OFF bytes behind.
BUSTER_WF_OPT_B1_WARM
static uint32_t wf_inl_object(WfB1FnCtx* fc, const WfInlBody* b, uint32_t size, uint16_t align, uint32_t* off)
{
    WfInline* const inl = &fc->mc->inl;
    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0u; i < inl->left_count; i += 1u)
    {
        const WfInlObject* const o = &inl->left[i];
        const bool fits = o->size >= size && o->align >= align;
        found = fits && (found == UINT32_MAX || o->size < inl->left[found].size) ? i : found;
    }
    WfInlObject object = { .size = size, .align = align };
    if (found != UINT32_MAX)
    {
        object = inl->left[found];
        inl->left_count -= 1u;
        inl->left[found] = inl->left[inl->left_count];
    }
    else
    {
        object.row = wf_opt_ssa_emit_stack_off(fc->ssa, size, align, &object.off);
        inl->frame += (inl->fns[b->fi].flags & WF_INL_ALWAYS) == 0u ? size : 0u;
    }
    if (object.row != BUSTER_WF_IR_VAL_NONE && inl->used_count < BUSTER_WF_INL_KEPT)
    {
        inl->used[inl->used_count] = object;
        inl->used_count += 1u;
    }
    *off = object.off;
    return object.row;
}

// Forgets what the map of B has only for the block that the caller has left.
static inline void wf_inl_let_go(WfInlBody* b)
{
    for (uint32_t i = 0u; i < b->held_count; i += 1u)
    {
        b->map[b->held[i]] = BUSTER_WF_IR_VAL_NONE;
    }
    b->held_count = 0u;
}

// Re-evaluates the folding rows of a duplicated block K for state U and updates b->left_out / b->todo for [off, end).
BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_enter_state(WfInlBody* b, uint32_t u, uint32_t k)
{
    WfInlAhead* const s = &b->ahead;
    WfInlSpec* const sp = s->spec;
    if (sp->block_copies[k] <= 1u)
    {
        sp->cur_end = 0u;
    }
    else
    {
        const WfOptFunc* const g = b->g;
        const WfOptBlock* const block = &g->blocks[k];
        const uint32_t off = block->inst_off;
        const uint32_t end = off + block->inst_count - 1u;
        const uint64_t* const folds = b->masks + WF_INL_FOLDS * b->mask_words;
        const uint64_t* const constants = b->masks + WF_INL_CONSTANT * b->mask_words;
        const uint64_t* const pinned = b->masks + WF_INL_PINNED * b->mask_words;
        if (!b->whole)
        {
            wf_inl_let_go(b);
        }
        sp->cur_off = off;
        sp->cur_end = end + 1u;
        const uint32_t cwords = (block->inst_count + 63u) / 64u;
        for (uint32_t w = 0u; w < cwords; w += 1u)
        {
            sp->cur_known[w] = 0u;
        }
        if (off < end)
        {
            const uint32_t w0 = off / 64u;
            const uint32_t w1 = (end - 1u) / 64u;
            for (uint32_t w = w0; w <= w1; w += 1u)
            {
                const uint64_t lo = w == w0 ? (UINT64_MAX << (off & 63u)) : UINT64_MAX;
                const uint64_t hi = w == w1 ? (UINT64_MAX >> (63u - ((end - 1u) & 63u))) : UINT64_MAX;
                const uint64_t span = lo & hi;
                uint64_t cc = sp->cross_block != NULL ? (sp->cross_block[w] & s->known[w] & span) : 0u;
                b->left_out[w] = (b->left_out[w] & ~span) | cc;
                b->todo[w] = (b->todo[w] & ~span) | (sp->base_todo[w] & span & ~cc);
                while (cc != 0u)
                {
                    b->map[w * 64u + (uint32_t)_tzcnt_u64(cc)] = BUSTER_WF_IR_VAL_NONE;
                    cc = _blsr_u64(cc);
                }
            }
        }
        for (uint32_t i = wf_inl_next_bit(folds, off, end); i < end; i = wf_inl_next_bit(folds, i + 1u, end))
        {
            uint64_t value = 0u;
            bool address = false;
            bool partly = false;
            const bool known = wf_inl_row_value_spec(b, u, i, &value, &address, &partly);
            wf_inl_set(sp->cur_known, i - off, known);
            wf_inl_set(sp->cur_address, i - off, address);
            sp->cur_values[i - off] = value;
            if (known)
            {
                const bool cross = sp->cross_block != NULL && wf_inl_has(sp->cross_block, i);
                const bool leave = !wf_inl_has(pinned, i) && (!cross || wf_inl_has(s->known, i));
                if (leave)
                {
                    wf_inl_set(b->left_out, i, true);
                    wf_inl_set(b->todo, i, false);
                    b->map[i] = BUSTER_WF_IR_VAL_NONE;
                    if (i > off && (g->insts[i].op0 == i - 1u || g->insts[i].op1 == i - 1u) && wf_inl_has(constants, i - 1u) &&
                        !wf_inl_has(pinned, i - 1u) && !(sp->cross_block != NULL && wf_inl_has(sp->cross_block, i - 1u)))
                    {
                        wf_inl_set(b->left_out, i - 1u, true);
                        wf_inl_set(b->todo, i - 1u, false);
                        b->map[i - 1u] = BUSTER_WF_IR_VAL_NONE;
                    }
                }
                else
                {
                    wf_inl_set(b->left_out, i, false);
                    wf_inl_set(b->todo, i, true);
                }
            }
            else if (partly)
            {
                wf_inl_set(b->todo, i, true);
            }
        }
        if (sp->bring_mask != b->left_out && sp->row_vars_mask != NULL && off < end)
        {
            const uint32_t w0 = off / 64u;
            const uint32_t w1 = (end - 1u) / 64u;
            for (uint32_t w = w0; w <= w1; w += 1u)
            {
                sp->bring_mask[w] = b->left_out[w] | sp->row_vars_mask[w];
            }
        }
    }
}

// Goes on with block K of B (1-state-per-block mode), whose rows come next.
static void wf_inl_enter(WfInlBody* b, uint32_t k)
{
    const WfOptBlock* const block = &b->g->blocks[k];
    b->block = k;
    b->row = k == 0u ? b->g->param_count : block->inst_off;
    b->last = block->inst_off + block->inst_count - 1u;
    b->list = b->list != b->lists && b->list[-1].first >= b->row ? b->lists : b->list;
    while (b->list != b->lists_end && b->list->first < b->row)
    {
        b->list += 1u;
    }
}

// Goes on with specialized state U of B, whose rows come next.
BUSTER_WF_INL_UNROLL
static void wf_inl_enter_spec(WfInlBody* b, uint32_t u)
{
    WfInlSpec* const sp = b->ahead.spec;
    const uint32_t k = sp->state_block[u];
    const WfOptBlock* const block = &b->g->blocks[k];
    sp->cur_state = u;
    b->block = k;
    b->row = k == 0u ? b->g->param_count : block->inst_off;
    b->last = block->inst_off + block->inst_count - 1u;
    b->list = b->list != b->lists && b->list[-1].first >= b->row ? b->lists : b->list;
    while (b->list != b->lists_end && b->list->first < b->row)
    {
        b->list += 1u;
    }
    if (sp->unrolled)
    {
        wf_inl_enter_state(b, u, k);
    }
}

// Whether operand OP of B is a place in the frame that a block makes when it needs it (wf_inl_bring_operands).
static inline bool wf_inl_makes_place(const WfInlBody* b, uint32_t op)
{
    uint64_t value = 0u;
    bool address = false;
    const WfInlSpec* const sp = b->ahead.spec;
    const bool brought = !b->one && (op >= b->g->inst_count || (b->left_out != NULL && wf_inl_has(b->left_out, op)));
    const bool known = brought && (BUSTER_UNLIKELY(sp != NULL) ? wf_inl_known_spec(b, sp->cur_state, op, &value, &address) : wf_inl_known_plain(b, b->block, op, &value, &address));
    return known && address && (value & BUSTER_WF_INL_PLACE) != 0u;
}

// Records a cross-block use of OP (from outside block K's [OFF, END]) if OP was defined in a duplicated block.
static inline void wf_inl_mark_cross(uint64_t* cross, const uint64_t* dup_row, uint32_t n, uint32_t off, uint32_t end, uint32_t op)
{
    if (op < n && (op < off || op > end) && wf_inl_has(dup_row, op))
    {
        wf_inl_set(cross, op, true);
    }
}

// Plans cross-block SSA variables for duplicated blocks and duplicated/multi-predecessor PHI2s when state specialization ran.
// Returns true iff b->left_out must be retained for per-state masking.
BUSTER_WF_INL_UNROLL
static bool wf_inl_plan_spec_rows(WfB1FnCtx* fc, WfInlBody* b)
{
    WfInline* const inl = &fc->mc->inl;
    WfInlAhead* const s = &b->ahead;
    WfInlSpec* const sp = s->spec;
    const WfOptFunc* const g = b->g;
    const uint32_t n = g->inst_count;
    bool keep_left_out = false;
    if (sp->unrolled && wf_b1_ok(fc))
    {
        sp->base_todo = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
        sp->cross_block = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
        memset(sp->cross_block, 0, b->mask_words * sizeof(uint64_t));
        for (uint32_t w = 0u; w < b->mask_words; w += 1u)
        {
            sp->base_todo[w] = b->todo[w] | b->masks[w];
        }
        const uint32_t scratch_mark = inl->room_used;
        uint64_t* const dup_row = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
        memset(dup_row, 0, b->mask_words * sizeof(uint64_t));
        for (uint32_t k = 0u; k < g->block_count; k += 1u)
        {
            if (sp->block_copies[k] > 1u)
            {
                const WfOptBlock* const blk = &g->blocks[k];
                for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                {
                    wf_inl_set(dup_row, i, true);
                }
            }
        }
        for (uint32_t k = 0u; k < g->block_count; k += 1u)
        {
            if (sp->block_copies[k] != 0u)
            {
                const WfOptBlock* const blk = &g->blocks[k];
                const uint32_t off = blk->inst_off;
                const uint32_t end = off + blk->inst_count - 1u;
                for (uint32_t i = off; i <= end; i += 1u)
                {
                    const WfOptInst in = g->insts[i];
                    wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, in.op0);
                    if (i != end)
                    {
                        wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, in.op1);
                        wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, in.op2);
                    }
                    if (in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND || in.op == WF_IR_OP_SYSCALL)
                    {
                        const uint32_t aoff = wf_ir_aux_lo(g->aux[i].imm_u64);
                        const uint32_t acnt = wf_ir_aux_hi(g->aux[i].imm_u64);
                        for (uint32_t a = 0u; a < acnt; a += 1u)
                        {
                            wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, g->call_args[aoff + a]);
                        }
                    }
                }
                for (uint32_t w = 0u; w < blk->hw_count; w += 1u)
                {
                    wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, g->home_writes[blk->hw_off + w].val);
                }
            }
        }
        for (const WfInlList* list = b->lists; list != b->lists_end; list += 1u)
        {
            const uint32_t first = list->first;
            uint32_t lk = 0u;
            while (lk < g->block_count && !(first >= g->blocks[lk].inst_off && first < g->blocks[lk].inst_off + g->blocks[lk].inst_count))
            {
                lk += 1u;
            }
            if (lk < g->block_count && sp->block_copies[lk] != 0u)
            {
                const uint32_t off = g->blocks[lk].inst_off;
                const uint32_t end = off + g->blocks[lk].inst_count - 1u;
                const WfB1VecTy vector = wf_b1_vec_ty(fc, list->wty);
                wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, list->ptr);
                for (uint32_t l = 0u; l < vector.size / vector.lane; l += 1u)
                {
                    wf_inl_mark_cross(sp->cross_block, dup_row, n, off, end, inl->lanes[list->lanes + l]);
                }
            }
        }
        inl->room_used = scratch_mark;
        keep_left_out = true;
    }
    if (!b->whole && wf_b1_ok(fc))
    {
        bool any_row = false;
        bool any_phi = false;
        if (sp->cross_block != NULL)
        {
            for (uint32_t r = wf_inl_next_bit(sp->cross_block, 0u, n); r < n && wf_b1_ok(fc); r = wf_inl_next_bit(sp->cross_block, r + 1u, n))
            {
                if (wf_inl_has(s->known, r))
                {
                    wf_inl_set(b->left_out, r, true);
                    wf_inl_set(b->todo, r, false);
                }
                else
                {
                    if (sp->row_vars == NULL)
                    {
                        sp->row_vars = (uint32_t*)wf_inl_alloc(inl, n * sizeof(uint32_t));
                        sp->row_vars_mask = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
                        wf_inl_fill(sp->row_vars, n * sizeof(uint32_t), -1);
                        memset(sp->row_vars_mask, 0, b->mask_words * sizeof(uint64_t));
                    }
                    sp->row_vars[r] = wf_opt_ssa_decl_local(fc->ssa, g->insts[r].ty, false, false, 0u, 0u);
                    if (sp->row_vars[r] == UINT32_MAX)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
                    }
                    wf_inl_set(sp->row_vars_mask, r, true);
                    wf_inl_set(b->todo, r, true);
                    wf_inl_set(sp->base_todo, r, true);
                    wf_inl_set(b->left_out, r, false);
                    any_row = true;
                }
            }
        }
        for (uint32_t u = wf_inl_next_bit(s->reached, 0u, sp->state_count); u < sp->state_count && wf_b1_ok(fc); u = wf_inl_next_bit(s->reached, u + 1u, sp->state_count))
        {
            if ((sp->phi_from[u] & 3u) == 3u)
            {
                const uint32_t k = sp->state_block[u];
                const uint32_t p0 = sp->pred0_state[u];
                const uint32_t p1 = sp->pred1_state[u];
                const bool blk_need = sp->block_copies[k] > 1u || p0 == UINT32_MAX || p1 == UINT32_MAX ||
                                      sp->block_copies[sp->state_block[p0]] > 1u || sp->block_copies[sp->state_block[p1]] > 1u;
                const WfOptBlock* const blk = &g->blocks[k];
                const uint32_t end = blk->inst_off + blk->inst_count - 1u;
                for (uint32_t r = wf_inl_next_bit(b->masks, blk->inst_off, end); r < end && wf_b1_ok(fc); r = wf_inl_next_bit(b->masks, r + 1u, end))
                {
                    if (g->insts[r].op == WF_IR_OP_PHI2)
                    {
                        const WfOptInst in = g->insts[r];
                        const bool op_need = sp->cross_block != NULL && ((in.op0 < n && wf_inl_has(sp->cross_block, in.op0)) || (in.op1 < n && wf_inl_has(sp->cross_block, in.op1)));
                        if (blk_need || op_need)
                        {
                            if (sp->row_vars == NULL)
                            {
                                sp->row_vars = (uint32_t*)wf_inl_alloc(inl, n * sizeof(uint32_t));
                                wf_inl_fill(sp->row_vars, n * sizeof(uint32_t), -1);
                            }
                            if (sp->phi_vars_mask == NULL)
                            {
                                sp->phi_vars_mask = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
                                memset(sp->phi_vars_mask, 0, b->mask_words * sizeof(uint64_t));
                            }
                            if (sp->row_vars[r] == UINT32_MAX)
                            {
                                sp->row_vars[r] = wf_opt_ssa_decl_local(fc->ssa, in.ty, false, false, 0u, 0u);
                                if (sp->row_vars[r] == UINT32_MAX)
                                {
                                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
                                }
                            }
                            wf_inl_set(sp->phi_vars_mask, r, true);
                            any_phi = true;
                        }
                    }
                }
            }
        }
        if (!any_row)
        {
            sp->row_vars_mask = NULL;
        }
        if (!any_phi)
        {
            sp->phi_vars_mask = NULL;
        }
        if (!any_row && !any_phi)
        {
            sp->row_vars = NULL;
        }
        if (sp->row_vars_mask != NULL)
        {
            sp->bring_mask = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
            for (uint32_t w = 0u; w < b->mask_words; w += 1u)
            {
                sp->bring_mask[w] = b->left_out[w] | sp->row_vars_mask[w];
            }
        }
    }
    return keep_left_out;
}

// Plans which rows of B are left out for what is known of them, and gives its objects their places.
static inline __attribute__((always_inline)) void wf_inl_plan_rows_core(WfB1FnCtx* fc, WfInlBody* b, bool spec)
{
    WfInline* const inl = &fc->mc->inl;
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const uint32_t n = g->inst_count;
    const uint64_t* const constants = b->masks + WF_INL_CONSTANT * b->mask_words;
    const uint64_t* const objects = b->masks + WF_INL_OBJECT * b->mask_words;
    const uint64_t* const pinned = b->masks + WF_INL_PINNED * b->mask_words;
    b->left_out = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
    // A block that uses an object makes its address, which costs nothing there.
    for (uint32_t i = wf_inl_next_bit(objects, 0u, n); i < n && wf_b1_ok(fc); i = wf_inl_next_bit(objects, i + 1u, n))
    {
        const uint64_t imm = g->aux[i].imm_u64;
        uint32_t off = 0u;
        const uint32_t base = wf_inl_object(fc, b, wf_ir_aux_lo(imm), (uint16_t)wf_ir_aux_hi(imm), &off);
        s->values[i] = BUSTER_WF_INL_PLACE | (uint64_t)base << 32 | off;
        if (base == BUSTER_WF_IR_VAL_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's objects");
        }
    }
    // Rows with one value: something that needs one gets a constant there. But a phi's operands must be in the blocks before.
    uint64_t any = 0u;
    for (uint32_t w = 0u; w < b->mask_words; w += 1u)
    {
        const uint64_t found = s->known[w] & ~constants[w];
        b->left_out[w] = found & ~pinned[w];
        any |= b->left_out[w];
    }
    for (uint32_t i = any != 0u ? wf_inl_next_bit(b->left_out, 1u, n) : n; i < n; i = wf_inl_next_bit(b->left_out, i + 1u, n))
    {
        // B1 has made a constant just for the operation behind it.
        const bool own = (g->insts[i].op0 == i - 1u || g->insts[i].op1 == i - 1u) && wf_inl_has(constants, i - 1u) && !wf_inl_has(pinned, i - 1u);
        wf_inl_set(b->left_out, i - 1u, own || wf_inl_has(b->left_out, i - 1u));
    }
    for (uint32_t w = 0u; w < b->mask_words; w += 1u)
    {
        b->todo[w] = (b->todo[w] | (s->known[w] & ~constants[w])) & ~b->left_out[w];
    }
    if (spec && wf_b1_ok(fc))
    {
        any |= wf_inl_plan_spec_rows(fc, b) ? 1u : 0u;
        b->left_out = any != 0u ? b->left_out : NULL;
        if (s->spec->bring_mask == NULL)
        {
            s->spec->bring_mask = b->left_out;
        }
    }
    else
    {
        b->left_out = any != 0u ? b->left_out : NULL;
    }
}

static void wf_inl_plan_rows(WfB1FnCtx* fc, WfInlBody* b)
{
    wf_inl_plan_rows_core(fc, b, false);
}

// Records incoming edge U -> DST in wf_inl_plan_spec_ways (updates into[], phi_from[], pred0_state[], pred1_state[]).
static inline void wf_inl_plan_spec_edge(WfInlAhead* s, WfInlSpec* sp, const WfOptFunc* g, uint32_t u, uint32_t dst)
{
    s->into[dst] += 1u;
    const uint32_t uk = sp->state_block[u];
    const uint32_t dk = sp->state_block[dst];
    if (g->blocks[dk].pred_count == 2u)
    {
        if (uk == g->preds[g->blocks[dk].pred_off])
        {
            sp->pred0_state[dst] = (sp->phi_from[dst] & 1u) == 0u ? u : UINT32_MAX;
            sp->phi_from[dst] |= 1u;
        }
        else
        {
            sp->pred1_state[dst] = (sp->phi_from[dst] & 2u) == 0u ? u : UINT32_MAX;
            sp->phi_from[dst] |= 2u;
        }
    }
}

// Computes exact reachability, RPO, incoming counts, and joined chains for state-specialized body B.
BUSTER_WF_INL_UNROLL
static void wf_inl_plan_spec_ways(WfInline* inl, WfInlBody* b)
{
    WfInlAhead* const s = &b->ahead;
    WfInlSpec* const sp = s->spec;
    const WfOptFunc* const g = b->g;
    const uint32_t states = sp->state_count;
    const uint32_t sbits = (states + 63u) / 64u;
    const uint32_t words = (g->home_count + 63u) / 64u;
    uint64_t* const written = (uint64_t*)(void*)b->held;
    uint32_t returns = 0u;
    uint32_t returning = 0u;
    b->often = (uint64_t*)wf_inl_alloc(inl, words * sizeof(uint64_t));
    b->joined = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
    sp->rpo = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    const uint32_t scratch_mark = inl->room_used;
    uint32_t* const stk_s = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    uint32_t* const stk_e = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    uint32_t* const post = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    memset(s->reached, 0, sbits * sizeof(uint64_t));
    memset(sp->block_copies, 0, g->block_count * sizeof(uint32_t));
    memset(sp->phi_from, 0, states * sizeof(uint8_t));
    wf_inl_fill(sp->pred0_state, states * sizeof(uint32_t), -1);
    wf_inl_fill(sp->pred1_state, states * sizeof(uint32_t), -1);
    uint32_t top = 1u;
    uint32_t post_cnt = 0u;
    stk_s[0] = 0u;
    stk_e[0] = 0u;
    wf_inl_set(s->reached, 0u, true);
    sp->block_copies[0] = 1u;
    while (top != 0u)
    {
        const uint32_t u = stk_s[top - 1u];
        const uint32_t e = stk_e[top - 1u];
        const uint32_t next = s->next[u];
        const uint32_t cnt = next == BUSTER_WF_INL_WAYS ? g->blocks[sp->state_block[u]].succ_count : next == BUSTER_WF_INL_STOP ? 0u : 1u;
        if (e < cnt)
        {
            stk_e[top - 1u] = e + 1u;
            const uint32_t v = next == BUSTER_WF_INL_WAYS ? sp->edges[sp->edge_off[u] + e] : next;
            if (!wf_inl_has(s->reached, v))
            {
                wf_inl_set(s->reached, v, true);
                sp->block_copies[sp->state_block[v]] += 1u;
                stk_s[top] = v;
                stk_e[top] = 0u;
                top += 1u;
            }
        }
        else
        {
            post[post_cnt] = u;
            post_cnt += 1u;
            top -= 1u;
        }
    }
    for (uint32_t i = 0u; i < post_cnt; i += 1u)
    {
        sp->rpo[i] = post[post_cnt - 1u - i];
    }
    sp->rpo_count = post_cnt;
    inl->room_used = scratch_mark;
    sp->unrolled = false;
    for (uint32_t k = 0u; k < g->block_count && !sp->unrolled; k += 1u)
    {
        sp->unrolled = sp->block_copies[k] > 1u;
    }
    memset(s->into, 0, states * sizeof(uint32_t));
    memset(written, 0, words * sizeof(uint64_t));
    memset(b->often, 0, words * sizeof(uint64_t));
    memset(b->joined, 0, sbits * sizeof(uint64_t));
    s->into[0] = 1u;
    for (uint32_t u = 0u; u < states; u = wf_inl_next_bit(s->reached, u + 1u, states))
    {
        const uint32_t k = sp->state_block[u];
        const WfOptBlock* const block = &g->blocks[k];
        const uint32_t next = s->next[u];
        const bool stops = next == BUSTER_WF_INL_STOP && g->insts[block->inst_off + block->inst_count - 1u].op == WF_IR_OP_RET;
        for (uint32_t w = 0u; w < block->succ_count && next == BUSTER_WF_INL_WAYS; w += 1u)
        {
            wf_inl_plan_spec_edge(s, sp, g, u, sp->edges[sp->edge_off[u] + w]);
        }
        for (uint32_t w = 0u; w < block->hw_count; w += 1u)
        {
            const uint32_t h = g->home_writes[block->hw_off + w].home;
            wf_inl_set(b->often, h, wf_inl_has(written, h));
            wf_inl_set(written, h, true);
        }
        if (next < BUSTER_WF_INL_STOP)
        {
            wf_inl_plan_spec_edge(s, sp, g, u, next);
        }
        returns += stops ? 1u : 0u;
        returning = stops ? u : returning;
    }
    for (uint32_t u = 0u; u < states; u = wf_inl_next_bit(s->reached, u + 1u, states))
    {
        const uint32_t next = s->next[u];
        if (next < BUSTER_WF_INL_STOP && s->into[next] == 1u)
        {
            wf_inl_set(b->joined, next, true);
            b->starts[next] = u;
        }
    }
    b->returning = returns == 1u ? returning : UINT32_MAX;
    b->tail = b->returning;
    while (b->tail != UINT32_MAX && wf_inl_has(b->joined, b->tail))
    {
        b->tail = b->starts[b->tail];
    }
    for (uint32_t w = 0u; w < sbits; w += 1u)
    {
        b->heads[w] = s->reached[w] & ~b->joined[w];
    }
    wf_inl_set(b->heads, 0u, false);
    uint32_t keep = 0u;
    for (uint32_t i = 0u; i < sp->rpo_count; i += 1u)
    {
        const uint32_t u = sp->rpo[i];
        if (wf_inl_has(b->heads, u) && u != b->tail)
        {
            sp->rpo[keep] = u;
            keep += 1u;
        }
    }
    sp->rpo_count = keep;
    sp->rpo_at = 0u;
}

// Which ways are left between the blocks of B.
static void wf_inl_plan_ways(WfInline* inl, WfInlBody* b)
{
    WfInlAhead* const s = &b->ahead;
    const WfOptFunc* const g = b->g;
    const uint32_t blocks = g->block_count;
    const uint32_t bbits = (blocks + 63u) / 64u;
    const uint32_t words = (g->home_count + 63u) / 64u;
    uint64_t* const written = (uint64_t*)(void*)b->held; // for now, the homes that are written
    uint32_t returns = 0u;
    uint32_t returning = 0u;
    b->often = (uint64_t*)wf_inl_alloc(inl, words * sizeof(uint64_t));
    b->joined = (uint64_t*)wf_inl_alloc(inl, bbits * sizeof(uint64_t));
    memset(s->into, 0, blocks * sizeof(uint32_t));
    memset(written, 0, words * sizeof(uint64_t));
    memset(b->often, 0, words * sizeof(uint64_t));
    memset(b->joined, 0, bbits * sizeof(uint64_t));
    s->into[0] = 1u;
    for (uint32_t k = 0u; k < blocks; k = wf_inl_next_bit(s->reached, k + 1u, blocks))
    {
        const WfOptBlock* const block = &g->blocks[k];
        const uint32_t next = s->next[k];
        const bool stops = next == BUSTER_WF_INL_STOP && g->insts[block->inst_off + block->inst_count - 1u].op == WF_IR_OP_RET;
        for (uint32_t w = 0u; w < block->succ_count && next == BUSTER_WF_INL_WAYS; w += 1u)
        {
            s->into[g->succs[block->succ_off + w]] += 1u;
        }
        for (uint32_t w = 0u; w < block->hw_count; w += 1u)
        {
            const uint32_t h = g->home_writes[block->hw_off + w].home;
            wf_inl_set(b->often, h, wf_inl_has(written, h));
            wf_inl_set(written, h, true);
        }
        s->into[next < BUSTER_WF_INL_STOP ? next : 0u] += next < BUSTER_WF_INL_STOP ? 1u : 0u;
        returns += stops ? 1u : 0u;
        returning = stops ? k : returning;
    }
    for (uint32_t k = 0u; k < blocks; k = wf_inl_next_bit(s->reached, k + 1u, blocks))
    {
        const uint32_t next = s->next[k];
        if (next < BUSTER_WF_INL_STOP && s->into[next] == 1u)
        {
            wf_inl_set(b->joined, next, true);
            b->starts[next] = k; // for now, the one before
        }
    }
    b->returning = returns == 1u ? returning : UINT32_MAX;
    b->tail = b->returning;
    while (b->tail != UINT32_MAX && wf_inl_has(b->joined, b->tail))
    {
        b->tail = b->starts[b->tail];
    }
    for (uint32_t w = 0u; w < bbits; w += 1u)
    {
        b->heads[w] = s->reached[w] & ~b->joined[w];
    }
    wf_inl_set(b->heads, 0u, false);
}

// Plans the copy of a body of several blocks from what is known, or, if it is PLAIN, without knowing anything: which rows are left out, which
// blocks go on where another one ends, and in which order the others come. The block that returns comes last if it is the only one, so that
// the caller goes on behind it.
static void wf_inl_plan(WfB1FnCtx* fc, WfInlBody* b, bool plain)
{
    WfInline* const inl = &fc->mc->inl;
    WfInlAhead* const s = &b->ahead;
    const WfInlFn* const f = &inl->fns[b->fi];
    const WfOptFunc* const g = b->g;
    const uint32_t blocks = g->block_count;
    const uint32_t bbits = (blocks + 63u) / 64u;
    const uint32_t homes = g->home_count;
    b->homes = (uint32_t*)wf_inl_alloc(inl, homes * sizeof(uint32_t));
    b->writes = (uint32_t*)wf_inl_alloc(inl, homes * sizeof(uint32_t));
    b->held = (uint32_t*)wf_inl_alloc(inl, ((size_t)homes + g->inst_count) * sizeof(uint32_t));
    b->heads = (uint64_t*)wf_inl_alloc(inl, bbits * sizeof(uint64_t));
    b->starts = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
    b->ends = (uint32_t*)wf_inl_alloc(inl, blocks * sizeof(uint32_t));
    wf_inl_fill(b->homes, homes * sizeof(uint32_t), -1);
    const bool objects = f->objects > (g->ret_ty == WF_IR_TY_AGG ? 1u : 0u);
    if (plain)
    {
        // The function's own notes: its constants are known, whose values are in the rows themselves.
        uint64_t* const masks = inl->masks + f->masks;
        uint64_t* const ways = masks + WF_INL_MASKS * b->mask_words;
        if (objects)
        {
            wf_inl_know_rows(inl, b);
        }
        s->known = objects ? s->known : masks + WF_INL_CONSTANT * b->mask_words;
        s->address = objects ? s->address : masks + WF_INL_ADDRESS * b->mask_words;
        s->next = (uint32_t*)(void*)ways;
        b->joined = ways + (blocks + 1u) / 2u;
        b->often = b->joined + 2u * bbits;
        for (uint32_t w = 0u; w < bbits; w += 1u)
        {
            b->heads[w] = b->joined[bbits + w];
        }
        b->returning = f->returning;
        b->tail = f->tail;
    }
    else
    {
        wf_inl_plan_ways(inl, b);
    }
    b->whole = b->tail == 0u;
    if (!plain || objects)
    {
        wf_inl_plan_rows(fc, b);
    }
    b->first = true;
    b->held_count = 0u;
    for (uint32_t a = 0u; a < g->param_count && !plain; a += 1u)
    {
        b->map[a] = wf_inl_makes_place(b, a) ? BUSTER_WF_IR_VAL_NONE : b->map[a];
    }
}

// Plans the copy of a state-specialized body of several blocks.
BUSTER_WF_INL_UNROLL
static void wf_inl_plan_spec(WfB1FnCtx* fc, WfInlBody* b)
{
    WfInline* const inl = &fc->mc->inl;
    const WfOptFunc* const g = b->g;
    const uint32_t states = b->ahead.spec->state_count;
    const uint32_t sbits = (states + 63u) / 64u;
    const uint32_t homes = g->home_count;
    b->homes = (uint32_t*)wf_inl_alloc(inl, homes * sizeof(uint32_t));
    b->writes = (uint32_t*)wf_inl_alloc(inl, homes * sizeof(uint32_t));
    b->held = (uint32_t*)wf_inl_alloc(inl, ((size_t)homes + g->inst_count) * sizeof(uint32_t));
    b->heads = (uint64_t*)wf_inl_alloc(inl, sbits * sizeof(uint64_t));
    b->starts = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    b->ends = (uint32_t*)wf_inl_alloc(inl, states * sizeof(uint32_t));
    wf_inl_fill(b->homes, homes * sizeof(uint32_t), -1);
    wf_inl_plan_spec_ways(inl, b);
    b->whole = b->tail == 0u;
    wf_inl_plan_rows_core(fc, b, true);
    b->first = true;
    b->held_count = 0u;
    for (uint32_t a = 0u; a < g->param_count; a += 1u)
    {
        b->map[a] = wf_inl_makes_place(b, a) ? BUSTER_WF_IR_VAL_NONE : b->map[a];
    }
}

// The row of the caller, or the read of a variable, that has operand OP of B: a constant that wasn't copied, a place in the frame, which
// costs nothing where it is made in the block that uses it, or a home.
static inline __attribute__((always_inline)) uint32_t wf_inl_bring_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t op, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t n = b->g->inst_count;
    uint64_t value = 0u;
    bool address = false;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const WfInlSpec* const sp = spec ? b->ahead.spec : NULL;
    const bool known = !b->one && (spec ? wf_inl_known_spec_inline(b, sp->cur_state, op, &value, &address) : wf_inl_known_plain(b, b->block, op, &value, &address));
    if (known && address && (value & BUSTER_WF_INL_PLACE) != 0u)
    {
        const uint32_t base = (uint32_t)((value & ~(BUSTER_WF_INL_PLACE | BUSTER_WF_INL_OWN)) >> 32);
        const uint64_t at = (value & BUSTER_WF_INL_OWN) != 0u ? b->ahead.values[base] : (uint64_t)base << 32;
        id = wf_b1_emit_ptradd_const(fc, (uint32_t)(at >> 32) & ~(uint32_t)(BUSTER_WF_INL_PLACE >> 32), (int64_t)(int32_t)(uint32_t)value + (int64_t)(uint32_t)at);
    }
    else if (known)
    {
        const uint8_t ty = wf_inl_type(b->g, op);
        const uint8_t as = ty == WF_IR_TY_PTR ? WF_IR_TY_I64 : ty;
        id = address ? wf_b1_emit_imm(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, value)
                     : wf_b1_emit_imm(fc, WF_IR_OP_ICONST, as, ty == WF_IR_TY_I1 ? value : (uint64_t)wf_b1_sext(value, wf_inl_bits[ty]));
        id = address || as == ty ? id : wf_b1_emit_checked(fc, WF_IR_OP_INTTOPTR, ty, 0u, id, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    }
    else if (spec && sp->row_vars != NULL && op < n && sp->row_vars[op] != UINT32_MAX)
    {
        id = wf_opt_ssa_read_var(ssa, sp->row_vars[op], 0u, 0u);
    }
    else if (b->params != NULL && op < b->g->param_count && b->params[op] != UINT32_MAX)
    {
        id = wf_opt_ssa_read_var(ssa, b->params[op], 0u, 0u);
    }
    else if (op >= n)
    {
        uint32_t* const var = &b->homes[op - n];
        *var = *var == UINT32_MAX ? wf_opt_ssa_decl_local(ssa, b->g->home_tys[op - n], false, false, 0u, 0u) : *var;
        id = *var != UINT32_MAX ? wf_opt_ssa_read_var(ssa, *var, 0u, 0u) : id;
    }
    if (id == BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
    }
    return id;
}

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_inl_bring(WfB1FnCtx* fc, WfInlBody* b, uint32_t op)
{
    return wf_inl_bring_core(fc, b, op, false);
}

BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_bring_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t op)
{
    return wf_inl_bring_core(fc, b, op, true);
}

// What operand OP of B is in the caller. What the caller's current block doesn't have yet is brought there.
static inline uint32_t wf_inl_value(WfB1FnCtx* fc, WfInlBody* b, uint32_t op)
{
    uint32_t id = op;
    if (op != BUSTER_WF_IR_VAL_NONE)
    {
        id = b->map[op];
        if (BUSTER_UNLIKELY(id == BUSTER_WF_IR_VAL_NONE))
        {
            id = wf_inl_bring(fc, b, op);
            b->map[op] = id;
            if (!b->whole)
            {
                b->held[b->held_count] = op;
                b->held_count += 1u;
            }
        }
    }
    return id;
}

BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_value_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t op)
{
    uint32_t id = op;
    if (op != BUSTER_WF_IR_VAL_NONE)
    {
        id = b->map[op];
        if (BUSTER_UNLIKELY(id == BUSTER_WF_IR_VAL_NONE))
        {
            id = wf_inl_bring_spec(fc, b, op);
            b->map[op] = id;
            if (!b->whole)
            {
                b->held[b->held_count] = op;
                b->held_count += 1u;
            }
        }
    }
    return id;
}

static inline __attribute__((always_inline)) uint32_t wf_inl_value_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t op, bool spec)
{
    return spec ? wf_inl_value_spec(fc, b, op) : wf_inl_value(fc, b, op);
}

// The caller's current block is about to end inside the body on top of the stack, which has DEPTH others below. What waits for the call's
// end, the arguments, and what the bodies below have there are read in this block and used in others.
static inline __attribute__((always_inline)) void wf_inl_begin_blocks_core(WfB1FnCtx* fc, uint32_t depth, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInlBody* const bodies = fc->mc->inl.bodies;
    WfInlBody* const b = &bodies[depth];
    WfB1SinkCtx* const sink = (WfB1SinkCtx*)fc->opt->b1_sink;
    const uint32_t level = sink->expr_depth;
    wf_sink_freeze_all_live(sink, ssa, level != 0u ? sink->vstk_sb[level - 1u] : 0u, level != 0u ? sink->vstk_vsp[level - 1u] : 0u);
    for (uint32_t d = 0u; d < depth; d += 1u)
    {
        WfInlBody* const below = &bodies[d];
        const uint32_t count = below->g->inst_count + below->g->home_count;
        for (uint32_t i = 0u; i < count && below->whole; i += 1u)
        {
            below->map[i] = wf_inl_makes_place(below, i) ? BUSTER_WF_IR_VAL_NONE : wf_opt_ssa_freeze_read(ssa, below->map[i]);
        }
        if (!below->whole)
        {
            wf_inl_let_go(below);
        }
    }
    // A variable that is passed keeps its value until the body ends, so each block can read it.
    const uint32_t params = b->g->param_count;
    b->params = (uint32_t*)wf_inl_alloc(&fc->mc->inl, params * sizeof(uint32_t));
    bool vary = false;
    for (uint32_t i = 0u; i < params; i += 1u)
    {
        const uint32_t var = wf_opt_ssa_var_of(ssa, b->map[i]);
        b->params[i] = var;
        b->map[i] = var == UINT32_MAX ? wf_opt_ssa_freeze_read(ssa, b->map[i]) : b->map[i];
        b->held[b->held_count] = i;
        b->held_count += var != UINT32_MAX ? 1u : 0u;
        vary = vary || var != UINT32_MAX;
    }
    b->params = vary ? b->params : NULL;
    const uint32_t states = spec ? b->ahead.spec->state_count : b->g->block_count;
    bool ok = true;
    b->starts[0] = ssa->cur_bb;
    for (uint32_t u = wf_inl_next_bit(b->heads, 0u, states); u < states && ok; u = wf_inl_next_bit(b->heads, u + 1u, states))
    {
        b->starts[u] = wf_opt_ssa_new_block(ssa);
        ok = b->starts[u] != BUSTER_WF_IR_BB_NONE;
    }
    if (ok && b->tail == UINT32_MAX)
    {
        b->exit = wf_opt_ssa_new_block(ssa);
        ok = b->exit != BUSTER_WF_IR_BB_NONE;
    }
    else if (ok)
    {
        wf_inl_set(b->heads, b->tail, false);
    }
    if (!ok)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's blocks");
    }
}

BUSTER_WF_OPT_B1_WARM
static void wf_inl_begin_blocks(WfB1FnCtx* fc, uint32_t depth)
{
    wf_inl_begin_blocks_core(fc, depth, false);
}

BUSTER_WF_INL_UNROLL
static void wf_inl_begin_blocks_spec(WfB1FnCtx* fc, uint32_t depth)
{
    wf_inl_begin_blocks_core(fc, depth, true);
}

// Which of the N rows from I on, of which LEFT belong to the run, are copied: a bit for each.
static inline uint32_t wf_inl_keeps(const WfInlBody* b, uint32_t i, uint32_t left, uint32_t n)
{
    uint32_t keeps = (UINT32_C(1) << (left < n ? left : n)) - 1u;
    if (b->left_out != NULL)
    {
        uint32_t out;
        memcpy(&out, (const uint8_t*)b->left_out + i / 8u, sizeof(out));
        keeps &= ~(out >> (i % 8u));
    }
    return keeps;
}

// Brings what the rows [FROM, FROM + COUNT) of B use and the caller's current block doesn't have yet.
static inline __attribute__((always_inline)) void wf_inl_bring_operands_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t from, uint32_t count, bool spec)
{
    const WfOptFunc* const g = b->g;
    const uint64_t* const mask = spec ? b->ahead.spec->bring_mask : b->left_out;
    const __m512i none = _mm512_set1_epi32(-1);
    const __m512i first_home = _mm512_set1_epi32((int)g->inst_count);
    const __m512i first_row = _mm512_set1_epi32((int)(b->params != NULL ? g->param_count : 0u));
    for (uint32_t i = 0u; i < count; i += 4u)
    {
        // Lanes 1 to 3 of a row are its operands. The rows behind the last may be of another function.
        const __mmask16 rows = (__mmask16)(_pdep_u32(wf_inl_keeps(b, from + i, count - i, 4u), 0x1111u) * 0xEu);
        const __m512i in = _mm512_loadu_si512((const void*)(g->insts + from + i));
        const __mmask16 operands = _mm512_mask_cmpneq_epi32_mask(rows, in, none);
        const __mmask16 homes = _mm512_mask_cmpge_epu32_mask(operands, in, first_home);
        uint32_t needs = homes | _mm512_mask_cmplt_epu32_mask(operands, in, first_row);
        if (mask != NULL)
        {
            const __mmask16 of_rows = (__mmask16)(operands & ~homes);
            const __m512i words = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), of_rows, _mm512_srli_epi32(in, 5), (const void*)mask, 4);
            needs |= _mm512_mask_test_epi32_mask(of_rows, words, _mm512_sllv_epi32(_mm512_set1_epi32(1), _mm512_and_si512(in, _mm512_set1_epi32(31))));
        }
        while (needs != 0u)
        {
            (void)wf_inl_value_core(fc, b, ((const uint32_t*)(const void*)(g->insts + from + i))[_tzcnt_u32(needs)], spec);
            needs = _blsr_u32(needs);
        }
    }
}

// Copies the rows [FROM, TO) of B behind the caller's last row, but for those that are left out.
static inline __attribute__((always_inline)) void wf_inl_copy_plain_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t from, uint32_t to, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptFunc* const g = b->g;
    uint32_t* const map = b->map;
    const uint32_t count = to - from;
    const uint64_t* const mask = spec ? b->ahead.spec->bring_mask : b->left_out;
    if (!b->one && (g->home_count != 0u || mask != NULL || b->params != NULL))
    {
        wf_inl_bring_operands_core(fc, b, from, count, spec);
    }
    const uint32_t begin = ssa->draft_count;
    if (begin + count + 4u > ssa->draft_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body");
    }
    else
    {
        const __m512i steps = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        const __m512i none = _mm512_set1_epi32(-1);
        uint32_t at = begin;
        for (uint32_t i = 0u; i < count; i += 16u)
        {
            const uint32_t keeps = wf_inl_keeps(b, from + i, count - i, 16u);
            const __m512i places = _mm512_add_epi32(_mm512_set1_epi32((int)at), _mm512_maskz_expand_epi32((__mmask16)keeps, steps));
            _mm512_mask_storeu_epi32((void*)(map + from + i), (__mmask16)keeps, places);
            at += _mm_popcnt_u32(keeps);
        }
        at = begin;
        for (uint32_t i = 0u; i < count; i += 4u)
        {
            const uint32_t keeps = wf_inl_keeps(b, from + i, count - i, 4u);
            const __mmask16 rows = (__mmask16)(_pdep_u32(keeps, 0x1111u) * 0xEu);
            const __m512i in = _mm512_loadu_si512((const void*)(g->insts + from + i));
            __m512i insts = _mm512_mask_i32gather_epi32(in, _mm512_mask_cmpneq_epi32_mask(rows, in, none), in, (const void*)map, 4);
            __m512i aux = _mm512_loadu_si512((const void*)(g->aux + from + i));
            if (b->left_out != NULL)
            {
                const __mmask8 halves = (__mmask8)(_pdep_u32(keeps, 0x55u) * 3u);
                insts = _mm512_maskz_compress_epi64(halves, insts);
                aux = _mm512_maskz_compress_epi64(halves, aux);
            }
            _mm512_storeu_si512((void*)(ssa->draft_inst + at), insts);
            _mm512_storeu_si512((void*)(ssa->draft_aux + at), aux);
            at += _mm_popcnt_u32(keeps);
        }
        ssa->draft_count = at;
        for (uint32_t i = begin; i < at && BUSTER_UNLIKELY(!ssa->cur_bb_contig); i += 1u)
        {
            wf_opt_ssa_emit_link_cold(ssa, ssa->cur_bb, i);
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

// Whether a call with the arguments ARGS and a value of type RET fits function SYM as far as the module knows it.
static bool wf_inl_fits(const WfB1FnCtx* fc, uint32_t sym, const uint32_t* args, uint32_t count, uint8_t ret, bool variadic)
{
    const WfOptModule* const mod = fc->mc->mod;
    const WfOptSymbol* const s = &mod->syms[sym];
    const bool described = s->kind == WF_IR_SYM_FUNC_DEF || (s->flags & BUSTER_WF_IR_SYM_SIGNATURE_KNOWN) != 0u;
    bool fits = !described || (s->ret_ty == ret && s->is_variadic == 0u && !variadic && s->param_count == count);
    for (uint32_t i = 0u; i < count && fits && described; i += 1u)
    {
        fits = wf_opt_ssa_val_ty(fc->ssa, args[i]) == mod->param_tys[s->param_off + i];
    }
    return fits;
}

// Whether devirtualizing an aggregate-returning indirect call to SYM matches the indirect call's return ABI class CLS (#6793).
static bool wf_inl_agg_ret_fits(const WfB1FnCtx* fc, uint32_t sym, uint8_t cls)
{
    const WfOptModule* const mod = fc->mc->mod;
    const WfOptSymbol* const s = &mod->syms[sym];
    bool ok = true;
    if (s->kind == WF_IR_SYM_FUNC_DEF)
    {
        const WfOptFunc* const callee = &mod->funcs[s->func_idx];
        ok = wf_ir_abi_in_memory(cls) == ((callee->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u);
    }
    else if (s->kind == WF_IR_SYM_FUNC_EXTERN)
    {
        ok = fc->eng->fn_target_max == 0u;
    }
    return ok;
}

// Copies the call in row I of B, with its arguments and the descriptors of the aggregates that it passes and returns. A call through a
// pointer that is one function's address is a call of the function. If that goes into its callers and isn't in one of the DEPTH bodies,
// *INNER is its index, and the arguments are behind those of the caller's last call.
static inline __attribute__((always_inline)) uint32_t wf_inl_copy_call_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    const WfOptFunc* const g = b->g;
    const WfOptInst in = g->insts[i];
    WfOptInstAux ax = g->aux[i];
    const uint32_t from = wf_ir_aux_lo(ax.imm_u64);
    const uint32_t count = wf_ir_aux_hi(ax.imm_u64);
    uint64_t sym = 0u;
    bool address = false;
    const bool one = in.op == WF_IR_OP_CALL_IND && !b->one &&
                     (spec ? wf_inl_known_spec_inline(b, b->ahead.spec->cur_state, in.op0, &sym, &address) : wf_inl_known_plain(b, b->block, in.op0, &sym, &address)) &&
                     address && (sym & BUSTER_WF_INL_PLACE) == 0u;
    address = one;
    uint32_t callee = one ? BUSTER_WF_IR_VAL_NONE : wf_inl_value_core(fc, b, in.op0, spec);
    if (in.op == WF_IR_OP_CALL_IND && b->one && callee < ssa->draft_count && ssa->draft_inst[callee].op == WF_IR_OP_SYMADDR && wf_ir_aux_hi(ssa->draft_aux[callee].imm_u64) == 0u)
    {
        sym = wf_ir_aux_lo(ssa->draft_aux[callee].imm_u64);
        address = fc->mc->mod->syms[sym].kind == WF_IR_SYM_FUNC_DEF || fc->mc->mod->syms[sym].kind == WF_IR_SYM_FUNC_EXTERN;
    }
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
            const uint32_t v = wf_inl_value_core(fc, b, g->call_args[from + a], spec);
            ssa->call_args[at + a] = v;
            aggregates += wf_opt_ssa_val_ty(ssa, v) == WF_IR_TY_AGG ? 1u : 0u;
        }
        const uint32_t described = in.op != WF_IR_OP_SYSCALL ? ax.meta >> BUSTER_WF_IR_CALL_ABI_SHIFT : 0u;
        const bool direct = address &&
                            (in.ty != WF_IR_TY_AGG || described == 0u ||
                             wf_inl_agg_ret_fits(fc, (uint32_t)sym, (uint8_t)g->const_pool[described - 1u].hi)) &&
                            wf_inl_fits(fc, (uint32_t)sym, ssa->call_args + at, count, in.ty, (ax.meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u);
        const uint32_t fi = direct && aggregates == 0u && sym < inl->sym_cap ? inl->fn_of_sym[sym] - 1u : UINT32_MAX;
        const WfOptFnDesc* const fns = fc->mc->eng->opt->store.fns;
        bool takes = fi != UINT32_MAX && depth < BUSTER_WF_INL_DEPTH && fns[fi].fenv_access == fc->fn_desc->fenv_access && wf_inl_here(fc, fi, false) &&
                     inl->room_used + wf_inl_room(&fc->mc->mod->funcs[inl->fns[fi].func]) <= BUSTER_WF_INL_ROOM;
        for (uint32_t d = 0u; d < depth && takes; d += 1u)
        {
            takes = inl->bodies[d].fi != fi;
        }
        if (takes && wf_inl_grows(fc->mc, inl, fi))
        {
            *inner = fi;
            b->args = count;
        }
        else
        {
            callee = direct || !one ? callee : wf_inl_value_core(fc, b, in.op0, spec);
            ssa->call_arg_count = at + count;
            if (described != 0u)
            {
                const uint32_t pool = wf_inl_copy_pool(fc, g, described - 1u, aggregates);
                if (in.ty == WF_IR_TY_AGG && pool < ssa->const_pool_count)
                {
                    const uint8_t rcls = wf_ir_abi_base((uint32_t)ssa->const_pool[pool].hi);
                    if (rcls == WF_IR_ABI_VEC32)
                    {
                        fc->need_isa |= BUSTER_WF_ISA_AVX;
                    }
                    else if (rcls == WF_IR_ABI_VEC64)
                    {
                        fc->need_isa |= BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX512F;
                    }
                }
                ax.meta = _bzhi_u32(ax.meta, BUSTER_WF_IR_CALL_ABI_SHIFT) | ((pool + 1u) << BUSTER_WF_IR_CALL_ABI_SHIFT);
            }
            id = wf_b1_emit_checked(fc, direct ? WF_IR_OP_CALL : in.op, in.ty, in.flags, direct ? BUSTER_WF_IR_VAL_NONE : callee, BUSTER_WF_IR_VAL_NONE,
                                    BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(at, count), direct ? (uint32_t)sym : ax.alias_id, ax.meta);
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_inl_copy_call(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner)
{
    return wf_inl_copy_call_core(fc, b, i, depth, inner, false);
}

BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_copy_call_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner)
{
    return wf_inl_copy_call_core(fc, b, i, depth, inner, true);
}

// Copies a PHI2 row I of B when state specialization ran.
BUSTER_WF_INL_UNROLL_INLINE
static uint32_t wf_inl_copy_spec_phi2(WfB1FnCtx* fc, WfInlBody* b, uint32_t i)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfInlSpec* const sp = b->ahead.spec;
    const WfOptInst in = b->g->insts[i];
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (sp->phi_vars_mask != NULL && wf_inl_has(sp->phi_vars_mask, i))
    {
        id = wf_opt_ssa_read_var(ssa, sp->row_vars[i], 0u, 0u);
    }
    else
    {
        const uint32_t u = sp->cur_state;
        const bool first = (sp->phi_from[u] & 1u) != 0u;
        const bool second = (sp->phi_from[u] & 2u) != 0u;
        id = first && second ? wf_opt_ssa_emit_direct_phi2(ssa, in.ty, b->ends[sp->pred0_state[u]], wf_inl_value_spec(fc, b, in.op0),
                                                           b->ends[sp->pred1_state[u]], wf_inl_value_spec(fc, b, in.op1))
                             : wf_inl_value_spec(fc, b, first ? in.op0 : in.op1);
    }
    return id;
}

// Copies row I of B through the function that emits such rows. *INNER as in wf_inl_copy_call.
static inline __attribute__((always_inline)) uint32_t wf_inl_copy_row_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptFunc* const g = b->g;
    const WfOptInst in = g->insts[i];
    const WfOptInstAux ax = g->aux[i];
    uint64_t value = 0u;
    bool address = false;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND || in.op == WF_IR_OP_SYSCALL)
    {
        id = spec ? wf_inl_copy_call_spec(fc, b, i, depth, inner) : wf_inl_copy_call(fc, b, i, depth, inner);
    }
    else if (b->one && in.op == WF_IR_OP_ALLOCA)
    {
        uint32_t off = 0u;
        id = wf_inl_object(fc, b, wf_ir_aux_lo(ax.imm_u64), (uint16_t)wf_ir_aux_hi(ax.imm_u64), &off);
        id = id != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_ptradd_const(fc, id, off) : id;
    }
    else if (!b->one && (spec ? wf_inl_known_spec_inline(b, b->ahead.spec->cur_state, i, &value, &address) : wf_inl_known_plain(b, b->block, i, &value, &address)))
    {
        id = spec ? wf_inl_bring_spec(fc, b, i) : wf_inl_bring(fc, b, i);
    }
    else if (in.op == WF_IR_OP_PHI2)
    {
        if (spec)
        {
            id = wf_inl_copy_spec_phi2(fc, b, i);
        }
        else
        {
            const uint32_t* const preds = g->preds + g->blocks[b->block].pred_off;
            const bool first = wf_inl_goes(&b->ahead, preds[0], b->block);
            const bool second = wf_inl_goes(&b->ahead, preds[1], b->block);
            id = first && second ? wf_opt_ssa_emit_direct_phi2(ssa, in.ty, b->ends[preds[0]], wf_inl_value(fc, b, in.op0), b->ends[preds[1]], wf_inl_value(fc, b, in.op1))
                                 : wf_inl_value(fc, b, first ? in.op0 : in.op1);
        }
    }
    else if (in.op == WF_IR_OP_FCONST)
    {
        const uint32_t from = wf_ir_aux_lo(ax.imm_u64);
        id = in.ty == WF_IR_TY_V128 ? wf_b1_vec_const(fc, g->const_pool[from].lo, g->const_pool[from].hi)
                                    : wf_b1_emit_checked(fc, in.op, in.ty, in.flags, in.op0, in.op1, in.op2,
                                                         wf_ir_aux_pack(wf_inl_copy_pool(fc, g, from, wf_ir_fconst_pieces(in.ty, ax.imm_u64)), wf_ir_aux_hi(ax.imm_u64)), ax.alias_id, ax.meta);
    }
    else
    {
        const uint32_t x = wf_inl_value_core(fc, b, in.op0, spec);
        const uint32_t y = wf_inl_value_core(fc, b, in.op1, spec);
        const uint32_t z = wf_inl_value_core(fc, b, in.op2, spec);
        const bool binary = in.op >= WF_IR_OP_ADD && in.op <= WF_IR_OP_ASHR;
        const bool unary = in.op == WF_IR_OP_NEG || in.op == WF_IR_OP_NOT || (in.op >= WF_IR_OP_TRUNC && in.op <= WF_IR_OP_SEXT);
        uint64_t ptr_off = 0u;
        id = (in.flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) == 0u && (binary || unary) ? wf_b1_emit_int(fc, in.op, in.ty, in.flags, x, y)
             : in.op == WF_IR_OP_ICMP ? wf_b1_emit_icmp(fc, (uint8_t)ax.imm_u64, x, y)
             : (in.op == WF_IR_OP_PTRADD && wf_b1_const_int(ssa, y, &ptr_off)) ? wf_b1_emit_ptradd_const(fc, x, (int64_t)ptr_off)
             : (!spec && BUSTER_UNLIKELY(in.op == WF_IR_OP_AGG_GET)) ? wf_b1_emit_agg_get(fc, in.ty, x, wf_ir_aux_lo(ax.imm_u64))
                                      : wf_b1_emit_checked(fc, in.op, in.ty, in.flags, x, y, z, ax.imm_u64, ax.alias_id, ax.meta);
    }
    if (id == BUSTER_WF_IR_VAL_NONE && *inner == UINT32_MAX && wf_b1_ok(fc))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body");
    }
    return id;
}

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_inl_copy_row(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner)
{
    return wf_inl_copy_row_core(fc, b, i, depth, inner, false);
}

BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_copy_row_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t depth, uint32_t* inner)
{
    return wf_inl_copy_row_core(fc, b, i, depth, inner, true);
}

// Writes row I's cross-block SSA variable when state specialization promoted it into sp->row_vars.
BUSTER_WF_INL_UNROLL
static void wf_inl_place_row_var(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t id)
{
    const WfInlSpec* const sp = b->ahead.spec;
    if (sp->row_vars_mask != NULL && wf_inl_has(sp->row_vars_mask, i))
    {
        const bool is_phi = sp->phi_vars_mask != NULL && wf_inl_has(sp->phi_vars_mask, i);
        if (!is_phi && !wf_opt_ssa_write_var(fc->ssa, sp->row_vars[i], id, 0u, 0u))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
        }
        if (b->map[i] == BUSTER_WF_IR_VAL_NONE)
        {
            b->held[b->held_count] = i;
            b->held_count += 1u;
        }
    }
}

// ID is what row I of B, its next, is in the caller.
static inline __attribute__((always_inline)) void wf_inl_place_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t id, bool spec)
{
    // What comes to one of its operands may be a variable's value here, which another block can use after the variable changes.
    if (spec)
    {
        wf_inl_place_row_var(fc, b, i, id);
    }
    b->map[i] = b->whole ? id : wf_opt_ssa_freeze_read(fc->ssa, id);
    if (b->one && b->folds < BUSTER_WF_INL_FOLDS && wf_b1_is_iconst(fc->ssa, id))
    {
        wf_inl_mark_users(b->g, i, b->todo);
        b->folds += 1u;
    }
    b->row = i + 1u;
}

static void wf_inl_place(WfB1FnCtx* fc, WfInlBody* b, uint32_t i, uint32_t id)
{
    wf_inl_place_core(fc, b, i, id, false);
}

// Writes incoming values for any multi-predecessor PHI2s in outgoing target states of B's current state.
BUSTER_WF_INL_UNROLL_INLINE
static void wf_inl_write_phi_vars(WfB1FnCtx* fc, WfInlBody* b, uint32_t next)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfInlSpec* const sp = b->ahead.spec;
    const WfOptFunc* const g = b->g;
    const WfOptBlock* const block = &g->blocks[b->block];
    const uint32_t cnt = next == BUSTER_WF_INL_WAYS ? block->succ_count : next == BUSTER_WF_INL_STOP ? 0u : 1u;
    for (uint32_t w = 0u; w < cnt && wf_b1_ok(fc); w += 1u)
    {
        const uint32_t dst = next == BUSTER_WF_INL_WAYS ? sp->edges[sp->edge_off[sp->cur_state] + w] : next;
        const uint32_t tk = sp->state_block[dst];
        const WfOptBlock* const tblk = &g->blocks[tk];
        const uint32_t tend = tblk->inst_off + tblk->inst_count - 1u;
        for (uint32_t j = wf_inl_next_bit(sp->phi_vars_mask, tblk->inst_off, tend); j < tend && wf_b1_ok(fc); j = wf_inl_next_bit(sp->phi_vars_mask, j + 1u, tend))
        {
            const uint32_t op = b->block == g->preds[tblk->pred_off] ? g->insts[j].op0 : g->insts[j].op1;
            const uint32_t val = wf_inl_value_spec(fc, b, op);
            if (!wf_opt_ssa_write_var(ssa, sp->row_vars[j], val, 0u, 0u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
            }
        }
    }
}

// Gives the homes that the current block of B writes at its end their values. The block writes them together, behind its last read: one
// may take another's old value.
static inline __attribute__((always_inline)) void wf_inl_write_homes_core(WfB1FnCtx* fc, WfInlBody* b, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptFunc* const g = b->g;
    const WfOptBlock* const block = &g->blocks[b->block];
    const WfOptHomeWrite* const writes = g->home_writes + block->hw_off;
    for (uint32_t w = 0u; w < block->hw_count; w += 1u)
    {
        // One that is written only once, before the body's first branch, needs no variable. Nor does what is known wherever it is read.
        const bool kept = b->whole || (b->first && !wf_inl_has(b->often, writes[w].home));
        uint64_t value = 0u;
        bool address = false;
        const bool known = kept && b->ahead.words != 0u &&
                           (spec ? wf_inl_known_spec_inline(b, b->ahead.spec->cur_state, writes[w].val, &value, &address)
                                 : wf_inl_known_plain(b, b->block, writes[w].val, &value, &address));
        const uint32_t id = known ? BUSTER_WF_IR_VAL_NONE : wf_inl_value_core(fc, b, writes[w].val, spec);
        b->writes[w] = kept && !b->whole ? wf_opt_ssa_freeze_read(ssa, id) : id;
    }
    for (uint32_t w = 0u; w < block->hw_count && wf_b1_ok(fc); w += 1u)
    {
        const uint32_t h = writes[w].home;
        const uint32_t op = g->inst_count + h;
        if (!b->whole && !(b->first && !wf_inl_has(b->often, h)))
        {
            b->homes[h] = b->homes[h] == UINT32_MAX ? wf_opt_ssa_decl_local(ssa, g->home_tys[h], false, false, 0u, 0u) : b->homes[h];
            if (b->homes[h] == UINT32_MAX || !wf_opt_ssa_write_var(ssa, b->homes[h], b->writes[w], 0u, 0u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's variables");
            }
            if (b->map[op] == BUSTER_WF_IR_VAL_NONE)
            {
                b->held[b->held_count] = op;
                b->held_count += 1u;
            }
        }
        b->map[op] = b->writes[w];
    }
}

// Copies the `switch` at the end of B's current block or state, on value V.
static inline __attribute__((always_inline)) void wf_inl_copy_switch_core(WfB1FnCtx* fc, const WfInlBody* b, uint32_t v, bool spec)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptFunc* const g = b->g;
    const uint64_t imm = g->aux[b->last].imm_u64;
    const uint32_t from = wf_ir_aux_lo(imm);
    const uint32_t count = wf_ir_aux_hi(imm);
    const uint32_t at = ssa->switch_case_count;
    if (at + count > ssa->switch_case_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case table cap");
    }
    else
    {
        const uint32_t* const se = spec ? b->ahead.spec->edges + b->ahead.spec->edge_off[b->ahead.spec->cur_state] : NULL;
        for (uint32_t c = 0u; c < count; c += 1u)
        {
            const uint32_t target = spec ? se[1u + c] : g->switch_cases[from + c].target_bb;
            ssa->switch_cases[at + c] = (WfOptSwitchCase){
                .value = g->switch_cases[from + c].value,
                .target_bb = b->starts[target],
                .edge_ord = 0u,
            };
        }
        ssa->switch_case_count = at + count;
        wf_opt_ssa_ensure_late_stack(ssa);
        v = wf_opt_ssa_freeze_clobbered_read(ssa, v);
        const uint32_t def_target = spec ? se[0] : g->insts[b->last].op1;
        (void)wf_b1_emit_checked(fc, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u, v, b->starts[def_target], 0u, wf_ir_aux_pack(at, count), 0u, 0u);
        fc->cur_terminated = true;
    }
}

BUSTER_WF_COLD
static void wf_inl_copy_switch(WfB1FnCtx* fc, const WfInlBody* b, uint32_t v)
{
    wf_inl_copy_switch_core(fc, b, v, false);
}

BUSTER_WF_INL_UNROLL
static void wf_inl_copy_switch_spec(WfB1FnCtx* fc, const WfInlBody* b, uint32_t v)
{
    wf_inl_copy_switch_core(fc, b, v, true);
}

// Gives the value V of a `return` of operand OP to what the caller reads behind the body.
static inline __attribute__((always_inline)) void wf_inl_return(WfB1FnCtx* fc, WfInlBody* b, uint32_t op, uint32_t v)
{
    if (b->object != BUSTER_WF_IR_VAL_NONE)
    {
        // Where the body's end is reached without a `return`, there's nothing to copy, not even an address.
        if (op != BUSTER_WF_IR_VAL_NONE && b->g->ret_agg_size != 0u && b->g->insts[op].op != WF_IR_OP_UNDEF)
        {
            // One that holds a vector is aligned as it is, which the row's class says.
            b->piece = wf_ir_abi_align(wf_ir_abi_base(b->g->aux[b->last].meta >> BUSTER_WF_IR_ABI_SHIFT)) >= 16u ? BUSTER_WF_IR_PIECE : 0u;
            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, wf_b1_emit_ptradd_const(fc, b->object, b->object_off), v, BUSTER_WF_IR_VAL_NONE,
                                     wf_ir_aux_pack(b->g->ret_agg_size, b->piece), 0u, wf_ir_meta_pack(1u, 0u));
        }
    }
    else if (b->result == UINT32_MAX)
    {
        b->value = v;
    }
    else if (op != BUSTER_WF_IR_VAL_NONE && !wf_opt_ssa_write_var(fc->ssa, b->result, v, 0u, 0u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's result");
    }
}

// Copies the last row of B's current specialized state, and goes on with the state that comes next.
BUSTER_WF_INL_UNROLL
static void wf_inl_end_block_spec(WfB1FnCtx* fc, WfInlBody* b)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInlSpec* const sp = b->ahead.spec;
    const uint32_t cur = sp->cur_state;
    const WfOptInst in = b->g->insts[b->last];
    const uint32_t next = b->ahead.next[cur];
    const bool returns = in.op == WF_IR_OP_RET;
    const uint32_t v = returns || next == BUSTER_WF_INL_WAYS ? wf_inl_value_spec(fc, b, in.op0) : BUSTER_WF_IR_VAL_NONE;
    if (returns)
    {
        wf_inl_return(fc, b, in.op0, v);
    }
    else
    {
        if (sp->phi_vars_mask != NULL)
        {
            wf_inl_write_phi_vars(fc, b, next);
        }
        wf_inl_write_homes_core(fc, b, true);
    }
    if (returns && b->exit == BUSTER_WF_IR_BB_NONE)
    {
        b->done = true;
    }
    else if (next < BUSTER_WF_INL_STOP && wf_inl_has(b->joined, next))
    {
        wf_inl_enter_spec(b, next);
    }
    else if (wf_b1_ok(fc))
    {
        b->ends[cur] = ssa->cur_bb;
        if (returns || next < BUSTER_WF_INL_STOP)
        {
            wf_b1_emit_br(fc, returns ? b->exit : b->starts[next]);
        }
        else if (next == BUSTER_WF_INL_WAYS && in.op == WF_IR_OP_COND_BR)
        {
            const uint32_t t0 = sp->edges[sp->edge_off[cur]];
            const uint32_t t1 = sp->edges[sp->edge_off[cur] + 1u];
            wf_b1_emit_cond_br(fc, v, b->starts[t0], b->starts[t1]);
        }
        else if (next == BUSTER_WF_INL_WAYS)
        {
            wf_inl_copy_switch_spec(fc, b, v);
        }
        else
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            fc->cur_terminated = true;
        }
        uint32_t u = UINT32_MAX;
        if (sp->rpo_at < sp->rpo_count)
        {
            u = sp->rpo[sp->rpo_at];
            sp->rpo_at += 1u;
        }
        else
        {
            u = b->tail;
            b->tail = UINT32_MAX;
        }
        wf_opt_ssa_set_block(ssa, u != UINT32_MAX ? b->starts[u] : b->exit);
        fc->cur_terminated = false;
        b->first = false;
        wf_inl_let_go(b);
        if (u != UINT32_MAX)
        {
            wf_inl_enter_spec(b, u);
        }
        b->done = u == UINT32_MAX;
    }
}

// Copies the last row of B's current block, and goes on with the block that comes next.
static inline __attribute__((always_inline)) void wf_inl_end_block(WfB1FnCtx* fc, WfInlBody* b)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptInst in = b->g->insts[b->last];
    const uint32_t next = b->one ? BUSTER_WF_INL_STOP : b->ahead.next[b->block];
    const bool returns = in.op == WF_IR_OP_RET;
    const uint32_t v = returns || next == BUSTER_WF_INL_WAYS ? wf_inl_value(fc, b, in.op0) : BUSTER_WF_IR_VAL_NONE;
    if (returns)
    {
        wf_inl_return(fc, b, in.op0, v);
    }
    else
    {
        wf_inl_write_homes_core(fc, b, false);
    }
    if (returns && b->exit == BUSTER_WF_IR_BB_NONE)
    {
        b->done = true;
    }
    else if (next < BUSTER_WF_INL_STOP && wf_inl_has(b->joined, next))
    {
        wf_inl_enter(b, next);
    }
    else if (wf_b1_ok(fc))
    {
        b->ends[b->block] = ssa->cur_bb;
        if (returns || next < BUSTER_WF_INL_STOP)
        {
            wf_b1_emit_br(fc, returns ? b->exit : b->starts[next]);
        }
        else if (next == BUSTER_WF_INL_WAYS && in.op == WF_IR_OP_COND_BR)
        {
            wf_b1_emit_cond_br(fc, v, b->starts[in.op1], b->starts[in.op2]);
        }
        else if (next == BUSTER_WF_INL_WAYS)
        {
            wf_inl_copy_switch(fc, b, v);
        }
        else
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            fc->cur_terminated = true;
        }
        const uint32_t blocks = b->g->block_count;
        const uint32_t found = wf_inl_next_bit(b->heads, 0u, blocks);
        const uint32_t k = found < blocks ? found : b->tail;
        wf_opt_ssa_set_block(ssa, k != UINT32_MAX ? b->starts[k] : b->exit);
        fc->cur_terminated = false;
        b->first = false;
        wf_inl_let_go(b);
        if (k != UINT32_MAX)
        {
            wf_inl_set(b->heads, k, false);
            b->tail = k == b->tail ? UINT32_MAX : b->tail;
            wf_inl_enter(b, k);
        }
        b->done = k == UINT32_MAX;
    }
}

// Copies rows of B, the last of DEPTH bodies, until it is done or a call takes a body as well, whose function's index is the result.
static inline __attribute__((always_inline)) uint32_t wf_inl_copy_core(WfB1FnCtx* fc, WfInlBody* b, uint32_t depth, bool spec)
{
    WfInline* const inl = &fc->mc->inl;
    uint32_t inner = UINT32_MAX;
    while (inner == UINT32_MAX && !b->done && wf_b1_ok(fc))
    {
        const uint32_t i = wf_inl_next_bit(b->todo, b->row, b->last);
        if (i != b->row)
        {
            wf_inl_copy_plain_core(fc, b, b->row, i, spec);
            b->row = i;
        }
        while (b->list != b->lists_end && b->list->first < i)
        {
            b->list += 1u;
        }
        if (i == b->last)
        {
            if (spec)
            {
                wf_inl_end_block_spec(fc, b);
            }
            else
            {
                wf_inl_end_block(fc, b);
            }
        }
        else if (b->list != b->lists_end && b->list->first == i)
        {
            const WfInlList* const list = b->list;
            const WfB1VecTy vector = wf_b1_vec_ty(fc, list->wty);
            uint32_t lanes[128];
            for (uint32_t l = 0u; l < vector.size / vector.lane; l += 1u)
            {
                lanes[l] = wf_inl_value_core(fc, b, inl->lanes[list->lanes + l], spec);
            }
            const uint32_t vec_id = wf_b1_vec_fill(fc, &vector, lanes, wf_inl_value_core(fc, b, list->ptr, spec));
            if (spec)
            {
                wf_inl_place_row_var(fc, b, list->result, vec_id);
            }
            b->map[list->result] = b->whole ? vec_id : wf_opt_ssa_freeze_read(fc->ssa, vec_id);
            b->row = list->end;
        }
        else
        {
            const uint32_t id = spec ? wf_inl_copy_row_spec(fc, b, i, depth, &inner) : wf_inl_copy_row(fc, b, i, depth, &inner);
            if (inner == UINT32_MAX)
            {
                wf_inl_place_core(fc, b, i, id, spec);
            }
        }
    }
    return inner;
}

static uint32_t wf_inl_copy(WfB1FnCtx* fc, WfInlBody* b, uint32_t depth)
{
    return wf_inl_copy_core(fc, b, depth, false);
}

BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_copy_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t depth)
{
    return wf_inl_copy_core(fc, b, depth, true);
}

// The value of B's call, whose rows have all been copied.
static inline __attribute__((always_inline)) uint32_t wf_inl_close(WfB1FnCtx* fc, const WfInlBody* b)
{
    uint32_t id = b->value;
    if (b->object != BUSTER_WF_IR_VAL_NONE)
    {
        const uint32_t size = b->g->ret_agg_size != 0u ? b->g->ret_agg_size : 1u;
        id = wf_b1_emit_checked(fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG, 0u, wf_b1_emit_ptradd_const(fc, b->object, b->object_off), BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(size, b->piece), 0u, wf_ir_meta_pack(1u, 0u));
    }
    else if (b->result != UINT32_MAX)
    {
        id = wf_opt_ssa_read_var(fc->ssa, b->result, 0u, 0u);
    }
    // The next body may use its objects. The aggregate that the call gives is a value: B2 copies it first if it is still to be read then.
    WfInline* const inl = &fc->mc->inl;
    for (uint32_t i = b->used; i < inl->used_count && inl->left_count < BUSTER_WF_INL_KEPT; i += 1u)
    {
        inl->left[inl->left_count] = inl->used[i];
        inl->left_count += 1u;
    }
    inl->used_count = b->used;
    inl->room_used = b->mark;
    return id;
}

// Finishes opening a state-specialized multi-block body at DEPTH.
BUSTER_WF_INL_UNROLL
static void wf_inl_open_spec(WfB1FnCtx* fc, uint32_t depth)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    WfInlBody* const b = &inl->bodies[depth];
    const WfInlFn* const f = &inl->fns[b->fi];
    const WfOptFunc* const g = b->g;
    wf_inl_plan_spec(fc, b);
    ssa->has_goto = ssa->has_goto || (f->flags & WF_INL_GOTO) != 0u;
    if (!b->whole)
    {
        wf_inl_begin_blocks_spec(fc, depth);
    }
    const bool aggregate = g->ret_ty == WF_IR_TY_AGG;
    const uint32_t returning = b->returning;
    const uint32_t ret_blk = returning != UINT32_MAX ? b->ahead.spec->state_block[returning] : UINT32_MAX;
    const uint32_t returned = ret_blk != UINT32_MAX ? g->insts[g->blocks[ret_blk].inst_off + g->blocks[ret_blk].inst_count - 1u].op0 : BUSTER_WF_IR_VAL_NONE;
    if (aggregate && (returned == BUSTER_WF_IR_VAL_NONE || g->insts[returned].op == WF_IR_OP_UNDEF))
    {
        b->object = wf_inl_object(fc, b, g->ret_agg_size != 0u ? g->ret_agg_size : 1u, 16u, &b->object_off);
    }
    else if (!aggregate && returning == UINT32_MAX && g->ret_ty != WF_IR_TY_VOID)
    {
        b->result = wf_opt_ssa_decl_local(ssa, g->ret_ty, false, false, 0u, 0u);
        if (b->result == UINT32_MAX)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's result");
        }
    }
    wf_inl_enter_spec(b, 0u);
}

BUSTER_WF_OPT_B1_SCAL_OZ
static void wf_inl_note_small_alloca_arg_cold(WfOptSsaBuilder* ssa, const uint32_t* args, uint32_t nargs);

// Puts function FI with the COUNT arguments ARGS on the stack, which has DEPTH bodies.
static void wf_inl_open(WfB1FnCtx* fc, uint32_t depth, uint32_t fi, const uint32_t* args, uint32_t count)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    const WfInlFn* const f = &inl->fns[fi];
    const WfOptFunc* const g = &fc->mc->mod->funcs[f->func];
    const uint32_t n = g->inst_count;
    _Static_assert((BUSTER_WF_IR_FN_HAS_AGG_OPS >> 6) == BUSTER_WF_SSA_PF_HAS_AGG_OPS, "agg ops flag bit shift");
    ssa->promo_flags |= (uint8_t)((g->flags & BUSTER_WF_IR_FN_HAS_AGG_OPS) >> 6);
    if (BUSTER_UNLIKELY(ssa->addr_taken_small_scalars != 0u))
    {
        if ((f->flags & WF_INL_PTR_PARAM) != 0u)
        {
            wf_inl_note_small_alloca_arg_cold(ssa, args, count);
        }
    }
    WfInlBody* const b = &inl->bodies[depth];
    memset(b, 0, sizeof(*b));
    b->g = g;
    b->fi = fi;
    b->masks = inl->masks + f->masks;
    b->mask_words = (n + 63u) / 64u;
    b->mark = inl->room_used;
    b->used = inl->used_count;
    b->one = g->block_count == 1u;
    b->whole = b->one;
    b->lists = inl->lists + f->lists;
    b->list = b->lists;
    b->lists_end = b->lists + f->list_count;
    b->value = BUSTER_WF_IR_VAL_NONE;
    b->result = UINT32_MAX;
    b->object = BUSTER_WF_IR_VAL_NONE;
    b->tail = UINT32_MAX;
    b->exit = BUSTER_WF_IR_BB_NONE;
    b->map = (uint32_t*)wf_inl_alloc(inl, ((size_t)n + g->home_count) * sizeof(uint32_t));
    b->todo = (uint64_t*)wf_inl_alloc(inl, b->mask_words * sizeof(uint64_t));
    if (!b->one || f->through != 0u)
    {
        wf_inl_fill(b->map, ((size_t)n + g->home_count) * sizeof(uint32_t), -1);
    }
    for (uint32_t a = 0u; a < count; a += 16u)
    {
        const __mmask16 in = (__mmask16)_bzhi_u32(0xFFFFu, count - a);
        _mm512_storeu_si512((void*)(b->map + a), _mm512_mask_loadu_epi32(_mm512_set1_epi32(-1), in, (const void*)(args + a)));
    }
    for (uint32_t w = 0u; w < b->mask_words; w += 8u)
    {
        // The notes of all functions lie in a row, with more behind them.
        _mm512_storeu_si512((void*)(b->todo + w), _mm512_loadu_si512((const void*)(b->masks + w)));
    }
    bool specialized = false;
    if (b->one)
    {
        for (uint32_t a = 0u; a < count; a += 1u)
        {
            if (wf_b1_is_iconst(ssa, b->map[a]))
            {
                wf_inl_mark_users(g, a, b->todo);
                b->folds += 1u;
            }
        }
    }
    else
    {
        const bool tells = wf_inl_tells(fc, args, count);
        if (tells)
        {
            wf_inl_look_ahead(fc, b);
        }
        if (BUSTER_UNLIKELY(b->ahead.spec != NULL))
        {
            wf_inl_open_spec(fc, depth);
            specialized = true;
        }
        else
        {
            wf_inl_plan(fc, b, !tells);
            ssa->has_goto = ssa->has_goto || (f->flags & WF_INL_GOTO) != 0u;
            if (!b->whole)
            {
                wf_inl_begin_blocks(fc, depth);
            }
        }
    }
    if (!specialized)
    {
        // The only return's value is the call's: an aggregate too, whose value no store changes. Several write a variable, or an object
        // that only the copies here reach.
        const bool aggregate = g->ret_ty == WF_IR_TY_AGG;
        const uint32_t returning = b->one ? 0u : b->returning;
        const uint32_t returned = returning != UINT32_MAX ? g->insts[g->blocks[returning].inst_off + g->blocks[returning].inst_count - 1u].op0 : BUSTER_WF_IR_VAL_NONE;
        if (aggregate && (returned == BUSTER_WF_IR_VAL_NONE || g->insts[returned].op == WF_IR_OP_UNDEF))
        {
            // An empty one has a byte, as elsewhere in B1.
            b->object = wf_inl_object(fc, b, g->ret_agg_size != 0u ? g->ret_agg_size : 1u, 16u, &b->object_off);
        }
        else if (!aggregate && returning == UINT32_MAX && g->ret_ty != WF_IR_TY_VOID)
        {
            b->result = wf_opt_ssa_decl_local(ssa, g->ret_ty, false, false, 0u, 0u);
            if (b->result == UINT32_MAX)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for an inlined body's result");
            }
        }
        wf_inl_enter(b, 0u);
    }
}

// Copies a plain (non-specialized) body when draining a stack that also holds a specialized body.
BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_copy_for_spec(WfB1FnCtx* fc, WfInlBody* b, uint32_t depth)
{
    return wf_inl_copy_core(fc, b, depth, false);
}

// Drains the inliner body stack from DEPTH down to 0 once any body on the stack has state specialization.
BUSTER_WF_INL_UNROLL
static uint32_t wf_inl_take_spec(WfB1FnCtx* fc, uint32_t depth)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    while (depth != 0u && wf_b1_ok(fc))
    {
        WfInlBody* const b = &inl->bodies[depth - 1u];
        const uint32_t inner = b->ahead.spec != NULL ? wf_inl_copy_spec(fc, b, depth) : wf_inl_copy_for_spec(fc, b, depth);
        if (inner != UINT32_MAX)
        {
            wf_inl_open(fc, depth, inner, ssa->call_args + ssa->call_arg_count, b->args);
            depth += 1u;
        }
        else if (wf_b1_ok(fc))
        {
            id = wf_inl_close(fc, b);
            depth -= 1u;
            if (depth != 0u)
            {
                if (b[-1].ahead.spec != NULL)
                {
                    wf_inl_place_row_var(fc, b - 1, b[-1].row, id);
                }
                wf_inl_place_core(fc, b - 1, b[-1].row, id, false);
            }
        }
    }
    return id;
}

// The value of a call of function FI with ARGS: the function's rows, copied into the caller's current block and new ones.
BUSTER_WF_OPT_B1_WARM
static WfB1Val wf_inl_take(WfB1FnCtx* fc, uint32_t fi, const uint32_t* args, uint32_t nargs, uint32_t ret_wty, WfTypeCode ret_code)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfInline* const inl = &fc->mc->inl;
    const bool nothing = fc->mc->mod->funcs[inl->fns[fi].func].ret_ty == WF_IR_TY_VOID;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    uint32_t depth = 1u;
    inl->room_used = 0u;
    wf_inl_open(fc, 0u, fi, args, nargs);
    if (BUSTER_UNLIKELY(inl->bodies[0].ahead.spec != NULL))
    {
        id = wf_inl_take_spec(fc, depth);
        depth = 0u;
    }
    while (depth != 0u && wf_b1_ok(fc))
    {
        WfInlBody* const b = &inl->bodies[depth - 1u];
        const uint32_t inner = wf_inl_copy(fc, b, depth);
        if (inner != UINT32_MAX)
        {
            wf_inl_open(fc, depth, inner, ssa->call_args + ssa->call_arg_count, b->args);
            depth += 1u;
            if (BUSTER_UNLIKELY(inl->bodies[depth - 1u].ahead.spec != NULL))
            {
                id = wf_inl_take_spec(fc, depth);
                depth = 0u;
            }
        }
        else if (wf_b1_ok(fc))
        {
            id = wf_inl_close(fc, b);
            depth -= 1u;
            if (depth != 0u)
            {
                wf_inl_place(fc, b - 1, b[-1].row, id);
            }
        }
    }
    return nothing ? wf_b1_make_imm_i(0, wf_ty_void()) : wf_b1_make_rval(id, ret_wty, ret_code);
}

// ---------------------------------------------------------------------------
// Which functions go into their callers, and when they are lowered
// ---------------------------------------------------------------------------

// Where by RULE the body of the ordinary function FI is worth its ROWS, of which some are CALLS: WF_INL_MAY for everywhere, else WF_INL_FEW and
// WF_INL_LOOPS say where. 0 for nowhere.
static uint32_t wf_inl_worth(const WfB1ModuleCtx* mc, const WfInlRule* rule, uint32_t fi, uint32_t rows, uint32_t calls)
{
    const WfOptFnDesc* const fn = &mc->eng->opt->store.fns[fi];
    const uint32_t uses = mc->inl.fns[fi].uses;
    // What the calls add: a call has some rows as well, and a static function needs no code of its own then, if no table refers to it.
    const bool only = (fn->flags & (BUSTER_WF_OPT_FN_STATIC | BUSTER_WF_OPT_FN_KEEP)) == BUSTER_WF_OPT_FN_STATIC && mc->eng->ident_sym_idx[fn->name_id] == 0u;
    const int64_t cost = (int64_t)uses * ((int64_t)rows - 4) - (only ? (int64_t)rows + 5 : 0);
    const uint32_t size = rows + rule->call * calls;
    uint32_t where = WF_INL_MAY;
    if (size > rule->rows)
    {
        // One without a call by its name is only passed on, and nothing says how often it is called. Where the code gets no larger, the calls in
        // it don't count.
        const bool few = uses != 0u && cost <= rule->cost && (cost > 0 ? size : rows) <= rule->few;
        where = (few ? WF_INL_FEW : 0u) | (size <= rule->loop ? WF_INL_LOOPS : 0u);
    }
    return where;
}

// Whether the rows of G, which function FI's lowering just made, may stand inside another function, and are worth it somewhere.
BUSTER_WF_OPT_B1_WARM
static bool wf_inl_judge(WfB1ModuleCtx* mc, uint32_t fi, const WfOptFunc* g)
{
    WfInlFn* const f = &mc->inl.fns[fi];
    const uint32_t n = g->inst_count;
    const bool always = (f->flags & WF_INL_ALWAYS) != 0u;
    const WfInlRule* const rule = always ? NULL : wf_inl_rule_of(mc, fi);
    bool ok = (always || (rule != NULL && n + (uint32_t)g->promo_cost_adj <= rule->few)) &&
              (f->flags & WF_INL_OWN_DATA) == 0u && g->block_count < BUSTER_WF_INL_BLOCKS &&
              n + g->home_count < BUSTER_WF_INL_ROWS && g->param_count <= n;
    uint32_t returns = 0u;
    uint64_t bytes = 0u;
    uint32_t calls = 0u;
    // The parameters come first, in their order.
    uint32_t params = 0u;
    for (uint32_t i = 0u; i < g->param_count && ok; i += 1u)
    {
        ok = g->insts[i].op == WF_IR_OP_PARAM && wf_ir_aux_lo(g->aux[i].imm_u64) == i;
    }
    for (uint32_t i = 0u; i < n && ok; i += 16u)
    {
        __m512i heads;
        const __m128i answers = wf_inl_ask(g, i, &heads);
        ok = _mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_STAYS)) == 0u;
        returns |= (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_RET));
        params += _mm_popcnt_u32((uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_PARAM)));
        for (uint32_t look = (uint32_t)_mm_test_epi8_mask(answers, _mm_set1_epi8((char)(WF_INL_OP_LOOK | WF_INL_OP_OBJECT))); look != 0u && ok; look = _blsr_u32(look))
        {
            const uint32_t r = i + (uint32_t)_tzcnt_u32(look);
            const WfOptInst* const in = &g->insts[r];
            bytes += in->op == WF_IR_OP_ALLOCA ? wf_ir_aux_lo(g->aux[r].imm_u64) : 0u;
            calls += in->op == WF_IR_OP_CALL || in->op == WF_IR_OP_CALL_IND ? 1u : 0u;
            // The code of one that calls itself stays, and that is where its calls are. A two-way phi has rows that B1 made for it in the blocks
            // before.
            ok = (in->op != WF_IR_OP_CALL || always || g->aux[r].alias_id != g->sym_id) && (in->op != WF_IR_OP_ALLOCA || in->op0 == BUSTER_WF_IR_VAL_NONE) &&
                 (in->op != WF_IR_OP_PHI2 || (in->op0 - g->param_count < r - g->param_count && in->op1 - g->param_count < r - g->param_count));
        }
    }
    const uint32_t where = always ? WF_INL_MAY : ok ? wf_inl_worth(mc, rule, fi, n + (uint32_t)g->promo_cost_adj, calls) : 0u;
    ok = ok && params == g->param_count && where != 0u;
    uint16_t extra_flags = (uint16_t)(where & (WF_INL_FEW | WF_INL_LOOPS));
    if (ok)
    {
        for (uint32_t i = 0u; i < g->param_count; i += 1u)
        {
            if (g->insts[i].ty == WF_IR_TY_PTR)
            {
                extra_flags |= WF_INL_PTR_PARAM;
                break;
            }
        }
        if ((g->flags & BUSTER_WF_IR_FN_HAS_AGG_OPS) != 0u && g->home_count > 0u &&
            (f->flags & (WF_INL_ALWAYS | WF_INL_NEEDED)) == 0u)
        {
            extra_flags |= WF_INL_AGG_HOMES;
        }
    }
    f->flags |= extra_flags;
    f->bytes = bytes < UINT32_MAX ? (uint32_t)bytes : UINT32_MAX;
    // Each call that waits for another one's end would keep a large object in the frame, too.
    return ok && returns != 0u && (always || bytes <= BUSTER_WF_INL_FRAME) && !wf_inl_returns_twice(mc, g);
}

// The most rows that ordinary functions may bring one of so many TOKENS, which itself has about half as many rows.
static inline uint32_t wf_inl_most(uint32_t tokens)
{
    return tokens + 2000u;
}

// Begins a lowering of function FI, be it the first one or not: what the last function brought and left is nothing to this one.
static inline void wf_inl_start(WfB1ModuleCtx* mc, uint32_t fi)
{
    WfInline* const inl = &mc->inl;
    inl->fn_flags = 0u;
    inl->grown = 0u;
    inl->most = wf_inl_most(mc->eng->opt->store.fns[fi].tok_count);
    inl->frame = 0u;
    inl->used_count = 0u;
    inl->left_count = 0u;
}

// Lowers function FI, whose callees have been, and says what its calls become. Its rows are kept either way.
static void wf_inl_lower(WfB1ModuleCtx* mc, uint32_t fi)
{
    WfInline* const inl = &mc->inl;
    WfInlFn* const f = &inl->fns[fi];
    const uint32_t lists = inl->list_count;
    const uint32_t lanes = inl->lane_count;
    const uint32_t funcs = mc->mod->func_count;
    const WfDiagMark diag_mark = wf_diag_mark(mc->eng);
    bool built = wf_b1_sink_lower_fn(mc, fi);
    if (!built && mc->last_refused == WF_B1_REFUSE_CAP_EXCEEDED && !mc->eng->failed)
    {
        inl->list_count = lists;
        inl->lane_count = lanes;
        wf_diag_rewind(mc->eng, diag_mark);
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
    f->flags = (uint16_t)((f->flags & (WF_INL_MAY | WF_INL_NEEDED | WF_INL_ALWAYS)) | inl->fn_flags | (built && mc->ssa->has_goto ? WF_INL_GOTO : 0u));
    f->lists = lists;
    f->list_count = moved ? 0u : inl->list_count - lists;
    f->state = built && (f->flags & WF_INL_MAY) != 0u && wf_inl_judge(mc, fi, g) ? WF_INL_TAKEN : WF_INL_CALLED;
    if (f->state == WF_INL_TAKEN)
    {
        wf_inl_note_rows(mc, f, g);
        inl->fn_of_sym[g->sym_id] = f->state == WF_INL_TAKEN ? fi + 1u : 0u;
    }
    else
    {
        inl->list_count = lists;
        inl->lane_count = lanes;
    }
}

// Whether calls of ID may take its body, or must. One that is being lowered itself isn't decided yet, and only its calls until then stay.
static bool wf_inl_may_take(WfB1ModuleCtx* mc, uint32_t id)
{
    const uint32_t fi = mc->inl.fns != NULL ? wf_inl_callee(mc, id) : UINT32_MAX;
    return fi != UINT32_MAX && (mc->inl.fns[fi].state != WF_INL_CALLED || (mc->inl.fns[fi].flags & WF_INL_NEEDED) != 0u);
}

static void wf_inl_read_only(void* data, const uint32_t* fns, uint32_t at)
{
    wf_inl_lower((WfB1ModuleCtx*)data, fns[at]);
}

// How far the callees of a function are lowered before it.
typedef struct WfInlStep WfInlStep;
struct WfInlStep
{
    uint32_t at;  // the call, or the token, that comes next
    bool through; // a callee calls through a pointer
    bool names;   // the tokens are looked through, for names without a call
    WfInlRoom room;
};

// Adds what a call of function FI may bring to the ROOM of function CALLER. The bodies that its calls through a pointer take are mostly small,
// and one that needs more has another try with eight times the room.
static inline void wf_inl_add_room(const WfB1ModuleCtx* mc, uint32_t caller, uint32_t fi, WfInlRoom* room)
{
    const WfInlFn* const f = &mc->inl.fns[fi];
    const bool always = (f->flags & WF_INL_ALWAYS) != 0u;
    if (f->state == WF_INL_TAKEN && (always || room->ordinary <= wf_inl_most(mc->eng->opt->store.fns[caller].tok_count)))
    {
        const WfOptFunc* const g = &mc->mod->funcs[f->func];
        room->insts += g->inst_count + 32u + f->through * 16u;
        room->blocks += g->block_count + 1u + f->through * 2u;
        room->vars += g->home_count + g->param_count + 2u + f->through * 2u;
        room->objects += f->objects;
        room->ordinary += always ? 0u : g->inst_count;
    }
}

// Lowers function ROOT with LOWER if it hasn't been, after every function that may go into it, each one's callees first. A function that
// is only named may go into it as well, where a callee calls through a pointer.
static void wf_inl_prepare(WfB1ModuleCtx* mc, uint32_t root, WfInlRead* lower, void* data)
{
    WfInline* const inl = &mc->inl;
    uint32_t fns[BUSTER_WF_INL_DEPTH]; // each goes into the one before it
    WfInlStep steps[BUSTER_WF_INL_DEPTH];
    uint32_t depth = inl->fns[root].state == WF_INL_NEW ? 1u : 0u;
    fns[0] = root;
    steps[0] = (WfInlStep){ 0 };
    inl->fns[root].state = depth != 0u ? WF_INL_OPEN : inl->fns[root].state;
    while (depth != 0u && !mc->eng->failed)
    {
        const uint32_t fn = fns[depth - 1u];
        (void)wf_opt_names_for(mc->eng, fn);
        WfInlStep* const step = &steps[depth - 1u];
        const uint32_t callee = step->names ? wf_inl_next_name(mc, fn, &step->at) : wf_inl_next_call(inl, fn, &step->at);
        if (callee == UINT32_MAX && step->through && !step->names)
        {
            step->names = true;
            step->at = 0u;
        }
        else if (callee == UINT32_MAX)
        {
            depth -= 1u;
            inl->needs = step->room;
            lower(data, fns, depth);
            inl->needs = (WfInlRoom){ 0 };
            if (depth != 0u && !steps[depth - 1u].names)
            {
                wf_inl_add_room(mc, fns[depth - 1u], fn, &steps[depth - 1u].room);
                steps[depth - 1u].through = steps[depth - 1u].through || inl->fns[fn].through != 0u;
            }
        }
        else if (inl->fns[callee].state == WF_INL_NEW && depth < BUSTER_WF_INL_DEPTH)
        {
            inl->fns[callee].state = WF_INL_OPEN;
            fns[depth] = callee;
            steps[depth] = (WfInlStep){ 0 };
            depth += 1u;
        }
        else if (!step->names)
        {
            wf_inl_add_room(mc, fn, callee, &step->room);
            step->through = step->through || (inl->fns[callee].state == WF_INL_TAKEN && inl->fns[callee].through != 0u);
        }
    }
}

// When a caller passes an addressed <= 16B scalar local alloca (or late_sub) pointer into an inlined callee,
// re-arm scalar promotion on that exact variable since inlining may remove the address escape (#5759).
BUSTER_WF_OPT_B1_SCAL_OZ
static void wf_inl_note_small_alloca_arg_cold(WfOptSsaBuilder* ssa, const uint32_t* args, uint32_t nargs)
{
    for (uint32_t i = 0u; i < nargs && ssa->addr_taken_small_scalars != 0u; i += 1u)
    {
        uint32_t a = args[i];
        if ((a & BUSTER_WF_IR_SSA_READ_TAG) != 0u)
        {
            const uint32_t r = a & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (r < ssa->ssa_read_count)
            {
                const WfOptSsaVar* const pv = &ssa->vars[ssa->ssa_read_var[r]];
                if (pv->is_stack_homed == 0u && pv->def_count == 1u)
                {
                    a = pv->last_def_val;
                }
            }
        }
        if (a < ssa->draft_count && ssa->draft_inst[a].ty == WF_IR_TY_PTR)
        {
            const uint8_t aop = ssa->draft_inst[a].op;
            uint32_t aid = BUSTER_WF_IR_VAL_NONE;
            uint32_t disp = 0u;
            if (aop == WF_IR_OP_ALLOCA)
            {
                const uint32_t asz = wf_ir_aux_lo(ssa->draft_aux[a].imm_u64);
                if (a == ssa->late_alloca_id || (asz >= 1u && asz <= 16u && (asz & (asz - 1u)) == 0u))
                {
                    aid = a;
                }
            }
            else if (aop == WF_IR_OP_PTRADD && ssa->draft_inst[a].op0 == ssa->late_alloca_id)
            {
                const uint32_t oi = ssa->draft_inst[a].op1;
                if (oi < ssa->draft_count && ssa->draft_inst[oi].op == WF_IR_OP_ICONST &&
                    ssa->draft_aux[oi].imm_u64 <= UINT32_MAX)
                {
                    aid = ssa->late_alloca_id;
                    disp = (uint32_t)ssa->draft_aux[oi].imm_u64;
                }
            }
            if (aid == ssa->late_alloca_id)
            {
                const uint32_t v = wf_opt_ssa_find_late_vid(ssa, (uint64_t)disp);
                if (v < ssa->var_count)
                {
                    WfOptSsaVar* const sv = &ssa->vars[v];
                    if ((sv->read_flags & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u)
                    {
                        sv->read_flags = (uint8_t)((sv->read_flags & ~BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) |
                                                   BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL |
                                                   BUSTER_WF_SSA_VAR_REARMED_SMALL);
                        ssa->unaddressed_small_scalars += 1u;
                        ssa->addr_taken_small_scalars -= 1u;
                    }
                }
            }
            else if (aid != BUSTER_WF_IR_VAL_NONE && ssa->addr_scal_count != 0u)
            {
                const bool use_list = ssa->addr_scal_count <= 64u;
                const uint32_t nscan = use_list ? (uint32_t)ssa->addr_scal_count : ssa->var_count;
                uint32_t rem = ssa->addr_taken_small_scalars;
                for (uint32_t k = 0u; k < nscan && rem != 0u; k += 1u)
                {
                    const uint32_t v = use_list ? (uint32_t)ssa->addr_scal_vids[k] : k;
                    WfOptSsaVar* const sv = &ssa->vars[v];
                    if ((sv->read_flags & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u)
                    {
                        if (sv->alloca_inst == aid && sv->alloca_off == disp)
                        {
                            sv->read_flags = (uint8_t)((sv->read_flags & ~BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) |
                                                       BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL |
                                                       BUSTER_WF_SSA_VAR_REARMED_SMALL);
                            ssa->unaddressed_small_scalars += 1u;
                            ssa->addr_taken_small_scalars -= 1u;
                            if (use_list)
                            {
                                ssa->addr_scal_count -= 1u;
                                ssa->addr_scal_vids[k] = ssa->addr_scal_vids[ssa->addr_scal_count];
                            }
                            if (ssa->small_scal_count < 128u && v <= UINT16_MAX)
                            {
                                ssa->small_scal_vids[ssa->small_scal_count++] = (uint16_t)v;
                            }
                            else
                            {
                                ssa->small_scal_count = 129u;
                            }
                            break;
                        }
                        rem -= 1u;
                    }
                }
            }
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
    if (fi != UINT32_MAX && mc->inl.fns[fi].state == WF_INL_TAKEN && fns[fi].fenv_access == fc->fn_desc->fenv_access && wf_inl_here(fc, fi, true))
    {
        const WfOptFunc* const g = &mc->mod->funcs[mc->inl.fns[fi].func];
        bool fits = g->param_count == nargs && g->ret_ty == ret &&
                    (BUSTER_LIKELY((mc->inl.fns[fi].flags & WF_INL_AGG_HOMES) == 0u) ||
                     fc->fn_desc->tok_count <= 512u);
        for (uint32_t i = 0u; i < nargs && fits; i += 1u)
        {
            const uint8_t ty = mc->mod->param_tys[g->param_off + i];
            fits = wf_opt_ssa_val_ty(fc->ssa, args[i]) == ty &&
                   (ty != WF_IR_TY_AGG || mc->mod->param_agg_sizes[g->param_off + i] == wf_type_byte_size(mc->eng, wf_ty_strip_bitfield(wtys[i])));
        }
        result = fits && wf_inl_grows(mc, &mc->inl, fi) ? fi : UINT32_MAX;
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
