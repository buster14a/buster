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
        wf_note_redeclared_cold(eng, id, before, both, wf_object_align_code(eng, id));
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

// Whether the file declared the tag id, whose value is VAL, behind the body or parameter list that is being read, which doesn't mean it then
// (#6172). A body that was queued or held back knows the numbers from before it, and a stored prototype has its own, which the tag knows. At
// file scope a mention declares the tag, so that another kind behind it is an error all the same.
static bool wf_tag_is_later(const WfEngine* eng, uint32_t id, uint32_t val)
{
    bool later = false;
    if (eng->local_scope_depth != 0u && wf_tag_current_scope(eng, id) == 0u)
    {
        const uint32_t sid = wf_tag_struct_sid_value(val);
        const uint32_t known = eng->tags_known;
        if (eng->late_proto != 0u)
        {
            later = (val & BUSTER_WF_TAG_PROTOS_MASK) >> BUSTER_WF_TAG_PROTOS_SHIFT >= eng->late_proto;
        }
        else if (known != 0u)
        {
            later = sid != 0u ? sid > (known & UINT32_C(0xffff)) : wf_tag_enum_number(val) > known >> 16;
        }
    }
    return later;
}

// wf_meet_tag's rest.
BUSTER_WF_PRESERVE_COLD
static void wf_meet_tag_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines)
{
    const uint32_t val = eng->tag_struct_id[id];
    const bool first = defines && wf_defines_first(eng, p);
    if (is_known && !wf_tag_is_later(eng, id, val))
    {
        wf_check_tag(eng, id, val, kind);
    }
    if (first && val != 0u)
    {
        // A struct's body may wait to be read.
        const uint32_t sid = wf_tag_struct_sid_value(val);
        const bool has_body = sid != 0u ? (eng->structs[sid].complete & 1u) != 0u || wf_si_is_lazy(&eng->structs[sid])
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

// Ends the scope of a parameter list, or of an old-style definition's declarations, that declared tags or enumerators: they are the undo
// logs' entries from the two marks on. A list that belongs to a definition gives them to the function's body too (C17 6.2.1p4), which is
// read later, so those of a list outside of every function are noted for wf_keep_list_names_cold.
BUSTER_WF_PRESERVE_COLD
static void wf_leave_list_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark)
{
    if (eng->local_scope_depth == 0u)
    {
        const uint32_t tags = eng->tag_undo_count - tag_mark;
        const uint32_t count = tags + eng->undo_count - mark;
        if (eng->list_names == NULL)
        {
            void* const m = mmap(NULL, BUSTER_WF_MAX_LIST_NAMES * sizeof(WfListName), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            eng->list_names = m != MAP_FAILED ? (WfListName*)m : NULL;
        }
        if (eng->list_names == NULL || count > BUSTER_WF_MAX_LIST_NAMES - eng->list_names_kept)
        {
            wf_fail_cold(eng, "no room for the tags and enumerators that parameter lists declare");
        }
        else
        {
            WfListName* const names = eng->list_names + eng->list_names_kept;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                const bool is_tag = i < tags;
                const uint32_t id = is_tag ? eng->tag_undo[tag_mark + i].ident_id : eng->undo[mark + i - tags].ident_id;
                names[i] = (WfListName){
                    .value = is_tag ? eng->tag_struct_id[id] : eng->binds[id],
                    .id = id,
                    .is_tag = is_tag,
                    .is_new = is_tag && eng->tag_undo[tag_mark + i].prev == 0u,
                };
            }
            eng->list_name_count = eng->list_names_kept + count;
            eng->list_declares = true;
        }
    }
    wf_bind_pop_to(eng, mark);
    wf_tag_pop_to(eng, tag_mark);
}

// The list that was just left, with names of its own, is that of the definition of fn, which may have been read before.
BUSTER_WF_PRESERVE_COLD
static void wf_keep_list_names_cold(WfEngine* eng, uint32_t fn)
{
    for (uint32_t i = 0u; i < eng->list_name_count; i += 1u)
    {
        WfListName* const name = &eng->list_names[i];
        name->fn = i >= eng->list_names_kept ? fn : (name->fn == fn ? 0u : name->fn);
    }
    eng->list_names_kept = eng->list_name_count;
}

// The parameter list of fn is read again at the function's entry, maybe behind later declarations of the file. A tag that it declared where
// nothing had that name means nothing yet, so its first mention declares it again.
BUSTER_WF_PRESERVE_COLD
static void wf_hide_list_tags_cold(WfEngine* eng, uint32_t fn)
{
    for (uint32_t i = 0u; i < eng->list_names_kept; i += 1u)
    {
        const WfListName name = eng->list_names[i];
        if (name.fn == fn && name.is_new && eng->tag_struct_id[name.id] != 0u)
        {
            wf_tag_bind_local(eng, name.id, 0u, 0u);
        }
    }
}

// Forgets the tags and enumerators that were declared since the two marks, by text that is read again now.
BUSTER_WF_PRESERVE_COLD
static void wf_forget_names_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark)
{
    wf_bind_pop_to(eng, mark);
    wf_tag_pop_to(eng, tag_mark);
}

