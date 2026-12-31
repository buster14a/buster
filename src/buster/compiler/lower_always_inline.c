// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Calls of always_inline functions, expanded where they stand (#5830). Included by compiler/lower.c.
//
// clang expands these calls at -O0 too, and headers count on it: the intrinsics are such functions, and a C17 `inline`
// one without an external definition (6.7.4p7) has no other body to call. An expansion is a statement expression whose
// block is the kept-back body: the arguments go to slots of the caller's frame, the names the caller hides get their
// file-scope meaning back, and the body is lowered from a slice of the lazy tile. A body that can't stand inside another
// function, or that is better off with registers of its own, is called as before.
//
// Above -O0 the bodies are in the optimizer's store, for the functions that take -O0's code there (#6080).

// These functions run once an expansion, hundreds of times in a unit that has any, and never in most units: away from the
// hot text, but optimized for speed, which `cold` isn't.
#define BUSTER_WF_AI_TEXT __attribute__((noinline BUSTER_WF_PLACED(".text.unlikely.")))

#define BUSTER_WF_AI_MAX_FNS 4095u
#define BUSTER_WF_AI_NAMES 16384u // of all bodies; one without room has its filter alone
#define BUSTER_WF_AI_LATE_ROWS 8192u
#define BUSTER_WF_AI_MAX_PARAMS 16384u
#define BUSTER_WF_AI_MAX_DEFS 65535u
#define BUSTER_WF_AI_MAX_DEPTH 8u
// Only a body of one statement and at most this many tokens is expanded, unless there is nothing to call: the compiler
// lowers it again at each call, and longer ones spend little of their time in the call.
#define BUSTER_WF_AI_MAX_TOKENS 32u
// Nested calls multiply: BLAKE3's portable rounds hold 56 copies of one function. One outermost call expands this many
// body tokens at most, then calls.
#define BUSTER_WF_AI_MAX_CALL_TOKENS 256u
// Every expansion of a body that defines a struct, union or enum makes another type, and a unit has 8,191 of them.
#define BUSTER_WF_AI_MAX_TAG_EXPANSIONS 512u
// The same limit for bodies that have nothing to call.
#define BUSTER_WF_AI_MAX_NEEDED_TOKENS 16384u
// One function's text expands this many, so that its labels stay well inside the 32,768 of a flush.
#define BUSTER_WF_AI_MAX_FN_TOKENS 65536u

// What a body holds, one bit a property.
enum WfAlwaysInlineFlags
{
    WF_AI_REFUSE = 0x01u,   // it can't be expanded
    WF_AI_EARLY = 0x02u,    // a `return` before its last statement
    WF_AI_LOOP = 0x04u,     // a loop, whose variables would lose their registers
    WF_AI_WRITES = 0x08u,   // an assignment, `++`, `--`, a va_* builtin or an address taken: a parameter may change
    WF_AI_ADDRESS = 0x10u,  // an address taken with `&`
    WF_AI_REACHES = 0x20u,  // it may reach an object of the caller: a pointer parameter, a global or another call
    WF_AI_TAGS = 0x40u,     // it names a tag
    WF_AI_NEW_TAGS = 0x80u, // it may define one
    WF_AI_ONE = 0x100u,     // one statement or none
    WF_AI_BUSY = 0x200u,    // it is being read: a function that reaches itself
};

typedef struct WfAlwaysInlineFn WfAlwaysInlineFn;
struct WfAlwaysInlineFn
{
    uint64_t names; // bit `id & 63` for each name the body uses, member names left out
    uint32_t def;
    uint32_t param_off;
    uint32_t return_at; // the last statement's `return`, from the body's `{`; 0 without one
    uint16_t nparams;
    uint16_t flags;
    uint32_t name_from; // the names, member names among them, in WfAlwaysInline.names, each once
    uint32_t name_count; // BUSTER_WF_AI_NAMES without room
    uint32_t late_from; // the rows of WfEngine.late_names that have one of them, in WfAlwaysInline.late_rows, if late_turn is that one's
    uint32_t late_count;
    uint32_t late_turn;
    uint32_t last_name;     // the highest of them
    uint32_t name_bits[16]; // bit `id & 511` for each
};

typedef struct WfAlwaysInline WfAlwaysInline;
struct WfAlwaysInline
{
    uint32_t unit;
    uint32_t listed; // the kept-back definitions that def_names has the always_inline ones of
    uint32_t def_count;
    uint32_t fn_count;
    uint32_t param_used;
    uint32_t tag_expansions;
    uint32_t call_tokens;
    uint32_t fn_name; // the function being lowered, and the tokens expanded in it
    uint32_t fn_tokens;
    uint32_t clock; // late_clock in the outermost body
    uint32_t name_used;
    uint32_t late_used;
    uint32_t late_turn; // counts the times that late_rows began anew
    uint64_t late_key;  // the state of WfEngine.late_names that it is made from
    uint32_t depth;
    uint32_t active[BUSTER_WF_AI_MAX_DEPTH];
    // The functions read so far, then all definitions, by name. A unit calls few of the thousands that its headers define:
    // a call looks through the first list, and the first call of a function through the second, 16 names at a time.
    uint32_t fn_names[BUSTER_WF_AI_MAX_FNS + 17u] __attribute__((aligned(64)));
    uint32_t def_names[BUSTER_WF_AI_MAX_DEFS + 17u] __attribute__((aligned(64)));
    uint16_t defs[BUSTER_WF_AI_MAX_DEFS + 1u];
    WfAlwaysInlineFn fns[BUSTER_WF_AI_MAX_FNS];
    uint32_t param_ids[BUSTER_WF_AI_MAX_PARAMS];
    uint32_t param_types[BUSTER_WF_AI_MAX_PARAMS];
    uint32_t names[BUSTER_WF_AI_NAMES + 16u];
    uint32_t late_rows[BUSTER_WF_AI_LATE_ROWS];
};

// How many definitions there are to look through: the optimizer's, which has every body of the unit where it runs, or the
// kept-back ones.
static inline uint32_t wf_ai_def_count(const WfEngine* eng)
{
#if BUSTER_WF_OPT
    return wf_opt_should_capture(eng) ? eng->opt->store.fn_count : eng->inl_def_count;
#else
    return eng->inl_def_count;
#endif
}

