// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// What one more declaration of a name may say (#6202, T4; C17 6.2.2, 6.2.7, 6.7p3-4, 6.7.2.3, 6.9p3-5).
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
BUSTER_WF_PRESERVE_COLD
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

// The entry of the block that declares the tag id, whose binding is the visible one, or NULL at file scope.
static WfTagUndo* wf_tag_entry(WfEngine* eng, uint32_t id)
{
    WfTagUndo* found = NULL;
    for (uint32_t u = eng->tag_undo_count; found == NULL && u > 0u; u -= 1u)
    {
        found = eng->tag_undo[u - 1u].ident_id == id ? &eng->tag_undo[u - 1u] : NULL;
    }
    return found;
}

// SID, the number of the tag id, or 0 if the numbers say that the file may declare it behind what is read late now. The function's own tags are
// newer than those that the file had at its definition, too.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_tag_late_sid_cold(WfEngine* eng, uint32_t id, uint32_t sid)
{
    const uint32_t protos = (eng->tag_struct_id[id] & BUSTER_WF_TAG_PROTOS_MASK) >> BUSTER_WF_TAG_PROTOS_SHIFT;
    const bool behind = sid - 1u > ((eng->tags_known - 1u) & UINT32_C(0xffff)) || protos > eng->late_proto - 1u;
    return behind && (sid == 0u || wf_tag_entry(eng, id) == NULL) ? 0u : sid;
}

// Whether the body behind token p is the one that the tag id has: a constant or an initializer whose type is asked first is read twice, and
// has one type.
BUSTER_WF_PRESERVE_COLD
static bool wf_tag_body_is_read_again(WfEngine* eng, uint32_t id, uint32_t p)
{
    const WfTagUndo* const entry = eng->local_scope_depth != 0u ? wf_tag_entry(eng, id) : NULL;
    return eng->local_scope_depth != 0u ? entry != NULL && entry->defined != 0u && entry->at == p + 1u : eng->tile != eng->lazy_tile && p < eng->defs_end;
}

// Notes that the block which declares the tag id has its body behind token p.
BUSTER_WF_PRESERVE_COLD
static void wf_note_tag_body(WfEngine* eng, uint32_t id, uint32_t p)
{
    WfTagUndo* const entry = wf_tag_entry(eng, id);
    if (entry != NULL)
    {
        entry->at = p + 1u;
        entry->defined = 1u;
    }
}

// The number of the record or enum among the first COUNT that have been noted that token P began, or 0.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_type_noted_cold(WfEngine* eng, uint32_t p, uint32_t count)
{
    const WfTextTypes* const types = &eng->constants->text_types;
    const __m512i key = _mm512_set1_epi64((int64_t)((uint64_t)wf_type_slice(eng) << 32 | p));
    uint32_t known = 0u;
    for (uint32_t i = 0u; i < count && known == 0u; i += 8u)
    {
        const uint32_t same = _bzhi_u32(_mm512_cmpeq_epi64_mask(_mm512_load_si512((const void*)(types->keys + i)), key), count - i < 8u ? count - i : 8u);
        known = same != 0u ? types->numbers[i + (uint32_t)__builtin_ctz(same)] : 0u;
    }
    return known;
}

// The number of the record or enum that the function has got from token P before, a body's `{` or the first tag that names it, or 0. An expression's
// text is read for its type and then for its code, for example, and its types are the same both times: `__auto_type s = (struct { int a; }){ 1 };`.
static inline uint32_t wf_type_of_text_cold(WfEngine* eng, uint32_t p)
{
    return wf_type_noted_cold(eng, p, eng->cur_fn_name_id != 0u ? eng->constants->text_types.count : 0u);
}

// The same for the parameter list that has just been read.
static inline uint32_t wf_type_of_list_cold(WfEngine* eng, uint32_t p)
{
    return wf_type_noted_cold(eng, p, eng->constants->text_types.count);
}

// Notes that the function, or a list outside of every function (wf_vm_keep_cold), has got the record or enum NUMBER from token P. Without room the unit fails: another reading would make another type.
BUSTER_WF_PRESERVE_COLD
static void wf_note_type_cold(WfEngine* eng, uint32_t p, uint32_t number)
{
    WfTextTypes* const types = &eng->constants->text_types;
    if (BUSTER_LIKELY(types->count < BUSTER_WF_TEXT_TYPES))
    {
        types->keys[types->count] = (uint64_t)wf_type_slice(eng) << 32 | p;
        types->numbers[types->count] = number;
        types->count += 1u;
    }
    else
    {
        wf_fail_limit_cold(eng, "a function with more than 8192 structs, unions and enums");
    }
}

// Refuses the definition of the tag or enumerator id, which has one already. That stays: the text of a constant is read again if the first
// reading failed, and the notes of what has been defined would say then that this definition is the one that was read.
BUSTER_WF_PRESERVE_COLD
static void wf_refuse_definition_cold(WfEngine* eng, uint32_t id, const char* why)
{
    const bool checks = wf_checks_on(eng);
    wf_refuse_again_cold(eng, id, why);
    eng->fail_stays = eng->fail_stays || (checks && eng->failed);
}

// Whether the visible tag id has its body. A struct's may wait to be read.
BUSTER_WF_COLD
static bool wf_tag_has_body_cold(const WfEngine* eng, uint32_t id)
{
    const uint32_t val = eng->tag_struct_id[id];
    const uint32_t sid = wf_tag_struct_sid_value(val);
    return sid != 0u ? (eng->structs[sid].complete & 1u) != 0u || wf_si_is_lazy(&eng->structs[sid])
                     : val != 0u && eng->types->slots[wf_tag_enum_number(val)].info.word != BUSTER_WF_ENUM_OPEN;
}

// wf_meet_tag's rest.
BUSTER_WF_PRESERVE_COLD
static void wf_meet_tag_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines)
{
    const uint32_t val = eng->tag_struct_id[id];
    if (is_known && !wf_tag_is_later(eng, id, val))
    {
        if (defines && val != 0u && (val & BUSTER_WF_TAG_KIND_MASK) != kind)
        {
            wf_refuse_definition_cold(eng, id, BUSTER_WF_AGAIN_TAG);
        }
        wf_check_tag(eng, id, val, kind);
    }
    if (defines && is_known)
    {
        const WfTagUndo* const entry = eng->local_scope_depth != 0u ? wf_tag_entry(eng, id) : NULL;
        bool twice;
        if (eng->local_scope_depth != 0u)
        {
            twice = entry != NULL && entry->defined != 0u && entry->at != p + 1u;
        }
        else
        {
            const bool has_body = wf_tag_has_body_cold(eng, id);
            const bool first = wf_defines_first(eng, p);
            twice = first && has_body;
        }
        if (twice)
        {
            wf_refuse_definition_cold(eng, id, BUSTER_WF_AGAIN_TWICE);
        }
    }
}

// The enumerator id, whose name has a meaning already.
BUSTER_WF_PRESERVE_COLD
static void wf_declare_enumerator_again_cold(WfEngine* eng, uint32_t id)
{
    const WfBind known = eng->binds[id];
    wf_refuse_definition_cold(eng, id, wf_bind_is_imm(known) || wf_bind_is_enum_const(known) ? BUSTER_WF_AGAIN_TWICE : BUSTER_WF_AGAIN_KIND);
}

