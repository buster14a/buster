// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// What one more declaration of a name at file scope may say (#6202, T4; C17 6.2.2, 6.2.7, 6.7p3-4, 6.7.2.3, 6.9p3-5).
// Included by compiler/lower.c, whose readers of declarations come here only with a name that means something already.
// The design is docs/c-types-and-constants.md, "Redeclarations".

BUSTER_WF_PRESERVE_COLD
static void wf_refuse_again_cold(WfEngine* eng, uint32_t id, const char* why)
{
    if (!eng->failed && wf_checks_on(eng))
    {
        wf_fail_ident_cold(eng, id, why);
    }
}

// Notes that the type of the object id, which a declaration has bound already, changes from before to after. The functions that are
// held back by now are read with the first one.
BUSTER_WF_PRESERVE_COLD
static void wf_note_redeclared_cold(WfEngine* eng, uint32_t id, WfType before, WfType after)
{
    if (eng->inl_def_count != 0u && !wf_type_is_one(before, after))
    {
        if (eng->redeclared_count < BUSTER_WF_MAX_REDECLARED)
        {
            const WfBind known = eng->binds[id];
            eng->types->redeclared[eng->redeclared_count] = (WfRedeclared){
                .before = known,
                .after = wf_bind_retyped(known, after.word),
                .id = id,
                .held_back = eng->inl_def_count,
                .before_code = before.code,
                .after_code = after.code,
            };
            eng->redeclared_count += 1u;
        }
        else
        {
            wf_fail_cold(eng, "too many objects that a second declaration completes");
        }
    }
}

// Whether a declaration gave the object id an array type with a size already, whose elements it counts in *count. One behind it that
// leaves the size open has the same, however many elements its initializer has: `extern int a[4]; int a[] = { 1 };` (C17 6.2.7p3-4).
BUSTER_WF_PRESERVE_COLD
static bool wf_counted_before_cold(const WfEngine* eng, uint32_t id, uint32_t* count)
{
    const WfType before = wf_type_make(wf_val_type(eng->binds[id]), 0u);
    const bool counted = wf_is_known_object(eng, id) && wf_type_is_array(before) && wf_type_array_is_counted(eng, before);
    if (counted)
    {
        *count = eng->arr_info[wf_ty_arr_id(before.word)].elem_count;
    }
    return counted;
}

// Declares id again, as an object of type now, whose code the caller gave it already. flags are wf_lower_tile's: 1 for static, 2 for
// extern, 16 for thread-local. Returns the type that it has from here on: the composite one (C17 6.2.7p4, #6154), as
// `extern int x[3];` completes `extern int x[];`. Functions that are held back have the first one.
BUSTER_WF_PRESERVE_COLD
static WfType wf_declare_object_again_cold(WfEngine* eng, uint32_t id, WfType now, uint32_t flags, bool has_value)
{
    const WfBind known = eng->binds[id];
    const WfType before = wf_type_make(wf_val_type(known), eng->code_before);
    // An alias has no symbol yet.
    const uint32_t si = eng->ident_sym_idx[id];
    const WfObjSym none = { .bind = STB_GLOBAL };
    const WfObjSym sym = si != 0u ? eng->syms[si] : none;
    const bool was_static = sym.bind == STB_LOCAL;
    const bool had_value = sym.shndx == BUSTER_WF_SH_DATA || sym.shndx == BUSTER_WF_SH_TDATA || (sym.type & BUSTER_WF_SYM_HAS_VALUE) != 0u;
    const char* why = NULL;
    WfType both = now;
    if (!wf_is_known_object(eng, id))
    {
        why = BUSTER_WF_AGAIN_KIND;
    }
    else if (!wf_type_is_one(before, now) && !wf_type_compatible(eng, before, now))
    {
        why = BUSTER_WF_AGAIN_TYPE;
    }
    else if ((wf_bind_sym_kind(known) == WF_SYM_TLS) != ((flags & 16u) != 0u))
    {
        why = BUSTER_WF_AGAIN_THREAD;
    }
    else if (si != 0u && was_static && (flags & 3u) == 0u)
    {
        why = BUSTER_WF_AGAIN_NOT_STATIC;
    }
    else if (si != 0u && !was_static && (flags & 1u) != 0u)
    {
        why = BUSTER_WF_AGAIN_STATIC;
    }
    else if (had_value && has_value)
    {
        why = BUSTER_WF_AGAIN_TWICE;
    }
    if (why != NULL)
    {
        wf_refuse_again_cold(eng, id, why);
    }
    else if (!wf_type_is_one(before, now))
    {
        both = wf_type_composite(eng, before, now);
        wf_note_redeclared_cold(eng, id, before, both);
        wf_set_bind(eng, id, wf_bind_retyped(known, both.word));
        wf_set_ty_extra(eng, id, both.code);
    }
    return both;
}