#if BUSTER_WF_OPT
// Captured function I as the definition that -O0 would have kept back. The unit has ended, so all that its declarations say
// is known: whether one of them is always_inline, and whether one makes the definition external (C17 6.7.4p7).
BUSTER_WF_AI_TEXT
static WfDeferredInline wf_ai_captured_def(const WfEngine* eng, uint32_t i)
{
    const WfOptFnDesc* const fn = &eng->opt->store.fns[i];
    const WfBind b = eng->binds[fn->name_id];
    const uint32_t flags = fn->flags;
    const bool kept = (flags & (BUSTER_WF_OPT_FN_DEFERRED_INLINE | BUSTER_WF_OPT_FN_OLD_STYLE | BUSTER_WF_OPT_FN_WEAK)) == BUSTER_WF_OPT_FN_DEFERRED_INLINE;
    uint8_t inl = kept && (b & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u ? BUSTER_WF_INL_ALWAYS : 0u;
    inl |= (flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u ? BUSTER_WF_INL_VARIADIC : 0u;
    inl |= (flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u ? BUSTER_WF_INL_PARAMS_LAZY : 0u;
    inl |= (flags & BUSTER_WF_OPT_FN_C99_INLINE) != 0u && !wf_bind_fn_needs_extdef(b) ? BUSTER_WF_INL_C99_ONLY : 0u;
    return (WfDeferredInline){
        .name_id = fn->name_id,
        .ret_ty = fn->wf_ret_ty,
        .fn_flags = fn->wf_fn_flags,
        .nparams = fn->nparams,
        .param_off = fn->param_off,
        .tok_off = fn->tok_off,
        .data_off = fn->data_off,
        .tok_count = fn->tok_count,
        .body_src_off = 0u,
        .inl_flags = inl,
        .is_extension = (fn->wf_fn_flags & BUSTER_WF_FN_EXTENSION_BIT) != 0u,
        .fenv_access = fn->fenv_access,
        .vis = fn->pragma_visibility,
        .pack = fn->pragma_pack,
        .ov_limit = fn->ov_limit,
    };
}
#endif

// Definition i: of the kept-back ones at defs or, put together in room, of the optimizer's.
static inline const WfDeferredInline* wf_ai_def(const WfEngine* eng, const WfDeferredInline* defs, uint32_t i, WfDeferredInline* room)
{
#if BUSTER_WF_OPT
    const bool captured = wf_opt_should_capture(eng);
    if (captured)
    {
        *room = wf_ai_captured_def(eng, i);
    }
    return captured ? room : defs + i;
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(room);
    return defs + i;
#endif
}

// Brings def_names up to the definitions kept back so far. False when they are too many.
BUSTER_WF_UNLIKELY_OZ
static bool wf_ai_list_defs_cold(WfEngine* eng, WfAlwaysInline* st)
{
    const WfDeferredInline* const defs = (const WfDeferredInline*)eng->inl_defs;
    const uint32_t count = wf_ai_def_count(eng);
    const bool fits = count < BUSTER_WF_AI_MAX_DEFS;
    uint32_t n = st->def_count;
#if BUSTER_WF_OPT
    // Also of the functions behind the one that is being read.
    const uint32_t names = wf_opt_names_in_body(eng, BUSTER_WF_OPT_NAMES_END);
#endif
    if (fits && st->listed == 0u)
    {
        // The list is written at once, and a page that faults costs several times one mapped here.
        const uintptr_t start = (uintptr_t)st->def_names & ~(uintptr_t)4095u;
        (void)madvise((void*)start, (uintptr_t)(st->def_names + count) - start, BUSTER_WF_MADV_POPULATE_WRITE);
    }
    for (uint32_t i = st->listed; i < count && fits; i += 1u)
    {
        WfDeferredInline room;
        const WfDeferredInline* const d = wf_ai_def(eng, defs, i, &room);
        st->def_names[n] = d->name_id;
        st->defs[n] = (uint16_t)i;
        n += (d->inl_flags & BUSTER_WF_INL_ALWAYS) != 0u ? 1u : 0u;
    }
#if BUSTER_WF_OPT
    (void)wf_opt_names_in_body(eng, names);
#endif
    st->def_count = n;
    st->listed = fits ? count : st->listed;
    return fits;
}

BUSTER_WF_COLD
static void wf_ai_rename_fn_cold(WfEngine* eng, uint32_t old_id, uint32_t new_id)
{
    WfAlwaysInline* const st = eng->always_inline;
    if (st != NULL && st->unit == eng->always_inline_unit)
    {
        for (uint32_t i = 0u; i < st->def_count; i += 1u)
        {
            if (st->def_names[i] == old_id)
            {
                st->def_names[i] = new_id;
            }
        }
        for (uint32_t i = 0u; i < st->fn_count; i += 1u)
        {
            if (st->fn_names[i] == old_id)
            {
                st->fn_names[i] = new_id;
            }
        }
    }
}

// Copies definition d's body into the lazy tile with its depths and masks. Returns the position of its `{`. The caller
// has checked that it fits and gives lazy_tile_used back.
BUSTER_WF_AI_TEXT
static uint32_t wf_ai_place_body(WfEngine* eng, const WfDeferredInline* d)
{
    WfTile* const lt = eng->lazy_tile;
    const uint32_t base = (eng->lazy_tile_used + 63u) & ~63u;
    wf_slice_cursor(eng, base + d->tok_count + 64u);
#if BUSTER_WF_OPT
    if (wf_opt_should_capture(eng))
    {
        const WfOptUnitStore* const s = &eng->opt->store;
        memcpy(lt->kind + base, s->tok_kind + d->tok_off, d->tok_count);
        memcpy(lt->data + base, s->tok_data + d->data_off, (size_t)d->tok_count * sizeof(uint32_t));
    }
    else
#endif
    if ((d->inl_flags & BUSTER_WF_INL_IN_TILE) != 0u)
    {
        memcpy(lt->kind + base, eng->main_tile->kind_buf0 + d->tok_off, d->tok_count);
        memcpy(lt->data + base, eng->main_tile->base_data + d->data_off, (size_t)d->tok_count * sizeof(uint32_t));
    }
    else if ((d->inl_flags & BUSTER_WF_INL_DATA_PACKED) != 0u)
    {
        wf_inl_expand_data_cold((const uint8_t*)eng->inl_data + d->tok_off, eng->inl_data + d->data_off, lt->kind + base,
                                lt->data + base, d->tok_count);
        if (d->tok_count > 0u)
        {
            lt->data[base] = d->body_src_off;
        }
    }
    else
    {
        memcpy(lt->kind + base, eng->inl_kind + d->tok_off, d->tok_count);
        memcpy(lt->data + base, eng->inl_data + d->data_off, (size_t)d->tok_count * sizeof(uint32_t));
    }
    wf_lazy_structure_slice(lt, base, d->tok_count);
    return base;
}

static inline bool wf_ai_room(const WfEngine* eng, uint32_t tokens)
{
    return ((eng->lazy_tile_used + 63u) & ~63u) + tokens + 192u <= BUSTER_WF_TILE_MAX;
}

// Token kinds a body's reading asks about.
enum WfAlwaysInlineClass
{
    WF_AIC_REFUSE = 0x01u,
    WF_AIC_LOOP = 0x02u,
    WF_AIC_WRITE = 0x04u,
    WF_AIC_TAG = 0x08u,
    WF_AIC_AMP = 0x20u,
    WF_AIC_RETURN = 0x40u,
    WF_AIC_VALUE_END = 0x80u, // a `&` behind it is the binary one
};

// `static` gives each copy an object of its own, `goto` and `asm goto` name the function's labels, and an asm
// statement's registers are the function's. A `switch` has its own table state.
static const uint8_t wf_ai_class[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = WF_AIC_VALUE_END,
    [WF_TOK_INT] = WF_AIC_VALUE_END,
    [WF_TOK_INT64] = WF_AIC_VALUE_END,
    [WF_TOK_CHAR] = WF_AIC_VALUE_END,
    [WF_TOK_FLOAT] = WF_AIC_VALUE_END,
    [WF_TOK_RBRACKET] = WF_AIC_VALUE_END,
    [WF_TOK_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_ADD_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_SUB_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_MUL_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_DIV_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_MOD_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_AND_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_OR_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_XOR_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_SHL_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_SHR_ASSIGN] = WF_AIC_WRITE,
    [WF_TOK_INC] = WF_AIC_WRITE,
    [WF_TOK_DEC] = WF_AIC_WRITE,
    [WF_TOK_KW_BUILTIN_VA_START] = WF_AIC_REFUSE,
    [WF_TOK_KW_BUILTIN_VA_ARG] = WF_AIC_WRITE,
    [WF_TOK_KW_BUILTIN_VA_END] = WF_AIC_WRITE,
    [WF_TOK_KW_BUILTIN_VA_COPY] = WF_AIC_WRITE,
    [WF_TOK_AMP] = WF_AIC_AMP,
    [WF_TOK_KW_STRUCT] = WF_AIC_TAG,
    [WF_TOK_KW_UNION] = WF_AIC_TAG,
    [WF_TOK_KW_ENUM] = WF_AIC_TAG,
    [WF_TOK_KW_WHILE] = WF_AIC_LOOP,
    [WF_TOK_KW_FOR] = WF_AIC_LOOP,
    [WF_TOK_KW_DO] = WF_AIC_LOOP,
    [WF_TOK_KW_RETURN] = WF_AIC_RETURN,
    [WF_TOK_KW_STATIC] = WF_AIC_REFUSE,
    [WF_TOK_KW_THREAD_LOCAL] = WF_AIC_REFUSE,
    [WF_TOK_KW_SWITCH] = WF_AIC_REFUSE,
    [WF_TOK_KW_GOTO] = WF_AIC_REFUSE,
    [WF_TOK_KW_ASM] = WF_AIC_REFUSE,
};

static uint32_t wf_ai_fn(WfEngine* eng, WfAlwaysInline* st, uint32_t name_id, bool* ok);

// What the name at q of a body asks for: the flags it adds. The caller's names are hidden. Spellings are read only where
// the binding doesn't answer: they are cold memory.
BUSTER_WF_AI_TEXT
static uint32_t wf_ai_name_flags(WfEngine* eng, WfAlwaysInline* st, const WfAlwaysInlineFn* f, uint32_t q, bool attributes)
{
    const uint8_t* const kinds = eng->lazy_tile->kind;
    const uint32_t id = eng->lazy_tile->data[q];
    const uint32_t len = eng->ident_str_len[id];
    const uint8_t before = kinds[q - 1u];
    const uint8_t after = kinds[q + 1u];
    const WfBind b = eng->binds[id];
    bool param = false;
    for (uint32_t a = 0u; a < f->nparams && !param; a += 16u)
    {
        const __m512i ids = _mm512_loadu_si512((const void*)(st->param_ids + f->param_off + a));
        const uint32_t left = f->nparams - a;
        const __mmask16 same = _mm512_testn_epi32_mask(_mm512_xor_si512(ids, _mm512_set1_epi32((int)id)),
                                                       _mm512_set1_epi32((int)BUSTER_WF_PARAM_ID_MASK));
        param = (same & (left >= 16u ? 0xffffu : (1u << left) - 1u)) != 0u;
    }
    const uint8_t* const name = !param || attributes ? wf_ident_ptr(eng, id) : NULL;
    uint32_t result = 0u;
    if ((after == WF_TOK_COLON && (before == WF_TOK_SEMI || before == WF_TOK_LBRACE || before == WF_TOK_RBRACE)) ||
        (attributes && ((len == 7u && memcmp(name, "cleanup", 7u) == 0) || (len == 11u && memcmp(name, "__cleanup__", 11u) == 0))))
    {
        // A label, or a scope whose end runs code.
        result = WF_AI_REFUSE;
    }
    else if (param || wf_bind_sym_kind(b) == WF_SYM_TYPEDEF || (wf_bind_is_fast(b) && wf_val_is_imm(b)))
    {
        result = 0u;
    }
    else if (b == 0u && len > 10u && memcmp(name, "__builtin_", 10u) == 0)
    {
        const bool refuses = len >= 16u && memcmp(name + 10u, "alloca", 6u) == 0;
        result = refuses ? WF_AI_REFUSE : wf_library_builtin_of(eng, id) != NULL ? WF_AI_REACHES : 0u;
    }
    else if ((b == 0u && wf_func_name_is_ident(eng, id)) || (len == 6u && memcmp(name, "alloca", 6u) == 0))
    {
        // The function's own name, or a frame of its own.
        result = WF_AI_REFUSE;
    }
    else
    {
        result = WF_AI_REACHES;
        if (after == WF_TOK_LPAREN && wf_bind_sym_kind(b) == WF_SYM_FUNC && (b & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u)
        {
            bool ok = false;
            const uint32_t g = wf_ai_fn(eng, st, id, &ok);
            result = ok && (st->fns[g].flags & (WF_AI_REFUSE | WF_AI_REACHES | WF_AI_BUSY)) == 0u ? 0u : WF_AI_REACHES;
        }
    }
    return result;
}

// What the body at base holds by its tokens' kinds alone, and where its last statement returns.
BUSTER_WF_AI_TEXT
static uint32_t wf_ai_read_kinds(const WfEngine* eng, WfAlwaysInlineFn* f, uint32_t base, uint32_t count, uint32_t ret_ty)
{
    const WfTile* const lt = eng->lazy_tile;
    const uint8_t* const kinds = lt->kind;
    const __m512i class_lo = _mm512_load_si512((const void*)wf_ai_class);
    const __m512i class_hi = _mm512_load_si512((const void*)(wf_ai_class + 64u));
    const uint32_t end = base + count - 1u;
    uint32_t flags = 0u;
    uint32_t returns = 0u;
    uint32_t last_return = 0u;
    uint32_t semis = 0u;
    uint32_t braces = 0u;
    uint64_t value_before = 0u;
    for (uint32_t i = base; i < end && (flags & WF_AI_REFUSE) == 0u; i += 64u)
    {
        const uint64_t live = _bzhi_u64(~UINT64_C(0), end - i < 64u ? end - i : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
        const __m512i c = _mm512_permutex2var_epi8(class_lo, k, class_hi);
        // The pragmas of a body have taken effect where it stands: the token of one has just what holds from there on.
        const uint64_t high = _mm512_mask_cmpgt_epu8_mask(live, k, _mm512_set1_epi8((char)WF_TOK_KW_LAST)) & ~_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK));
        const uint64_t known = live & ~(uint64_t)_mm512_movepi8_mask(k);
        const uint64_t value_end = _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8((char)WF_AIC_VALUE_END));
        const uint64_t amp = _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_AMP)) & ~((value_end << 1) | value_before);
        value_before = value_end >> 63;
        flags |= (high != 0u || _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_REFUSE)) != 0u) ? WF_AI_REFUSE : 0u;
        flags |= _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_LOOP)) != 0u ? WF_AI_LOOP : 0u;
        flags |= _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_WRITE)) != 0u ? WF_AI_WRITES : 0u;
        flags |= _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_TAG)) != 0u ? WF_AI_TAGS : 0u;
        flags |= amp != 0u ? WF_AI_WRITES | WF_AI_ADDRESS : 0u;
        semis += (uint32_t)_mm_popcnt_u64(_mm512_mask_cmpeq_epi8_mask(live, k, _mm512_set1_epi8(WF_TOK_SEMI)));
        braces += (uint32_t)_mm_popcnt_u64(_mm512_mask_cmpeq_epi8_mask(live, k, _mm512_set1_epi8(WF_TOK_LBRACE)));
        const uint64_t ret = _mm512_mask_test_epi8_mask(known, c, _mm512_set1_epi8(WF_AIC_RETURN));
        returns += (uint32_t)_mm_popcnt_u64(ret);
        last_return = ret != 0u ? i + 63u - (uint32_t)_lzcnt_u64(ret) : last_return;
    }
    flags |= (flags & WF_AI_TAGS) != 0u && braces > 1u ? WF_AI_NEW_TAGS : 0u;
    flags |= semis <= 1u ? WF_AI_ONE : 0u;
    // One `return`, at the block's own level behind a statement's end, whose `;` is the body's last token.
    const bool is_void = (ret_ty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID;
    if (returns != 0u)
    {
        const uint8_t before = kinds[last_return - 1u];
        uint32_t semi = wf_next_bit(lt->semi_mask, last_return, end);
        while (semi < end && lt->brace_depth[semi] != 1u)
        {
            semi = wf_next_bit(lt->semi_mask, semi + 1u, end);
        }
        const bool last = returns == 1u && lt->brace_depth[last_return] == 1u && lt->paren_depth[last_return] == 0u &&
                          (before == WF_TOK_LBRACE || before == WF_TOK_SEMI || before == WF_TOK_RBRACE) &&
                          semi == end - 1u;
        flags |= last ? 0u : WF_AI_EARLY;
        f->return_at = last ? last_return - base : 0u;
        flags |= last && !is_void && last_return + 1u == end - 1u ? WF_AI_REFUSE : 0u;
    }
    return flags;
}