// Ends the scope of a parameter list, or of an old-style definition's declarations, whose entries in the undo logs are those from the two
// marks on. The tags and enumerators among them are the function's body's too, if the list belongs to a definition (C17 6.2.1p4). That is
// read later, so those of a list outside of every function are noted for wf_keep_list_names_cold. None may have the name of one of the
// COUNT parameters with these identifier words. Returns whether there are any.
BUSTER_WF_PRESERVE_COLD
static bool wf_leave_list_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark, const uint32_t* params, uint32_t count)
{
    const uint32_t tags = eng->tag_undo_count - tag_mark;
    const uint32_t entries = tags + eng->undo_count - mark;
    const bool is_kept = eng->local_scope_depth == 0u;
    uint32_t declared = 0u;
    if (is_kept && eng->list_names == NULL)
    {
        void* const m = mmap(NULL, BUSTER_WF_MAX_LIST_NAMES * sizeof(WfListName), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->list_names = m != MAP_FAILED ? (WfListName*)m : NULL;
    }
    if (is_kept && (eng->list_names == NULL || entries > BUSTER_WF_MAX_LIST_NAMES - eng->list_names_kept))
    {
        wf_fail_cold(eng, "no room for the tags and enumerators that parameter lists declare");
    }
    for (uint32_t i = 0u; !eng->failed && i < entries; i += 1u)
    {
        const bool is_tag = i < tags;
        const uint32_t u = mark + i - tags;
        const uint32_t id = is_tag ? eng->tag_undo[tag_mark + i].ident_id : eng->undo[u].ident_id;
        const WfBind value = is_tag ? eng->tag_struct_id[id] : eng->binds[id];
        // A parameter that something in the list names is in the log too.
        const bool is_enumerator = !is_tag && ((eng->undo_at[u] - 1u) & BUSTER_WF_UNDO_AT_ENUMERATOR) != 0u && eng->undo_at[u] != 0u;
        for (uint32_t a = 0u; is_enumerator && a < count; a += 1u)
        {
            if ((params[a] & BUSTER_WF_PARAM_ID_MASK) == id)
            {
                wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_SCOPE);
            }
        }
        if (is_kept && (is_tag || is_enumerator))
        {
            eng->list_names[eng->list_names_kept + declared] = (WfListName){
                .value = value,
                .id = id,
                .is_tag = is_tag,
                .is_new = is_tag && eng->tag_undo[tag_mark + i].prev == 0u,
                .is_defined = is_tag && eng->tag_undo[tag_mark + i].defined != 0u,
            };
        }
        declared += is_tag || is_enumerator ? 1u : 0u;
    }
    if (is_kept && declared != 0u)
    {
        eng->list_name_count = eng->list_names_kept + declared;
        eng->list_declares = true;
    }
    wf_bind_pop_to(eng, mark);
    wf_tag_pop_to(eng, tag_mark);
    return declared != 0u;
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
            wf_tag_bind_local(eng, name.id, 0u, 0u, 0u);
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

// Binds what the parameter list of fn declared, where its body begins: both are in the scope of the body's outermost block, whose `{`, at
// token BRACE, stands for them.
BUSTER_WF_PRESERVE_COLD
static void wf_enter_list_names_cold(WfEngine* eng, uint32_t fn, uint32_t brace)
{
    for (uint32_t i = 0u; i < eng->list_names_kept; i += 1u)
    {
        const WfListName name = eng->list_names[i];
        if (name.fn == fn && name.is_tag)
        {
            wf_tag_bind_local(eng, name.id, (uint32_t)name.value, UINT32_C(1) << 8, brace + 1u);
            eng->tag_undo[eng->tag_undo_count - 1u].defined = name.is_defined ? 1u : 0u;
        }
        else if (name.fn == fn)
        {
            wf_bind_push(eng, name.id, name.value, 0u);
            eng->undo_at[eng->undo_count - 1u] = brace + 1u;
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
    if (apart && eng->fn_sig_ext_used + count > eng->fn_sig_ext_cap && !wf_grow_fn_sig_ext_cold(eng, eng->fn_sig_ext_used + count))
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

// The number of the place that the file's definition of the name id has (wf_note_place_cold), or 0. Each place is indexed once, by the first question
// behind it, so that a unit's questions take the time of its places and one step each.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_place_of_cold(WfEngine* eng, uint32_t id)
{
    uint32_t number = 0u;
    if (eng->place_count <= BUSTER_WF_FEW_PLACES)
    {
        const __mmask16 in = (__mmask16)_bzhi_u32(0xffffu, eng->place_count);
        const uint32_t hit = _mm512_mask_cmpeq_epi32_mask(in, _mm512_loadu_si512((const void*)eng->few_places), _mm512_set1_epi32((int)id));
        number = hit != 0u ? _tzcnt_u32(hit) + 1u : 0u;
    }
    else if (eng->places != NULL)
    {
        WfPlaces* const places = eng->places;
        for (uint32_t i = eng->places_indexed; i < eng->place_count; i += 1u)
        {
            uint32_t* const first = &places->number_of[places->ids[i]];
            *first = *first != 0u ? *first : i + 1u;
        }
        eng->places_indexed = eng->place_count;
        number = places->number_of[id];
    }
    return number;
}

// Notes where the definition of the name id stands that is being read. Bodies that are read late compare it with their own place (wf_note_linked_cold).
// A name comes here at most twice, as a function and as an array, of which one is refused.
BUSTER_WF_PRESERVE_COLD
static void wf_note_place_cold(WfEngine* eng, uint32_t id)
{
    const uint32_t count = eng->place_count;
    if (count == BUSTER_WF_FEW_PLACES && eng->places == NULL)
    {
        void* const m = mmap(NULL, sizeof(WfPlaces), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->places = m != MAP_FAILED ? (WfPlaces*)m : NULL;
    }
    if (count < BUSTER_WF_FEW_PLACES)
    {
        eng->few_places[count] = id;
        eng->place_count = count + 1u;
    }
    else if (eng->places == NULL || count == BUSTER_WF_MAX_IDENTS)
    {
        wf_fail_cold(eng, "out of memory for the places of definitions");
    }
    else
    {
        if (count == BUSTER_WF_FEW_PLACES)
        {
            memcpy(eng->places->ids, eng->few_places, sizeof(eng->few_places));
        }
        eng->places->ids[count] = id;
        eng->place_count = count + 1u;
    }
}

// Forgets the places, for a new unit.
BUSTER_WF_PRESERVE_COLD
static void wf_forget_places_cold(WfEngine* eng)
{
    for (uint32_t i = 0u; i < eng->places_indexed; i += 1u)
    {
        eng->places->number_of[eng->places->ids[i]] = 0u;
    }
    eng->places_indexed = 0u;
    eng->place_count = 0u;
}

// The array id with external linkage gets its size from its initializer.
BUSTER_WF_PRESERVE_COLD
static void wf_note_counted_cold(WfEngine* eng, uint32_t id)
{
    wf_note_ident_link(eng, id, BUSTER_WF_LINK_LOG_COUNTED);
}

// The function id, which nothing has declared before, was defined with an empty list. If that is `()`, the binding says so.
BUSTER_WF_PRESERVE_COLD
static void wf_keep_no_params_cold(WfEngine* eng, uint32_t id)
{
    wf_note_place_cold(eng, id);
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
// Or, if PROTO isn't 0, one that was declared behind the stored prototype with that number, which has the same words: there it was the list's.
static bool wf_params_declare_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count, uint32_t proto)
{
    _Static_assert(BUSTER_WF_TAG_UNION_BIT == 1u << 30 && BUSTER_WF_TAG_ENUM_BIT == 2u << 30, "a tag's kind is its keyword's place");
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
            const uint32_t val = at < count && kinds[at] == WF_TOK_IDENT ? eng->tag_struct_id[datas[at]] : 1u;
            found = val == 0u || (proto != 0u && (val & BUSTER_WF_TAG_PROTOS_MASK) >> BUSTER_WF_TAG_PROTOS_SHIFT >= proto);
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

BUSTER_WF_COLD_OZ static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id);
BUSTER_WF_WARM_FE static uint32_t wf_parse_fn_params_cold(WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty, WfFnParamRes* io);

// Reads the parameter list from token p on, which was kept with the definition of fn.
BUSTER_WF_PRESERVE_COLD
static void wf_read_kept_list_cold(WfEngine* eng, uint32_t fn, uint32_t p, uint32_t limit, uint32_t result, WfFnParamRes* out)
{
    uint8_t palign[BUSTER_WF_MAX_PARAMS];
    out->dst_palign = palign;
    out->has_palign = false;
    eng->list_declares = false;
    (void)wf_parse_fn_params_cold(eng, p, limit, result, out);
    wf_place_note_registers_cold(eng, fn, out->dst_pids, &out->registers);
    if (BUSTER_UNLIKELY(out->has_palign))
    {
        wf_record_param_aligns_cold(eng, fn, palign, out->nparams);
    }
    out->dst_palign = NULL;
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
    // The signature that it had stays as it is: a type can have it. A name that had one isn't new.
    const uint32_t names = eng->late_name_count;
    const bool known = eng->binds[id] != 0u;
    wf_set_bind(eng, id, 0u);
    wf_bind_func_sig_cold(eng, id, result.word, types, idents, p->count, p->variadic || p->open, linkage);
    wf_set_ty_extra(eng, id, result.code);
    eng->late_name_count = known ? names : eng->late_name_count;
}

// Compares the types where the parameters' tokens don't show that they are the same.
BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_compare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d, WfType before, WfType now)
{
    WfFnAgain again = WF_FN_SAME;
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
    if (a.listed && a.count == 0u && !b.open && !d->old_style && b.count != 0u && !b.variadic)
    {
        a.listed = wf_empty_list_counts_cold(eng, id, now);
    }
    if (!(one_result || wf_type_compatible(eng, before, now)) || !wf_fn_params_match_cold(eng, &a, &b, d->old_style, &both))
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
            // The functions that are waiting call it as it was, those that are queued and those that are held back.
            wf_flush_queued_fns(eng);
            if (a.open && !b.open)
            {
                wf_note_prototype_cold(eng, id);
            }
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

// The same for a declaration that is like the one before. Nothing reads its list, so it is read if two parameters may have one name.
BUSTER_WF_PRESERVE_COLD
static WfFnAgain wf_declare_fn_alike_cold(WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags, uint32_t count)
{
    const bool repeats = wf_proto_names_repeat(eng->tile->kind + p + 1u, eng->tile->data + p + 1u, count);
    return repeats ? wf_declare_fn_by_types_cold(eng, id, result, p, flags) : WF_FN_SAME;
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
        const bool same = alike == WF_ALIKE_TAGS ? !wf_params_declare_tag(eng, eng->tile->kind + list, eng->tile->data + list, count, waits)
                                                 : (waits | differs) == 0u && count == 1u && eng->tile->kind[list] == WF_TOK_KW_VOID && wf_bind_fn_takes_none(known);
        again = same ? WF_FN_SAME : wf_declare_fn_by_types_cold(eng, id, result, p, flags);
    }
    if (BUSTER_UNLIKELY(eng->tile->kind[list + count + 1u] != WF_TOK_LBRACE || (flags & 4u) != 0u) && again == WF_FN_SAME && count > 3u)
    {
        again = wf_declare_fn_alike_cold(eng, id, result, p, flags, count);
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
    const WfBind known = eng->binds[id];
    uint32_t count;
    const uint32_t* const words = wf_fn_few_words(eng, known, &count);
    bool same = words != NULL && !old_style && !read->is_variadic && read->nparams == count && wf_fn_result_is_same(eng, id, known, result, flags);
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
        d.old_style = old_style;
        d.read = read;
        again = wf_declare_fn_again_cold(eng, id, &d);
    }
    return again;
}

// Notes the names of the functions that wait in SET, a bit for each identifier. Returns how many names that are.
static inline uint32_t wf_set_of_kept_names(const WfEngine* eng, uint64_t* set)
{
    const uint32_t words = (eng->ident_count >> 6) + 1u;
    const uint32_t* const names = eng->inl_names;
    memset(set, 0, (size_t)words * sizeof(uint64_t));
    for (uint32_t i = 0u; i < eng->inl_def_count; i += 1u)
    {
        set[names[i] >> 6] |= UINT64_C(1) << (names[i] & 63u);
    }
    uint32_t different = 0u;
    for (uint32_t w = 0u; w < words; w += 1u)
    {
        different += (uint32_t)_mm_popcnt_u64(set[w]);
    }
    return different;
}

// Whether one of the functions that wait has a name that is defined already.
static inline bool wf_some_kept_is_defined(const WfEngine* eng)
{
    bool some = false;
    for (uint32_t from = 0u; !some && from < eng->inl_def_count; from += 16u)
    {
        const __mmask16 rows = wf_first_rows(eng->inl_def_count - from);
        const __m512i names = _mm512_maskz_loadu_epi32(rows, eng->inl_names + from);
        const __m512i syms = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), rows, names, (const void*)eng->ident_sym_idx, 4);
        uint32_t at[16];
        _mm512_storeu_si512((void*)at, syms);
        for (uint32_t left = _mm512_test_epi32_mask(syms, syms); left != 0u; left &= left - 1u)
        {
            some = some || eng->syms[at[__builtin_ctz(left)]].shndx != SHN_UNDEF;
        }
    }
    return some;
}

// Refuses a function that two definitions gave a body, one of which at least waits until something names the function: a function that is
// lowered at once shows it by its symbol (wf_finish_func_sym_cold). A definition that is only for inlining (gnu_inline) isn't one.
// Runs where a definition's name was a function already, and before any of those that wait is lowered.
// Only for a unit with a name twice among those that wait, or with one of them defined: else there is none.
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

// The last entry of the undo log that the name id has in this function, or UINT32_MAX.
static uint32_t wf_undo_of(const WfEngine* eng, uint32_t id)
{
    return wf_undo_from(eng, id, eng->undo_base);
}

// Whether the `{` at token U is a type's or an initializer's, and no block's. Behind another `{` it is what that one is, which this doesn't say.
BUSTER_WF_PRESERVE_COLD
static bool wf_brace_is_no_scope_cold(const WfTile* tile, uint32_t u)
{
    const uint8_t* const kinds = tile->kind;
    const uint8_t before = u != 0u ? kinds[u - 1u] : (uint8_t)WF_TOK_EOF;
    uint32_t tag = u; // where a type's keyword stands in front of
    bool value = before == WF_TOK_ASSIGN || before == WF_TOK_COMMA || before == WF_TOK_RBRACKET;
    if (before == WF_TOK_RPAREN)
    {
        // A type's attribute, the head of a statement or of a function, or a compound literal's type name.
        const uint32_t head = wf_group_start(kinds, u - 1u);
        const uint8_t front = head != 0u ? kinds[head - 1u] : (uint8_t)WF_TOK_EOF;
        const bool body = tile->brace_depth[u] == 1u && tile->paren_depth[u] == 0u;
        tag = front == WF_TOK_KW_ATTRIBUTE ? head - 1u : u;
        value = front != WF_TOK_KW_ATTRIBUTE && !wf_tok_controls(front) && !body;
    }
    else if (before == WF_TOK_IDENT)
    {
        const bool attribute = u > 1u && kinds[u - 2u] == WF_TOK_RPAREN;
        const uint32_t head = attribute ? wf_group_start(kinds, u - 2u) : 0u;
        tag = head != 0u && kinds[head - 1u] == WF_TOK_KW_ATTRIBUTE ? head - 1u : u - 1u;
    }
    return value || (tag != 0u && wf_tok_is_tag_kw(kinds[tag - 1u]));
}

// The keywords from `return` to `case` stand between the braces of a block, and never directly between those of a type or an initializer. `default`
// can: `int a[_Generic(x, default: 3)];`.
_Static_assert(WF_TOK_KW_IF == WF_TOK_KW_RETURN + 1 && WF_TOK_KW_ELSE == WF_TOK_KW_RETURN + 2 && WF_TOK_KW_WHILE == WF_TOK_KW_RETURN + 3 &&
                   WF_TOK_KW_FOR == WF_TOK_KW_RETURN + 4 && WF_TOK_KW_DO == WF_TOK_KW_RETURN + 5 && WF_TOK_KW_BREAK == WF_TOK_KW_RETURN + 6 &&
                   WF_TOK_KW_CONTINUE == WF_TOK_KW_RETURN + 7 && WF_TOK_KW_SWITCH == WF_TOK_KW_RETURN + 8 && WF_TOK_KW_CASE == WF_TOK_KW_RETURN + 9,
               "wf_brace_around looks for them as a range");

// The last `{` in front of token AT that opens brace depth DEPTH, or such a keyword between those braces if one is nearer, which says that they are
// a block's: their `{` can be 100,000 tokens away. UINT32_MAX if there is neither.
static uint32_t wf_brace_around(const WfTile* tile, uint32_t at, uint32_t depth)
{
    const __m512i open = _mm512_set1_epi8((char)WF_TOK_LBRACE);
    const __m512i first = _mm512_set1_epi8((char)WF_TOK_KW_RETURN);
    const __m512i more = _mm512_set1_epi8((char)(WF_TOK_KW_CASE - WF_TOK_KW_RETURN));
    const __m512i level = _mm512_set1_epi8((char)depth);
    uint32_t found = UINT32_MAX;
    for (uint32_t end = at; found == UINT32_MAX && end > 0u;)
    {
        const uint32_t start = end > 64u ? end - 64u : 0u;
        const __mmask64 in = (__mmask64)_bzhi_u64(~UINT64_C(0), end - start);
        const __m512i kinds = _mm512_maskz_loadu_epi8(in, tile->kind + start);
        const __mmask64 here = _mm512_mask_cmpeq_epi8_mask(in, _mm512_maskz_loadu_epi8(in, tile->brace_depth + start), level);
        const uint64_t hit = (uint64_t)(_mm512_mask_cmpeq_epi8_mask(here, kinds, open) | _mm512_mask_cmple_epu8_mask(here, _mm512_sub_epi8(kinds, first), more));
        found = hit != 0u ? start + 63u - (uint32_t)_lzcnt_u64(hit) : UINT32_MAX;
        end = start;
    }
    return found;
}

// Leaves the braces of types and initializers around token AT, which are no scope: the brace depth of its block, and in *OUTSIDE the outermost
// of those braces, or AT if there are none.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_block_depth_cold(const WfTile* tile, uint32_t at, uint32_t* outside)
{
    const uint8_t* const kinds = tile->kind;
    uint32_t block = tile->brace_depth[at];
    uint32_t p = at;
    bool more = true;
    *outside = at;
    for (uint32_t depth = block; more && depth > 0u; depth -= 1u)
    {
        p = wf_brace_around(tile, p, depth);
        const bool brace = p != UINT32_MAX && kinds[p] == WF_TOK_LBRACE;
        // Behind another `{` it is what that one is.
        const bool as_outer = brace && p != 0u && kinds[p - 1u] == WF_TOK_LBRACE;
        const bool leaves = brace && !as_outer && wf_brace_is_no_scope_cold(tile, p);
        if (leaves)
        {
            block = depth - 1u;
            *outside = p;
        }
        more = as_outer || leaves;
    }
    return block;
}

// The walk of wf_scope_of_token_cold from token U, which stands in no group inside of its scope. *MET says that it came to token STOP first, on the
// same level, which has the same scope then. *STEPS counts the tokens and groups that it goes over.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_scope_statement_cold(const WfTile* tile, uint32_t u, uint32_t stop, bool* met, uint32_t* steps)
{
    const uint8_t* const kinds = tile->kind;
    uint32_t statement = 0u;
    bool done = false;
    *met = false;
    while (!done && u > 0u)
    {
        *steps += 1u;
        u -= 1u;
        const uint8_t kind = kinds[u];
        const uint8_t before = u != 0u ? kinds[u - 1u] : (uint8_t)WF_TOK_EOF;
        const uint8_t behind = kinds[u + 1u];
        if (kind == WF_TOK_RPAREN || kind == WF_TOK_RBRACKET || kind == WF_TOK_RBRACE)
        {
            u = wf_group_start(kinds, u);
            // What a compound statement ends, and not an initializer or a type.
            const uint32_t head = u != 0u && kinds[u - 1u] == WF_TOK_RPAREN ? wf_group_start(kinds, u - 1u) : 0u;
            const uint8_t front = u != 0u ? kinds[u - 1u] : (uint8_t)WF_TOK_EOF;
            done = kind == WF_TOK_RBRACE && behind != WF_TOK_COMMA && (front == WF_TOK_SEMI || front == WF_TOK_LBRACE || front == WF_TOK_RBRACE || front == WF_TOK_COLON ||
                                             wf_tok_controls(front) || (head != 0u && wf_tok_controls(kinds[head - 1u])));
            if (!done && u == stop && (kind != WF_TOK_RPAREN || u == 0u || !wf_tok_controls(kinds[u - 1u])))
            {
                *met = true;
                done = true;
            }
        }
        else if (kind == WF_TOK_LBRACE)
        {
            done = true;
        }
        else if (u == stop)
        {
            *met = true;
            done = true;
        }
        else if (kind == WF_TOK_LPAREN && wf_tok_controls(before))
        {
            statement = 2u * u;
            done = true;
        }
        else if (kind == WF_TOK_SEMI)
        {
            const uint32_t loop = wf_for_of_clause_cold(tile, u);
            statement = loop != 0u ? 2u * (loop + 1u) : 0u;
            done = true;
        }
        else if (wf_tok_controls(kind))
        {
            statement = 2u * (u + 1u) + 1u;
            done = true;
        }
    }
    return statement;
}

// The innermost scope that token at stands in within its block (C17 6.2.1p4): the depth of the block's braces, and in the low half 0 for the
// block itself, or the keyword of an `if`, `else`, `while`, `switch`, `do` or `for` around it. Such a statement is a block, and so is what it
// controls without braces (6.8.4p3, 6.8.5p5), which the lowest bit says. The braces of an enum, a struct or an initializer are no scope. The
// body's `{` stands for its function's parameters.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_scope_of_token_cold(WfEngine* eng, const WfTile* tile, uint32_t at)
{
    const bool brace = tile->kind[at] == WF_TOK_LBRACE;
    uint32_t u = at;
    const uint32_t depth = brace ? tile->brace_depth[at] : wf_block_depth_cold(tile, at, &u);
    bool met = false;
    const uint32_t statement = brace ? 0u : wf_scope_statement_cold(tile, u, UINT32_MAX, &met, &eng->jumps.scope_steps);
    return (uint64_t)depth << 32 | statement;
}

// The same for the declarator at token AT of the body, one of many in a declaration perhaps: the walk back ends at the last one asked about, whose scope is
// in NOTE. Text of other tiles comes and goes while a body is read, so it has no notes.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_scope_of_name_cold(WfEngine* eng, WfScopeNote* note, uint32_t at)
{
    const WfTile* const tile = eng->tile;
    const bool keeps = tile->kind == eng->jumps.text && at < eng->jumps.end && tile->kind[at] != WF_TOK_LBRACE;
    bool met = false;
    if (keeps && note->at != 0u && note->at < at)
    {
        (void)wf_scope_statement_cold(tile, at, note->at, &met, &eng->jumps.scope_steps);
    }
    const uint64_t scope = met || (keeps && note->at == at) ? note->scope : wf_scope_of_token_cold(eng, tile, at);
    if (keeps)
    {
        *note = (WfScopeNote){ .at = at, .scope = scope };
    }
    return scope;
}

// The token behind the scope that wf_scope_of_token_cold gives token at, a statement that keyword begins, or what that controls without braces.
// Token at is being read, and a reader can mark the end of an expression in the kinds, so the header's end is found by the depths, and that of
// the statement around it by the mask.
BUSTER_WF_PRESERVE_RARE
static uint32_t wf_statement_end_cold(const WfTile* tile, uint32_t keyword, bool controlled, uint32_t at)
{
    const uint8_t* const kinds = tile->kind;
    const uint32_t end = tile->count;
    uint32_t p;
    if (controlled)
    {
        p = wf_next_bit(tile->semi_mask, at, end);
        while (p < end && (tile->brace_depth[p] != tile->brace_depth[keyword] || tile->paren_depth[p] != tile->paren_depth[keyword]))
        {
            p = wf_next_bit(tile->semi_mask, p + 1u, end);
        }
    }
    else
    {
        // A few tokens: the rest of the header, whose `)` has the depth outside.
        p = at;
        while (p < end && tile->paren_depth[p] >= tile->paren_depth[keyword + 1u])
        {
            p += 1u;
        }
    }
    p += 1u;
    // Each `if`, `else` or `do` whose first statement is being read, the innermost last.
    uint8_t open[BUSTER_WF_MAX_CONTROL];
    uint32_t depth = !controlled && kinds[keyword] == WF_TOK_KW_IF ? 1u : 0u;
    open[0] = WF_TOK_KW_IF;
    bool done = controlled;
    while (!done && p < end)
    {
        const uint8_t kind = kinds[p];
        bool ended = false;
        if ((kind == WF_TOK_KW_IF || kind == WF_TOK_KW_DO) && depth < BUSTER_WF_MAX_CONTROL)
        {
            open[depth] = kind;
            depth += 1u;
            p = kind == WF_TOK_KW_IF ? wf_group_end(kinds, p + 1u, end) : p + 1u;
        }
        else if (kind == WF_TOK_KW_WHILE || kind == WF_TOK_KW_FOR || kind == WF_TOK_KW_SWITCH)
        {
            p = wf_group_end(kinds, p + 1u, end); // ends with what it controls
        }
        else if (kind == WF_TOK_KW_CASE || kind == WF_TOK_KW_DEFAULT || (kind == WF_TOK_IDENT && p + 1u < end && kinds[p + 1u] == WF_TOK_COLON))
        {
            uint32_t choices = 0u;
            bool label = true;
            for (p += 1u; label && p < end;)
            {
                const uint8_t k = kinds[p];
                label = k != WF_TOK_COLON || choices != 0u;
                choices += k == WF_TOK_QUESTION ? 1u : 0u;
                choices -= k == WF_TOK_COLON && choices != 0u ? 1u : 0u;
                p = k == WF_TOK_LPAREN ? wf_group_end(kinds, p, end) : p + 1u;
            }
        }
        else
        {
            const bool block = kind == WF_TOK_LBRACE;
            const uint32_t semi = block ? p : wf_find_outside(kinds, p, end, WF_TOK_SEMI);
            p = block ? wf_group_end(kinds, p, end) : semi + 1u;
            ended = true;
        }
        while (ended)
        {
            const uint8_t first = depth != 0u ? open[depth - 1u] : 0u;
            if (depth == 0u)
            {
                done = true;
                ended = false;
            }
            else if (first == WF_TOK_KW_IF && p < end && kinds[p] == WF_TOK_KW_ELSE)
            {
                open[depth - 1u] = WF_TOK_KW_ELSE;
                p += 1u;
                ended = false;
            }
            else
            {
                p = first == WF_TOK_KW_DO ? wf_group_end(kinds, p + 1u, end) + 1u : p;
                depth -= 1u;
            }
        }
    }
    return p < end ? p : end;
}

// The scope of the tag at token p, as the log has it, from SCOPE, its wf_tag_scope_at, which counts every brace: only those of blocks count.
// The low half of *BLOCK, its wf_scope_of_token_cold, is 0 in a parameter list.
BUSTER_WF_PRESERVE_RARE
static uint32_t wf_tag_block_scope_cold(WfEngine* eng, uint32_t p, uint32_t scope, uint64_t* block)
{
    uint32_t result = scope;
    *block = 0u;
    if ((scope & BUSTER_WF_TAG_SCOPE_LIST) == 0u)
    {
        const uint64_t at = wf_scope_of_token_cold(eng, eng->tile, p);
        const uint32_t braces = (uint32_t)(at >> 32);
        const bool in_list = eng->list_scope != 0u && (uint32_t)eng->list_scope >> 8 == braces;
        result = in_list ? eng->list_scope : (braces << 8 | (scope & 0xffu));
        *block = in_list ? 0u : at;
    }
    return result;
}

// A tag or an enumerator is declared at token p, whose wf_tag_scope_at is SCOPE. Notes the statement that ends its scope, unless that is a
// block, a list or a `for`, whose frame has marks of its own. Returns the scope as the log has it.
BUSTER_WF_PRESERVE_RARE
static uint32_t wf_enter_statement_cold(WfEngine* eng, uint32_t p, uint32_t scope)
{
    const WfTile* const tile = eng->tile;
    uint64_t block;
    const uint32_t entered = wf_tag_block_scope_cold(eng, p, scope, &block);
    const uint32_t statement = (uint32_t)block;
    const uint32_t keyword = statement / 2u - 1u;
    if (statement != 0u && (tile->kind[keyword] != WF_TOK_KW_FOR || (statement & 1u) != 0u))
    {
        wf_end_statements_cold(eng, p);
        const bool known = eng->statement_count > eng->statement_base && eng->statements[eng->statement_count - 1u].statement == statement;
        if (!known && eng->statement_count < BUSTER_WF_MAX_STATEMENT_NAMES)
        {
            eng->statements[eng->statement_count] = (WfStatementNames){
                .statement = statement,
                .end = wf_statement_end_cold(tile, keyword, (statement & 1u) != 0u, p),
                .undo_mark = eng->undo_count,
                .tag_mark = eng->tag_undo_count,
            };
            eng->statement_count += 1u;
        }
        else if (!known)
        {
            wf_fail_cold(eng, "too many statements inside one another that declare tags or enumerators");
        }
        if (eng->tag_undo_count <= eng->statements[eng->statement_count - 1u].tag_mark)
        {
            wf_tag_bind_local(eng, 0u, 0u, (uint32_t)(block >> 32) << 8, 0u); // of no name
        }
    }
    return entered;
}

// Ends the scopes of the statements that end in front of token p, or at it.
BUSTER_WF_PRESERVE_RARE
static void wf_end_statements_cold(WfEngine* eng, uint32_t p)
{
    while (eng->statement_count > eng->statement_base && eng->statements[eng->statement_count - 1u].end <= p)
    {
        eng->statement_count -= 1u;
        const WfStatementNames* const top = &eng->statements[eng->statement_count];
        wf_bind_pop_to(eng, top->undo_mark);
        wf_tag_pop_to(eng, top->tag_mark);
    }
}

// The `for` at the current token begins inside of statements that declare names (wf_hold_statements).
BUSTER_WF_PRESERVE_RARE
static void wf_hold_statements_cold(WfEngine* eng)
{
    if (eng->statement_count == eng->statement_base)
    {
        // The tags are a block's.
    }
    else if (eng->statement_count < BUSTER_WF_MAX_STATEMENT_NAMES)
    {
        eng->statements[eng->statement_count] = (WfStatementNames){
            .end = UINT32_MAX,
            .undo_mark = eng->undo_count,
            .tag_mark = eng->tag_undo_count,
        };
        eng->statement_count += 1u;
    }
    else
    {
        wf_fail_cold(eng, "too many statements inside one another that declare tags or enumerators");
    }
}

// Ends the names of a `for` that ends at p, whose step has been lowered: the tags from tag_mark on, and what ends there with it.
BUSTER_WF_PRESERVE_RARE
static void wf_end_for_names_cold(WfEngine* eng, uint32_t tag_mark, uint32_t p)
{
    if (tag_mark < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tag_mark);
    }
    if (eng->statement_count > eng->statement_base && eng->statements[eng->statement_count - 1u].end == UINT32_MAX)
    {
        eng->statement_count -= 1u;
    }
    wf_end_statements_cold(eng, p);
}

// Whether two declarations, neither of which has left scope, stand in one, by tokens as in wf_declare_local.
static bool wf_same_scope_cold(WfEngine* eng, uint32_t a, uint32_t b)
{
    return wf_scope_of_token_cold(eng, eng->tile, a & ~BUSTER_WF_UNDO_AT_ENUMERATOR) == wf_scope_of_token_cold(eng, eng->tile, b & ~BUSTER_WF_UNDO_AT_ENUMERATOR);
}

// Whether the last scope that declared the tag id is the one of token p, whose wf_tag_scope_at is SCOPE. In a parameter list that says it
// all, and in a block the parentheses that a tag stands in are none.
BUSTER_WF_PRESERVE_RARE
static bool wf_tag_is_here_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t scope)
{
    const WfTagUndo* const entry = wf_tag_entry(eng, id);
    uint64_t block;
    const uint32_t mine = entry != NULL ? wf_tag_block_scope_cold(eng, p, scope, &block) : 0u;
    bool here = entry != NULL && entry->scope == mine;
    if (entry != NULL && entry->at != 0u && ((entry->scope | mine) & BUSTER_WF_TAG_SCOPE_LIST) == 0u)
    {
        here = wf_same_scope_cold(eng, entry->at - 1u, p);
    }
    return here;
}