// Binds what the parameter list of fn declared, where its body begins: both are in the scope of the body's outermost block.
BUSTER_WF_PRESERVE_COLD
static void wf_enter_list_names_cold(WfEngine* eng, uint32_t fn)
{
    for (uint32_t i = 0u; i < eng->list_names_kept; i += 1u)
    {
        const WfListName name = eng->list_names[i];
        if (name.fn == fn && name.is_tag)
        {
            wf_tag_bind_local(eng, name.id, (uint32_t)name.value, UINT32_C(1) << 8);
        }
        else if (name.fn == fn)
        {
            wf_bind_push(eng, name.id, name.value, 0u);
        }
    }
}

// The parameters of a function: their words (wf_param_word), or none of them where it has no prototype.
typedef struct WfFnParams WfFnParams;
struct WfFnParams
{
    uint32_t words[BUSTER_WF_MAX_PARAMS];
    uint32_t count;
    bool variadic;
    bool open;       // no prototype
    bool listed;     // then: a definition gave the names of its count parameters, whose words are those of the arguments
};

// The parameters that the binding b of a function has, whose prototype doesn't wait to be read.
BUSTER_WF_PRESERVE_COLD
static void wf_fn_params_of_bind_cold(const WfEngine* eng, WfBind b, WfFnParams* out)
{
    const uint32_t number = wf_bind_fn_call_sig(b);
    const WfFnSig* const sig = number != 0u && number <= eng->fn_sig_count ? &eng->fn_sigs[number] : NULL;
    out->count = 0u;
    out->listed = false;
    out->variadic = false;
    out->open = wf_bind_fn_is_open(eng, b);
    if (out->open)
    {
        out->listed = number == BUSTER_WF_FUNC_NO_PARAMS_SIG;
        if (sig != NULL && wf_fn_sig_is_old_style(sig))
        {
            const uint32_t count = sig->param_words[0];
            out->listed = true;
            out->count = count;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                out->words[i] = count >= BUSTER_WF_SIG_INLINE_PARAMS ? eng->fn_sig_ext_words[sig->param_words[1] + i] : sig->param_words[i + 1u];
            }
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
// Its callers don't know it, but a prototype behind it has to agree (C17 6.7.6.3p15). The signature has their number, and their words
// too if they fit; else those stand behind the longer signatures' at an index that it has. Without room for them the unit fails, as it does
// for a long prototype.
BUSTER_WF_PRESERVE_COLD
static void wf_keep_old_style_cold(WfEngine* eng, uint32_t id, const uint32_t* types, const uint32_t* idents, uint32_t count)
{
    const uint32_t number = wf_bind_fn_call_sig(eng->binds[id]);
    const bool apart = count >= BUSTER_WF_SIG_INLINE_PARAMS;
    if (apart && !(wf_fn_sig_ext_ensure_cold(eng) && eng->fn_sig_ext_used + count <= eng->fn_sig_ext_cap))
    {
        wf_fail_cold(eng, BUSTER_WF_NO_SIG_ROOM);
    }
    else if (number != 0u && number <= eng->fn_sig_count)
    {
        WfFnSig* const sig = &eng->fn_sigs[number];
        uint32_t* const kept = apart ? eng->fn_sig_ext_words + eng->fn_sig_ext_used : sig->param_words + 1u;
        sig->abi_meta |= BUSTER_WF_SIG_META_OLD_STYLE;
        sig->param_words[0] = count;
        if (apart)
        {
            sig->param_words[1] = eng->fn_sig_ext_used;
            eng->fn_sig_ext_used += count;
        }
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const WfType t = wf_type_plain(eng, wf_type_make(types[i], (WfTypeCode)(idents[i] >> BUSTER_WF_PARAM_CODE_SHIFT)));
            kept[i] = wf_param_word(eng, wf_type_of_promoted_argument(eng, t));
        }
    }
}

// The function id, which nothing has declared before, was defined with an empty list. If that is `()`, the binding says so.
BUSTER_WF_PRESERVE_COLD
static void wf_keep_no_params_cold(WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    if (wf_bind_fn_call_sig(b) == BUSTER_WF_FUNC_OPEN_SIG)
    {
        wf_set_bind(eng, id, wf_bind_func_renumbered(b, BUSTER_WF_FUNC_NO_PARAMS_SIG));
    }
    else if (wf_bind_fn_is_open(eng, b))
    {
        wf_keep_old_style_cold(eng, id, NULL, NULL, 0u);
    }
}

// `int f();` behind that definition. For C17 a prototype behind the two still has to take no parameters. clang and gcc forget it there, and
// so does the binding from here on, since a unit that both compile isn't refused.
BUSTER_WF_PRESERVE_COLD
static void wf_forget_no_params_cold(WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    const uint32_t number = wf_bind_fn_call_sig(b);
    if (number == BUSTER_WF_FUNC_NO_PARAMS_SIG)
    {
        wf_set_bind(eng, id, wf_bind_func_renumbered(b, BUSTER_WF_FUNC_OPEN_SIG));
    }
    else if (number != 0u && number <= eng->fn_sig_count)
    {
        eng->fn_sigs[number].abi_meta &= (uint8_t)~BUSTER_WF_SIG_META_OLD_STYLE;
    }
}

// Whether the parameters a and b belong to compatible functions (C17 6.7.6.3p15), and those of the composite type. In an old-style
// definition, b's are compared as an argument passes them, too, and clang and gcc let the prototype go on with `...`.
BUSTER_WF_PRESERVE_COLD
static bool wf_fn_params_match_cold(WfEngine* eng, const WfFnParams* a, const WfFnParams* b, bool old_style, WfFnParams* both)
{
    bool match = true;
    *both = a->open ? *b : *a;
    if (a->open && !b->open && !old_style && a->listed)
    {
        match = a->count == b->count && !b->variadic;
        for (uint32_t i = 0u; match && i < a->count; i += 1u)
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

// What a token of a plain parameter list can be, by its kind, in bits: the ones that wf_params_read_alike asks for from the highest on. A
// kind of 128 or more isn't in one, and an array isn't plain: in its size a word could pass for a parameter's name.
#define BUSTER_WF_PW_IDENT 128u
#define BUSTER_WF_PW_TYPE 64u // a word that a type can end with, in front of a name
#define BUSTER_WF_PW_STOP 32u // what stands behind a parameter's name
#define BUSTER_WF_PW_TAG 16u  // `struct` and the like
#define BUSTER_WF_PW_OTHER 1u
static const uint8_t wf_param_words_of_kind[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_PW_TYPE | BUSTER_WF_PW_IDENT,
    [WF_TOK_STAR] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_RESTRICT] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_VOID] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_CHAR] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_SHORT] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_INT] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_LONG] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_UNSIGNED] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_SIGNED] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_BOOL] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_FLOAT] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_DOUBLE] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_COMPLEX] = BUSTER_WF_PW_TYPE,
    [WF_TOK_KW_CONST] = BUSTER_WF_PW_OTHER,
    [WF_TOK_KW_VOLATILE] = BUSTER_WF_PW_OTHER,
    [WF_TOK_COMMA] = BUSTER_WF_PW_STOP,
    [WF_TOK_LPAREN] = BUSTER_WF_PW_OTHER,
    [WF_TOK_RPAREN] = BUSTER_WF_PW_STOP,
    [WF_TOK_DOT] = BUSTER_WF_PW_OTHER,
    [WF_TOK_KW_STRUCT] = BUSTER_WF_PW_TAG,
    [WF_TOK_KW_UNION] = BUSTER_WF_PW_TAG,
    [WF_TOK_KW_ENUM] = BUSTER_WF_PW_TAG,
};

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