// Lists the names of the body at BASE, for wf_ai_find_late_rows_cold.
BUSTER_WF_COLD
static void wf_ai_list_names_cold(const WfEngine* eng, WfAlwaysInline* st, WfAlwaysInlineFn* f, uint32_t base, uint32_t count)
{
    const WfTile* const lt = eng->lazy_tile;
    uint32_t* const names = st->names + st->name_used;
    const uint32_t room = BUSTER_WF_AI_NAMES - st->name_used;
    uint32_t listed = 0u;
    uint32_t last = 0u;
    memset(f->name_bits, 0, sizeof(f->name_bits));
    for (uint32_t i = 0u; i < count && listed < room; i += 64u)
    {
        const uint64_t live = _bzhi_u64(~UINT64_C(0), count - i < 64u ? count - i : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(lt->kind + base + i));
        for (uint64_t m = _mm512_mask_cmpeq_epi8_mask(live, k, _mm512_set1_epi8(WF_TOK_IDENT)); m != 0u && listed < room; m &= m - 1u)
        {
            const uint32_t id = lt->data[base + i + (uint32_t)_tzcnt_u64(m)];
            const bool known = wf_find_word(names, listed, id) != listed;
            names[listed] = id;
            listed += known ? 0u : 1u;
            last = last > id ? last : id;
            f->name_bits[id >> 5 & 15u] |= UINT32_C(1) << (id & 31u);
        }
    }
    if (listed == room)
    {
        last = UINT32_MAX;
        memset(f->name_bits, 0xff, sizeof(f->name_bits));
    }
    f->last_name = last;
    f->name_from = st->name_used;
    f->name_count = listed < room ? listed : BUSTER_WF_AI_NAMES;
    st->name_used += listed;
}

// What the names of the body at base add to f's flags, and which they are.
BUSTER_WF_AI_TEXT
static void wf_ai_read_names(WfEngine* eng, WfAlwaysInline* st, WfAlwaysInlineFn* f, uint32_t base, uint32_t count)
{
    const WfTile* const lt = eng->lazy_tile;
    const uint32_t end = base + count - 1u;
    uint32_t flags = f->flags;
    uint64_t names = 0u;
    bool attributes = false;
    for (uint32_t i = base; i < end && (flags & WF_AI_REFUSE) == 0u; i += 64u)
    {
        const uint64_t live = _bzhi_u64(~UINT64_C(0), end - i < 64u ? end - i : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(lt->kind + i));
        const __m512i before = _mm512_loadu_si512((const void*)(lt->kind + i - 1u));
        const uint64_t member = (uint64_t)_mm512_cmpeq_epi8_mask(before, _mm512_set1_epi8(WF_TOK_DOT)) |
                                (uint64_t)_mm512_cmpeq_epi8_mask(before, _mm512_set1_epi8(WF_TOK_ARROW));
        attributes = attributes || _mm512_mask_cmpeq_epi8_mask(live, k, _mm512_set1_epi8(WF_TOK_KW_ATTRIBUTE)) != 0u;
        // A name at a time: what it means is in tables indexed by it.
        for (uint64_t m = _mm512_mask_cmpeq_epi8_mask(live & ~member, k, _mm512_set1_epi8(WF_TOK_IDENT)); m != 0u; m &= m - 1u)
        {
            const uint32_t q = i + (uint32_t)_tzcnt_u64(m);
            names |= UINT64_C(1) << (lt->data[q] & 63u);
            flags |= wf_ai_name_flags(eng, st, f, q, attributes);
        }
    }
    f->names = names;
    f->flags = (uint16_t)flags;
}

// Reads the function of definition def_idx: what its body holds, and if it may be expanded, its parameters and names. The
// names of the function being lowered are hidden meanwhile, as they are for its lazy parameter lists.
BUSTER_WF_AI_TEXT
static uint32_t wf_ai_read_fn(WfEngine* eng, WfAlwaysInline* st, uint32_t def_idx)
{
    WfDeferredInline room;
    const WfDeferredInline* const d = wf_ai_def(eng, (const WfDeferredInline*)eng->inl_defs, def_idx, &room);
    const uint32_t index = st->fn_count++;
    WfAlwaysInlineFn* const f = &st->fns[index];
    st->fn_names[index] = d->name_id;
    *f = (WfAlwaysInlineFn){ .def = def_idx, .param_off = st->param_used, .flags = WF_AI_REFUSE };
    const uint32_t ret = d->ret_ty;
    const uint32_t saved_used = eng->lazy_tile_used;
    WfTile* const saved_tile = eng->tile;
    const uint32_t list = (d->inl_flags & BUSTER_WF_INL_PARAMS_LAZY) != 0u ? d->nparams : 0u;
    const bool needed = (d->inl_flags & BUSTER_WF_INL_C99_ONLY) != 0u;
    const bool scalar_or_struct = !wf_ty_is_i128(ret) && !wf_ty_is_ldouble(ret) && !wf_ty_is_float128(ret);
    uint32_t flags = WF_AI_REFUSE;
    if (scalar_or_struct && (needed || d->tok_count <= BUSTER_WF_AI_MAX_TOKENS) && (d->inl_flags & (BUSTER_WF_INL_VARIADIC | BUSTER_WF_INL_KR_PROMOTED)) == 0u && !eng->failed &&
        d->fn_flags >> BUSTER_WF_FN_VM_LIST_SHIFT == 0u &&
        wf_ai_room(eng, d->tok_count + list + 128u) && st->param_used + BUSTER_WF_MAX_PARAMS + 16u <= BUSTER_WF_AI_MAX_PARAMS)
    {
        const uint32_t body = wf_ai_place_body(eng, d);
        flags = wf_ai_read_kinds(eng, f, body, d->tok_count, ret);
        flags |= needed || (flags & (WF_AI_ONE | WF_AI_EARLY | WF_AI_LOOP)) == WF_AI_ONE ? 0u : WF_AI_REFUSE;
        if ((flags & WF_AI_REFUSE) == 0u && (d->inl_flags & BUSTER_WF_INL_PARAMS_LAZY) != 0u)
        {
            const uint32_t base = wf_lazy_prepare_tile_slice_cold(eng, d->param_off, list);
            WfTile* const lt = eng->lazy_tile;
            const uint32_t rp = base + list;
            lt->kind[rp] = WF_TOK_RPAREN;
            lt->paren_depth[rp] = 0u;
            lt->kind[rp + 1u] = WF_TOK_LBRACE;
            const bool saved_tile_data_packed = eng->tile_data_packed;
            eng->tile = lt;
            eng->tile_data_packed = false;
            WfFnParamRes pr = {
                .dst_pids = st->param_ids + st->param_used,
                .dst_ptys = st->param_types + st->param_used,
                .may_be_names = true,
            };
            const uint32_t saved_known = eng->tags_known;
            const uint32_t saved_protos = eng->protos_known;
            const uint32_t saved_places = eng->places_known;
            eng->tags_known = d->tags_known;
            eng->protos_known = d->protos_known;
            eng->places_known = d->places_known;
            wf_read_kept_list_cold(eng, d->name_id, base, rp + 2u, ret, &pr);
            eng->tags_known = saved_known;
            eng->protos_known = saved_protos;
            eng->places_known = saved_places;
            eng->tile = saved_tile;
            eng->tile_data_packed = saved_tile_data_packed;
            f->nparams = (uint16_t)pr.nparams;
            // The sizes in its parameter list are computed at a call's entry (#5560).
            flags |= pr.is_variadic || eng->failed || pr.computes ? WF_AI_REFUSE : 0u;
        }
        else if ((flags & WF_AI_REFUSE) == 0u)
        {
            f->nparams = (uint16_t)d->nparams;
#if BUSTER_WF_OPT
            if (wf_opt_should_capture(eng))
            {
                memcpy(st->param_ids + st->param_used, eng->opt->store.param_ids + d->param_off, (size_t)d->nparams * sizeof(uint32_t));
                memcpy(st->param_types + st->param_used, eng->opt->store.param_wf_tys + d->param_off, (size_t)d->nparams * sizeof(uint32_t));
            }
            else
#endif
            {
                memcpy(st->param_ids + st->param_used, eng->inl_param_ids + d->param_off, (size_t)d->nparams * sizeof(uint32_t));
                memcpy(st->param_types + st->param_used, eng->inl_param_types + d->param_off, (size_t)d->nparams * sizeof(uint32_t));
            }
        }
        st->param_used += f->nparams;
        if ((flags & WF_AI_REFUSE) == 0u)
        {
            for (uint32_t a = 0u; a < f->nparams; a += 1u)
            {
                flags |= (st->param_types[f->param_off + a] & BUSTER_WF_TY_PTR_MASK) != 0u ? WF_AI_REACHES : 0u;
            }
            f->flags = (uint16_t)(flags | WF_AI_BUSY);
            wf_ai_list_names_cold(eng, st, f, body, d->tok_count);
            wf_ai_read_names(eng, st, f, body, d->tok_count);
            flags = f->flags & ~(uint32_t)WF_AI_BUSY;
        }
        wf_slice_cursor(eng, saved_used);
    }
    f->flags = (uint16_t)flags;
    return index;
}