// Declares id again, as a typedef of type now. Only the same type may be repeated (C17 6.7p3).
BUSTER_WF_PRESERVE_COLD
static void wf_declare_typedef_again_cold(WfEngine* eng, uint32_t id, WfType now)
{
    const WfBind known = eng->binds[id];
    if (wf_bind_sym_kind(known) != WF_SYM_TYPEDEF)
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_KIND);
    }
    else if (!wf_type_same(eng, wf_type_make(wf_val_type(known), wf_ident_code(eng, id)), now))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TYPE);
    }
}

// The tag id at token p, of KIND, as wf_check_tag has it. IS_KNOWN says that it means the tag that is visible, and not one that it declares
// for its own block, and DEFINES that a body for the file follows it: a type has one at most (C17 6.7.2.3p1).
BUSTER_WF_PRESERVE_COLD
static void wf_meet_tag_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines)
{
    const uint32_t val = eng->tag_struct_id[id];
    const bool first = defines && wf_defines_first(eng, p);
    if (is_known)
    {
        wf_check_tag(eng, id, val, kind);
    }
    if (first && val != 0u)
    {
        // A struct's body may wait to be read.
        const uint32_t sid = wf_tag_struct_sid_value(val);
        const bool has_body = sid != 0u ? (eng->structs[sid].complete & 1u) != 0u || eng->structs[sid].has_lazy
                                        : eng->types->slots[wf_tag_enum_number(val)].info.word != 0u;
        if (has_body)
        {
            wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TWICE);
        }
    }
}

// The enumerator id, whose name has a meaning already.
BUSTER_WF_PRESERVE_COLD
static void wf_declare_enumerator_again_cold(WfEngine* eng, uint32_t id)
{
    const WfBind known = eng->binds[id];
    wf_refuse_again_cold(eng, id, wf_bind_is_imm(known) || wf_bind_is_enum_const(known) ? BUSTER_WF_AGAIN_TWICE : BUSTER_WF_AGAIN_KIND);
}

// The parameters of a function: their words (wf_param_word), or none of them where it has no prototype.
typedef struct WfFnParams WfFnParams;
struct WfFnParams
{
    uint32_t words[BUSTER_WF_MAX_PARAMS];
    uint32_t count;
    bool variadic;
    bool open;       // no prototype
    uint32_t passed; // then, of an old-style definition: how many of the count parameters have words, which are those of the arguments
};

// The parameters that the binding b of a function has, whose prototype doesn't wait to be read.
BUSTER_WF_PRESERVE_COLD
static void wf_fn_params_of_bind_cold(const WfEngine* eng, WfBind b, WfFnParams* out)
{
    const uint32_t number = wf_bind_fn_call_sig(b);
    const WfFnSig* const sig = number != 0u && number <= eng->fn_sig_count ? &eng->fn_sigs[number] : NULL;
    out->count = 0u;
    out->passed = 0u;
    out->variadic = false;
    out->open = wf_bind_fn_is_open(eng, b);
    if (out->open)
    {
        if (sig != NULL && (sig->abi_meta & BUSTER_WF_SIG_META_OLD_STYLE) != 0u)
        {
            const uint32_t room = BUSTER_WF_SIG_INLINE_PARAMS - 1u;
            out->count = sig->param_words[0];
            out->passed = out->count < room ? out->count : room;
            memcpy(out->words, sig->param_words + 1u, (size_t)out->passed * sizeof(uint32_t));
        }
    }
    else if (wf_bind_fn_has_plain_sig(b))
    {
        out->count = wf_bind_fn_plain_nparams(b);
        memcpy(out->words, eng->fn_sig_ext_words + wf_bind_fn_plain_off(b), (size_t)out->count * sizeof(uint32_t));
    }
    else if (sig != NULL)
    {
        out->count = sig->nparams;
        out->variadic = wf_fn_sig_is_variadic(sig);
        for (uint32_t i = 0u; i < out->count; i += 1u)
        {
            out->words[i] = wf_fn_sig_param_word(eng, sig, i);
        }
    }
}