// Whether a name with the binding b has linkage: a function, or an object without a place of its own, which a block's static one has.
static inline bool wf_local_is_linked(WfBind b)
{
    const uint32_t kind = wf_bind_sym_kind(b);
    const bool object = (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS) || kind == WF_SYM_TLS;
    return kind == WF_SYM_FUNC || (object && (b >> 32) == 0u);
}

// The name id means something already where the declaration at token at, as wf_declare_local has it, binds it to a type with this code.
// Refuses it if the same scope has declared the name, but for a typedef of the same type and for what has linkage (C17 6.7p3).
BUSTER_WF_PRESERVE_COLD
static void wf_declare_local_again_cold(WfEngine* eng, uint32_t id, WfBind bind, WfTypeCode code, uint32_t at)
{
    const uint32_t u = wf_undo_of(eng, id);
    const uint32_t before_at = u != UINT32_MAX ? eng->undo_at[u] : 0u;
    // One declarator can bind its name again, as a static array gets its size from its initializer, and an enum in a constant can be read more
    // than once.
    const bool read_again = before_at == at + 1u;
    if (!eng->failed && wf_checks_on(eng) && before_at != 0u && !read_again &&
        wf_scope_of_name_cold(eng, &eng->jumps.scope_notes[1], (before_at - 1u) & ~BUSTER_WF_UNDO_AT_ENUMERATOR) ==
            wf_scope_of_name_cold(eng, &eng->jumps.scope_notes[0], at & ~BUSTER_WF_UNDO_AT_ENUMERATOR))
    {
        const WfBind known = eng->binds[id];
        const WfType before = wf_type_make(wf_val_type(known), wf_ident_code(eng, id));
        const WfType now = wf_type_make(wf_val_type(bind), code);
        const bool was_typedef = wf_bind_sym_kind(known) == WF_SYM_TYPEDEF;
        const bool is_typedef = wf_bind_sym_kind(bind) == WF_SYM_TYPEDEF;
        if (was_typedef && is_typedef)
        {
            if (wf_ty_varies_cold(eng, before.word, false) || wf_ty_varies_cold(eng, now.word, false))
            {
                wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_VARIES);
            }
            else if (!wf_type_same(eng, before, now))
            {
                wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TYPE);
            }
        }
        else if (!wf_local_is_linked(known) || !wf_local_is_linked(bind))
        {
            wf_refuse_again_cold(eng, id, was_typedef != is_typedef ? BUSTER_WF_AGAIN_KIND : BUSTER_WF_AGAIN_SCOPE);
        }
    }
}