// The function name_id, read at its first call: its index in st->fns. *ok is false when it has no definition yet or the
// tables are full.
static uint32_t wf_ai_fn(WfEngine* eng, WfAlwaysInline* st, uint32_t name_id, bool* ok)
{
    const uint32_t count = st->fn_count;
    uint32_t result = wf_find_word(st->fn_names, count, name_id);
    *ok = result < count;
    if (!*ok && wf_ai_def_count(eng) != 0u && count < BUSTER_WF_AI_MAX_FNS &&
        (st->listed == wf_ai_def_count(eng) || wf_ai_list_defs_cold(eng, st)))
    {
        const uint32_t at = wf_find_word(st->def_names, st->def_count, name_id);
        const WfHiddenScopes hidden = at < st->def_count ? wf_hide_scopes(eng) : (WfHiddenScopes){ 0 };
        *ok = at < st->def_count && !hidden.rows.no_room;
        if (*ok)
        {
            const uint16_t saved_scope = eng->local_scope_depth;
            eng->local_scope_depth = 0u;
#if BUSTER_WF_OPT
            const bool stored = wf_opt_should_capture(eng);
            const uint32_t names = stored ? wf_opt_names_for(eng, st->defs[at]) : 0u;
#endif
            result = wf_ai_read_fn(eng, st, st->defs[at]);
#if BUSTER_WF_OPT
            if (stored)
            {
                (void)wf_opt_names_for(eng, names);
            }
#endif
            eng->local_scope_depth = saved_scope;
            wf_show_scopes(eng, hidden);
        }
    }
    return result;
}