// The type that an argument for a parameter of type t has without a prototype (C17 6.5.2.2p6).
static WfType wf_type_of_promoted_argument(WfEngine* eng, WfType t)
{
    const bool is_float = wf_ty_is_float(t.word) && !wf_ty_is_f64(t.word);
    return is_float ? wf_type_make(wf_ty_float(true), 0u) : (wf_type_is_int(t) ? wf_type_promote(eng, t, 0u) : t);
}

// Keeps what the old-style definition of the function id, whose binding has a signature without a prototype, says of its parameters.
// Its callers don't know it, but a prototype behind it has to agree (C17 6.7.6.3p15).
BUSTER_WF_PRESERVE_COLD
static void wf_keep_old_style_cold(WfEngine* eng, uint32_t id, const uint32_t* types, const uint32_t* idents, uint32_t count)
{
    const uint32_t number = wf_bind_fn_call_sig(eng->binds[id]);
    if (number != 0u && number <= eng->fn_sig_count)
    {
        WfFnSig* const sig = &eng->fn_sigs[number];
        sig->abi_meta |= BUSTER_WF_SIG_META_OLD_STYLE;
        sig->param_words[0] = count;
        for (uint32_t i = 0u; i < count && i + 1u < BUSTER_WF_SIG_INLINE_PARAMS; i += 1u)
        {
            const WfType t = wf_type_plain(eng, wf_type_make(types[i], (WfTypeCode)(idents[i] >> BUSTER_WF_PARAM_CODE_SHIFT)));
            sig->param_words[i + 1u] = wf_param_word(eng, wf_type_of_promoted_argument(eng, t));
        }
    }
}

// Whether the parameters a and b belong to compatible functions (C17 6.7.6.3p15), and those of the composite type. In an old-style
// definition, b's are compared as an argument passes them, too, and clang and gcc let the prototype go on with `...`.
BUSTER_WF_PRESERVE_COLD
static bool wf_fn_params_match_cold(WfEngine* eng, const WfFnParams* a, const WfFnParams* b, bool old_style, WfFnParams* both)
{
    bool match = true;
    *both = a->open ? *b : *a;
    if (a->open && !b->open && !old_style && a->passed != 0u)
    {
        match = a->count == b->count && !b->variadic;
        for (uint32_t i = 0u; match && i < a->passed; i += 1u)
        {
            match = wf_type_compatible(eng, wf_param_word_full(eng, a->words[i]), wf_param_word_full(eng, b->words[i]));
        }
    }
    else if (a->open != b->open)
    {
        const WfFnParams* const given = a->open ? b : a;
        match = !given->variadic || (old_style && a->open);
        for (uint32_t i = 0u; match && !(old_style && a->open) && i < given->count; i += 1u)
        {
            match = wf_type_stays_promoted(eng, wf_param_word_full(eng, given->words[i]), 0u);
        }
    }
    else if (!a->open)
    {
        match = a->count == b->count && (a->variadic == b->variadic || old_style);
        for (uint32_t i = 0u; match && i < a->count; i += 1u)
        {
            if (a->words[i] != b->words[i])
            {
                const WfType ta = wf_param_word_full(eng, a->words[i]);
                const WfType tb = wf_param_word_full(eng, b->words[i]);
                match = wf_type_compatible(eng, ta, tb);
                both->words[i] = match ? wf_param_word(eng, wf_type_composite(eng, ta, tb)) : a->words[i];
                match = match || (old_style && wf_type_compatible(eng, ta, wf_type_of_promoted_argument(eng, tb)));
            }
        }
    }
    return match;
}