// A block declares the function id, whose result has the type word RESULT, which can't vary (C17 6.7.6.2p2).
BUSTER_WF_PRESERVE_COLD
static void wf_check_block_fn_cold(WfEngine* eng, uint32_t id, uint32_t result)
{
    if (wf_ty_varies_cold(eng, result, false))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_BLOCK_VARIES);
    }
}

// wf_proto_names_repeat's precise half, for a list with an identifier that stands in it twice. A name stands in front of `,`, `[`, `)` or
// the list's end, and isn't what a parameter or a parenthesis begins with but for qualifiers, nor a tag. In an array's size, and in the
// list of a function that is a parameter, that can be another name, so the list has to be read to tell.
BUSTER_WF_END
static bool wf_proto_names_repeat_warm(const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    const __m256i k = _mm256_maskz_loadu_epi8(_bzhi_u32(~UINT32_C(0), count), kinds);
    const uint32_t idents = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_IDENT));
    const uint32_t commas = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_COMMA));
    const uint32_t opens = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_LPAREN));
    const uint32_t closes = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_RPAREN)) |
                            _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_LBRACKET));
    const uint32_t quals = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_KW_CONST)) |
                           _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_KW_VOLATILE));
    const uint32_t tags = _mm256_mask_cmple_epu8_mask(~UINT32_C(0), _mm256_sub_epi8(k, _mm256_set1_epi8((char)WF_TOK_KW_STRUCT)), _mm256_set1_epi8(2));
    // A carry goes from the first token of each over its qualifiers to the next one.
    const uint32_t starts = ((commas | opens) << 1) | 1u;
    const uint32_t first = (starts + quals) & ~quals;
    const uint32_t ends = ((commas | closes) >> 1) | (UINT32_C(1) << ((count - 1u) & 31u));
    return wf_names_repeated(wf_pack_values(datas, idents & ends & ~first & ~(tags << 1)), 16u) != 0u;
}