// The unit's state, mapped by the first call of an always_inline function. NULL without memory.
BUSTER_WF_COLD
static WfAlwaysInline* wf_ai_state_cold(WfEngine* eng)
{
    if (eng->always_inline == NULL)
    {
        void* const m = mmap(NULL, sizeof(WfAlwaysInline), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->always_inline = m != MAP_FAILED ? m : NULL;
    }
    WfAlwaysInline* const st = eng->always_inline;
    if (st != NULL && st->unit != eng->always_inline_unit)
    {
        memset(st, 0, offsetof(WfAlwaysInline, fn_names));
        st->unit = eng->always_inline_unit;
    }
    return st;
}

// Whether a call of f is expanded in the function being lowered. The answer rests on the function and the definitions
// before it alone, never on where a tile ends.
static bool wf_ai_expands(const WfEngine* eng, const WfAlwaysInline* st, uint32_t fi)
{
    const WfAlwaysInlineFn* const f = &st->fns[fi];
    WfDeferredInline room;
    const WfDeferredInline* const d = wf_ai_def(eng, (const WfDeferredInline*)eng->inl_defs, f->def, &room);
    const uint32_t flags = f->flags;
    // An inline definition without an external one has nothing to call.
    const bool must = (d->inl_flags & BUSTER_WF_INL_C99_ONLY) != 0u;
    bool result = (flags & WF_AI_REFUSE) == 0u && st->depth < BUSTER_WF_AI_MAX_DEPTH && wf_ai_room(eng, d->tok_count) &&
                  (st->depth == 0u || st->call_tokens + d->tok_count <= (must ? BUSTER_WF_AI_MAX_NEEDED_TOKENS : BUSTER_WF_AI_MAX_CALL_TOKENS)) &&
                  (st->fn_name != eng->cur_fn_name_id || st->fn_tokens + d->tok_count <= BUSTER_WF_AI_MAX_FN_TOKENS);
    result = result && ((flags & WF_AI_NEW_TAGS) == 0u || st->tag_expansions < BUSTER_WF_AI_MAX_TAG_EXPANSIONS);
    // These functions' frames can't be realigned (#5571), which a local or an addressed parameter may ask for.
    result = result && (must || (!eng->fn_is_variadic && eng->fn_n_stack_params <= 12u) || (flags & (WF_AI_ONE | WF_AI_ADDRESS)) == WF_AI_ONE);
    for (uint32_t i = 0u; i < st->depth; i += 1u)
    {
        result = result && st->active[i] != fi;
    }
    return result;
}

// Whether the function being expanded, if any, takes no address: then none of its names can be reached through one.
static inline bool wf_ai_body_is_private(const WfAlwaysInline* st)
{
    return st->depth != 0u && (st->fns[st->active[st->depth - 1u]].flags & WF_AI_ADDRESS) == 0u;
}

// The end of the argument at s: its `,` at the depth of the call's `(` at lparen, or the call's `)` rp. A comma in brackets, or between a `?` and its `:`, is an operator.
static uint32_t wf_ai_argument_end(const WfTile* tile, uint32_t s, uint32_t rp, uint32_t lparen)
{
    const uint32_t e = wf_next_comma_at(tile, s, rp, tile->paren_depth[lparen], tile->brace_depth[lparen]);
    return BUSTER_UNLIKELY(wf_may_have_comma_operator(tile->kind, s, e)) ? wf_find_comma(tile->kind, s, rp) : e;
}

// Loads v into reg as a value of the scalar type ty, as the initializer of a variable of that type is.
BUSTER_WF_AI_TEXT
static void wf_ai_load_as(WfEngine* eng, WfVal v, uint32_t ty, uint8_t reg)
{
    const uint32_t vty = wf_val_type(v);
    if (wf_ty_is_float(ty) || wf_ty_is_float(vty) || wf_ty_is_ldouble(vty) || wf_ty_is_bool(ty) || wf_ty_is_i128(vty) ||
        (wf_ty_size_log2(ty) == 3u && wf_ty_size_log2(vty) < 3u) || wf_val_is_ov(v) ||
        (vty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
    {
        v = wf_emit_cast_cold(eng, v, ty, reg);
    }
    wf_emit_load_lval(eng, v, reg);
    if ((ty & ~7u) == 0u && (ty & 3u) < 2u)
    {
        wf_emit_narrow_warm(eng, ty, reg);
    }
}

// Evaluates the argument tokens [s, e) for a parameter of type pty and returns the parameter's binding. An argument that
// nothing can change while the body runs is the parameter itself; any other is converted into a slot.
BUSTER_WF_AI_TEXT
static WfBind wf_ai_argument(WfEngine* eng, const WfAlwaysInline* st, const WfAlwaysInlineFn* f, uint32_t s, uint32_t e, uint32_t pty, uint32_t place_align)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t id = kinds[s] == WF_TOK_IDENT ? tile->data[s] : 0u;
    const WfBind b = eng->binds[id];
    const bool is_struct = (pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT;
    const bool is_vector = is_struct && wf_ty_is_vector(eng, pty);
    const bool over_aligned = place_align > wf_type_align(eng, pty);
    const bool keeps = (f->flags & WF_AI_WRITES) == 0u && !over_aligned;
    // A vector's elements can be addressed without a mark on its name, so its function may reach no memory at all.
    const bool apart = is_vector && (f->flags & WF_AI_REACHES) == 0u;
    WfBind result = 0u;
    if (e == s + 1u && id != 0u && keeps && wf_bind_is_fast(b) && wf_val_type(b) == pty && wf_ty_unatomic(eng, pty) == pty &&
        (pty & BUSTER_WF_TY_ARRAY) == 0u && (wf_type_own_quals(eng, wf_ident_code(eng, id)) & BUSTER_WF_TYPE_VOLATILE) == 0u &&
        (is_struct ? apart : (!wf_is_addr_taken_fast(eng, id) || wf_ai_body_is_private(st) || wf_val_is_imm(b))))
    {
        result = b;
    }
    else
    {
        wf_maybe_flush_mops(eng);
        const bool from_call = is_struct && kinds[s + 1u] == WF_TOK_LPAREN && wf_bind_sym_kind(b) == WF_SYM_FUNC &&
                               wf_find_rparen_depth(tile->kind, tile->paren_depth, s + 2u, e, tile->paren_depth[s + 1u]) == e - 1u;
        WfVal v = wf_lower_expr_slice(eng, s, e, WF_REG_RAX);
        (void)wf_convert_arg_invalid(eng, pty, v);
        const uint32_t vty = wf_val_type(v);
        // A called function's result has a slot of its own. An expanded one's may be the caller's object.
        if (from_call && keeps && wf_val_is_stack(v) && wf_val_is_lval(v) && vty == pty &&
            ((b & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) == 0u || apart))
        {
            result = wf_bind_local_stack(wf_val_disp(v), pty);
        }
        else
        {
            const bool wide = is_struct || wf_ty_is_i128(pty) || wf_ty_is_ldouble(pty);
            if (!is_struct && wf_ty_is_uncastable_record(eng, vty) && wf_checks_on(eng))
            {
                wf_fail_cold(eng, BUSTER_WF_ARG_ERROR); // as for a call
            }
            const bool need_16 = wide || place_align >= 16u;
            const uint32_t size = wide ? wf_type_byte_size(eng, pty) : 8u;
            if (need_16)
            {
                eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
            }
            const uint32_t pal = over_aligned ? place_align
                                              : (is_struct && (f->flags & WF_AI_ADDRESS) != 0u ? wf_type_align(eng, pty) : 0u);
            if (BUSTER_UNLIKELY(wf_fn_cannot_realign(eng, pal)))
            {
                const uint32_t alloc_sz = (size + 15u) & ~15u;
                const int32_t raw_slot = wf_frame_sub(eng, (alloc_sz > 0u ? alloc_sz : 16u) + (pal - 16u));
                const int32_t top = raw_slot + (int32_t)(pal - 16u);
                wf_maybe_flush_mops(eng);
                if (is_struct)
                {
                    if (wf_ty_is_atomic_record(eng, pty))
                    {
                        v = wf_emit_atomic_argument_cold(eng, v, pty);
                    }
                    else if (!wf_ty_is_complex(eng, pty) && wf_arg_is_member(eng, pty, vty))
                    {
                        v = wf_transparent_union_cold(eng, v, pty);
                    }
                    if (wf_ty_is_complex(eng, pty))
                    {
                        v = wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    }
                    const uint8_t sbase = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
                    const uint8_t dreg = sbase == WF_REG_RDI ? WF_REG_RCX : WF_REG_RDI;
                    wf_em_d(eng, WF_MOP_LEA_DISP | (3u << 6), dreg, WF_REG_RBP, top);
                    wf_em_d(eng, WF_MOP_AND_RI | (3u << 6), dreg, 0u, -(int32_t)pal);
                    wf_emit_rep_movsb_cold(eng, dreg, 0, sbase, wf_val_disp(v), size);
                }
                else if (wf_ty_is_ldouble(pty))
                {
                    v = wf_ty_ldouble_same(vty, pty) ? v : wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    const uint8_t sbase = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
                    const uint8_t dreg = sbase == WF_REG_RDI ? WF_REG_RCX : WF_REG_RDI;
                    wf_em_d(eng, WF_MOP_LEA_DISP | (3u << 6), dreg, WF_REG_RBP, top);
                    wf_em_d(eng, WF_MOP_AND_RI | (3u << 6), dreg, 0u, -(int32_t)pal);
                    wf_emit_ldouble_copy_cold(eng, dreg, 0, sbase, wf_val_disp(v));
                }
                else if (wf_ty_is_i128(pty))
                {
                    v = wf_ty_is_i128(vty) ? v : wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    const uint8_t sbase = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
                    const uint8_t dreg = sbase == WF_REG_RDI ? WF_REG_RCX : WF_REG_RDI;
                    wf_em_d(eng, WF_MOP_LEA_DISP | (3u << 6), dreg, WF_REG_RBP, top);
                    wf_em_d(eng, WF_MOP_AND_RI | (3u << 6), dreg, 0u, -(int32_t)pal);
                    wf_emit_i128_copy_cold(eng, dreg, 0, sbase, wf_val_disp(v));
                }
                else
                {
                    wf_ai_load_as(eng, v, pty, WF_REG_RAX);
                    wf_em_d(eng, WF_MOP_LEA_DISP | (3u << 6), WF_REG_RDI, WF_REG_RBP, top);
                    wf_em_d(eng, WF_MOP_AND_RI | (3u << 6), WF_REG_RDI, 0u, -(int32_t)pal);
                    uint32_t store_size = 2u;
                    const uint32_t store = wf_store_op_for_type(pty, &store_size);
                    wf_emit_mop_fast(eng, wf_mop_pack(store, store_size, WF_REG_RAX, WF_REG_RDI, 0u, 0u, 0));
                }
                result = wf_bind_local_aligned(top, pal, pty);
            }
            else
            {
                const uint32_t sub_sz = need_16 ? (size == 0u ? 16u : (size + 15u) & ~15u) : (size == 0u ? 8u : (size + 7u) & ~7u);
                (void)wf_frame_sub(eng, sub_sz);
                if (pal > 16u)
                {
                    wf_local_align_slot(eng, pal);
                }
                const int32_t slot = eng->fn_next_slot;
                wf_maybe_flush_mops(eng);
                if (is_struct)
                {
                    if (wf_ty_is_atomic_record(eng, pty))
                    {
                        v = wf_emit_atomic_argument_cold(eng, v, pty);
                    }
                    else if (!wf_ty_is_complex(eng, pty) && wf_arg_is_member(eng, pty, vty))
                    {
                        v = wf_transparent_union_cold(eng, v, pty);
                    }
                    if (wf_ty_is_complex(eng, pty))
                    {
                        v = wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    }
                    wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), wf_val_disp(v), size);
                }
                else if (wf_ty_is_ldouble(pty))
                {
                    v = wf_ty_ldouble_same(vty, pty) ? v : wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), wf_val_disp(v));
                }
                else if (wf_ty_is_i128(pty))
                {
                    v = wf_ty_is_i128(vty) ? v : wf_emit_cast_cold(eng, v, pty, WF_REG_RAX);
                    wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), wf_val_disp(v));
                }
                else
                {
                    wf_ai_load_as(eng, v, pty, WF_REG_RAX);
                    uint32_t store_size = 2u;
                    const uint32_t store = wf_store_op_for_type(pty, &store_size);
                    wf_emit_mop_fast(eng, wf_mop_pack(store, store_size, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
                }
                result = wf_bind_local_stack(slot, pty);
            }
        }
    }
    return result;
}

// Binds id to b with the code of its type.
static void wf_ai_bind(WfEngine* eng, uint32_t id, WfBind b, WfTypeCode code)
{
    wf_bind_push(eng, id, b, 0u);
    (void)wf_swap_local_ex(eng, id, code);
}

// Begins late_rows anew, for the rows that late_names has now.
BUSTER_WF_COLD
static void wf_ai_new_late_rows_cold(WfEngine* eng, WfAlwaysInline* st, uint64_t key)
{
    (void)wf_least_late_ids_cold(eng);
    st->late_key = key;
    st->late_turn += 1u;
    st->late_used = 0u;
}

// Finds the rows of late_names that have a name of F's. A unit can have thousands, and a body has a few of them. False without room.
BUSTER_WF_COLD
static bool wf_ai_find_late_rows_cold(const WfEngine* eng, WfAlwaysInline* st, WfAlwaysInlineFn* f)
{
    const uint32_t* const names = st->names + f->name_from;
    const uint32_t count = eng->late_name_count;
    const __m512i bits = _mm512_loadu_si512((const void*)f->name_bits);
    const __m512i last = _mm512_set1_epi32((int)f->last_name);
    uint32_t used = st->late_used;
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i low = _mm512_set1_epi32(31);
    const uint32_t* const ids = eng->late_ids;
    const uint32_t blocks = (count + 63u) / 64u;
    for (uint32_t first = 0u; first < blocks; first += 16u)
    {
        const __mmask16 has_some = _mm512_mask_cmple_epu32_mask(wf_first_rows(blocks - first), _mm512_loadu_si512((const void*)(eng->late_least + first)), last);
        // Four vectors for each block that has one.
        for (uint64_t some = _pdep_u64(has_some, UINT64_C(0x1111111111111111)) * 15u; some != 0u; some &= some - 1u)
        {
            const uint32_t row = first * 64u + (uint32_t)__builtin_ctzll(some) * 16u;
            const __m512i words = _mm512_loadu_si512((const void*)(ids + row));
            const __m512i bit = _mm512_sllv_epi32(one, _mm512_and_si512(words, low));
            const __mmask16 may = _mm512_mask_test_epi32_mask(_mm512_mask_cmple_epu32_mask(0xffffu, words, last), bit, _mm512_permutexvar_epi32(_mm512_srli_epi32(words, 5), bits));
            for (uint32_t left = BUSTER_LIKELY(may == 0u) || row >= count ? 0u : may & wf_first_rows(count - row); left != 0u && used < BUSTER_WF_AI_LATE_ROWS; left &= left - 1u)
            {
                const uint32_t at = row + (uint32_t)__builtin_ctz(left);
                const bool has = f->name_count == BUSTER_WF_AI_NAMES || wf_find_word(names, f->name_count, ids[at]) != f->name_count;
                st->late_rows[used] = at;
                used += has ? 1u : 0u;
            }
        }
    }
    const bool fits = used < BUSTER_WF_AI_LATE_ROWS;
    f->late_from = st->late_used;
    f->late_count = used - st->late_used;
    f->late_turn = fits ? st->late_turn : 0u;
    st->late_used = fits ? used : st->late_used;
    st->late_key = fits ? st->late_key : 0u; // the next one begins anew
    return fits;
}