// Those of the first 32 dwords at datas that the mask has, up to 16 of them, close together.
static inline __m512i wf_pack_values(const uint32_t* datas, uint32_t mask)
{
    const __mmask16 low = (__mmask16)mask;
    const __mmask16 high = (__mmask16)(mask >> 16);
    const __m512i from_low = _mm512_maskz_compress_epi32(low, _mm512_maskz_loadu_epi32(low, datas));
    const __m512i from_high = _mm512_maskz_compress_epi32(high, _mm512_maskz_loadu_epi32(high, datas + 16u));
    return _mm512_or_si512(from_low, _mm512_maskz_expand_epi32((__mmask16)(0xffffu << (uint32_t)_mm_popcnt_u32(low)), from_high));
}

// What the tokens of two parameter lists say. Only the first two say that they are the same.
typedef enum WfAlike
{
    WF_ALIKE_UNKNOWN,
    WF_ALIKE,
    WF_ALIKE_TAGS, // if none of their tags is new (wf_params_declare_tag)
} WfAlike;

// Whether the prototype WAITS of eng->lazy_protos has the same parameters as the COUNT tokens at p: the same words but for the
// parameters' names, which most headers and definitions spell alike or leave out. A name is an identifier behind a type's word and in front of
// `,`, `)` or the list's end. Both lists are in one vector, the prototype's first, and so are their bits in each mask. Longer ones are read.
static inline __attribute__((always_inline)) WfAlike wf_params_read_alike(const WfEngine* eng, uint32_t waits, uint32_t p, uint32_t count)
{
    const WfLazyProto lp = eng->lazy_protos[waits];
    WfAlike result = WF_ALIKE_UNKNOWN;
    if (BUSTER_LIKELY(count <= 32u && lp.tok_len <= 32u))
    {
        const bool in_tile = (lp.tok_off & BUSTER_WF_LAZY_IN_TILE_BIT) != 0u;
        const uint32_t off = lp.tok_off & ~BUSTER_WF_LAZY_IN_TILE_BIT;
        const uint8_t* const ka = in_tile ? eng->main_tile->kind_buf0 + off : eng->lazy_tok_k + off;
        const uint32_t* const da = in_tile ? eng->main_tile->base_data + off : eng->lazy_tok_d + off;
        const uint32_t* const db = eng->tile->data + p;
        const uint64_t in_a = _bzhi_u64(UINT32_MAX, lp.tok_len);
        const uint64_t in_b = _bzhi_u64(UINT32_MAX, count);
        const uint64_t in = in_a | in_b << 32;
        const __m256i a = _mm256_maskz_loadu_epi8((__mmask32)in_a, ka);
        const __m256i b = _mm256_maskz_loadu_epi8((__mmask32)in_b, eng->tile->kind + p);
        const __m512i kinds = _mm512_inserti64x4(_mm512_castsi256_si512(a), b, 1);
        const __m512i words = _mm512_permutex2var_epi8(_mm512_load_si512(wf_param_words_of_kind), kinds, _mm512_load_si512(wf_param_words_of_kind + 64));
        const __m512i words2 = _mm512_add_epi8(words, words);
        const __m512i words4 = _mm512_add_epi8(words2, words2);
        const uint64_t idents = _cvtmask64_u64(_mm512_movepi8_mask(words));
        const uint64_t types = _cvtmask64_u64(_mm512_movepi8_mask(words2));
        const uint64_t stops = _cvtmask64_u64(_mm512_movepi8_mask(words4));
        const uint64_t tags = _cvtmask64_u64(_mm512_movepi8_mask(_mm512_add_epi8(words4, words4)));
        const uint64_t last = in & ~(in >> 1);
        const uint64_t left = in & ~(idents & (types << 1) & ((stops >> 1) | last));
        const __mmask64 differ = _mm512_cmpneq_epi8_mask(_mm512_maskz_compress_epi8(_cvtu64_mask64(left & UINT32_MAX), kinds),
                                                         _mm512_maskz_compress_epi8(_cvtu64_mask64(left & ~(uint64_t)UINT32_MAX), kinds));
        const __mmask64 odd = _kor_mask64(_mm512_mask_testn_epi8_mask(_cvtu64_mask64(in), words, words), _mm512_movepi8_mask(kinds));
        if (BUSTER_LIKELY(_kortestz_mask64_u8(differ, odd) != 0))
        {
            // The identifiers that are left stand at other places in the two lists. They are types, so there are at most 16.
            const uint64_t values = idents & left;
            const uint32_t va = (uint32_t)values;
            const uint32_t vb = (uint32_t)(values >> 32);
            __m512i na;
            __m512i nb;
            bool same = true;
            if (BUSTER_LIKELY(((va | vb) >> 16) == 0u))
            {
                na = _mm512_maskz_compress_epi32((__mmask16)va, _mm512_maskz_loadu_epi32((__mmask16)va, da));
                nb = _mm512_maskz_compress_epi32((__mmask16)vb, _mm512_maskz_loadu_epi32((__mmask16)vb, db));
            }
            else
            {
                na = wf_pack_values(da, va);
                nb = wf_pack_values(db, vb);
                same = _mm_popcnt_u32(va) <= 16;
            }
            same = same && _mm512_cmpneq_epi32_mask(na, nb) == 0u;
            result = !same ? WF_ALIKE_UNKNOWN : (tags != 0u ? WF_ALIKE_TAGS : WF_ALIKE);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id);
BUSTER_WF_WARM_FE static uint32_t wf_parse_fn_params_cold(WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty, WfFnParamRes* io);

// Reads the parameter list from token p on, which was kept with the definition of fn.
BUSTER_WF_PRESERVE_COLD
static void wf_read_kept_list_cold(WfEngine* eng, uint32_t fn, uint32_t p, uint32_t limit, uint32_t result, WfFnParamRes* out)
{
    eng->list_declares = false;
    (void)wf_parse_fn_params_cold(eng, p, limit, result, out);
    if (eng->list_declares)
    {
        wf_keep_list_names_cold(eng, fn);
    }
}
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
    else if (a.listed && a.count == 0u && b.open && !d->defines)
    {
        wf_forget_no_params_cold(eng, id);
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
        again = wf_compare_fn_again_cold(eng, id, d, before, now);
    }
    return again;
}

// What wf_declare_fn_again_cold takes for the function id in the tile, whose `(` is at token p, with this result and wf_lower_tile's flags.
static WfFnDeclared wf_fn_declared_at(const WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags)
{
    const WfTile* const tile = eng->tile;
    const uint32_t close = wf_find_rparen_depth(tile->kind, tile->paren_depth, p + 1u, tile->count, tile->paren_depth[p]);
    return (WfFnDeclared){
        .result = wf_type_make(result, wf_ident_code(eng, id)),
        .at = p + 1u,
        .count = close - p - 1u,
        .is_static = (flags & 1u) != 0u,
        .defines = tile->kind[close + 1u] == WF_TOK_LBRACE,
    };
}

// Whether the function id with the binding KNOWN and the declaration with this result and wf_lower_tile's flags differ in their parameters
// at most.
static inline __attribute__((always_inline)) bool wf_fn_result_is_same(const WfEngine* eng, uint32_t id, WfBind known, uint32_t result, uint32_t flags)
{
    return wf_bind_sym_kind(known) == WF_SYM_FUNC && wf_type_is_one(wf_type_make(wf_val_type(known), eng->code_before), wf_type_make(result, wf_ident_code(eng, id))) &&
           !((flags & 1u) != 0u && wf_bind_fn_needs_extdef(known));
}

// The function whose list opens at p is declared once that is read (wf_declare_read_fn_cold).
static inline WfFnAgain wf_declare_fn_later(WfEngine* eng, uint32_t p)
{
    eng->fn_again_at = p;
    eng->list_declares = false;
    return WF_FN_LATER;
}

// The rest of wf_declare_fn_by_tokens, whose arguments these are.
BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_declare_fn_by_types_cold(WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags)
{
    WfFnAgain again;
    const WfFnDeclared d = wf_fn_declared_at(eng, id, result, p, flags);
    const WfBind known = eng->binds[id];
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    // An old-style definition, which starts with a name that is no type, can only be compared once its parameters are read. So is any other
    // definition, since its list is read anyway, but for an inline function's.
    const uint8_t after = d.at + d.count + 1u < eng->tile->count ? kinds[d.at + d.count + 1u] : 0u;
    const bool old_style = after != WF_TOK_SEMI && after != WF_TOK_COMMA && after != WF_TOK_RPAREN &&
                           kinds[d.at] == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[d.at]]) != WF_SYM_TYPEDEF;
    const bool is_inline = (flags & 4u) != 0u || wf_bind_fn_is_static_inline(known);
    const bool later = wf_bind_sym_kind(known) == WF_SYM_FUNC && (old_style || (d.defines && !is_inline && d.count > 1u));
    if (later)
    {
        if (!old_style)
        {
            wf_materialize_fn_proto_cold(eng, id);
        }
        again = wf_declare_fn_later(eng, p);
    }
    else
    {
        again = wf_declare_fn_again_cold(eng, id, &d);
    }
    return again;
}