// The kinds of tokens that a plain parameter list has: 1 for a word of a type, 2 for the others. `struct` and the like are 4.
static const uint8_t wf_param_kind_class[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = 1u,
    [WF_TOK_STAR] = 1u,
    [WF_TOK_KW_RESTRICT] = 1u,
    [WF_TOK_KW_VOID] = 1u,
    [WF_TOK_KW_CHAR] = 1u,
    [WF_TOK_KW_SHORT] = 1u,
    [WF_TOK_KW_INT] = 1u,
    [WF_TOK_KW_LONG] = 1u,
    [WF_TOK_KW_UNSIGNED] = 1u,
    [WF_TOK_KW_SIGNED] = 1u,
    [WF_TOK_KW_BOOL] = 1u,
    [WF_TOK_KW_FLOAT] = 1u,
    [WF_TOK_KW_DOUBLE] = 1u,
    [WF_TOK_KW_CONST] = 2u,
    [WF_TOK_KW_VOLATILE] = 2u,
    [WF_TOK_COMMA] = 2u,
    [WF_TOK_LPAREN] = 2u,
    [WF_TOK_RPAREN] = 2u,
    [WF_TOK_LBRACKET] = 2u,
    [WF_TOK_RBRACKET] = 2u,
    [WF_TOK_DOT] = 2u,
    [WF_TOK_KW_STRUCT] = 4u,
    [WF_TOK_KW_UNION] = 4u,
    [WF_TOK_KW_ENUM] = 4u,
};

// The tokens of a parameter list, up to 64, without the parameters' names.
typedef struct WfParamTokens WfParamTokens;
struct WfParamTokens
{
    __m512i kinds;   // of the tokens that are left, close together
    uint64_t valued; // the tokens that are left and have a value, where they stand
    bool tagged;     // `struct` or the like is among them
    uint32_t count;
    bool plain;      // the names could be told
};

// Reads the count tokens with these kinds. A name stands behind a word of a type and in front of `,`, `)`, `[` or the list's end.
// Inside of brackets an expression could look like that, so only empty ones count as plain.
static inline WfParamTokens wf_param_tokens(const uint8_t* kinds, uint32_t count)
{
    WfParamTokens result = { .plain = false };
    if (count <= 64u)
    {
        const __mmask64 in = _cvtu64_mask64(_bzhi_u64(~UINT64_C(0), count));
        const __m512i k = _mm512_maskz_loadu_epi8(in, kinds);
        const __m512i kind_class = _mm512_permutex2var_epi8(_mm512_load_si512(wf_param_kind_class), k, _mm512_load_si512(wf_param_kind_class + 64));
        const uint64_t high = _cvtmask64_u64(_mm512_movepi8_mask(k));
        const uint64_t known = _cvtmask64_u64(_mm512_mask_test_epi8_mask(in, kind_class, kind_class));
        const uint64_t type_word = _cvtmask64_u64(_mm512_mask_cmpeq_epi8_mask(in, kind_class, _mm512_set1_epi8(1)));
        const uint64_t ident = _cvtmask64_u64(_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_IDENT)));
        const uint64_t open = _cvtmask64_u64(_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LBRACKET)));
        const uint64_t close = _cvtmask64_u64(_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_RBRACKET)));
        const uint64_t stop = open | _cvtmask64_u64(_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_COMMA)) |
                                                    _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_RPAREN)));
        const uint64_t last = count != 0u ? UINT64_C(1) << (count - 1u) : 0u;
        const uint64_t names = ident & (type_word << 1) & ((stop >> 1) | last);
        const uint64_t left = _cvtmask64_u64(in) & ~names;
        result.kinds = _mm512_maskz_compress_epi8(_cvtu64_mask64(left), k);
        result.valued = ident & left;
        result.tagged = _mm512_mask_cmpeq_epi8_mask(in, kind_class, _mm512_set1_epi8(4)) != 0u;
        result.count = (uint32_t)_mm_popcnt_u64(left);
        result.plain = high == 0u && known == _cvtmask64_u64(in) && (open << 1) == close;
    }
    return result;
}

// Whether a parameter list has a tag that nothing has declared: it is a type of its own, which ends with the list (C17 6.2.1p4).
static bool wf_params_declare_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    _Static_assert(WF_TOK_KW_UNION == WF_TOK_KW_STRUCT + 1 && WF_TOK_KW_ENUM == WF_TOK_KW_STRUCT + 2, "three kinds in a row");
    bool found = false;
    for (uint32_t i = 0u; !found && i < count; i += 64u)
    {
        const uint32_t left = count - i;
        const __mmask64 in = _cvtu64_mask64(left < 64u ? _bzhi_u64(~UINT64_C(0), left) : ~UINT64_C(0));
        const __m512i from_struct = _mm512_sub_epi8(_mm512_maskz_loadu_epi8(in, kinds + i), _mm512_set1_epi8((char)WF_TOK_KW_STRUCT));
        // Few lists have one, and then one or two.
        for (uint64_t tags = _cvtmask64_u64(_mm512_mask_cmplt_epu8_mask(in, from_struct, _mm512_set1_epi8(3))); !found && tags != 0u; tags &= tags - 1u)
        {
            const uint32_t at = i + (uint32_t)_tzcnt_u64(tags) + 1u;
            found = at < count && kinds[at] == WF_TOK_IDENT && eng->tag_struct_id[datas[at]] == 0u;
        }
    }
    return found;
}