// NAME is a function that the file hides, with a prototype that waits. Reads that for the row, at file scope, before the body has the name: a reading from inside of the body would be
// for the file's name, which this is not. One of a type that isn't supported waits on.
BUSTER_WF_COLD_OZ
static void wf_ai_read_late_proto_cold(WfEngine* eng, WfLateName* name, uint32_t id)
{
    const WfHiddenScopes hidden = wf_hide_scopes(eng);
    if (!hidden.rows.no_room)
    {
        eng->binds[id] = name->bind;
        eng->fn_proto_idx[id] = (uint16_t)name->proto;
        (void)wf_read_proto_early_cold(eng, name->proto);
        name->bind = eng->binds[id];
        name->proto = eng->fn_proto_idx[id];
        eng->binds[id] = 0u;
        eng->fn_proto_idx[id] = 0u;
        wf_show_scopes(eng, hidden);
    }
}

// The body of F, which is read next, has the names that the file had declared where it stands. Of those that it may use, hides the ones behind it, and shows the ones in front of it that
// the body around it doesn't see. The end of the expansion takes this back with the parameters.
BUSTER_WF_COLD
static void wf_ai_late_names_cold(WfEngine* eng, WfAlwaysInline* st, WfAlwaysInlineFn* f)
{
    const uint64_t key = (uint64_t)eng->late_name_moves << 32 | eng->late_name_count;
    if (st->late_key != key)
    {
        wf_ai_new_late_rows_cold(eng, st, key);
    }
    const bool found = f->late_turn == st->late_turn || wf_ai_find_late_rows_cold(eng, st, f);
    const uint32_t count = found ? f->late_count : eng->late_name_count;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t row = found ? st->late_rows[f->late_from + i] : i;
        WfLateName* const name = &eng->late_names[row];
        const uint32_t id = eng->late_ids[row];
        const WfBind now = eng->binds[id];
        const bool sees = eng->late_behind[row] >> BUSTER_WF_LATE_FNS_BITS <= f->def;
        if ((f->names >> (id & 63u) & 1u) != 0u && sees != (now != 0u))
        {
            name->bind = now != 0u ? now : name->bind;
            name->proto = now != 0u ? eng->fn_proto_idx[id] : name->proto;
            if (BUSTER_UNLIKELY(now == 0u && name->proto != 0u))
            {
                wf_ai_read_late_proto_cold(eng, name, id);
            }
            wf_ai_bind(eng, id, sees ? name->bind : 0u, wf_ident_code(eng, id));
            eng->fn_proto_idx[id] = (uint16_t)name->proto; // of a name that was hidden, the end takes it back
        }
    }
}

// Gives the names of the body their file-scope meaning: what the lowest undo entry of each put aside. st's bit of a
// name may be another's, whose own meaning is then hidden from a body that doesn't use it.
//
// Where the caller has tags of its own, at least one entry at depth 0 goes above them. Each `}` of the body drops the tags of the
// deeper blocks (wf_tag_pop_to_brace_cold), and the body's depths start at 1 again, so it would take the caller's for its own
// (#6199).
BUSTER_WF_AI_TEXT
static void wf_ai_hide_caller(WfEngine* eng, const WfAlwaysInlineFn* f)
{
    const uint32_t mark = eng->undo_count;
    for (uint32_t u = 0u; u < mark; u += 1u)
    {
        const WfUndo entry = eng->undo[u];
        if (((f->names >> (entry.ident_id & 63u)) & 1u) != 0u)
        {
            bool seen = false;
            for (uint32_t h = mark; h < eng->undo_count && !seen; h += 1u)
            {
                seen = eng->undo[h].ident_id == entry.ident_id;
            }
            if (!seen)
            {
                wf_ai_bind(eng, entry.ident_id, entry.prev, entry.prev_code);
                wf_note_own_align(eng, wf_object_align_code(eng, entry.ident_id));
            }
        }
    }
    if ((f->flags & WF_AI_TAGS) != 0u)
    {
        const uint32_t tag_mark = eng->tag_undo_count;
        for (uint32_t t = 0u; t < tag_mark; t += 1u)
        {
            const uint32_t tid = eng->tag_undo[t].ident_id;
            bool seen = false;
            for (uint32_t h = tag_mark; h < eng->tag_undo_count && !seen; h += 1u)
            {
                seen = eng->tag_undo[h].ident_id == tid;
            }
            if (!seen)
            {
                wf_tag_bind_local(eng, tid, eng->tag_undo[t].prev, 0u, 0u);
            }
        }
    }
    else if (eng->tag_undo_count != 0u)
    {
        wf_tag_bind_local(eng, 0u, 0u, 0u, 0u); // of no name
    }
}

// Gives the names whose type a second declaration completed the types that they have where late_clock is TO, from those where it is FROM.
BUSTER_WF_PRESERVE_COLD
static void wf_ai_names_at(WfEngine* eng, uint32_t from, uint32_t to)
{
    // 0 is behind everything. What was changed between the two is taken back from the last change on, or made again from the first on.
    // redeclared[] is append-only in held_back order, so binary search bounds [first, last) in O(log N + K) (#6584).
    const uint32_t start = from != 0u ? from : UINT32_MAX;
    if (to != start)
    {
        const uint32_t low = start < to ? start : to;
        const uint32_t high = start < to ? to : start;
        const WfRedeclared* const log = eng->types->redeclared;
        const uint32_t n = eng->redeclared_count;
        uint32_t first = 0u;
        uint32_t hi = n;
        while (first < hi)
        {
            const uint32_t mid = first + ((hi - first) >> 1);
            if (log[mid].held_back < low)
            {
                first = mid + 1u;
            }
            else
            {
                hi = mid;
            }
        }
        uint32_t last = high == UINT32_MAX ? n : first;
        if (high != UINT32_MAX)
        {
            hi = n;
            while (last < hi)
            {
                const uint32_t mid = last + ((hi - last) >> 1);
                if (log[mid].held_back < high)
                {
                    last = mid + 1u;
                }
                else
                {
                    hi = mid;
                }
            }
        }
        wf_read_late_prototypes_cold(eng, first, last);
        for (uint32_t i = first; i < last; i += 1u)
        {
            const WfRedeclared* const e = &log[to < start ? (last - 1u - (i - first)) : i];
            wf_ai_bind(eng, e->id, wf_bind_linked_as(to < start ? e->before : e->after, eng->binds[e->id]), to < start ? e->before_code : e->after_code);
            wf_note_own_align(eng, to < start ? e->before_align : e->after_align);
        }
    }
}

// The value v of a `return` as one of type ty in dst, or in the frame for a struct or vector.
BUSTER_WF_AI_TEXT
static WfVal wf_ai_returned(WfEngine* eng, WfVal v, uint32_t ty, uint8_t dst)
{
    WfVal result = wf_val_pack(dst, 0u, ty, 0);
    const uint32_t vty = wf_val_type(v);
    if ((ty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID)
    {
        if ((vty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_VOID)
        {
            wf_fail_return_cold(eng, true);
        }
    }
    else if (wf_convert_invalid(eng, ty, v))
    {
        // An error.
    }
    else if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
    {
        if (wf_ty_is_complex(eng, ty))
        {
            v = wf_emit_cast_cold(eng, v, ty, dst);
        }
        else if (!wf_val_is_lval(v))
        {
            wf_fail_cold(eng, BUSTER_WF_WRONG_RETURN);
        }
        int32_t slot = wf_val_disp(v);
        if (!wf_val_is_stack(v))
        {
            // An object behind an address is read now: another operand's call may change it before the value is used.
            const uint32_t size = wf_type_byte_size(eng, ty);
            eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
            slot = wf_frame_sub(eng, size == 0u ? 16u : (size + 15u) & ~15u);
            wf_maybe_flush_mops(eng);
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, wf_val_reg(v), wf_val_disp(v), size);
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
    }
    else
    {
        wf_ai_load_as(eng, v, ty, dst);
    }
    return result;
}

// Lowers the statements of the placed body from s to e, with the control state of the statement around the call kept: the
// frames the body may write, of which a token opens one at most, behind the body's own.
BUSTER_WF_AI_TEXT
static void wf_ai_statements(WfEngine* eng, uint32_t s, uint32_t e)
{
    WfCtrlFrame saved_ctrl[BUSTER_WF_MAX_CONTROL];
    uint32_t saved_cont[BUSTER_WF_MAX_CONTROL];
    uint8_t saved_leaves[BUSTER_WF_MAX_CONTROL];
    const uint32_t frames = e - s + 2u < BUSTER_WF_MAX_CONTROL ? e - s + 2u : BUSTER_WF_MAX_CONTROL;
    memcpy(saved_ctrl, eng->ctrl, (size_t)frames * sizeof(saved_ctrl[0]));
    memcpy(saved_cont, eng->ctrl_cont_lbl, (size_t)frames * sizeof(saved_cont[0]));
    memcpy(saved_leaves, eng->ctrl_leaves, (size_t)frames * sizeof(saved_leaves[0]));
    const uint32_t saved_body_end = eng->fn_body_end;
    const uint32_t saved_stmt = eng->stmt_p;
    const uint32_t saved_no_return = eng->no_return_p;
    const uint32_t saved_base = eng->walk_base;
    const uint32_t saved_ctrl_sp = eng->ctrl_sp;
    const uint32_t saved_ctrl_floor = eng->ctrl_floor;
    eng->fn_body_end = e;
    eng->stmt_p = UINT32_MAX;
    eng->no_return_p = 0u;
    eng->walk_base = 1u;
    eng->ctrl_sp = 1u;
    eng->ctrl_floor = 0u;
    wf_lower_function_body_fast(eng, eng->tile, s, e);
    eng->fn_body_end = saved_body_end;
    eng->stmt_p = saved_stmt;
    eng->no_return_p = saved_no_return;
    eng->walk_base = saved_base;
    eng->ctrl_sp = saved_ctrl_sp;
    eng->ctrl_floor = saved_ctrl_floor;
    memcpy(eng->ctrl, saved_ctrl, (size_t)frames * sizeof(saved_ctrl[0]));
    memcpy(eng->ctrl_cont_lbl, saved_cont, (size_t)frames * sizeof(saved_cont[0]));
    memcpy(eng->ctrl_leaves, saved_leaves, (size_t)frames * sizeof(saved_leaves[0]));
}

// A body that returns early: its returns leave their value as a called function's do and jump behind the body, where
// the value is taken as a call's is. A return pops what the body's statement expressions pushed, and not what waits around the
// call (#6051).
BUSTER_WF_COLD
static WfVal wf_ai_returning_body_cold(WfEngine* eng, uint32_t base, uint32_t end, uint32_t ty, uint8_t dst)
{
    const uint32_t saved_ret = eng->fn_ret_type;
    const uint32_t saved_label = eng->fn_epilogue_label;
    const int32_t saved_sret = eng->fn_sret_slot;
    const bool saved_jumps = eng->fn_return_jumps;
    const bool is_struct = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT;
    const uint32_t cls = is_struct ? wf_sysv_ret_class(eng, ty, eng->cur_fn_target_bits) : 0u;
    const uint32_t size = is_struct ? wf_type_byte_size(eng, ty) : 0u;
    const uint32_t label = eng->label_count++;
    int32_t slot = 0;
    if (is_struct && cls == WF_SYSV_MEMORY)
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        slot = wf_frame_sub(eng, size == 0u ? 16u : (size + 15u) & ~15u);
        eng->fn_sret_slot = wf_frame_sub(eng, 8u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot));
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, eng->fn_sret_slot);
    }
    const uint32_t saved_push_bytes = eng->push_bytes;
    const WfStmtExprScope* const saved_stmt_expr = eng->stmt_expr;
    eng->push_bytes = 0u;
    eng->stmt_expr = NULL;
    eng->fn_ret_type = ty;
    eng->fn_epilogue_label = label;
    eng->fn_return_jumps = false;
    wf_ai_statements(eng, base + 1u, end);
    if (BUSTER_UNLIKELY(eng->cleanup_count > eng->cleanup_base))
    {
        // The body's end, which a return passes by, releases its arrays of variable length as each return did.
        (void)wf_release_vlas_cold(eng, eng->cleanup_base, wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)label));
    eng->push_bytes = saved_push_bytes;
    eng->stmt_expr = saved_stmt_expr;
    eng->fn_ret_type = saved_ret;
    eng->fn_epilogue_label = saved_label;
    eng->fn_sret_slot = saved_sret;
    eng->fn_return_jumps = saved_jumps;
    WfVal result;
    if (is_struct && cls == WF_SYSV_MEMORY)
    {
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
    }
    else if (is_struct || wf_ty_is_float(ty))
    {
        result = wf_call_reg_emit_ret_special_cold(eng, ty, is_struct, cls, size, dst);
    }
    else
    {
        if (dst != WF_REG_RAX)
        {
            wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), dst, WF_REG_RAX);
        }
        result = wf_val_pack(dst, 0u, ty, 0);
    }
    return result;
}