// Reads the parameters of the prototype WAITS of eng->lazy_protos, whose name can have been declared again since it was stored.
BUSTER_WF_PRESERVE_COLD
static void wf_read_stored_proto_cold(WfEngine* eng, uint32_t waits)
{
    const uint32_t id = eng->lazy_protos[waits].name_id;
    const uint16_t later = eng->fn_proto_idx[id];
    const WfBind bind = eng->binds[id];
    const WfTypeCode code = wf_ident_code(eng, id);
    wf_set_fn_proto_idx(eng, id, (uint16_t)waits);
    const uint32_t names = eng->late_name_count;
    wf_materialize_fn_proto_cold(eng, id);
    if (later != waits)
    {
        eng->late_name_count = names;
        wf_set_bind(eng, id, bind);
        wf_set_ty_extra(eng, id, code);
        wf_set_fn_proto_idx(eng, id, later);
    }
}

// Those of the first COUNT tokens, 32 at most, that are the first name of a parameter, behind qualifiers and `register` if there are any: its type, or in `f(T (x))` and
// `f(void (*x)(int))` the parameter itself. An inner list's parameters count, too.
static inline __attribute__((always_inline)) uint32_t wf_proto_first_names(const uint8_t* kinds, uint32_t count)
{
    _Static_assert(WF_TOK_KW_VOLATILE == WF_TOK_KW_CONST + 1u && (WF_TOK_KW_CONST & 1u) == 0u, "one comparison finds both");
    const __m256i k = _mm256_loadu_si256((const __m256i*)(const void*)kinds);
    const uint32_t fronts = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_COMMA)) | _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_LPAREN));
    const uint32_t quals = _mm256_cmpeq_epi8_mask(_mm256_or_si256(k, _mm256_set1_epi8(1)), _mm256_set1_epi8((char)WF_TOK_KW_VOLATILE)) |
                           _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_KW_REGISTER));
    const uint32_t starts = fronts << 1 | 1u;
    // The sum carries each start through the qualifiers behind it, to the token that follows them.
    const uint32_t behind = (starts & ~quals) | (((starts & quals) + quals) & ~quals);
    return _bzhi_u32(_mm256_mask_cmpeq_epi8_mask(behind, k, _mm256_set1_epi8((char)WF_TOK_IDENT)), count);
}

// Whether token AT of a list of parameters, which is the first name of one, stands for a type: in `f(T (x))` it is x that is declared.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_proto_name_is_type_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t at)
{
    const bool group = at > 1u && kinds[at - 1u] == WF_TOK_LPAREN;
    const bool list = group && (kinds[at - 2u] == WF_TOK_RPAREN || (kinds[at - 2u] == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[at - 2u]]) != WF_SYM_TYPEDEF));
    return !group || list;
}

// Reads the parameters of the prototype WAITS of eng->lazy_protos, before something uses the function. If they have a type that isn't supported, returns true, and all is as it was.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_read_proto_early_cold(WfEngine* eng, uint32_t waits)
{
    const uint32_t id = eng->lazy_protos[waits].name_id;
    const WfFailure was = wf_failure_now(eng);
    const bool stays = eng->fail_stays;
    const uint16_t index = eng->fn_proto_idx[id];
    const WfBind bind = eng->binds[id];
    const WfTypeCode code = wf_ident_code(eng, id);
    wf_read_stored_proto_cold(eng, waits);
    const bool limited = eng->failed && !was.failed && eng->fail_limit;
    if (limited)
    {
        eng->fail_stays = stays;
        wf_failure_take_back(eng, was);
        wf_set_bind(eng, id, bind);
        wf_set_ty_extra(eng, id, code);
        wf_set_fn_proto_idx(eng, id, index);
    }
    return limited;
}

// The same for what is wrong with their types. A name that nothing declares can still stand behind a type that isn't supported: `int f(_Float16 a, nope b);`.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_read_typeless_proto_cold(WfEngine* eng, uint32_t waits, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    const WfFailure was = wf_failure_now(eng);
    const bool stays = eng->fail_stays;
    bool limited = wf_read_proto_early_cold(eng, waits);
    for (uint32_t rest = limited ? wf_proto_first_names(kinds, count) : 0u; rest != 0u && limited; rest &= rest - 1u)
    {
        const uint32_t at = (uint32_t)__builtin_ctz(rest);
        if (wf_bind_sym_kind(eng->binds[datas[at]]) != WF_SYM_TYPEDEF && wf_proto_name_is_type_cold(eng, kinds, datas, at))
        {
            wf_fail_name_cold(eng, "a function's parameter has no known type", datas[at]);
            limited = eng->fail_limit;
            if (limited)
            {
                eng->fail_stays = stays;
                wf_failure_take_back(eng, was);
            }
        }
    }
}

// Whether a parameter in the list of COUNT tokens, 32 at most, may lack a type: `int f(sise_t n);`. For `T (x)` this says yes, too, and
// the list is read for nothing. A `void n` is only found where the function is used.
static inline __attribute__((always_inline)) bool wf_proto_lacks_type(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    // In `int (__attribute__(()) T)`, wf_paren_opens_param_list_cold looks past the attributes to decide whether T names
    // a parameter or a type. Let it decide before a later typedef can change the answer (#7204).
    const __m256i k = _mm256_loadu_si256((const __m256i*)(const void*)kinds);
    const uint32_t opens = _mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8((char)WF_TOK_LPAREN));
    const uint32_t attributes = _mm256_mask_cmpeq_epi8_mask(opens << 1, k, _mm256_set1_epi8((char)WF_TOK_KW_ATTRIBUTE));
    bool lacks = _bzhi_u32(attributes, count) != 0u;
    for (uint32_t rest = wf_proto_first_names(kinds, count); rest != 0u; rest &= rest - 1u)
    {
        lacks |= wf_bind_sym_kind(eng->binds[datas[__builtin_ctz(rest)]]) != WF_SYM_TYPEDEF;
    }
    return lacks;
}