// Whether the prototype that waits for the function id has the same parameters as the count tokens at p: the same words but for the
// parameters' names, which most headers and definitions spell alike or leave out. False says nothing.
static bool wf_params_read_alike(const WfEngine* eng, uint32_t id, uint32_t p, uint32_t count)
{
    const WfLazyProto lp = eng->lazy_protos[eng->fn_proto_idx[id]];
    const bool in_tile = (lp.tok_off & BUSTER_WF_LAZY_IN_TILE_BIT) != 0u;
    const uint32_t off = lp.tok_off & ~BUSTER_WF_LAZY_IN_TILE_BIT;
    const uint32_t* const da = in_tile ? eng->main_tile->data_buf0 + off : eng->lazy_tok_d + off;
    const uint32_t* const db = eng->tile->data + p;
    const WfParamTokens a = wf_param_tokens(in_tile ? eng->main_tile->kind_buf0 + off : eng->lazy_tok_k + off, lp.tok_len);
    const WfParamTokens b = wf_param_tokens(eng->tile->kind + p, count);
    bool alike = a.plain && b.plain && a.count == b.count && _mm512_cmpneq_epi8_mask(a.kinds, b.kinds) == 0u;
    // Few have a value, and they stand at other places in the two lists: one at a time.
    uint64_t va = a.valued;
    uint64_t vb = b.valued;
    while (alike && va != 0u)
    {
        alike = da[_tzcnt_u64(va)] == db[_tzcnt_u64(vb)];
        va &= va - 1u;
        vb &= vb - 1u;
    }
    return alike && !(b.tagged && wf_params_declare_tag(eng, eng->tile->kind + p, db, count));
}

BUSTER_WF_PRESERVE_COLD static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id);
BUSTER_WF_WARM_FE static uint32_t wf_parse_fn_params_cold(WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty, WfFnParamRes* io);
BUSTER_WF_COLD static void wf_bind_func_sig_cold(WfEngine* eng, uint32_t name_id, uint32_t ret_type, const uint32_t* param_types,
                                                 const uint32_t* param_idents, uint32_t nparams, bool is_variadic, uint64_t linkage_bits);

// Binds the function id with the result and the parameters p, and keeps its linkage.
BUSTER_WF_COLD
static void wf_bind_fn_params_cold(WfEngine* eng, uint32_t id, WfType result, const WfFnParams* p)
{
    uint32_t types[BUSTER_WF_MAX_PARAMS];
    uint32_t idents[BUSTER_WF_MAX_PARAMS];
    for (uint32_t i = 0u; i < p->count; i += 1u)
    {
        const WfType t = wf_param_word_full(eng, p->words[i]);
        types[i] = t.word;
        idents[i] = wf_param_pack(0u, t.code);
    }
    const uint64_t linkage = eng->binds[id] & BUSTER_WF_FUNC_LINKAGE_MASK;
    // The signature that it had stays as it is: a type can have it.
    wf_set_bind(eng, id, 0u);
    wf_bind_func_sig_cold(eng, id, result.word, types, idents, p->count, p->variadic || p->open, linkage);
    wf_set_ty_extra(eng, id, result.code);
}