// The expansion of the call at p, whose arguments end at the `)` rp. It keeps what a call keeps: the registers of
// save_mask are pushed and popped around it, and its value is in call_dst or in memory.
BUSTER_WF_AI_TEXT
static WfVal wf_ai_expand(WfEngine* eng, WfAlwaysInline* st, uint32_t fi, uint32_t p, uint32_t rp, uint32_t save_mask, uint8_t call_dst)
{
    const WfAlwaysInlineFn* const f = &st->fns[fi];
    WfDeferredInline room;
    const WfDeferredInline* const d = wf_ai_def(eng, (const WfDeferredInline*)eng->inl_defs, f->def, &room);
    WfTile* const caller = eng->tile;
    if (save_mask != 0u)
    {
        wf_call_save_regs_cold(eng, save_mask);
    }
    WfBind bound[BUSTER_WF_MAX_PARAMS];
    uint32_t s = p + 2u;
    for (uint32_t a = 0u; a < f->nparams; a += 1u)
    {
        const uint32_t e = wf_ai_argument_end(caller, s, rp, p + 1u);
        const uint32_t word = st->param_ids[f->param_off + a];
        const uint32_t pty = st->param_types[f->param_off + a];
        const uint32_t own_code = wf_param_own_align_code(eng, d->name_id, a);
        const uint32_t own_al = own_code != 0u ? (UINT32_C(1) << (own_code - 1u)) : 0u;
        const WfTypeCode pcode = (WfTypeCode)(word >> BUSTER_WF_PARAM_CODE_SHIFT);
        const uint32_t type_al = wf_type_alignment(eng, wf_type_make(pty, pcode));
        const uint32_t place_al = own_al > type_al ? own_al : type_al;
        bound[a] = wf_ai_argument(eng, st, f, s, e, pty, place_al);
        s = e + 1u;
    }

    wf_calls_settle_cold(eng); // The caller's calls so far are checked with its tokens and pragmas, and the body's below with those of the body.
    const uint32_t saved_undo = eng->undo_count;
    const uint32_t saved_tag_undo = eng->tag_undo_count;
    const uint8_t saved_nat = (uint8_t)eng->fn_nat;
    const uint32_t saved_used = eng->lazy_tile_used;
    const uint32_t saved_end = eng->expr_end;
    const uint32_t saved_body_end = eng->fn_body_end;
    const uint32_t saved_req = eng->decl_req_align;
    const uint32_t saved_alignas = eng->decl_alignas;
    const bool saved_has_alignas = eng->decl_has_alignas;
    const uint32_t saved_cleanup = eng->decl_cleanup_fn;
    const uint32_t saved_scopes = eng->cleanup_base;
    const uint32_t saved_count = eng->cleanup_count;
    const uint32_t saved_push_bytes = eng->push_bytes;
    const WfStmtExprScope* const saved_stmt_expr = eng->stmt_expr;
    const uint32_t saved_ctrl_floor = eng->ctrl_floor;
    const uint8_t saved_pack = eng->pragma_pack;
    const uint8_t saved_fenv = eng->pragma_fenv_access;
    const uint8_t saved_vis = eng->pragma_visibility;
    const uint16_t saved_link = eng->decl_link_attrs;
    const uint8_t saved_decl_target = eng->decl_target_bits;
    const uint8_t saved_decl_vis = eng->decl_attr_vis;
    const uint16_t saved_decl_target_idx = eng->decl_target_idx;
    const uint8_t saved_fn_target = eng->cur_fn_target_bits;
    const uint16_t saved_fn_target_idx = eng->cur_fn_target_idx;
    const uint32_t saved_fn_target_name = eng->cur_fn_target_name_id;
    const bool saved_packed = eng->decl_is_packed;
    const uint32_t saved_clock = eng->late_clock;
    const bool saved_fn_ext = eng->diag_fn_extension;
    const bool saved_decl_ext = eng->diag_decl_extension;
    const uint32_t saved_fn_floor = eng->diag_fn_floor;
    // Its body has the names of its own definition, before the caller's or after it, and the types that were complete there.
#if BUSTER_WF_OPT
    const uint32_t names = wf_opt_should_capture(eng) ? wf_opt_names_in_body(eng, f->def) : 0u;
    const bool kept_back = !wf_opt_should_capture(eng);
#else
    const bool kept_back = true;
#endif
    eng->late_clock = kept_back ? f->def + 1u : 0u;
    const uint32_t saved_known = eng->tags_known;
    const uint32_t saved_protos = eng->protos_known;
    const uint32_t saved_places = eng->places_known;
    const uint32_t saved_ov_lim = eng->ov_visible_limit;
    eng->tags_known = d->tags_known;
    eng->protos_known = d->protos_known;
    eng->places_known = d->places_known;
    eng->ov_visible_limit = d->ov_limit;
    if (BUSTER_UNLIKELY(eng->overloads != NULL))
    {
        wf_ov_invalidate_cache_cold(eng);
    }
    wf_ai_hide_caller(eng, f);
    // Its names have by now the types that the outermost body gives them, however deep this one is.
    st->clock = st->depth == 0u ? saved_clock : st->clock;
    // A name is shown before its type is completed, and hidden behind that.
    const bool ahead = st->clock != 0u && eng->late_clock > st->clock;
    if (BUSTER_UNLIKELY(eng->late_name_count != 0u) && kept_back && ahead)
    {
        wf_ai_late_names_cold(eng, st, &st->fns[fi]);
    }
    if (BUSTER_UNLIKELY(eng->redeclared_count != 0u) && kept_back)
    {
        wf_ai_names_at(eng, st->clock, eng->late_clock);
    }
    if (BUSTER_UNLIKELY(eng->late_name_count != 0u) && kept_back && !ahead)
    {
        wf_ai_late_names_cold(eng, st, &st->fns[fi]);
    }
    for (uint32_t a = 0u; a < f->nparams; a += 1u)
    {
        const uint32_t word = st->param_ids[f->param_off + a];
        const uint32_t id = word & BUSTER_WF_PARAM_ID_MASK;
        if (id != 0u)
        {
            wf_ai_bind(eng, id, bound[a], (WfTypeCode)(word >> BUSTER_WF_PARAM_CODE_SHIFT));
            const uint32_t own_code = wf_param_own_align_code(eng, d->name_id, a);
            if (BUSTER_UNLIKELY(own_code != 0u))
            {
                wf_note_own_align(eng, own_code);
            }
        }
    }
    if (BUSTER_UNLIKELY(eng->list_names_kept != 0u))
    {
        wf_enter_list_names_cold(eng, d->name_id, UINT32_MAX);
    }
    const WfLinkedReading reading = wf_linked_begin(eng, d->name_id);
    // The body's own names stand in a tile of their own.
    const uint32_t saved_undo_base = eng->undo_base;
    const uint32_t saved_statements = eng->statement_base;
    eng->undo_base = eng->undo_count;
    eng->statement_base = eng->statement_count;
    st->active[st->depth] = fi;
    st->call_tokens = st->depth == 0u ? d->tok_count : st->call_tokens + d->tok_count;
    st->fn_tokens = st->fn_name == eng->cur_fn_name_id ? st->fn_tokens + d->tok_count : d->tok_count;
    st->fn_name = eng->cur_fn_name_id;
    st->depth += 1u;
    st->tag_expansions += (f->flags & WF_AI_NEW_TAGS) != 0u ? 1u : 0u;
    const uint32_t base = wf_ai_place_body(eng, d);
    const uint32_t end = base + d->tok_count - 1u;
    const uint32_t saved_mark = eng->place_mark;
    const uint32_t saved_start = eng->place_start;
    const uint32_t saved_place_fn = eng->place_fn;
    wf_place_begin_function(eng, d->name_id);
    const bool saved_tile_data_packed = eng->tile_data_packed;
    bool ai_data_packed = (d->inl_flags & BUSTER_WF_INL_DATA_PACKED) != 0u && (d->inl_flags & BUSTER_WF_INL_IN_TILE) == 0u;
#if BUSTER_WF_OPT
    ai_data_packed = ai_data_packed && !wf_opt_should_capture(eng);
#endif
    eng->tile = eng->lazy_tile;
    eng->tile_data_packed = ai_data_packed;
    eng->tok_kind = eng->tile->kind;
    eng->tok_data = eng->tile->data;
    eng->expr_end = end;
    eng->fn_body_end = end;
    eng->diag_fn_extension = d->is_extension != 0u;
    eng->diag_decl_extension = false;
    eng->diag_fn_floor = base + 1u;
    // Expansion refuses jumps. A list here cannot be reached by a jump in the caller's tokens.
    const uint32_t saved_jump_end = eng->jumps.end;
    eng->jumps.end = 0u;
    eng->pragma_pack = d->pack;
    eng->pragma_fenv_access = d->fenv_access;
    eng->pragma_visibility = d->vis;
    const uint8_t callee_target = wf_fn_target_of(eng, d->name_id);
    eng->cur_fn_target_bits = callee_target != 0u ? callee_target : saved_fn_target;
    eng->cur_fn_target_idx = wf_fn_target_idx_of(eng, d->name_id);
    eng->cur_fn_target_name_id = d->name_id;
    eng->decl_cleanup_fn = 0u;
    eng->cleanup_base = eng->cleanup_count;
    eng->push_bytes = 0u;
    eng->stmt_expr = NULL;
    eng->ctrl_floor = eng->ctrl_sp;
    // Its variables stay in the frame: the caller's registers were given out by the caller's own text.
    eng->fn_nat = 65u;

    // Every register that isn't pushed may be scratch, but r11 is the lowering's own.
    const uint8_t dst = call_dst == WF_REG_R11 ? WF_REG_RAX : call_dst;
    WfVal result;
    if ((f->flags & WF_AI_EARLY) != 0u)
    {
        result = wf_ai_returning_body_cold(eng, base, end, d->ret_ty, dst);
    }
    else
    {
        const uint32_t ret = f->return_at != 0u ? base + f->return_at : end;
        if (ret > base + 1u)
        {
            wf_ai_statements(eng, base + 1u, ret);
        }
        result = wf_val_pack(dst, 0u, d->ret_ty, 0);
        if (ret + 1u < end - 1u)
        {
            result = wf_ai_returned(eng, wf_lower_expr_slice(eng, ret + 1u, end - 1u, dst), d->ret_ty, dst);
        }
    }
    if (dst != call_dst && !wf_val_is_stack(result) && wf_val_reg(result) == dst)
    {
        wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), call_dst, dst);
        result = wf_val_pack(call_dst, (uint32_t)result & 0xf0u, wf_val_type(result), wf_val_disp(result));
    }

    if (BUSTER_UNLIKELY(eng->cleanup_count > saved_count))
    {
        result = wf_release_vlas_cold(eng, saved_count, result);
    }

    wf_calls_settle_cold(eng);
    st->depth -= 1u;
    while (eng->undo_count > saved_undo)
    {
        const WfUndo u = eng->undo[--eng->undo_count];
        eng->binds[u.ident_id] = u.prev;
        (void)wf_swap_local_ex(eng, u.ident_id, u.prev_code);
        eng->fn_proto_idx[u.ident_id] = u.prev != 0u ? eng->fn_proto_idx[u.ident_id] : 0u;
    }
    wf_const_locals_end(eng, saved_undo);
    eng->undo_base = saved_undo_base;
    eng->place_mark = saved_mark;
    eng->place_start = saved_start;
    eng->place_fn = saved_place_fn;
    eng->statement_count = eng->statement_base;
    eng->statement_base = saved_statements;
    wf_linked_end(eng, &reading, true);
    if (saved_tag_undo < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, saved_tag_undo);
    }