// Cold precise check for deferred parameter lists that contain `restrict`, a trailing qualifier, or more than 32 tokens (#6619).
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_proto_has_bad_spec_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    bool bad = false;
    uint32_t paren_depth = 0u;
    bool at_param_start = true;
    for (uint32_t i = 0u; i < count && !bad; i += 1u)
    {
        const uint8_t k = kinds[i];
        if (k == WF_TOK_LPAREN)
        {
            paren_depth += 1u;
            at_param_start = true;
        }
        else if (k == WF_TOK_RPAREN)
        {
            paren_depth -= paren_depth != 0u ? 1u : 0u;
            at_param_start = false;
        }
        else if (k == WF_TOK_COMMA)
        {
            at_param_start = true;
        }
        else if (k == WF_TOK_KW_TYPEDEF || k == WF_TOK_KW_STATIC || k == WF_TOK_KW_EXTERN || k == WF_TOK_KW_INLINE ||
                 k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL || k == WF_TOK_KW_ALIGNAS)
        {
            bad = true;
        }
        else if (k == WF_TOK_KW_AUTO)
        {
            at_param_start = false;
            if (!wf_tok_is_atomic_kw(k, datas[i]))
            {
                bad = true;
            }
            else
            {
                const uint8_t nk = i + 1u < count ? kinds[i + 1u] : WF_TOK_COMMA;
                if (nk == WF_TOK_LPAREN || nk == WF_TOK_KW_VOID)
                {
                    bad = true;
                }
                else if (nk == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[i + 1u]]) == WF_SYM_TYPEDEF)
                {
                    const uint32_t tw = wf_val_type(eng->binds[datas[i + 1u]]);
                    bad = (tw & BUSTER_WF_TY_ARRAY) != 0u || wf_ty_is_fn_type(tw);
                }
            }
        }
        else if (k == WF_TOK_KW_RESTRICT)
        {
            at_param_start = false;
            uint32_t prev = i;
            while (prev > 0u && (kinds[prev - 1u] == WF_TOK_KW_CONST || kinds[prev - 1u] == WF_TOK_KW_VOLATILE ||
                                 kinds[prev - 1u] == WF_TOK_KW_RESTRICT))
            {
                prev -= 1u;
            }
            if (paren_depth != 0u || prev == 0u || (kinds[prev - 1u] != WF_TOK_STAR && kinds[prev - 1u] != WF_TOK_LBRACKET))
            {
                bad = true;
            }
            else if (kinds[prev - 1u] == WF_TOK_STAR)
            {
                if (prev == 1u || kinds[prev - 2u] == WF_TOK_COMMA || kinds[prev - 2u] == WF_TOK_LPAREN)
                {
                    bad = true;
                }
                else
                {
                    uint32_t base = prev - 2u;
                    while (base > 0u && (kinds[base] == WF_TOK_KW_CONST || kinds[base] == WF_TOK_KW_VOLATILE))
                    {
                        base -= 1u;
                    }
                    if (kinds[base] == WF_TOK_RPAREN ||
                        (kinds[base] == WF_TOK_IDENT && wf_ty_is_fn_type(wf_val_type(eng->binds[datas[base]]))))
                    {
                        bad = true;
                    }
                }
            }
        }
        else if (k == WF_TOK_KW_CONST || k == WF_TOK_KW_VOLATILE || k == WF_TOK_KW_REGISTER)
        {
            if (at_param_start)
            {
                const uint8_t nk = i + 1u < count ? kinds[i + 1u] : WF_TOK_COMMA;
                const uint8_t nnk = i + 2u < count ? kinds[i + 2u] : WF_TOK_COMMA;
                if (nk == WF_TOK_COMMA || nk == WF_TOK_RPAREN || nk == WF_TOK_STAR || nk == WF_TOK_LPAREN || nk == WF_TOK_LBRACKET)
                {
                    bad = true;
                }
                else if (nk == WF_TOK_IDENT && (nnk == WF_TOK_COMMA || nnk == WF_TOK_RPAREN || nnk == WF_TOK_LBRACKET) &&
                         wf_bind_sym_kind(eng->binds[datas[i + 1u]]) != WF_SYM_TYPEDEF)
                {
                    bad = true;
                }
            }
        }
        else
        {
            at_param_start = false;
        }
    }
    return bad;
}

// Whether one name follows two of the TAGS in a list of parameters with `struct`, `union` or `enum` in front that aren't the same.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_proto_mixes_tags_cold(const uint8_t* kinds, const uint32_t* datas, uint32_t tags)
{
    bool mixes = false;
    for (; tags != 0u; tags &= tags - 1u)
    {
        const uint32_t at = (uint32_t)__builtin_ctz(tags);
        for (uint32_t rest = tags & (tags - 1u); rest != 0u; rest &= rest - 1u)
        {
            const uint32_t other = (uint32_t)__builtin_ctz(rest);
            mixes |= kinds[at] != kinds[other] && kinds[at + 1u] == WF_TOK_IDENT && kinds[other + 1u] == WF_TOK_IDENT && datas[at + 1u] == datas[other + 1u];
        }
    }
    return mixes;
}

// Whether the list of COUNT tokens, 32 at most, of prototype I names a tag as another kind of type than it is (C17 6.7.2.3p3): one that the file declares
// in front of it, or one of its own.
static inline __attribute__((always_inline)) bool wf_proto_has_other_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count, uint32_t i)
{
    _Static_assert(WF_TOK_KW_UNION == WF_TOK_KW_STRUCT + 1u && WF_TOK_KW_ENUM == WF_TOK_KW_STRUCT + 2u, "one comparison finds all three");
    const __m256i k = _mm256_sub_epi8(_mm256_loadu_si256((const __m256i*)(const void*)kinds), _mm256_set1_epi8((char)WF_TOK_KW_STRUCT));
    const uint32_t tags = _bzhi_u32(_mm256_cmplt_epu8_mask(k, _mm256_set1_epi8(3)), count);
    bool other = false;
    uint32_t seen = 0u;
    for (uint32_t rest = tags; rest != 0u; rest &= rest - 1u)
    {
        const uint32_t at = (uint32_t)__builtin_ctz(rest);
        const uint32_t which = kinds[at] - (uint32_t)WF_TOK_KW_STRUCT;
        const uint32_t val = kinds[at + 1u] == WF_TOK_IDENT ? eng->tag_struct_id[datas[at + 1u]] : 0u;
        other |= val != 0u && (val & BUSTER_WF_TAG_KIND_MASK) != which << 30 && (val & BUSTER_WF_TAG_PROTOS_MASK) >> BUSTER_WF_TAG_PROTOS_SHIFT < i;
        seen |= 1u << which;
    }
    return other || (BUSTER_UNLIKELY((seen & (seen - 1u)) != 0u) && wf_proto_mixes_tags_cold(kinds, datas, tags));
}

// Reads those of the prototypes stored since the last call whose lists may have one name twice, which refuses them (C17 6.7p3),
// a forbidden parameter specifier (#6619), a tag of another kind, or a parameter without a type. Once a tile, and before the file declares a type's name,
// which none of them sees (wf_check_waiting_protos):
// the readers that store them are the hottest that a file's declarations have.
BUSTER_WF_WARM_FE
static void wf_check_stored_protos(WfEngine* eng)
{
    const uint32_t count = eng->lazy_proto_count;
    for (uint32_t i = eng->protos_checked + 1u; i <= count; i += 1u)
    {
        const WfLazyProto proto = eng->lazy_protos[i];
        const bool in_tile = (proto.tok_off & BUSTER_WF_LAZY_IN_TILE_BIT) != 0u;
        const uint32_t off = proto.tok_off & ~BUSTER_WF_LAZY_IN_TILE_BIT;
        const uint8_t* const kinds = in_tile ? eng->main_tile->kind_buf0 + off : eng->lazy_tok_k + off;
        const uint32_t* const datas = in_tile ? eng->main_tile->base_data + off : eng->lazy_tok_d + off;
        if (BUSTER_UNLIKELY(wf_proto_names_repeat(kinds, datas, proto.tok_len) ||
                            wf_proto_has_bad_spec(eng, kinds, datas, proto.tok_len) ||
                            wf_proto_has_other_tag(eng, kinds, datas, proto.tok_len, i)))
        {
            wf_read_stored_proto_cold(eng, i);
        }
        else if (BUSTER_UNLIKELY(wf_proto_lacks_type(eng, kinds, datas, proto.tok_len)))
        {
            wf_read_typeless_proto_cold(eng, i, kinds, datas, proto.tok_len);
        }
    }
    eng->protos_checked = count;
}

// Refuses the first of the count parameters with these identifier words that has the name of one before it (C17 6.7p3).
BUSTER_WF_PRESERVE_COLD
static void wf_refuse_repeated_param_cold(WfEngine* eng, const uint32_t* words, uint32_t count)
{
    for (uint32_t i = 1u; i < count; i += 1u)
    {
        const uint32_t id = words[i] & BUSTER_WF_PARAM_ID_MASK;
        bool repeated = false;
        for (uint32_t k = 0u; id != 0u && k < i; k += 1u)
        {
            repeated = repeated || (words[k] & BUSTER_WF_PARAM_ID_MASK) == id;
        }
        if (repeated)
        {
            wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_PARAM);
        }
    }
}

// The parameter id, of this type, comes into scope in its list, where only its type can be asked for.
BUSTER_WF_PRESERVE_COLD
static void wf_declare_param_cold(WfEngine* eng, uint32_t id, WfType type)
{
    const WfBind bind = wf_bind_local_stack(0, type.word);
    if (eng->binds[id] != bind || wf_ident_code(eng, id) != type.code)
    {
        wf_bind_push(eng, id, bind, type.code);
    }
}