// Declares id, whose name has a meaning already, as a function with this result, whose `(` is at token p of the tile. flags are
// wf_lower_tile's. Most of these are definitions behind their prototypes, spelled alike, which this is written for.
BUSTER_WF_WARM_FE
static WfFnAgain wf_declare_fn_by_tokens(WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags)
{
    WfFnAgain again = WF_FN_SAME;
    WfAlike alike = WF_ALIKE_UNKNOWN;
    const uint32_t waits = eng->fn_proto_idx[id];
    const WfBind known = eng->binds[id];
    // The list's own `)`, unless the function's name is in parentheses. Such a list, with a `)` too many, is like no other.
    const uint32_t list = p + 1u;
    const uint32_t count = wf_find_rparen_depth(eng->tile->kind, eng->tile->paren_depth, list, eng->tile->count, 1u) - list;
    // As wf_fn_result_is_same, which knows a type by its row, too.
    const uint32_t differs = ((uint32_t)wf_bind_sym_kind(known) ^ WF_SYM_FUNC) | (wf_val_type(known) ^ result) | ((uint32_t)eng->code_before ^ wf_ident_code(eng, id)) |
                             ((uint32_t)wf_bind_fn_needs_extdef(known) & flags & 1u);
    if (BUSTER_LIKELY(waits != 0u) && BUSTER_LIKELY(differs == 0u))
    {
        alike = wf_params_read_alike(eng, waits, list, count);
    }
    if (waits == 0u && wf_bind_sym_kind(known) == WF_SYM_FUNC && count > 1u && eng->tile->kind[list + count + 1u] == WF_TOK_LBRACE &&
        (flags & 4u) == 0u && !wf_bind_fn_is_static_inline(known))
    {
        // The definition of a function whose prototype was read for a call, or of one without a prototype. Its list is read anyway.
        again = wf_declare_fn_later(eng, p);
    }
    else if (BUSTER_UNLIKELY(alike != WF_ALIKE))
    {
        // `(void)` twice, or the same words, whose tags have been declared.
        const bool same = alike == WF_ALIKE_TAGS ? !wf_params_declare_tag(eng, eng->tile->kind + list, eng->tile->data + list, count)
                                                 : (waits | differs) == 0u && count == 1u && eng->tile->kind[list] == WF_TOK_KW_VOID && wf_bind_fn_takes_none(known);
        again = same ? WF_FN_SAME : wf_declare_fn_by_types_cold(eng, id, result, p, flags);
    }
    return again;
}