// Compares the types where the parameters' tokens don't show that they are the same.
BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_compare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d, WfType before, WfType now)
{
    WfFnAgain again = WF_FN_SAME;
    const bool own_tag = d->own_tag || (d->read == NULL && wf_params_declare_tag(eng, eng->tile->kind + d->at, eng->tile->data + d->at, d->count));
    wf_materialize_fn_proto_cold(eng, id);
    WfFnParams a;
    WfFnParams b;
    WfFnParams both;
    wf_fn_params_of_bind_cold(eng, eng->binds[id], &a);
    WfFnParamRes list = {
        .dst_pids = eng->param_ids_ext,
        .dst_ptys = eng->param_types_ext,
    };
    if (d->read == NULL)
    {
        (void)wf_parse_fn_params_cold(eng, d->at, eng->tile->count, d->result.word, &list);
    }
    const WfFnParamRes* const read = d->read != NULL ? d->read : &list;
    b.count = read->nparams;
    b.open = !d->old_style && (d->read == NULL || d->defines ? d->count == 0u : read->nparams == 0u && read->is_variadic);
    b.variadic = read->is_variadic && !b.open;
    // `int f() { ... }` gives no prototype, but behind one it has to have as many parameters.
    b.open = b.open && !(d->defines && !a.open);
    wf_param_words(eng, b.words, read->dst_ptys, read->dst_pids, b.count);
    const bool one_result = wf_type_is_one(before, now);
    if ((own_tag && !a.open) || !(one_result || wf_type_compatible(eng, before, now)) || !wf_fn_params_match_cold(eng, &a, &b, d->old_style, &both))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TYPE);
    }
    else if (!d->old_style)
    {
        const bool as_before = a.open == both.open && memcmp(both.words, a.words, (size_t)both.count * sizeof(uint32_t)) == 0;
        if (one_result && as_before)
        {
            again = b.open || memcmp(both.words, b.words, (size_t)both.count * sizeof(uint32_t)) == 0 ? WF_FN_SAME : WF_FN_KEPT;
        }
        else
        {
            // The functions that are waiting call it as it was.
            wf_flush_queued_fns(eng);
            again = one_result && a.open ? WF_FN_OWN : WF_FN_KEPT;
            if (again == WF_FN_KEPT)
            {
                wf_bind_fn_params_cold(eng, id, wf_type_composite(eng, before, now), &both);
            }
        }
    }
    return again;
}

BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_declare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d)
{
    WfFnAgain again = WF_FN_SAME;
    const WfBind known = eng->binds[id];
    // A function's type has its result's without the result's own qualifiers (C17 6.7.6.3p5). Behind declarations that are all
    // `inline`, clang or gcc takes a static one.
    const WfType before = wf_type_plain(eng, wf_type_make(wf_val_type(known), eng->code_before));
    const WfType now = wf_type_plain(eng, d->result);
    if (wf_bind_sym_kind(known) != WF_SYM_FUNC)
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_KIND);
    }
    else if (d->is_static && wf_bind_fn_needs_extdef(known))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_STATIC);
    }
    else
    {
        const uint32_t waits = eng->fn_proto_idx[id];
        bool alike = false;
        if (d->read != NULL || !wf_type_is_one(before, now))
        {
            // Only their types say it.
        }
        else if (waits != 0u)
        {
            alike = d->count != 0u && eng->lazy_protos[waits].tok_len != 0u ? wf_params_read_alike(eng, id, d->at, d->count)
                                                                             : d->count == eng->lazy_protos[waits].tok_len;
        }
        else
        {
            alike = d->count == 1u && eng->tile->kind[d->at] == WF_TOK_KW_VOID && wf_bind_fn_takes_none(known);
        }
        again = alike ? WF_FN_SAME : wf_compare_fn_again_cold(eng, id, d, before, now);
    }
    return again;
}

// Refuses a function that two definitions gave a body, one of which at least waits until something names the function: a function that is
// lowered at once shows it by its symbol (wf_finish_func_sym_cold). A definition that is only for inlining (gnu_inline) isn't one.
// Runs where a definition's name was a function already, and before any of those that wait is lowered.
BUSTER_WF_PRESERVE_COLD
static void wf_check_defined_once_cold(WfEngine* eng)
{
    uint64_t seen[BUSTER_WF_MAX_IDENTS / 64u];
    memset(seen, 0, ((size_t)eng->ident_count / 64u + 1u) * sizeof(uint64_t));
    const WfDeferredInline* const defs = (const WfDeferredInline*)eng->inl_defs;
    for (uint32_t i = 0u; i < eng->inl_def_count; i += 1u)
    {
        const uint32_t id = defs[i].name_id;
        const uint32_t si = eng->ident_sym_idx[id];
        const bool gnu_inline = (defs[i].inl_flags & BUSTER_WF_INL_GNU) != 0u;
        const bool lowered = !defs[i].emitted && si != 0u && eng->syms[si].shndx != SHN_UNDEF;
        if (!gnu_inline && (lowered || ((seen[id / 64u] >> (id % 64u)) & 1u) != 0u))
        {
            wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TWICE);
        }
        seen[id / 64u] |= (uint64_t)!gnu_inline << (id % 64u);
    }
}