// Binds those of the COUNT parameters with these identifier words and types that the one at token p names: a parameter is in scope
// behind its own declarator, in the rest of its list too (C17 6.2.1p4, p7).
BUSTER_WF_PRESERVE_COLD
static void wf_enter_params_cold(WfEngine* eng, uint32_t p, uint32_t limit, const uint32_t* ids, const uint32_t* types, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    uint32_t depth = 0u;
    bool in_param = count != 0u;
    for (uint32_t t = p; in_param && t < limit; t += 1u)
    {
        const uint8_t kind = tile->kind[t];
        const bool opens = kind == WF_TOK_LPAREN || kind == WF_TOK_LBRACKET || kind == WF_TOK_LBRACE;
        const bool closes = kind == WF_TOK_RPAREN || kind == WF_TOK_RBRACKET || kind == WF_TOK_RBRACE;
        in_param = depth != 0u || (!closes && kind != WF_TOK_COMMA);
        depth += opens ? 1u : 0u;
        depth -= closes && in_param ? 1u : 0u;
        for (uint32_t i = 0u; in_param && kind == WF_TOK_IDENT && i < count; i += 1u)
        {
            if ((ids[i] & BUSTER_WF_PARAM_ID_MASK) == tile->data[t])
            {
                wf_declare_param_cold(eng, tile->data[t], wf_type_make(types[i], (WfTypeCode)(ids[i] >> BUSTER_WF_PARAM_CODE_SHIFT)));
            }
        }
    }
}

// The function id with this result and these parameters, as a binding with its type's code. The name keeps its own.
BUSTER_WF_PRESERVE_COLD
static WfBind wf_fn_bind_of_params_cold(WfEngine* eng, uint32_t id, WfType result, const WfFnParams* params)
{
    const WfBind was = eng->binds[id];
    const WfTypeCode was_code = wf_ident_code(eng, id);
    const uint32_t names = eng->late_name_count;
    wf_bind_fn_params_cold(eng, id, result, params);
    const WfBind made = eng->binds[id];
    wf_set_bind(eng, id, was);
    wf_set_ty_extra(eng, id, was_code);
    eng->late_name_count = names;
    return made;
}

// Whether a name without linkage hides the file's id from the block that is being read, by the entry FIRST of the undo log, the name's first.
BUSTER_WF_PRESERVE_COLD
static bool wf_file_is_hidden_cold(const WfEngine* eng, uint32_t id, uint32_t first)
{
    bool hidden = first < eng->undo_count && !wf_local_is_linked(eng->binds[id]);
    for (uint32_t u = first + 1u; !hidden && u < eng->undo_count; u += 1u)
    {
        hidden = eng->undo[u].ident_id == id && !wf_local_is_linked(eng->undo[u].prev);
    }
    return hidden;
}

// Whether the function id has a prototype that waits, and stands behind the function that is being read.
static bool wf_proto_is_later(const WfEngine* eng, uint32_t id)
{
    const uint16_t waits = eng->fn_proto_idx[id];
    return waits != 0u && !wf_proto_is_known(eng, waits);
}

// Whether two types of the array id differ in its size alone, which only its initializer gives in the file: `extern int x[4];` in a block in front
// of `int x[] = { 1, 2, 3 };`. clang and gcc compare the block's declaration with `int x[]` there. C17 leaves the difference undefined (6.2.7p2).
BUSTER_WF_PRESERVE_COLD
static bool wf_only_count_differs_cold(WfEngine* eng, uint32_t id, WfType a, WfType b)
{
    return (wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_COUNTED) != 0u && wf_type_is_array(a) && wf_type_is_array(b) &&
           wf_type_compatible(eng, wf_type_element(eng, a), wf_type_element(eng, b));
}

// What is wrong if a and b are two declarations of the name in a->id, an object or a function, or NULL: every one with linkage means the
// same thing, with a compatible type (C17 6.2.2p2, 6.2.7p2, 6.7.1p3). a's type becomes the composite one (C17 6.2.7p3). COUNTS says that the
// size counts, too, which only an initializer behind one of them gives the array (wf_only_count_differs_cold).
BUSTER_WF_PRESERVE_COLD
static const char* wf_join_linked_cold(WfEngine* eng, WfLinkedName* a, WfBind b, WfTypeCode code, bool counts)
{
    const char* why = NULL;
    const uint32_t kind_a = wf_bind_sym_kind(a->bind);
    const uint32_t kind_b = wf_bind_sym_kind(b);
    const bool function = kind_a == WF_SYM_FUNC;
    WfType ta = wf_type_make(wf_val_type(a->bind), a->code);
    WfType tb = wf_type_make(wf_val_type(b), code);
    if (function)
    {
        // A function's type has its result's without the result's own qualifiers (C17 6.7.6.3p5).
        ta = wf_type_plain(eng, ta);
        tb = wf_type_plain(eng, tb);
    }
    const bool one = wf_type_is_one(ta, tb);
    if (function != (kind_b == WF_SYM_FUNC))
    {
        why = BUSTER_WF_AGAIN_KIND;
    }
    else if (!one && !wf_type_compatible(eng, ta, tb))
    {
        why = !counts && wf_only_count_differs_cold(eng, a->id, ta, tb) ? NULL : BUSTER_WF_AGAIN_TYPE;
    }
    else if (function)
    {
        WfFnParams pa;
        WfFnParams pb;
        WfFnParams both;
        wf_fn_params_of_bind_cold(eng, a->bind, &pa);
        wf_fn_params_of_bind_cold(eng, b, &pb);
        // clang and gcc forget an empty list at any `int f();`, also one in a block that isn't read yet (wf_empty_list_counts_cold).
        pa.listed = pa.listed && pa.count != 0u;
        pb.listed = pb.listed && pb.count != 0u;
        // An old-style definition's go first, wherever it stands.
        const bool swap = pb.listed;
        if (!wf_fn_params_match_cold(eng, swap ? &pb : &pa, swap ? &pa : &pb, false, &both))
        {
            why = BUSTER_WF_AGAIN_TYPE;
        }
        else if (!one || pa.open != both.open || memcmp(both.words, pa.words, (size_t)both.count * sizeof(uint32_t)) != 0)
        {
            const WfType result = wf_type_composite(eng, ta, tb);
            a->bind = wf_fn_bind_of_params_cold(eng, a->id, result, &both);
            a->code = result.code;
        }
    }
    else if ((kind_a == WF_SYM_TLS) != (kind_b == WF_SYM_TLS))
    {
        why = BUSTER_WF_AGAIN_THREAD;
    }
    else if (!one)
    {
        const WfType both = wf_type_composite(eng, ta, tb);
        a->bind = wf_bind_retyped(a->bind, both.word);
        a->code = both.code;
    }
    return why;
}

// Whether the binding b, which the file gives the name id, is of an object or a function, and in *is_static whether that is static.
static bool wf_file_is_linked(const WfEngine* eng, uint32_t id, WfBind b, bool* is_static)
{
    const uint32_t kind = wf_bind_sym_kind(b);
    const uint32_t si = eng->ident_sym_idx[id];
    const bool object = (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS) || kind == WF_SYM_TLS;
    *is_static = kind == WF_SYM_FUNC ? wf_bind_fn_is_static(b) : object && si != 0u && eng->syms[si].bind == STB_LOCAL;
    return object || kind == WF_SYM_FUNC;
}