#if BUSTER_WF_OPT
    if (wf_opt_should_capture(eng))
    {
        (void)wf_opt_names_in_body(eng, names);
    }
#endif
    eng->late_clock = saved_clock;
    eng->diag_fn_extension = saved_fn_ext;
    eng->diag_decl_extension = saved_decl_ext;
    eng->diag_fn_floor = saved_fn_floor;
    eng->tags_known = saved_known;
    eng->protos_known = saved_protos;
    eng->places_known = saved_places;
    eng->ov_visible_limit = saved_ov_lim;
    if (BUSTER_UNLIKELY(eng->overloads != NULL))
    {
        wf_ov_invalidate_cache_cold(eng);
    }
    eng->fn_nat = saved_nat;
    wf_slice_cursor(eng, saved_used);
    eng->expr_end = saved_end;
    eng->fn_body_end = saved_body_end;
    eng->jumps.end = saved_jump_end;
    eng->decl_req_align = saved_req;
    eng->decl_alignas = saved_alignas;
    eng->decl_has_alignas = saved_has_alignas;
    eng->decl_cleanup_fn = saved_cleanup;
    eng->cleanup_base = saved_scopes;
    eng->push_bytes = saved_push_bytes;
    eng->stmt_expr = saved_stmt_expr;
    eng->ctrl_floor = saved_ctrl_floor;
    eng->pragma_pack = saved_pack;
    eng->pragma_fenv_access = saved_fenv;
    eng->pragma_visibility = saved_vis;
    eng->decl_link_attrs = saved_link;
    eng->decl_target_bits = saved_decl_target;
    eng->decl_attr_vis = saved_decl_vis;
    eng->decl_target_idx = saved_decl_target_idx;
    eng->cur_fn_target_bits = saved_fn_target;
    eng->cur_fn_target_idx = saved_fn_target_idx;
    eng->cur_fn_target_name_id = saved_fn_target_name;
    eng->decl_is_packed = saved_packed;
    eng->tile_data_packed = saved_tile_data_packed;
    eng->tile = caller;
    eng->tok_kind = caller->kind;
    eng->tok_data = caller->data;
    if (save_mask != 0u)
    {
        wf_call_restore_regs_cold(eng, save_mask);
    }
    wf_maybe_flush_mops(eng);
    wf_place_mark_value(eng, result); // a structure's
    return result;
}

// A direct call of an always_inline function, after wf_eval_direct_call_hot's set-up: its expansion, or the call it would
// have been.
BUSTER_WF_PRESERVE_UNLIKELY
static WfExprOut wf_eval_always_inline_call_cold(
    WfEngine* eng, uint32_t id, WfBind bv, uint32_t p, uint32_t save_mask, uint8_t call_dst, uint32_t lbase)
{
    WfExprOut result = { .v = 0u, .next_p = 0u, .cc = 1u };
    wf_check_half_float_fn(eng, id);
    if (BUSTER_UNLIKELY(eng->fn_target_max != 0u && !eng->dead))
    {
        const uint32_t caller_id = eng->cur_fn_target_name_id != 0u ? eng->cur_fn_target_name_id : eng->cur_fn_name_id;
        wf_check_ai_target_for_cold(eng, caller_id, eng->cur_fn_target_idx, id);
    }
    bv = eng->binds[id];
#if BUSTER_WF_ENABLE_TRACE
    // The trace census counts the calls and the tokens of the unit's own text.
    const bool traced = eng->trace_on != 0u;
#else
    const bool traced = false;
#endif
#if BUSTER_WF_OPT
    // A function that is only checked keeps its calls: each called body has a check of its own.
    const bool checked = wf_only_checking(eng);
#else
    const bool checked = false;
#endif
    WfAlwaysInline* const st = !traced && !checked && !eng->failed ? wf_ai_state_cold(eng) : NULL;
    bool ok = false;
    const uint32_t fi = st != NULL ? wf_ai_fn(eng, st, id, &ok) : 0u;
    if (ok && wf_ai_expands(eng, st, fi))
    {
        const WfTile* const tile = eng->tile;
        const uint32_t end = eng->expr_end;
        const uint32_t rp = wf_find_rparen_depth(tile->kind, tile->paren_depth, p + 2u, end, tile->paren_depth[p + 1u]);
        uint32_t nargs = rp > p + 2u ? 1u : 0u;
        for (uint32_t s = p + 2u; nargs != 0u && s < rp; nargs += 1u)
        {
            s = wf_ai_argument_end(tile, s, rp, p + 1u) + 1u;
        }
        nargs -= nargs != 0u ? 1u : 0u;
        // A wrong number of arguments is the call's to report.
        if (rp < end && nargs == st->fns[fi].nparams)
        {
            result = (WfExprOut){ .v = wf_ai_expand(eng, st, fi, p, rp, save_mask, call_dst), .next_p = rp + 1u, .cc = 0u };
        }
    }
    if (result.cc != 0u)
    {
        if (ok && (st->fns[fi].flags & WF_AI_REFUSE) != 0u)
        {
            // Its other calls needn't come here, while ident_link retains always_inline for #6252 target checks.
            wf_note_ident_link(eng, id, BUSTER_WF_LINK_LOG_ALWAYS_INLINE);
            wf_set_bind(eng, id, eng->binds[id] & ~BUSTER_WF_FUNC_ALWAYS_INLINE_BIT);
            bv &= ~BUSTER_WF_FUNC_ALWAYS_INLINE_BIT;
        }
        if (((bv >> 32) & 1u) != 0u && eng->fn_proto_idx[id] != 0u)
        {
            wf_materialize_fn_proto_cold(eng, id);
            bv = eng->binds[id];
        }
        result = wf_eval_direct_call_after_materialize_cold(eng, id, bv, p, save_mask, call_dst, lbase);
    }
    return result;
}