// The words of up to 16 parameters of a function with the binding b and a prototype that isn't variadic, or NULL. Their number is in *count.
static const uint32_t* wf_fn_few_words(const WfEngine* eng, WfBind b, uint32_t* count)
{
    const uint32_t number = wf_bind_fn_call_sig(b);
    const WfFnSig* const sig = number != 0u && number <= eng->fn_sig_count ? &eng->fn_sigs[number] : NULL;
    const uint32_t* words = NULL;
    *count = 0u;
    if (wf_bind_fn_has_plain_sig(b))
    {
        *count = wf_bind_fn_plain_nparams(b);
        words = *count <= 16u ? eng->fn_sig_ext_words + wf_bind_fn_plain_off(b) : NULL;
    }
    else if (sig != NULL && sig->nparams <= BUSTER_WF_SIG_INLINE_PARAMS && !wf_fn_sig_is_variadic(sig) && !wf_fn_sig_is_old_style(sig))
    {
        *count = sig->nparams;
        words = sig->param_words;
    }
    return words;
}

// The same behind WF_FN_LATER, once the parameters are in READ. Most have the prototype's words, and then the binding stays as it is.
BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_declare_read_fn_cold(
    WfEngine* eng, uint32_t id, uint32_t result, uint32_t flags, bool old_style, const WfFnParamRes* read)
{
    WfFnAgain again = WF_FN_KEPT;
    const bool own_tag = eng->list_declares && !old_style;
    const WfBind known = eng->binds[id];
    uint32_t count;
    const uint32_t* const words = wf_fn_few_words(eng, known, &count);
    bool same = words != NULL && !own_tag && !old_style && !read->is_variadic && read->nparams == count && wf_fn_result_is_same(eng, id, known, result, flags);
    if (same)
    {
        uint32_t own[16];
        const __mmask16 in = (__mmask16)_bzhi_u32(0xffffu, count);
        wf_param_words(eng, own, read->dst_ptys, read->dst_pids, count);
        same = _mm512_cmpneq_epi32_mask(_mm512_maskz_loadu_epi32(in, own), _mm512_maskz_loadu_epi32(in, words)) == 0u;
    }
    if (!same)
    {
        WfFnDeclared d = wf_fn_declared_at(eng, id, result, eng->fn_again_at, flags);
        d.own_tag = own_tag;
        d.old_style = old_style;
        d.read = read;
        again = wf_declare_fn_again_cold(eng, id, &d);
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

BUSTER_WF_PRESERVE_COLD static bool wf_fn_typedef_sig_cold(WfEngine* eng, uint32_t fn_ty, uint32_t* out_ret, uint32_t* ptys,
                                                           uint32_t* idents, uint32_t* out_n, bool* out_var);

// Reads the canonical signature (return type and parameters) of reserved math builtin ID into *OUT_RET and *OUT_PARAMS.
// Returns false if ID is not a reserved math builtin (#6889).
BUSTER_WF_PRESERVE_COLD
static bool wf_math_builtin_sig_cold(WfEngine* eng, uint32_t id, WfType* out_ret, WfFnParams* out_params)
{
    bool found = false;
    const uint8_t inl = wf_math_inline_builtin_kind(eng, id);
    if (inl != 0u)
    {
        const WfType ty = wf_type_make(wf_ty_float(inl == 1u), 0u);
        *out_ret = ty;
        out_params->words[0] = wf_param_word(eng, ty);
        out_params->count = 1u;
        out_params->variadic = false;
        out_params->open = false;
        out_params->listed = false;
        found = true;
    }
    else
    {
        const WfLibraryBuiltin* const row = wf_math_library_builtin_of(eng, id);
        if (row != NULL)
        {
            uint32_t n = 0u;
            const char* letter = row->type + 1;
            while (*letter != '\0' && *letter != '.' && *letter != '!')
            {
                out_params->words[n] = wf_param_word(eng, wf_library_type_cold(eng, *letter));
                n += 1u;
                letter += 1u;
            }
            *out_ret = wf_library_type_cold(eng, row->type[0]);
            out_params->count = n;
            out_params->variadic = *letter == '.';
            out_params->open = false;
            out_params->listed = false;
            found = true;
        }
    }
    return found;
}

// Checks a block-scope non-static function declaration of reserved math builtin ID, with return type RESULT
// (from either a declarator's `(` at LPAREN up to LIMIT, or a function typedef FN_TY when LPAREN == 0).
// LOCAL_SHADOW is true if a block-scope binding hides file-scope bindings of ID.
// Returns true when ID designates the reserved math builtin (not a visible file-scope static function).
BUSTER_WF_PRESERVE_COLD
static bool wf_check_block_math_builtin_cold(
    WfEngine* eng, uint32_t id, WfType result, uint32_t lparen, uint32_t limit, uint32_t fn_ty, bool local_shadow)
{
    WfType expected_ret = { 0 };
    WfFnParams expected_params;
    bool is_math = wf_math_builtin_sig_cold(eng, id, &expected_ret, &expected_params);
    bool check_sig = is_math;
    if (is_math && !local_shadow && eng->binds[id] != 0u)
    {
        const WfBind known = eng->binds[id];
        if (wf_is_known_object(eng, id))
        {
            wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_KIND);
            check_sig = false;
        }
        else if (wf_bind_sym_kind(known) == WF_SYM_FUNC && wf_bind_fn_is_static(known))
        {
            wf_materialize_fn_proto_cold(eng, id);
            expected_ret = wf_type_plain(eng, wf_type_make(wf_val_type(eng->binds[id]), wf_ident_code(eng, id)));
            wf_fn_params_of_bind_cold(eng, eng->binds[id], &expected_params);
            is_math = false;
        }
    }
    if (check_sig)
    {
        uint32_t ptys[BUSTER_WF_MAX_PARAMS];
        uint32_t pids[BUSTER_WF_MAX_PARAMS];
        WfFnParams actual;
        memset(&actual, 0, sizeof(actual));
        WfType actual_ret = wf_type_plain(eng, result);
        bool own_tag = false;
        bool parsed = false;
        if (lparen != 0u)
        {
            const WfTile* const tile = eng->tile;
            const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, lparen + 1u, limit, tile->paren_depth[lparen]);
            if (rp < limit && tile->kind[rp] == WF_TOK_RPAREN)
            {
                const uint32_t pcount = rp - lparen - 1u;
                own_tag = wf_params_declare_tag(eng, tile->kind + lparen + 1u, tile->data + lparen + 1u, pcount);
                WfFnParamRes pr = {
                    .dst_pids = pids,
                    .dst_ptys = ptys,
                };
                (void)wf_parse_fn_params_cold(eng, lparen + 1u, rp + 1u, result.word, &pr);
                actual.count = pr.nparams;
                actual.open = pcount == 0u;
                actual.variadic = pr.is_variadic && !actual.open;
                wf_param_words(eng, actual.words, pr.dst_ptys, pr.dst_pids, actual.count);
                parsed = true;
            }
        }
        else if (fn_ty != 0u)
        {
            uint32_t ret_word = 0u;
            uint32_t nparams = 0u;
            bool is_variadic = false;
            if (wf_fn_typedef_sig_cold(eng, fn_ty, &ret_word, ptys, pids, &nparams, &is_variadic))
            {
                actual_ret = wf_type_plain(eng, wf_type_make(ret_word, result.code));
                actual.count = nparams;
                actual.open = nparams == 0u && is_variadic;
                actual.variadic = is_variadic && !actual.open;
                wf_param_words(eng, actual.words, ptys, pids, actual.count);
                parsed = true;
            }
        }
        if (parsed && !eng->failed)
        {
            WfFnParams both;
            const bool ret_ok = wf_type_is_one(expected_ret, actual_ret) || wf_type_compatible(eng, expected_ret, actual_ret);
            if ((own_tag && !expected_params.open) || !ret_ok || !wf_fn_params_match_cold(eng, &expected_params, &actual, false, &both))
            {
                wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TYPE);
            }
        }
    }
    return is_math;
}

// Checks a block-scope `extern` object declaration of ID: if ID is a reserved math builtin and no visible file-scope
// object is bound, rejects it as a conflicting symbol kind (#6889).
BUSTER_WF_PRESERVE_COLD
static void wf_check_block_math_object_cold(WfEngine* eng, uint32_t id, bool local_shadow)
{
    if (wf_is_reserved_math_builtin_cold(eng, id) && (local_shadow || !wf_is_known_object(eng, id)))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_KIND);
    }
}