// The row of eng->linked for the name id, or a new one with this binding and code. NULL without memory.
BUSTER_WF_PRESERVE_COLD
static WfLinkedName* wf_linked_row_cold(WfEngine* eng, uint32_t id, WfBind bind, WfTypeCode code)
{
    WfLinkedName* row = NULL;
    if (eng->linked == NULL)
    {
        void* const m = mmap(NULL, sizeof(WfLinkedNames), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->linked = m != MAP_FAILED ? (WfLinkedNames*)m : NULL;
    }
    if (eng->linked == NULL)
    {
        wf_fail_cold(eng, "out of memory for what blocks declare with linkage");
    }
    else
    {
        const uint32_t known = eng->linked->row_of[id];
        row = &eng->linked->rows[known != 0u ? known - 1u : eng->linked_count];
        if (known == 0u)
        {
            *row = (WfLinkedName){ .id = id, .code = code, .bind = bind };
            eng->linked_count += 1u;
            eng->linked->row_of[id] = eng->linked_count;
        }
    }
    return row;
}

// The function id has a definition with an empty list, and a prototype with parameters stands behind it at file scope. Returns whether that
// is an error (C17 6.7.6.3p15). It is none for clang and gcc where a block has declared `int f();`. One in a function that isn't read
// yet shows at the unit's end (wf_check_linked_cold).
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_list_counts_cold(WfEngine* eng, uint32_t id, WfType result)
{
    wf_flush_queued_fns(eng);
    bool waits = eng->inl_def_count != 0u;
#if BUSTER_WF_OPT
    waits = waits || (eng->opt != NULL && eng->opt->store.fn_count != 0u);
#endif
    WfLinkedName* const row = wf_linked_row_cold(eng, id, wf_bind_func_open(result.word), result.code);
    if (row != NULL)
    {
        row->flags |= BUSTER_WF_LINKED_EMPTY | BUSTER_WF_LINKED_FILES;
    }
    return !waits && row != NULL && (row->flags & BUSTER_WF_LINKED_OPEN) == 0u;
}

// The first entry that the name id has in the undo log since the scopes that are hidden, or undo_count.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_first_undo_of_cold(const WfEngine* eng, uint32_t id)
{
    const __m512i want = _mm512_set1_epi32((int)id);
    uint32_t found = UINT32_MAX;
    for (uint32_t u = 0u; found == UINT32_MAX && u < eng->undo_count; u += 4u)
    {
        const __mmask16 in = (__mmask16)_bzhi_u32(0x1111u, 4u * (eng->undo_count - u < 4u ? eng->undo_count - u : 4u));
        const uint32_t hit = _mm512_mask_cmpeq_epi32_mask(in, _mm512_maskz_loadu_epi32(in, eng->undo + u), want);
        found = hit != 0u ? u + _tzcnt_u32(hit) / 4u : UINT32_MAX;
    }
    return found != UINT32_MAX ? found : eng->undo_count;
}

// Forgets what blocks have declared with linkage, for the next unit.
BUSTER_WF_PRESERVE_COLD
static void wf_forget_linked_cold(WfEngine* eng)
{
    for (uint32_t i = 0u; i < eng->linked_count; i += 1u)
    {
        eng->linked->row_of[eng->linked->rows[i].id] = 0u;
    }
    for (uint32_t i = 0u; i < eng->linked_noted; i += 1u)
    {
        eng->linked->is_noted[eng->linked->noted[i]] = 0u;
    }
    eng->linked_count = 0u;
    eng->linked_noted = 0u;
    eng->linked_readings = 0u;
    eng->linked_changes = 0u;
    eng->linked_quiet = false;
}

// wf_linked_end's rest.
BUSTER_WF_PRESERVE_COLD
static void wf_linked_end_cold(WfEngine* eng, const WfLinkedReading* reading, bool whole)
{
    if (whole)
    {
        eng->linked->is_noted[reading->fn] = 1u;
        eng->linked->noted[eng->linked_noted] = reading->fn;
        eng->linked_noted += 1u;
        eng->linked_changes = eng->linked_readings != 0u ? eng->linked_changes : 0u;
    }
    else
    {
        while (eng->linked_changes > reading->mark)
        {
            eng->linked_changes -= 1u;
            const WfLinkedChange change = eng->linked->changes[eng->linked_changes];
            WfLinkedName* const row = &eng->linked->rows[change.row];
            if (change.was.id == 0u)
            {
                eng->linked->row_of[row->id] = 0u;
                eng->linked_count -= 1u;
            }
            *row = change.was;
        }
        while (eng->linked_noted > reading->noted)
        {
            eng->linked_noted -= 1u;
            eng->linked->is_noted[eng->linked->noted[eng->linked_noted]] = 0u;
        }
    }
}

// Notes that a block declares the name id with linkage, as bind with this code. Refuses it if the file or another block has declared
// another type, whether that is visible here or not (C17 6.2.7p2).
BUSTER_WF_PRESERVE_COLD
static void wf_note_linked_cold(WfEngine* eng, uint32_t id, WfBind bind, WfTypeCode code)
{
    // What the file says is behind the first entry that the name has in the undo log.
    const uint32_t u = eng->binds[id] != 0u ? wf_first_undo_of_cold(eng, id) : eng->undo_count;
    const bool hidden = u < eng->undo_count;
    const WfBind file = hidden ? eng->undo[u].prev : eng->binds[id];
    const WfTypeCode file_code = hidden ? eng->undo[u].prev_code : wf_ident_code(eng, id);
    bool is_static;
    // One that stands behind the function is compared at the unit's end (wf_check_linked_cold).
    const bool later = wf_proto_is_later(eng, id);
    const bool linked = wf_file_is_linked(eng, id, file, &is_static) && !later;
    is_static = is_static && !later;
    const bool is_open = wf_bind_sym_kind(bind) == WF_SYM_FUNC && wf_bind_fn_is_open(eng, bind);
    // Where a parameter hides a static function, the block's has external linkage (C17 6.2.2p4). C17 leaves a name with both undefined (6.2.2p7).
    // gcc takes any such function, and clang one of the same type.
    const bool apart = linked && is_static && wf_bind_sym_kind(file) == WF_SYM_FUNC && wf_file_is_hidden_cold(eng, id, u);
    const uint16_t flags = (uint16_t)((is_static ? 0u : BUSTER_WF_LINKED_EXTERNAL) | (is_open ? BUSTER_WF_LINKED_OPEN : 0u) | (apart ? 0u : BUSTER_WF_LINKED_FILES));
    // A body that is read late sees a definition behind it already, but knows its own place.
    const bool is_early = linked && eng->places_known != 0u && eng->places_known <= wf_place_of_cold(eng, id);
    const WfType declared = wf_type_make(wf_val_type(file), file_code);
    const bool has_no_size = linked && wf_type_is_array(declared) && !wf_type_array_is_counted(eng, declared); // `extern int x[];`
    bool in_front = !linked || is_early || has_no_size;
    if (in_front && wf_bind_sym_kind(bind) == WF_SYM_FUNC)
    {
        // In front of `int f() { ... }`, as the file's first declaration, a prototype can't have parameters (C17 6.7.6.3p15).
        WfFnParams params;
        wf_fn_params_of_bind_cold(eng, bind, &params);
        in_front = !is_open && params.count != 0u;
    }
    const char* why = NULL;
    if (linked && !apart)
    {
        WfLinkedName joined = { .id = id, .code = code, .bind = bind };
        why = wf_join_linked_cold(eng, &joined, file, file_code, !is_early);
    }
    const uint32_t count = eng->linked_count;
    WfLinkedName* const row = wf_linked_row_cold(eng, id, bind, code);
    if (row != NULL && eng->linked_readings != 0u && eng->linked_changes == BUSTER_WF_MAX_LINKED_CHANGES)
    {
        wf_fail_cold(eng, "too many declarations with linkage in a function's blocks");
    }
    else if (row != NULL)
    {
        if (eng->linked_readings != 0u)
        {
            const bool is_new = eng->linked_count != count;
            eng->linked->changes[eng->linked_changes] = (WfLinkedChange){
                .was = is_new ? (WfLinkedName){ 0 } : *row,
                .row = (uint32_t)(row - eng->linked->rows),
            };
            eng->linked_changes += 1u;
        }
        // The blocks in front of the initializer that gives an array its size have to agree with each other, and those behind it with the file alone.
        const bool is_counted = (wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_COUNTED) != 0u;
        const bool was_front = (row->flags & BUSTER_WF_LINKED_FRONT) != 0u;
        const char* other = NULL;
        if (is_counted && in_front && !was_front)
        {
            row->bind = bind;
            row->code = code;
        }
        else if (!is_counted || in_front)
        {
            other = wf_join_linked_cold(eng, row, bind, code, true);
        }
        row->flags |= flags | (in_front ? BUSTER_WF_LINKED_FRONT : 0u);
        why = why != NULL ? why : other;
    }
    if (why != NULL)
    {
        wf_refuse_again_cold(eng, id, why);
    }
}

// Whether a function but id was kept back and nothing needed it, at the end of a unit: what its blocks declare isn't known.
BUSTER_WF_PRESERVE_COLD
static bool wf_some_fn_is_unread_cold(const WfEngine* eng, uint32_t id)
{
    bool found = false;
    const WfDeferredInline* const defs = (const WfDeferredInline*)eng->inl_defs;
    for (uint32_t i = 0u; !found && i < eng->inl_def_count; i += 1u)
    {
        found = !defs[i].emitted && defs[i].name_id != id;
    }
#if BUSTER_WF_OPT
    for (uint32_t i = 0u; !found && eng->opt != NULL && i < eng->opt->store.fn_count; i += 1u)
    {
        found = (eng->opt->store.fns[i].flags & BUSTER_WF_OPT_FN_EMITTED) == 0u && eng->opt->store.fns[i].name_id != id;
    }
#endif
    return found;
}

// At the end of the unit: what the file has declared behind the blocks has to agree with them, too, and isn't static if one of them
// was without a static declaration (C17 6.2.2p7).
BUSTER_WF_PRESERVE_COLD
static void wf_check_linked_cold(WfEngine* eng)
{
    for (uint32_t i = 0u; i < eng->linked_count; i += 1u)
    {
        WfLinkedName* const at = &eng->linked->rows[i];
        const uint32_t id = at->id;
        bool is_static;
        if (wf_file_is_linked(eng, id, eng->binds[id], &is_static) && (at->flags & BUSTER_WF_LINKED_FILES) != 0u)
        {
            if (wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC)
            {
                wf_materialize_fn_proto_cold(eng, id);
            }
            const char* const why = wf_join_linked_cold(eng, at, eng->binds[id], wf_ident_code(eng, id), false);
            const bool is_empty = (at->flags & (BUSTER_WF_LINKED_EMPTY | BUSTER_WF_LINKED_OPEN)) == BUSTER_WF_LINKED_EMPTY && !wf_some_fn_is_unread_cold(eng, id);
            const bool in_front = wf_bind_sym_kind(at->bind) == WF_SYM_FUNC && (at->flags & BUSTER_WF_LINKED_FRONT) != 0u && wf_place_of_cold(eng, id) != 0u;
            if (why != NULL || is_empty || in_front || (is_static && (at->flags & BUSTER_WF_LINKED_EXTERNAL) != 0u))
            {
                wf_refuse_again_cold(eng, id, why != NULL ? why : (is_empty || in_front ? BUSTER_WF_AGAIN_TYPE : BUSTER_WF_AGAIN_STATIC));
            }
        }
    }
}

// A block declares the object id `extern`, with the type now. Returns the type that it has there: the composite one with a declaration
// that is visible and has linkage (C17 6.2.7p4).
BUSTER_WF_PRESERVE_COLD
static WfType wf_declare_block_object_cold(WfEngine* eng, uint32_t id, WfType now, bool is_tls)
{
    WfType both = now;
    const WfBind visible = eng->binds[id];
    const WfType known = wf_type_make(wf_val_type(visible), wf_ident_code(eng, id));
    if (wf_is_known_object(eng, id) && wf_local_is_linked(visible) && !wf_type_is_one(known, now) && wf_type_compatible(eng, known, now))
    {
        both = wf_type_composite(eng, now, known);
    }
    if (!eng->linked_quiet)
    {
        wf_note_linked_cold(eng, id, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, now.word), now.code);
    }
    return both;
}

// A block declares the function id at token at, as in wf_declare_local, with the type of own, whose result has this code. Behind a
// visible prototype it has the composite type (C17 6.2.7p4).
BUSTER_WF_PRESERVE_COLD
static void wf_declare_block_fn_cold(WfEngine* eng, uint32_t id, WfBind own, WfTypeCode code, uint32_t at)
{
    const bool later = wf_proto_is_later(eng, id);
    if (!later)
    {
        wf_materialize_fn_proto_cold(eng, id);
    }
    const bool visible = !later && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC && wf_fn_has_prototype_cold(eng, id);
    if (!eng->linked_quiet)
    {
        wf_note_linked_cold(eng, id, own, code);
    }
    WfLinkedName both = { .id = id, .code = wf_ident_code(eng, id), .bind = eng->binds[id] };
    if (visible && wf_join_linked_cold(eng, &both, own, code, true) == NULL)
    {
        const uint64_t linkage = eng->binds[id] & BUSTER_WF_FUNC_LINKAGE_MASK;
        wf_declare_local(eng, id, both.bind | linkage, both.code, at);
    }
    else
    {
        const uint64_t keep_ai = !later && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC
                                     ? (eng->binds[id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT)
                                     : 0u;
        wf_declare_local(eng, id, own | keep_ai, code, at);
    }
}
