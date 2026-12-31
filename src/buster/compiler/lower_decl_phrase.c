// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// File-scope prototypes, simple typedefs, `extern` objects and inline functions, read from their token kinds (#5928).
// Included by compiler/lower.c.
//
// Headers are made of `extern int f (const char *, int) __attribute__ ((__nothrow__));`,
// `typedef unsigned long int size_t;` and the intrinsics' `static __inline__` functions, and most of what they declare
// is never used. They mix types, pointers, attributes and parentheses in no order a branch predictor knows, but they
// spell few phrases: what the tokens in front of a name mean, and which attribute lists to ignore, is remembered by
// those tokens, and a declaration is read without a branch on what it says. Any other declaration is left to
// wf_lower_tile, which reads it again from its first token.

// What an attribute list does, as far as these declarations care. A list that does anything else is refused.
enum WfAttrMemoEffect
{
    WF_AMEMO_INLINE = 1u,
    WF_AMEMO_GNU_INLINE = 2u,
    WF_AMEMO_VIS = 4u,
    WF_AMEMO_REFUSE = 8u,
    WF_AMEMO_TARGET = 16u,
    WF_AMEMO_NORETURN = 32u, // the bit of a function's binding
};
_Static_assert(WF_AMEMO_NORETURN == BUSTER_WF_FUNC_NORETURN_BIT, "the effect goes into a binding as it is");

// Whether e still holds.
static inline __attribute__((always_inline)) bool wf_attr_memo_holds(const WfEngine* eng, const WfAttrMemo* e)
{
    return e->gen == eng->attr_memo_gen[e->per_unit] + 1u;
}

// Remembers in e the len tokens at q, 32 at most, as attribute lists that do effect.
static inline __attribute__((always_inline)) void wf_attr_memo_keep(const WfEngine* eng, uint32_t q, uint32_t len, uint32_t effect, WfAttrMemo* e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const __mmask32 used = _bzhi_u32(~UINT32_C(0), len);
    const __m256i k = _mm256_maskz_loadu_epi8(used, (const void*)(kinds + q));
    // Only names, numbers and strings carry a value; the others' data is whatever the lexer left there.
    const __mmask32 valued = _mm256_mask_cmple_epu8_mask(used, _mm256_sub_epi8(k, _mm256_set1_epi8((char)WF_TOK_IDENT)),
                                                         _mm256_set1_epi8((char)(WF_TOK_SPELL - WF_TOK_IDENT)));
    _mm256_store_si256((__m256i*)e->kind, k);
    _mm512_store_si512(e->data, _mm512_maskz_loadu_epi32((__mmask16)valued, (const void*)(datas + q)));
    _mm512_store_si512(e->data + 16u, _mm512_maskz_loadu_epi32((__mmask16)(valued >> 16), (const void*)(datas + q + 16u)));
    e->kind_mask = used;
    e->data_mask = valued;
    e->len = (uint8_t)len;
    e->effect = (uint8_t)effect;
    // A name's value is its number and an integer's its own. Any other is a place in this unit's text.
    const __mmask32 lasting = _mm256_mask_cmpeq_epi8_mask(valued, k, _mm256_set1_epi8((char)WF_TOK_IDENT)) |
                              _mm256_mask_cmpeq_epi8_mask(valued, k, _mm256_set1_epi8((char)WF_TOK_INT));
    e->per_unit = lasting == valued ? 0u : 1u;
    e->gen = eng->attr_memo_gen[e->per_unit] + 1u;
}

// Reads the attribute list at q and remembers in e what it does. One that cannot be remembered is refused.
BUSTER_WF_COLD
static void wf_attr_memo_learn_cold(WfEngine* eng, uint32_t q, uint32_t count, WfAttrMemo* e)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    e->gen = 0u;
    e->effect = WF_AMEMO_REFUSE;
    if (kinds[q + 1u] == WF_TOK_LPAREN && kinds[q + 2u] == WF_TOK_LPAREN)
    {
        const uint32_t end = wf_find_rparen_depth(tile->kind, pdepths, q + 2u, count, pdepths[q + 1u]);
        const uint32_t len = end + 1u - q;
        if (end < count && kinds[end] == WF_TOK_RPAREN && len <= 32u)
        {
            // The reading of wf_skip_attr_cold: a known name at the list's own depth is an item.
            const uint8_t item_pd = pdepths[q + 3u];
            uint32_t effect = 0u;
            uint8_t vis = STV_DEFAULT;
            uint8_t target_bits = 0u;
            uint16_t target_idx = 0u;
            bool has_target = false;
            for (uint32_t i = q + 3u; i < end; i += 1u)
            {
                const uint32_t kind = kinds[i] == WF_TOK_IDENT ? wf_attr_kind(wf_ident_ptr(eng, datas[i]), eng->ident_str_len[datas[i]])
                                                               : (uint32_t)WF_ATTR_NONE;
#if BUSTER_WF_OPT
                if (kinds[i] == WF_TOK_KW_CONST && pdepths[i] == item_pd)
                {
                    effect |= WF_AMEMO_REFUSE;
                }
#endif
                if (kind != WF_ATTR_NONE && pdepths[i] == item_pd)
                {
                    if (kind == WF_ATTR_ALWAYS_INLINE)
                    {
                        effect |= WF_AMEMO_INLINE;
                    }
                    else if (kind == WF_ATTR_GNU_INLINE)
                    {
                        effect |= WF_AMEMO_GNU_INLINE;
                    }
                    else if (kind == WF_ATTR_NORETURN)
                    {
                        effect |= WF_AMEMO_NORETURN;
                    }
                    else if (kind == WF_ATTR_TARGET)
                    {
                        if (!has_target && kinds[i + 1u] == WF_TOK_LPAREN)
                        {
                            const uint32_t arg_end = wf_find_rparen_depth(kinds, pdepths, i + 2u, end, pdepths[i + 1u]);
                            uint8_t parsed = 0u;
                            uint16_t parsed_idx = 0u;
                            if (wf_attr_target_spec_cold(eng, i + 2u, arg_end, &parsed, &parsed_idx))
                            {
                                has_target = true;
                                target_bits = parsed;
                                target_idx = parsed_idx;
                                effect |= WF_AMEMO_TARGET;
                            }
                        }
                    }
                    else if (kind == WF_ATTR_VISIBILITY && kinds[i + 1u] == WF_TOK_LPAREN)
                    {
                        const uint32_t vid = wf_attr_str_arg_cold(eng, i + 2u, end);
                        const uint8_t* const vs = wf_ident_ptr(eng, vid);
                        const uint32_t vl = vid != 0u ? eng->ident_str_len[vid] : 0u;
                        const bool hidden = wf_attr_is(vs, vl, "hidden") || wf_attr_is(vs, vl, "internal");
                        const bool protect = wf_attr_is(vs, vl, "protected");
                        effect |= (hidden || protect || wf_attr_is(vs, vl, "default")) ? WF_AMEMO_VIS : WF_AMEMO_REFUSE;
                        vis = hidden ? STV_HIDDEN : (protect ? STV_PROTECTED : (uint8_t)BUSTER_WF_ATTR_VIS_DEFAULT);
                    }
                    else
                    {
                        effect |= WF_AMEMO_REFUSE;
                    }
                }
            }
            e->vis = vis;
            e->target_bits = target_bits;
            e->target_idx = target_idx;
            wf_attr_memo_keep(eng, q, len, effect, e);
        }
    }
}

// What the attribute list at q does.
static inline __attribute__((always_inline)) const WfAttrMemo* wf_attr_memo(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas,
                                                                             uint32_t q, uint32_t count)
{
    // The slot comes from the first item: its name, and the three tokens behind it unless the list ends there. The
    // intrinsics' lists differ in the string of the third, `__target__("avx512f")`.
    uint32_t head;
    memcpy(&head, kinds + q + 3u, sizeof(head));
    const bool single = kinds[q + 4u] == WF_TOK_RPAREN;
    const uint64_t first = ((uint64_t)datas[q + 3u] << 32) | (single ? (head & 0xffffu) : head);
    const uint32_t third = kinds[q + 9u] == WF_TOK_STR ? datas[q + 9u] : 0u;
    const uint64_t slot = _mm_crc32_u64(_mm_crc32_u32(third, single ? 0u : datas[q + 5u]), first);
    WfAttrMemo* const e = &eng->attr_memos[slot & (BUSTER_WF_ATTR_MEMOS - 1u)];
    const uint32_t kind_diff = _mm256_mask_cmpneq_epi8_mask(e->kind_mask, _mm256_loadu_si256((const void*)(kinds + q)),
                                                            _mm256_load_si256((const __m256i*)e->kind));
    const uint32_t data_lo = _mm512_mask_cmpneq_epi32_mask((__mmask16)e->data_mask, _mm512_loadu_si512((const void*)(datas + q)),
                                                           _mm512_load_si512(e->data));
    uint32_t data_hi = 0u;
    if (BUSTER_UNLIKELY((e->data_mask >> 16) != 0u))
    {
        data_hi = _mm512_mask_cmpneq_epi32_mask((__mmask16)(e->data_mask >> 16), _mm512_loadu_si512((const void*)(datas + q + 16u)),
                                                _mm512_load_si512(e->data + 16u));
    }
    if (BUSTER_UNLIKELY((kind_diff | data_lo | data_hi) != 0u || !wf_attr_memo_holds(eng, e)))
    {
        wf_attr_memo_learn_cold(eng, q, count, e);
    }
    return e;
}

// The storage keywords in a declaration: the index of wf_fs_linkage, whose bits are WF_SPEC_EXTERN's, WF_SPEC_STATIC's and
// WF_SPEC_INLINE's.
enum WfFsStorageWord
{
    WF_FS_SE = 1u,
    WF_FS_SS = 2u,
    WF_FS_SI = 4u,
};

// The linkage bits of a function's binding, as wf_fn_decl_needs_extdef and wf_lower_tile have them.
static const uint64_t wf_fs_linkage[8] = {
    [0] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SE] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SE | WF_FS_SI] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SS] = BUSTER_WF_FUNC_STATIC_BIT,
    [WF_FS_SS | WF_FS_SI] = BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT,
};

// What the tokens in front of a name say.
typedef struct WfFsPhrase WfFsPhrase;
struct WfFsPhrase
{
    WfType type;
    uint32_t words; // WfSpecWord's
    bool typed;     // there is a type
    bool named;     // and it is a typedef's name or a tag
    bool ok;        // nothing here needs the general reading
};

enum WfFsKind
{
    // `struct` or `union` in a phrase, whose tag wf_fs_listed_decl looked up as if it named a typedef. No token has this
    // kind.
    WF_FS_TAG = 0xf0u,
    // `(f)(`, four kinds.
    WF_FS_PAREN_NAME = WF_TOK_LPAREN | (WF_TOK_IDENT << 8) | (WF_TOK_RPAREN << 16) | (WF_TOK_LPAREN << 24),
};

// Reads the first n of the up to eight token kinds in key. What is bound to the first name among them is named_bind,
// with named_ex in ident_ty_extra. A type with a row is read only where it stays as the name has it: anything that would
// need another row is left to the general reading.
static inline WfFsPhrase wf_fs_read_phrase(uint64_t key, uint32_t n, WfBind named_bind, uint16_t named_ex)
{
    const __m128i k = _mm_cvtsi64_si128((long long)_bzhi_u64(key, 8u * n));
    const uint32_t in = _bzhi_u32(0xffu, n);
    const uint32_t names = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_IDENT));
    const uint32_t stars = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_STAR));
    const uint32_t consts = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_CONST));
    const uint32_t restricts = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_RESTRICT));
    const uint32_t volatiles = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_VOLATILE));
    const uint32_t tags = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_FS_TAG));
    const uint32_t keywords = in & ~(names | stars | consts | restricts | volatiles | tags);
    const __m128i bit = wf_spec_bits(k);
    WfFsPhrase r;
    r.words = wf_spec_words(bit, keywords);
    // Two `long`s are one more word; any other that stands twice leaves fewer words than tokens.
    const uint32_t longs = keywords & (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_LONG));
    r.words |= (longs & (longs - 1u)) != 0u ? WF_SPEC_LONG2 : 0u;
    // The type: a mix of keywords, or one typedef.
    const uint32_t mix = r.words & WF_SPEC_MIX;
    const WfSpecType* const entry = wf_spec_type_entry(mix);
    const uint32_t named_ty = wf_val_type(named_bind);
    r.named = names != 0u;
    r.typed = r.named || mix != 0u;
    const bool plain_name = wf_bind_sym_kind(named_bind) == WF_SYM_TYPEDEF && !wf_bind_typedef_is_aligned(named_bind) && !wf_ty_is_fn_type(named_ty) &&
                            named_ty != BUSTER_WF_TY_AUTO_MARK;
    WfType type = r.named ? wf_type_make(named_ty, named_ex & BUSTER_WF_TYPE_CODE_MASK) : wf_spec_type_of(entry);
    bool in_place = true;
    // Behind the first star only stars and qualifiers may follow. Each star makes a pointer, and a qualifier belongs to
    // what stands in front of it.
    const uint32_t declarator = in & (0u - (stars & (0u - stars)));
    for (uint32_t left = stars | consts | volatiles | restricts; left != 0u; left &= left - 1u)
    {
        const uint32_t at = left & (0u - left);
        const bool star = (stars & at) != 0u;
        const uint32_t qual = (consts & at) != 0u ? BUSTER_WF_TYPE_CONST : (volatiles & at) != 0u ? BUSTER_WF_TYPE_VOLATILE : BUSTER_WF_TYPE_RESTRICT;
        in_place = in_place && (type.code & BUSTER_WF_TYPE_ROW) == 0u && !(star && wf_type_pointer_is_cold(type));
        type = star ? wf_type_make(wf_ty_ptr(type.word, 0u), wf_type_code_pointer(type.code)) : wf_type_make(type.word, type.code | qual);
    }
    r.type = type;
    // Words that the general reading has to look at: `inline inline` is C, and rare enough for it.
    const uint32_t taken = WF_SPEC_MIX | WF_SPEC_TYPEDEF | WF_SPEC_EXTERN | WF_SPEC_STATIC | WF_SPEC_FUNCTION | WF_SPEC_EXTENSION;
    r.ok = (keywords & ~(uint32_t)_mm_test_epi8_mask(bit, bit)) == 0u && (r.words & ~taken) == 0u &&
           __builtin_popcount(r.words) == __builtin_popcount(keywords) && wf_spec_storage_ok(r.words, WF_SPEC_IN_FILE) &&
           (declarator & (keywords | names)) == 0u && in_place && (restricts & ~declarator) == 0u && (tags == 0u || tags << 1 == names) &&
           (r.named ? plain_name && mix == 0u && (names & (names - 1u)) == 0u : entry->mix == mix);
    return r;
}

// What a phrase has that needs the general reading: a pattern no tokens match.
static const WfPhraseMemo wf_fs_refused = {
    .around = UINT32_MAX,
    .around_mask = UINT32_MAX,
};

// A tile with this many tokens has definitions enough for their phrases to be learned.
#define BUSTER_WF_LEARNS_DEFINITIONS 8192u

// Reads the kinds in key, a declaration's tokens up to its first `(`, `[` or `;` without the attribute lists among them,
// and remembers in e what they say of the declared name. That depends on nothing but the key and what is bound to the
// first name from there on, which is the type's, or the declared name itself behind keywords and then new.
BUSTER_WF_WARM_FE
static const WfPhraseMemo* wf_fs_learn_phrase(uint64_t key, WfBind first_bind, uint16_t first_ex, WfPhraseMemo* e)
{
    const WfPhraseMemo* result = &wf_fs_refused;
    const bool is_free = first_bind == 0u && first_ex == 0u;
    // Only a typedef can name a type. Anything else bound to the first name is what the declared name had already.
    if (is_free || wf_bind_sym_kind(first_bind) == WF_SYM_TYPEDEF)
    {
        const uint32_t stop = (63u - (uint32_t)_lzcnt_u64(key)) / 8u;
        const uint32_t last = (uint32_t)(key >> (8u * stop));
        const bool is_call = last == WF_TOK_LPAREN;
        // `int f(`, or `int (f)(` with the name behind the parenthesis.
        const bool before = stop != 0u && ((key >> (8u * stop - 8u)) & 0xffu) == WF_TOK_IDENT;
        WfFsPhrase f = wf_fs_read_phrase(key, stop - (before ? 1u : 0u), first_bind, first_ex);
        const bool paren = is_call && (!before || !f.typed);
        if (paren && before)
        {
            f = wf_fs_read_phrase(key, stop, first_bind, first_ex);
        }
        if (is_free || f.named)
        {
            const bool is_typedef = (f.words & WF_SPEC_TYPEDEF) != 0u;
            const uint32_t storage = _pext_u32(f.words, WF_SPEC_EXTERN | WF_SPEC_STATIC | WF_SPEC_INLINE);
            *e = wf_fs_refused;
            // No function returns an array or a function: wf_lower_tile refuses `A f(` with an array typedef.
            const bool returns = (f.type.word & BUSTER_WF_TY_ARRAY) == 0u && !wf_ty_is_fn_type(f.type.word);
            if (f.ok && is_call && !is_typedef && returns)
            {
                // `(void)` binds the finished prototype unless the return type needs a signature. Any other parameters
                // wait for wf_materialize_fn_proto_cold.
                const bool special = wf_ty_is_float(f.type.word) || wf_ty_is_bool(f.type.word) || wf_ty_is_i128(f.type.word) || wf_ty_is_ldouble(f.type.word) ||
                                     wf_ty_is_half_float(f.type.word) || wf_ty_is_half_float_pointee_ptr(f.type.word) ||
                                     ((f.type.word & BUSTER_WF_TY_STRUCT) != 0u && (f.type.word & BUSTER_WF_TY_PTR_MASK) == 0u);
                const uint64_t link = wf_fs_linkage[storage] | ((f.words & WF_SPEC_NORETURN) != 0u ? BUSTER_WF_FUNC_NORETURN_BIT : 0u);
                e->bind[0] = wf_bind_func(f.type.word, 0u, true, 0u) | link;
                e->bind[1] = special ? e->bind[0] : (wf_bind_func(f.type.word, 0u, false, 0u) | link);
                e->kept[0] = UINT16_MAX;
                e->kept[1] = special ? UINT16_MAX : 0u;
                e->around = paren ? WF_FS_PAREN_NAME : 0u;
                e->around_mask = paren ? UINT32_MAX : 0u;
                e->name_at = paren ? 1u : UINT32_MAX;
                e->params_at = paren ? 4u : 1u;
                e->fn_mask = UINT32_MAX;
                e->use = WF_PHRASE_FUNCTION;
            }
            else if (f.ok && before && last == WF_TOK_SEMI && is_typedef && storage == 0u)
            {
                e->bind[0] = wf_bind_sym(WF_SYM_TYPEDEF, f.type.word);
                e->bind[1] = e->bind[0];
                e->around = 0u;
                e->around_mask = 0u;
                e->name_at = UINT32_MAX;
                e->params_at = 1u;
                e->use = WF_PHRASE_TYPEDEF;
            }
            else if (f.ok && before && (last == WF_TOK_SEMI || last == WF_TOK_LBRACKET) && storage == WF_FS_SE &&
                     (f.words & (WF_SPEC_TYPEDEF | WF_SPEC_NORETURN | WF_SPEC_EXTENSION)) == 0u && f.type.word != BUSTER_WF_TY_VOID && (f.type.word & BUSTER_WF_TY_ARRAY) == 0u && !wf_ty_is_fn_type(f.type.word))
            {
                // wf_fs_phrase_run refuses it for wf_fs_listed_decl.
                e->name_at = UINT32_MAX;
                e->use = WF_PHRASE_OBJECT;
            }
            e->ty = f.type.word;
            e->code = f.type.code;
            e->kinds = key;
            e->first_bind = first_bind;
            e->first_ex = first_ex;
            result = e;
        }
    }
    return result;
}

// What the declaration whose tokens up to its first `(` or its `;` are key's says of its name. first_bind and first_ex
// are what is bound to the first name from the declaration's start on.
static inline __attribute__((always_inline)) const WfPhraseMemo* wf_fs_phrase(WfEngine* eng, uint64_t key, WfBind first_bind, uint16_t first_ex, bool learns)
{
    WfPhraseMemo* const slot = &eng->phrase_memos[_mm_crc32_u64(first_bind, key) & (BUSTER_WF_PHRASE_MEMOS - 1u)];
    const WfPhraseMemo* f = slot;
    if (BUSTER_UNLIKELY(f->kinds != key || f->first_bind != first_bind || f->first_ex != first_ex))
    {
        f = learns ? wf_fs_learn_phrase(key, first_bind, first_ex, slot) : &wf_fs_refused;
    }
    return f;
}

// Reads the attribute lists from q up to end, a function's `;`, and remembers what they do.
BUSTER_WF_COLD
static void wf_fs_learn_tail_cold(WfEngine* eng, uint32_t q, uint32_t end, uint32_t count, WfAttrMemo* e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t len = end - q;
    bool ok = true;
    uint32_t effect = 0u;
    uint32_t at = q;
    while (ok && at < end)
    {
        const WfAttrMemo* const m = kinds[at] == WF_TOK_KW_ATTRIBUTE ? wf_attr_memo(eng, kinds, datas, at, count) : NULL;
        ok = m != NULL && (m->effect & ~(uint32_t)WF_AMEMO_NORETURN) == 0u;
        effect |= ok ? m->effect : 0u;
        at += ok ? m->len : 0u;
    }
    wf_attr_memo_keep(eng, q, len, ok && at == end ? effect : WF_AMEMO_REFUSE, e);
}

// What the 1 to 31 tokens from q to end, a function's `;`, do: 0 or WF_AMEMO_NORETURN for attribute lists that need nothing else.
// Queued bodies come first, as in wf_lower_tile: they don't know the function's name.
static inline __attribute__((always_inline)) uint32_t wf_fs_tail_effect(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t q,
                                                                        uint32_t end, uint32_t count)
{
    uint32_t result = WF_AMEMO_REFUSE;
    // `__asm__` renames the function.
    if (kinds[q] == WF_TOK_KW_ATTRIBUTE && eng->qfn_count == 0u)
    {
        const uint32_t len = end - q;
        const __m256i k = _mm256_maskz_loadu_epi8(_bzhi_u32(~UINT32_C(0), len), (const void*)(kinds + q));
        const __mmask32 valued = _mm256_cmplt_epu8_mask(_mm256_sub_epi8(k, _mm256_set1_epi8((char)WF_TOK_IDENT)),
                                                        _mm256_set1_epi8((char)(WF_TOK_SPELL - WF_TOK_IDENT + 1u)));
        const __m512i lo = _mm512_maskz_loadu_epi32((__mmask16)valued, (const void*)(datas + q));
        const bool has_hi = (valued >> 16) != 0u;
        __m512i hi = _mm512_setzero_si512();
        if (BUSTER_UNLIKELY(has_hi))
        {
            hi = _mm512_maskz_loadu_epi32((__mmask16)(valued >> 16), (const void*)(datas + q + 16u));
        }
        // Hash valued mask, length and up to three valued payloads with 2x CRC32 instead of a ZMM reduction (#6506).
        const uint32_t first_v = valued != 0u ? (uint32_t)_tzcnt_u32(valued) : 0u;
        const uint32_t last_v = valued != 0u ? (31u - (uint32_t)_lzcnt_u32(valued)) : 0u;
        const uint32_t rem_v = valued & ~(UINT32_C(1) << last_v);
        const uint32_t prev_v = rem_v != 0u ? (31u - (uint32_t)_lzcnt_u32(rem_v)) : first_v;
        const uint32_t d0 = valued != 0u ? datas[q + first_v] : 0u;
        const uint32_t d1 = valued != 0u ? datas[q + prev_v] : 0u;
        const uint32_t d2 = valued != 0u ? datas[q + last_v] : 0u;
        const uint64_t h0 = _mm_crc32_u64(((uint64_t)valued << 8) | len, ((uint64_t)d0 << 32) | d1);
        const uint64_t h1 = _mm_crc32_u64(h0, d2);
        WfAttrMemo* const e = &eng->tail_memos[h1 & (BUSTER_WF_TAIL_MEMOS - 1u)];
        uint32_t diff = (uint32_t)_mm256_cmpneq_epi8_mask(k, _mm256_load_si256((const __m256i*)e->kind)) |
                        (uint32_t)_mm512_cmpneq_epi32_mask(lo, _mm512_load_si512(e->data));
        if (BUSTER_UNLIKELY(has_hi))
        {
            diff |= (uint32_t)_mm512_cmpneq_epi32_mask(hi, _mm512_load_si512(e->data + 16u));
        }
        if (BUSTER_UNLIKELY(diff != 0u || !wf_attr_memo_holds(eng, e)))
        {
            wf_fs_learn_tail_cold(eng, q, end, count, e);
        }
        result = e->effect;
    }
    return result;
}

// Appends id to one of the engine's lists of the names a new unit has to clear, if it is new there. The list has a slot
// for every count up to 4,097, which says that it overflowed and the unit clears every name.
static inline __attribute__((always_inline)) void wf_fs_note_dirty(uint32_t* ids, uint32_t* n, uint32_t id, uint32_t is_new)
{
    const uint32_t at = *n;
    ids[at] = id;
    *n = at + (is_new & (at <= 4096u ? 1u : 0u));
}

// Binds id, which is new, with the code of its type and its visibility, for which link_log always has room.
static inline __attribute__((always_inline)) void wf_fs_bind_new(WfEngine* eng, uint32_t id, WfBind bind, WfTypeCode code, uint32_t vis)
{
    const uint32_t linked = vis != STV_DEFAULT ? 1u : 0u;
    const uint32_t extra = code | (linked * BUSTER_WF_IDENT_LINK_BIT);
    if (BUSTER_UNLIKELY(linked != 0u))
    {
        const uint32_t stv = vis == BUSTER_WF_ATTR_VIS_DEFAULT ? (uint32_t)STV_DEFAULT : vis;
        const uint32_t bits = (stv << BUSTER_WF_LINK_LOG_VIS_SHIFT) | BUSTER_WF_LINK_LOG_VIS_SET;
        if (BUSTER_UNLIKELY(eng->link_log_count >= eng->link_log_cap))
        {
            (void)wf_grow_link_log_cold(eng);
        }
        eng->link_log[eng->link_log_count] = id | bits;
        eng->link_log_count += 1u;
        eng->ident_link[id] = (uint16_t)(bits >> BUSTER_WF_LINK_LOG_VIS_SHIFT);
    }
    wf_note_late_name(eng, id, true);
    wf_fs_note_dirty(eng->bind_dirty_ids, &eng->bind_dirty_count, id, 1u);
    wf_fs_note_dirty(eng->ty_extra_dirty_ids, &eng->ty_extra_dirty_count, id, extra != 0u ? 1u : 0u);
#if BUSTER_WF_OPT
    wf_opt_bind_changes(eng, id, bind);
#endif
    eng->binds[id] = bind;
    eng->ident_ty_extra[id] = (uint16_t)extra;
}

// Copies up to 31 parameter tokens from kinds+ps / datas+ps into lazy_tok at off.
static inline __attribute__((always_inline)) void wf_fs_copy_params(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t off,
                                                                    uint32_t ps, uint32_t np)
{
    if (BUSTER_LIKELY(np <= 16u))
    {
        _mm_storeu_si128((__m128i*)(void*)(eng->lazy_tok_k + off), _mm_loadu_si128((const __m128i*)(const void*)(kinds + ps)));
        _mm512_storeu_si512((void*)(eng->lazy_tok_d + off), _mm512_loadu_si512((const void*)(datas + ps)));
    }
    else
    {
        _mm256_storeu_si256((__m256i*)(void*)(eng->lazy_tok_k + off), _mm256_loadu_si256((const __m256i*)(const void*)(kinds + ps)));
        _mm512_storeu_si512((void*)(eng->lazy_tok_d + off), _mm512_loadu_si512((const void*)(datas + ps)));
        _mm512_storeu_si512((void*)(eng->lazy_tok_d + off + 16u), _mm512_loadu_si512((const void*)(datas + ps + 16u)));
    }
}

// Binds the function id, whose np parameter tokens stand at ps. Only a name that waits for its parameters
// (wf_materialize_fn_proto_cold's) allocates a lazy_protos slot and advances lazy_tok_used. Returns 1 if a slot was
// consumed, 0 otherwise. The caller checked wf_fs_room.
static inline __attribute__((always_inline)) uint32_t wf_fs_bind_params(WfEngine* eng, const WfPhraseMemo* f, uint32_t id, const uint8_t* kinds,
                                                                        const uint32_t* datas, uint32_t ps, uint32_t np, uint32_t vis, uint64_t link)
{
    uint16_t two;
    memcpy(&two, kinds + ps, sizeof(two));
    const uint32_t none = two == (WF_TOK_KW_VOID | ((uint32_t)WF_TOK_RPAREN << 8)) ? 1u : 0u;
    const uint32_t mask = f->kept[none];
    const uint32_t keep = mask & 1u;
    const uint32_t pidx = eng->lazy_proto_count + 1u;
    if (eng->in_tile_lazy)
    {
        eng->lazy_protos[pidx] = (WfLazyProto){
            .tok_off = ps | BUSTER_WF_LAZY_IN_TILE_BIT,
            .tok_len = np,
            .ret_type = f->ty,
            .name_id = id,
        };
        eng->has_in_tile_lazy = true;
    }
    else
    {
        const uint32_t off = eng->lazy_tok_used;
        wf_fs_copy_params(eng, kinds, datas, off, ps, np);
        eng->lazy_protos[pidx] = (WfLazyProto){
            .tok_off = off,
            .tok_len = np,
            .ret_type = f->ty,
            .name_id = id,
        };
        eng->lazy_tok_used = off + (np & mask);
    }
    eng->lazy_proto_count = eng->lazy_proto_count + keep;
#if BUSTER_WF_OPT
    wf_opt_proto_changes(eng, id, (uint16_t)(pidx & mask));
#endif
    eng->fn_proto_idx[id] = (uint16_t)(pidx & mask);
    WfBind bind = f->bind[none] | link;
    if (BUSTER_UNLIKELY(eng->has_half_float_typedef && wf_ty_hf_kind(eng, f->ty) != 0u))
    {
        bind |= UINT64_C(1) << 32;
    }
    wf_fs_bind_new(eng, id, bind, f->code, vis & f->fn_mask);
    return keep;
}

// How many more prototypes of up to 32 tokens the tables hold.
static inline __attribute__((always_inline)) uint32_t wf_fs_room(const WfEngine* eng)
{
    const uint32_t protos = eng->lazy_proto_cap > eng->lazy_proto_count + 1u ? eng->lazy_proto_cap - eng->lazy_proto_count - 1u : 0u;
    const uint32_t lists = eng->in_tile_lazy ? protos : (eng->lazy_tok_cap - eng->lazy_tok_used) / 32u;
    return protos < lists ? protos : lists;
}

// The answer of wf_fs_param_tokens for np tokens with a string, a brace or a bracket among them.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_fs_odd_param_tokens_cold(const WfEngine* eng, const uint8_t* kinds, uint32_t ps, uint32_t np)
{
    const __m256i params = _mm256_loadu_si256((const __m256i*)(const void*)(kinds + ps));
    const uint32_t odd = (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_LBRACE)) |
                         (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_STR));
    return _bzhi_u32(odd, np) != 0u || wf_list_is_read_here_cold(eng, ps, np) ? 64u : np;
}

// The number of a function's parameter tokens from ps on, up to its `)`. 32 or more if there are too many to keep, or a
// string or a brace among them, which wf_materialize_fn_proto_cold cannot read, or an array for
// which the list is read where it stands (#6494).
static inline __attribute__((always_inline)) uint32_t wf_fs_param_tokens(const WfEngine* eng, const WfTile* tile, const uint8_t* kinds, uint32_t ps)
{
    const __m256i params = _mm256_loadu_si256((const __m256i*)(const void*)(kinds + ps));
    const __m256i depths = _mm256_loadu_si256((const __m256i*)(const void*)(tile->paren_depth + ps));
    const __mmask32 close = _mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8(WF_TOK_RPAREN));
    const uint32_t np = (uint32_t)_tzcnt_u32((uint32_t)_mm256_mask_cmpeq_epi8_mask(close, depths, _mm256_setzero_si256()));
    const uint32_t odd = (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_LBRACE)) |
                         (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_STR)) |
                         (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_LBRACKET));
    return BUSTER_LIKELY(_bzhi_u32(odd, np) == 0u) ? np : wf_fs_odd_param_tokens_cold(eng, kinds, ps, np);
}

// Binds id, whose phrase f ends at q, to an `extern` object of f's type or an array of it. Returns the token after the
// declaration, or 0 to leave it to wf_lower_tile.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_extern_object(WfEngine* eng, const WfPhraseMemo* f, uint32_t id, uint32_t q, uint32_t count, uint32_t vis)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t next = 0u;
    // `T x;`, `T x[];` or `T x[4];`.
    const bool is_array = kinds[q] == WF_TOK_LBRACKET;
    const bool sized = is_array && kinds[q + 1u] == WF_TOK_INT;
    const uint32_t end = q + (is_array ? 2u : 0u) + (sized ? 1u : 0u);
    if (kinds[end] == WF_TOK_SEMI && (!is_array || kinds[end - 1u] == WF_TOK_RBRACKET) && eng->ident_sym_idx[id] == 0u && eng->qfn_count == 0u)
    {
        WfType type = wf_type_make(f->ty, f->code);
        if (is_array)
        {
            uint32_t after = 0u;
            const int64_t n = sized ? wf_eval_const_expr_cold(eng, q + 1u, count, &after) : 0;
            const uint32_t dim = wf_array_dim(eng, n);
            type = wf_type_array_of(eng, type, sized ? wf_count_of_dim(dim) : 0u);
        }
        wf_check_declarator(eng, q - 1u, end, count, wf_type_make(f->ty, f->code), WF_DECL_MODE_FILE, id, type);
        if ((type.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) != 0u)
        {
            // The size is of no use here, but a struct whose body still waits to be read is read for it.
            (void)wf_type_byte_size(eng, type.word);
        }
        wf_check_half_float(eng, type.word);
        wf_fs_bind_new(eng, id, wf_bind_sym(WF_SYM_GLOBAL_DATA, type.word), type.code, vis);
        wf_set_ident_sym_idx(eng, id, wf_add_sym_id(eng, id, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_OBJECT));
        next = end + 1u;
    }
    return next;
}

// Whether a function's body is queued or kept back here. The optimizer stores all of them, which the general reading does.
static inline bool wf_fs_takes_bodies(const WfEngine* eng)
{
#if BUSTER_WF_OPT
    return !wf_opt_should_capture(eng);
#else
    BUSTER_UNUSED(eng);
    return true;
#endif
}

// Stores a deferred `static inline` function body and binds its name. `(void)` inlines consume no lazy_protos slot;
// all others store their parameter tokens lazily. When eng->in_tile_lazy is set, tokens stay zero-copy in main_tile
// (#6506). Returns 1 if a lazy_protos slot was consumed.
static inline __attribute__((always_inline)) uint32_t wf_fs_store_inline(
    WfEngine* eng, const WfTile* tile, const uint8_t* kinds, const uint32_t* datas, uint32_t id, uint32_t ty,
    uint16_t code, uint64_t bind0, uint64_t bind1, uint16_t kept1, uint32_t ps, uint32_t np, uint32_t tail,
    uint32_t body, bool made_inline, bool is_ext)
{
    const bool is_void = np == 1u && kinds[ps] == WF_TOK_KW_VOID;
    uint32_t data_off = 0u;
    uint32_t tok_off;
    uint8_t base_inl = (made_inline ? BUSTER_WF_INL_ALWAYS : 0u);
    if (eng->in_tile_lazy)
    {
        tok_off = tail;
        data_off = tail;
        wf_note_held_body(eng, tile, tail, body, tail - ps);
        base_inl |= BUSTER_WF_INL_IN_TILE;
        eng->has_in_tile_lazy = true;
    }
    else
    {
        tok_off = wf_inl_store_body(eng, tile, tail, body, tail - ps, &data_off);
        base_inl |= wf_inl_pack_data(eng) ? BUSTER_WF_INL_DATA_PACKED : 0u;
    }
    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
    eng->inl_names[eng->inl_def_count] = id;
    uint32_t used_slot = 0u;
    if (BUSTER_UNLIKELY(is_void))
    {
        const bool hf_ret = BUSTER_UNLIKELY(eng->has_half_float_typedef && wf_ty_hf_kind(eng, ty) != 0u);
        defs[eng->inl_def_count] = (WfDeferredInline){
            .name_id = id,
            .ret_ty = ty,
            .fn_flags = (kept1 != 0u || hf_ret ? 2u : 0u) | 1u,
            .nparams = 0u,
            .param_off = 0u,
            .tok_off = tok_off,
            .data_off = data_off,
            .tok_count = body,
            .body_src_off = datas[tail],
            .is_extension = is_ext,
            .inl_flags = base_inl,
            .emitted = false,
            .fenv_access = eng->pragma_fenv_access,
            .vis = eng->pragma_visibility,
            .pack = eng->pragma_pack,
            .tags_known = wf_tags_known(eng),
            .protos_known = wf_protos_known(eng),
            .places_known = wf_places_known(eng),
            .ov_limit = wf_ov_capture_limit(eng),
            .last_name = eng->last_held,
        };
        eng->inl_def_count += 1u;
        if (kept1 != 0u || hf_ret)
        {
            wf_bind_func_sig_cold(eng, id, ty, NULL, NULL, 0u, false, bind1 & BUSTER_WF_FUNC_LINKAGE_MASK);
        }
        else
        {
            wf_fs_bind_new(eng, id, bind1, code, 0u);
        }
    }
    else
    {
        const uint32_t pidx = eng->lazy_proto_count + 1u;
        uint32_t off;
        if (eng->in_tile_lazy)
        {
            off = ps | BUSTER_WF_LAZY_IN_TILE_BIT;
        }
        else
        {
            off = eng->lazy_tok_used;
            wf_fs_copy_params(eng, kinds, datas, off, ps, np);
            eng->lazy_tok_used = off + np;
        }
        defs[eng->inl_def_count] = (WfDeferredInline){
            .name_id = id,
            .ret_ty = ty,
            .fn_flags = 1u,
            .nparams = np,
            .param_off = off,
            .tok_off = tok_off,
            .data_off = data_off,
            .tok_count = body,
            .body_src_off = datas[tail],
            .is_extension = is_ext,
            .inl_flags = BUSTER_WF_INL_PARAMS_LAZY | base_inl,
            .emitted = false,
            .fenv_access = eng->pragma_fenv_access,
            .vis = eng->pragma_visibility,
            .pack = eng->pragma_pack,
            .tags_known = wf_tags_known(eng),
            .protos_known = wf_protos_known(eng),
            .places_known = wf_places_known(eng),
            .ov_limit = wf_ov_capture_limit(eng),
            .last_name = eng->last_held,
        };
        eng->inl_def_count += 1u;
        eng->lazy_protos[pidx] = (WfLazyProto){
            .tok_off = off,
            .tok_len = np,
            .ret_type = ty,
            .name_id = id,
        };
        eng->lazy_proto_count = pidx;
        eng->fn_proto_idx[id] = (uint16_t)pidx;
        wf_fs_bind_new(eng, id, bind0, code, 0u);
        used_slot = 1u;
    }
    return used_slot;
}

// Binds the `extern` object, the inline function or the prototype at p, with a tag or attribute lists in front of its
// name, and returns the token after it. 0 leaves it to wf_lower_tile. An inline function's body is kept back until
// something names it, as wf_try_defer_inline_lazy_cold does. When out_prefix is non-NULL and a plain-name `static
// inline` definition with a <= 32-token prefix is stored, records its prefix stamped with gen for wf_fs_inline_run.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_listed_decl(WfEngine* eng, uint32_t p, uint32_t count, WfFsInlPrefix* out_prefix, uint32_t gen)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t vis = eng->pragma_visibility;
    uint32_t effect = 0u;
    uint8_t target_bits = 0u;
    uint16_t target_idx = 0u;
    bool has_target = false;
    WfBind first_bind = 0u;
    uint16_t first_ex = 0u;
    bool has_name = false;
    uint32_t next = 0u;
    // Gather the tokens up to the first `(`, `;` or other bracket outside the attribute lists.
    uint64_t key = 0u;
    uint32_t len = 0u;
    uint32_t q = p;
    bool more = true;
    bool ok = true;
    while (ok && more)
    {
        if (kinds[q] == WF_TOK_KW_ATTRIBUTE)
        {
            const WfAttrMemo* const m = wf_attr_memo(eng, kinds, datas, q, count);
            ok = (m->effect & WF_AMEMO_REFUSE) == 0u;
            effect |= m->effect;
            vis = (m->effect & WF_AMEMO_VIS) != 0u ? m->vis : vis;
            if (BUSTER_UNLIKELY((m->effect & WF_AMEMO_TARGET) != 0u) && !has_target)
            {
                has_target = true;
                target_bits = m->target_bits;
                target_idx = m->target_idx;
            }
            q += m->len;
        }
        else
        {
            uint64_t kinds8;
            memcpy(&kinds8, kinds + q, sizeof(kinds8));
            __m128i k = _mm_cvtsi64_si128((long long)kinds8);
            const uint32_t lists = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_ATTRIBUTE));
            const uint32_t stops = lists | _mm_cmplt_epu8_mask(_mm_sub_epi8(k, _mm_set1_epi8((char)WF_TOK_LPAREN)), _mm_set1_epi8(8));
            const uint32_t n = _tzcnt_u32(stops);
            const uint32_t names = _bzhi_u32(_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_IDENT)), n);
            const uint32_t unions = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_UNION));
            const uint32_t tags = _bzhi_u32(_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_STRUCT)) | unions, n);
            more = ((lists >> (n & 31u)) & 1u) != 0u;
            const uint32_t taken = n + (more ? 0u : 1u);
            ok = n < 8u && len + taken <= 8u;
            if (ok && names != 0u && !has_name)
            {
                const uint32_t at = _tzcnt_u32(names);
                const uint32_t first = datas[q + at];
                const bool is_tag = ((tags << 1) >> at & 1u) != 0u;
                // A tag that has no struct yet declares one.
                const uint32_t sid = is_tag ? wf_tag_record_sid(eng->tag_struct_id[first], ((unions << 1) >> at & 1u) != 0u) : 0u;
                const uint32_t tag_ty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                first_bind = is_tag ? wf_bind_sym(WF_SYM_TYPEDEF, tag_ty) : eng->binds[first];
                first_ex = is_tag ? (uint16_t)0u : eng->ident_ty_extra[first];
                ok = !is_tag || sid != 0u;
                has_name = true;
            }
            k = _mm_mask_mov_epi8(k, (__mmask16)tags, _mm_set1_epi8((char)WF_FS_TAG));
            key |= _bzhi_u64((uint64_t)_mm_cvtsi128_si64(k), 8u * taken) << (8u * (len & 7u));
            len += taken;
            q += n;
        }
    }
    if (ok && (effect & ~(uint32_t)(WF_AMEMO_VIS | WF_AMEMO_INLINE | WF_AMEMO_NORETURN | WF_AMEMO_TARGET)) == 0u)
    {
        const WfPhraseMemo* const f = wf_fs_phrase(eng, key, first_bind, first_ex, true);
        // No list may stand behind the name.
        const uint32_t name = q + f->name_at;
        const uint32_t id = kinds[name] == WF_TOK_IDENT ? datas[name] : 0u;
        uint32_t around;
        memcpy(&around, kinds + q, sizeof(around));
        const bool is_new = id != 0u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u;
        // The attribute is the keyword, which only a definition that has the keyword too can do without.
        const bool made_inline = (effect & WF_AMEMO_INLINE) != 0u;
        uint32_t link = effect & WF_AMEMO_NORETURN;
        if (is_new && f->use == WF_PHRASE_OBJECT)
        {
            next = !made_inline && link == 0u && !has_target ? wf_fs_extern_object(eng, f, id, q, count, vis) : 0u;
        }
        else if (is_new && f->use == WF_PHRASE_FUNCTION && ((around ^ f->around) & f->around_mask) == 0u)
        {
            const uint32_t ps = q + f->params_at;
            const uint32_t np = wf_fs_param_tokens(eng, tile, kinds, ps);
            const uint32_t tail = ps + np + 1u;
            const uint64_t local = BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT;
            if (np < 32u && tail < count && wf_fs_room(eng) != 0u)
            {
                const uint32_t end = wf_next_bit_inbounds(tile->top_end_mask, tail, count);
                if (kinds[end] == WF_TOK_SEMI)
                {
                    link |= tail == end ? 0u : end - tail < 32u ? wf_fs_tail_effect(eng, kinds, datas, tail, end, count) : (uint32_t)WF_AMEMO_REFUSE;
                    if (!made_inline && (link & ~(uint32_t)WF_AMEMO_NORETURN) == 0u)
                    {
                        (void)wf_fs_bind_params(eng, f, id, kinds, datas, ps, np, vis, link);
                        if (BUSTER_UNLIKELY(target_bits != 0u || target_idx != 0u))
                        {
                            wf_note_fn_target_cold(eng, id, target_bits, target_idx);
                        }
#if BUSTER_WF_OPT
                        wf_opt_note_attributes(eng, id, has_target ? BUSTER_WF_LINK_TARGET : 0u);
#endif
                        next = end + 1u;
                    }
                }
                else if (end < count && kinds[end] == WF_TOK_RBRACE && kinds[tail] == WF_TOK_LBRACE && (f->bind[0] & local) == local &&
                         vis == STV_DEFAULT && np != 0u && (!(np == 1u && kinds[ps] == WF_TOK_KW_VOID) || f->kept[1] == 0u || f->code == 0u) &&
                         wf_fs_takes_bodies(eng) &&
                         end + 1u - tail < 4096u && !eng->emitting_deferred && !(eng->lazy_static_fns && eng->qfn_count != 0u) &&
                         eng->inl_defs != NULL && eng->inl_def_count < eng->inl_def_cap &&
                         (eng->in_tile_lazy || wf_inl_store_fits(eng, end + 1u - tail)))
                {
                    const uint64_t extra_link = (made_inline ? BUSTER_WF_FUNC_ALWAYS_INLINE_BIT : 0u) | link;
                    const uint64_t bind0 = f->bind[0] | extra_link;
                    const uint64_t bind1 = f->bind[1] | extra_link;
                    const bool is_ext = _mm_cmpeq_epi8_mask(_mm_cvtsi64_si128((long long)key), _mm_set1_epi8((char)WF_TOK_KW_EXTENSION)) != 0u;
                    (void)wf_fs_store_inline(eng, tile, kinds, datas, id, f->ty, f->code, bind0, bind1, f->kept[1], ps, np, tail, end + 1u - tail,
                                             made_inline, is_ext);
                    if (BUSTER_UNLIKELY(target_bits != 0u || target_idx != 0u))
                    {
                        wf_note_fn_target_cold(eng, id, target_bits, target_idx);
                    }
                    if (out_prefix != NULL && !is_ext && f->around_mask == 0u && name > p && name - p <= 32u)
                    {
                        const uint32_t plen = name - p;
                        const __mmask32 km = _bzhi_u32(~UINT32_C(0), plen);
                        const __m256i pk = _mm256_maskz_loadu_epi8(km, (const void*)(kinds + p));
                        const __mmask32 dm = _mm256_mask_cmple_epu8_mask(km, _mm256_sub_epi8(pk, _mm256_set1_epi8((char)WF_TOK_IDENT)),
                                                                         _mm256_set1_epi8((char)(WF_TOK_SPELL - WF_TOK_IDENT)));
                        *out_prefix = (WfFsInlPrefix){
                            .bind = { bind0, bind1 },
                            .gen = gen,
                            .ref_p = p,
                            .kind_mask = km,
                            .data_mask = dm,
                            .ty = f->ty,
                            .kept1 = f->kept[1],
                            .code = f->code,
                            .target_idx = target_idx,
                            .plen = (uint8_t)plen,
                            .made_inline = made_inline ? 1u : 0u,
                            .target_bits = target_bits,
                        };
                    }
                    next = end + 1u;
                }
            }
        }
    }
    return next;
}

// Binds a streak of `static inline` definitions from *io_p on up to limit, reusing prefixes stamped with gen in
// eng->inl_prefixes (#6506). Returns true if *io_p reached limit or a non-`static inline` declaration so
// wf_fs_phrase_run should continue; false if *io_p stopped on a `static inline` declaration that wf_lower_tile must read.
BUSTER_WF_WARM_FE
static bool wf_fs_inline_run(WfEngine* eng, uint32_t* io_p, uint32_t limit, uint32_t count, uint32_t gen)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const bool in_tile = eng->in_tile_lazy;
    uint32_t p = *io_p;
    bool keep_going = true;
    if (BUSTER_UNLIKELY((eng->lazy_static_fns && eng->qfn_count != 0u) || !wf_fs_takes_bodies(eng)))
    {
        keep_going = false;
    }
    else
    {
        uint32_t room = wf_fs_room(eng);
        while (p < limit && kinds[p] == WF_TOK_KW_STATIC && kinds[p + 1u] == WF_TOK_KW_INLINE)
        {
            const uint8_t k2 = kinds[p + 2u];
            const uint32_t h0 = k2 == WF_TOK_IDENT ? datas[p + 2u] : (uint32_t)k2;
            const uint32_t h1 = ((uint32_t)kinds[p + 3u] << 8) | (uint32_t)kinds[p + 4u];
            WfFsInlPrefix* const c = &eng->inl_prefixes[_mm_crc32_u32(h0, h1) & (BUSTER_WF_INL_PREFIXES - 1u)];
            bool hit = false;
            if (BUSTER_LIKELY(c->gen == gen))
            {
                const uint32_t plen = c->plen;
                const uint32_t kdiff = _mm256_mask_cmpneq_epi8_mask(c->kind_mask, _mm256_loadu_si256((const void*)(kinds + p)),
                                                                    _mm256_loadu_si256((const void*)(kinds + c->ref_p)));
                const uint32_t dlo = _mm512_mask_cmpneq_epi32_mask((__mmask16)c->data_mask, _mm512_loadu_si512((const void*)(datas + p)),
                                                                   _mm512_loadu_si512((const void*)(datas + c->ref_p)));
                uint32_t dhi = 0u;
                if ((c->data_mask >> 16) != 0u)
                {
                    dhi = _mm512_mask_cmpneq_epi32_mask((__mmask16)(c->data_mask >> 16), _mm512_loadu_si512((const void*)(datas + p + 16u)),
                                                        _mm512_loadu_si512((const void*)(datas + c->ref_p + 16u)));
                }
                if (BUSTER_LIKELY((kdiff | dlo | dhi) == 0u && kinds[p + plen] == WF_TOK_IDENT && kinds[p + plen + 1u] == WF_TOK_LPAREN))
                {
                    const uint32_t id = datas[p + plen];
                    const uint32_t ps = p + plen + 2u;
                    const uint32_t np = wf_fs_param_tokens(eng, tile, kinds, ps);
                    const uint32_t tail = ps + np + 1u;
                    if (BUSTER_LIKELY(id != 0u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u && np < 32u &&
                                      kinds[tail] == WF_TOK_LBRACE && room != 0u && eng->inl_def_count < eng->inl_def_cap))
                    {
                        const uint32_t end = wf_next_close_top(tile, tail + 1u, count);
                        const uint32_t body = end + 1u - tail;
                        const bool is_void = np == 1u && kinds[ps] == WF_TOK_KW_VOID;
                        if (BUSTER_LIKELY(end < count && kinds[end] == WF_TOK_RBRACE && body < 4096u &&
                                          (in_tile || wf_inl_store_fits(eng, body)) &&
                                          np != 0u && (!is_void || c->kept1 == 0u || c->code == 0u)))
                        {
                            room -= wf_fs_store_inline(eng, tile, kinds, datas, id, c->ty, c->code, c->bind[0], c->bind[1], c->kept1, ps, np, tail,
                                                       body, c->made_inline != 0u, false);
                            if (BUSTER_UNLIKELY(c->target_bits != 0u || c->target_idx != 0u))
                            {
                                wf_note_fn_target_cold(eng, id, c->target_bits, c->target_idx);
                            }
                            p = end + 1u;
                            hit = true;
                        }
                    }
                }
            }
            if (!hit)
            {
                WfFsInlPrefix learned;
                learned.gen = 0u;
                const uint32_t next = wf_fs_listed_decl(eng, p, count, &learned, gen);
                if (next == 0u)
                {
                    keep_going = false;
                    break;
                }
                if (learned.gen == gen)
                {
                    *c = learned;
                }
                room = wf_fs_room(eng);
                p = next;
            }
        }
    }
    *io_p = p;
    return keep_going;
}

// Binds the function id, whose phrase f ends at the parameters at ps, and queues its body, as wf_lower_tile does. Returns the token behind the
// body, or 0 with nothing done for a definition that needs more than that: one with a list that isn't all plain items, an inline one, or in a unit
// with overloaded functions one whose name may have others.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_define(WfEngine* eng, const WfPhraseMemo* f, uint32_t id, uint32_t ps, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t len = wf_fs_param_tokens(eng, tile, kinds, ps);
    const uint32_t body = ps + len + 1u;
    const WfBind before = eng->binds[id];
    const bool known = wf_bind_sym_kind(before) == WF_SYM_FUNC;
    const uint32_t po = eng->qfn_pused;
    uint32_t next = 0u;
    if (BUSTER_LIKELY((len - 1u < 31u) & (before == 0u || (known && !eng->has_overloads))) && kinds[body] == WF_TOK_LBRACE && !wf_bind_fn_is_static_inline(before) &&
        eng->qfn_count < eng->qfn_cap && po + BUSTER_WF_MAX_PARAMS <= eng->qfn_param_cap)
    {
        WfItems items;
        items.count = 0u;
        items.next = len + 1u;
        if (BUSTER_LIKELY(len != 1u || kinds[ps] != WF_TOK_KW_VOID))
        {
            wf_items_read(eng, kinds + ps, tile->data + ps, len, true, WF_TOK_COMMA, BUSTER_WF_NO_STOP, &items);
            wf_check_items(eng, ps, body, WF_DECL_MODE_PROTOTYPE_PARAM, &items);
        }
        if (BUSTER_LIKELY(items.next == len + 1u))
        {
            const bool special = wf_result_is_special(eng, f->ty);
            WfFnParamRes list = {
                .dst_pids = eng->qfn_pids + po,
                .dst_ptys = eng->qfn_ptys + po,
                .has_special = special,
                .record_sig = special,
            };
            wf_params_take(eng, &items, &list);
            wf_check_item_names(eng, &items);
            const uint32_t n = list.nparams;
            list.has_special = list.has_special || n > 6u;
            wf_declare_ty_extra(eng, id, f->code);
            uint32_t is_static = (f->bind[0] & BUSTER_WF_FUNC_STATIC_BIT) != 0u ? 1u : 0u;
            WfFnAgain again = WF_FN_OWN;
            uint32_t at = po;
            if (known)
            {
                again = wf_declare_fn_by_tokens(eng, id, f->ty, ps - 1u, is_static);
                is_static |= wf_bind_fn_is_static(eng->binds[id]) ? 1u : 0u;
                if (BUSTER_UNLIKELY(again == WF_FN_LATER))
                {
                    again = wf_declare_read_fn_cold(eng, id, f->ty, is_static, false, &list);
                }
                if (BUSTER_UNLIKELY(wf_queue_goes_first(eng, id, f->ty, false)))
                {
                    wf_flush_queued_fns(eng);
                    at = 0u;
                }
            }
            const WfBind prev = eng->binds[id];
            const uint64_t linkage = (known ? prev & BUSTER_WF_FUNC_LINKAGE_MASK : 0u) | (is_static != 0u ? BUSTER_WF_FUNC_STATIC_BIT : BUSTER_WF_FUNC_EXTDEF_BIT);
            wf_set_fn_proto_idx(eng, id, 0u);
            if (BUSTER_UNLIKELY(again == WF_FN_KEPT))
            {
                wf_set_bind_inline(eng, id, prev | linkage);
            }
            else
            {
                wf_bind_fn_proto_params_cold(eng, id, f->ty, &list, linkage);
            }
            if (BUSTER_UNLIKELY((n == 0u) & !known) && wf_bind_fn_sig(eng->binds[id]) != 0u)
            {
                wf_keep_no_params_cold(eng, id);
            }
            const uint32_t end = wf_next_close_top(tile, body + 1u, count);
            if (BUSTER_UNLIKELY(eng->param_align_count != 0u))
            {
                wf_record_param_aligns_cold(eng, id, NULL, 0u); // those of an earlier definition
            }
            eng->fn_defined_again = eng->fn_defined_again || (known && wf_may_be_kept_back(eng, prev));
            if (BUSTER_UNLIKELY(at != po))
            {
                // The queue is empty now, and its lists start again.
                memmove(eng->qfn_pids, list.dst_pids, (size_t)n * sizeof(uint32_t));
                memmove(eng->qfn_ptys, list.dst_ptys, (size_t)n * sizeof(uint32_t));
            }
            eng->qfn_pused = at + n;
            eng->qfn[eng->qfn_count] = (WfFnJob){
                .name_id = id,
                .ret_ty = f->ty,
                .fn_flags = (n << 2) | (list.has_special ? 2u : 0u) | is_static,
                .body_start = body,
                .body_end = end,
                .p_off = at,
                .nparams = (uint8_t)n,
                .tags_known = wf_tags_known(eng),
                .protos_known = wf_protos_known(eng),
                .places_known = wf_places_known(eng),
            };
            eng->qfn_count += 1u;
            eng->late_watch = UINT32_MAX;
            next = end < count ? end + 1u : count;
        }
    }
    return next;
}

// Keeps the body of a struct or union from its `{` at open to its `}` at close, to be read when something asks for a member or the size, as
// wf_parse_struct_spec_cold does. Returns the first kept token's place, or UINT32_MAX for a body that has to be read where it stands: one that
// defines a tag, has an enumerator or a pragma, one that asks for a type, which a later declaration can complete (#6490), or one that there is no room
// for. The tags that it only mentions are declared here (C17 6.7.2.3p8).
static inline __attribute__((always_inline)) uint32_t wf_fs_keep_members(WfEngine* eng, uint32_t open, uint32_t close)
{
    const uint8_t* const kinds = eng->tile->kind + open + 1u;
    const uint32_t* const datas = eng->tile->data + open + 1u;
    const uint32_t len = close - open;
    const uint32_t used = eng->lazy_tok_used;
    const bool in_tile = eng->in_tile_lazy;
    uint32_t result = UINT32_MAX;
    if (in_tile || used + len + 64u <= eng->lazy_tok_cap)
    {
        uint64_t odd = 0u;
        uint64_t behind_struct = 0u;
        uint32_t i = 0u;
        do
        {
            const uint64_t in = _bzhi_u64(~UINT64_C(0), len - i < 64u ? len - i : 64u);
            const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
            const uint64_t records = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)) |
                                     (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_UNION));
            // A `{` behind anything but the keyword belongs to a tag of its own.
            const uint64_t opening = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LBRACE)) & ~((records << 1) | behind_struct);
            const uint64_t mentioned = in & records;
            behind_struct = records >> 63;
            odd |= in & (opening | (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_ENUM)) |
                         (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) |
                         (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_STR)) |
                         (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_COMPLEX)) |
                         (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_GENERIC)) |
                         (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_TYPEOF)));
            if (mentioned != 0u && odd == 0u)
            {
                odd = wf_declare_waiting_tags_cold(eng, open + 1u + i, mentioned, eng->tile->paren_depth[open]) ? 0u : 1u;
            }
            if (!in_tile)
            {
                // They stay unless the body is odd: nothing counts them before that is known.
                _mm512_storeu_si512((void*)(eng->lazy_tok_k + used + i), k);
                for (uint32_t j = 0u; j < 64u; j += 16u)
                {
                    _mm512_storeu_si512((void*)(eng->lazy_tok_d + used + i + j), _mm512_loadu_si512((const void*)(datas + i + j)));
                }
            }
            i += 64u;
        }
        while (i < len);
        if (odd == 0u)
        {
            result = in_tile ? (open + 1u) | BUSTER_WF_LAZY_IN_TILE_BIT : used;
            eng->lazy_tok_used = used + (in_tile ? 0u : len);
            eng->has_in_tile_lazy = eng->has_in_tile_lazy || in_tile;
        }
    }
    return result;
}

// Declares the struct or union at p, if that is `struct T;`, `struct T { ... };`, `typedef struct T N;` or `typedef struct T { ... } N;` with or
// without the tag, for a tag without members so far and a new name. Returns the token behind it, or 0 with nothing done, as for a body in the unit's
// own file, which is read where it stands (#6494).
BUSTER_WF_WARM_FE
static uint32_t wf_fs_record(WfEngine* eng, uint32_t p, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const bool is_typedef = kinds[p] == WF_TOK_KW_TYPEDEF;
    const uint32_t keyword = p + (is_typedef ? 1u : 0u);
    const bool tagged = kinds[keyword + 1u] == WF_TOK_IDENT;
    const uint32_t tag = tagged ? datas[keyword + 1u] : 0u;
    const uint32_t at = keyword + 1u + (tagged ? 1u : 0u);
    const bool has_body = kinds[at] == WF_TOK_LBRACE;
    const uint32_t close = has_body ? wf_next_close_top(tile, at + 1u, count) : at;
    // What stands behind the type: a new name if it is a typedef, and `;`.
    const uint32_t behind = close + (has_body ? 1u : 0u);
    const uint32_t end = behind + (is_typedef ? 1u : 0u);
    const uint32_t name = is_typedef && behind < count && kinds[behind] == WF_TOK_IDENT ? datas[behind] : 0u;
    const bool is_union = kinds[keyword] == WF_TOK_KW_UNION;
    // A tag that means another kind of type is an error, which wf_lower_tile has to find.
    const uint32_t value = tagged ? eng->tag_struct_id[tag] : 0u;
    const uint32_t known = wf_tag_record_sid(value, is_union);
    uint32_t next = 0u;
    if (BUSTER_LIKELY(end < count && kinds[end] == WF_TOK_SEMI && (name != 0u) == is_typedef && eng->binds[name] == 0u && eng->ident_ty_extra[name] == 0u &&
                      (tagged || (has_body && is_typedef)) && (value == 0u) == (known == 0u) &&
                      !(has_body && ((known != 0u && (eng->structs[known].complete != 0u || wf_si_is_lazy(&eng->structs[known]))) || wf_is_own_text_cold(eng, at)))))
    {
        // The type's own tag first, which its body may mention. It is declared as well if the body has to be read where it stands.
        uint32_t sid = known;
        if (tagged && known == 0u)
        {
            sid = wf_new_struct_sid(eng);
            wf_set_tag_struct_id(eng, tag, wf_tag_pack_record(sid, is_union));
        }
        const uint32_t kept = has_body ? wf_fs_keep_members(eng, at, close) : 0u;
        if (BUSTER_LIKELY(kept != UINT32_MAX))
        {
            if (has_body && tagged)
            {
                (void)wf_defines_first(eng, keyword);
            }
            sid = tagged ? sid : wf_new_struct_sid(eng);
            if (has_body && sid != 0u)
            {
                eng->lazy_structs[sid] = (WfLazyStruct){
                    .tok_off = kept,
                    .tok_len = close - at,
                    .pragma_pack = eng->pragma_pack,
                    .is_union = is_union,
                };
                eng->structs[sid].lazy_flags |= BUSTER_WF_STRUCT_LAZY;
#if BUSTER_WF_OPT
                wf_opt_struct_completes(eng, sid, tag);
#endif
            }
            if (is_typedef)
            {
                wf_check_waiting_protos(eng);
                wf_fs_bind_new(eng, name, wf_bind_sym(WF_SYM_TYPEDEF, BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT)), 0u, STV_DEFAULT);
            }
            next = end + 1u;
        }
    }
    return next;
}

// Binds the declarations from p on that this file reads, each the first of its name, up to limit. Returns the first
// token of one left to wf_lower_tile, or a position from limit on.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_phrase_run(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t file_vis = eng->pragma_visibility;
    uint32_t room = wf_fs_room(eng);
    uint32_t inl_gen = 0u;
    uint32_t next = p;
    do
    {
        p = next;
        next = 0u;
        // The declaration's end comes from the tile's mask, not from the reading below, so that the core can start on
        // the next declaration while it still reads this one.
        uint64_t ends;
        memcpy(&ends, (const uint8_t*)tile->top_end_mask + (p >> 3), sizeof(ends));
        ends >>= p & 7u;
        const uint32_t end = p + (uint32_t)_tzcnt_u64(ends);
        uint32_t b = p;
        uint32_t vis = file_vis;
        if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_KW_ATTRIBUTE))
        {
            // musl's `hidden`. Any other list, or a second one, goes the longer way.
            const WfAttrMemo* const m = wf_attr_memo(eng, kinds, datas, p, count);
            ends = m->effect == WF_AMEMO_VIS ? ends : 0u;
            vis = m->vis;
            b = p + m->len;
        }
        const __m128i k = _mm_loadu_si128((const __m128i*)(const void*)(kinds + b));
        const uint32_t lp = (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_LPAREN));
        const uint32_t names = (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_IDENT));
        if (BUSTER_LIKELY(ends != 0u && kinds[end] == WF_TOK_SEMI && room != 0u))
        {
            // The first `(`, or the `;` that ends a typedef.
            const uint64_t stops = (uint64_t)(lp & 0xffu) | (UINT64_C(1) << ((end - b) & 63u));
            const uint32_t open = (uint32_t)_tzcnt_u64(stops);
            if (BUSTER_LIKELY(open < 8u && names != 0u))
            {
                const uint64_t key = (uint64_t)_mm_cvtsi128_si64(k);
                const uint32_t first = datas[b + (uint32_t)_tzcnt_u32(names)];
                const WfPhraseMemo* const f = wf_fs_phrase(eng, _bzhi_u64(key, 8u * open + 8u), eng->binds[first], eng->ident_ty_extra[first], true);
                const uint32_t at = b + open;
                uint32_t around;
                memcpy(&around, kinds + at, sizeof(around));
                if (BUSTER_LIKELY(((around ^ f->around) & f->around_mask) == 0u))
                {
                    const uint32_t id = datas[at + f->name_at];
                    if (BUSTER_LIKELY(f->fn_mask != 0u))
                    {
                        // A function's parameters and the lists behind them.
                        const uint32_t ps = at + f->params_at;
                        const uint32_t close = wf_fs_param_tokens(eng, tile, kinds, ps);
                        const uint32_t tail = ps + close + 1u;
                        const uint32_t tail_len = end - tail;
                        // `noreturn` in a list behind it goes the longer way, too.
                        if (BUSTER_LIKELY((close | tail_len) < 32u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u &&
                                          (tail_len == 0u || wf_fs_tail_effect(eng, kinds, datas, tail, end, count) == 0u)))
                        {
                            room -= wf_fs_bind_params(eng, f, id, kinds, datas, ps, close, vis, 0u);
                            next = end + 1u;
                        }
                    }
                    else if (BUSTER_LIKELY(eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u))
                    {
                        wf_check_waiting_protos(eng);
                        wf_fs_bind_new(eng, id, f->bind[0], f->code, 0u);
                        next = end + 1u;
                    }
                }
            }
        }
        else if ((lp & 0xffu) != 0u && names != 0u && b == p && vis == STV_DEFAULT)
        {
            // A definition has the same phrase as the prototype. A function's name is no type: the phrase is read as if it were new.
            const uint32_t open = (uint32_t)_tzcnt_u32(lp);
            const uint32_t named = datas[p + (uint32_t)_tzcnt_u32(names)];
            const uint32_t first = wf_bind_sym_kind(eng->binds[named]) == WF_SYM_FUNC ? 0u : named;
            // The few definitions of a small file aren't worth the code that learns a phrase: they use those of the prototypes before them.
            const WfPhraseMemo* const f = wf_fs_phrase(eng, _bzhi_u64((uint64_t)_mm_cvtsi128_si64(k), 8u * open + 8u), eng->binds[first], eng->ident_ty_extra[first],
                                                       count >= BUSTER_WF_LEARNS_DEFINITIONS);
            uint32_t around;
            memcpy(&around, kinds + p + open, sizeof(around));
            // What `inline` makes of a definition depends on the declarations before it: it may have no external definition, or wait for a use.
            const uint32_t inlines = _bzhi_u32((uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_INLINE)), open);
            if (((around ^ f->around) & f->around_mask) == 0u && f->use == WF_PHRASE_FUNCTION && inlines == 0u && wf_fs_takes_bodies(eng) &&
                (f->bind[0] & BUSTER_WF_FUNC_NORETURN_BIT) == 0u)
            {
                next = wf_fs_define(eng, f, datas[p + open + f->name_at], p + open + f->params_at, count);
            }
        }
        const uint8_t record = kinds[p + (kinds[p] == WF_TOK_KW_TYPEDEF ? 1u : 0u)];
        if (next == 0u && (record == WF_TOK_KW_STRUCT || record == WF_TOK_KW_UNION))
        {
            next = wf_fs_record(eng, p, count);
            room = wf_fs_room(eng);
        }
        if (BUSTER_UNLIKELY(next == 0u))
        {
            // Only an object, an inline function, a function returning a struct or a list in front of the name is worth
            // the longer way. A struct's own declaration is not.
            const __m128i k8 = _mm_loadl_epi64((const __m128i*)(const void*)(kinds + p));
            const uint32_t listed = _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_EXTERN)) |
                                    _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_INLINE)) |
                                    _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_ATTRIBUTE)) |
                                    (kinds[p] == WF_TOK_KW_STRUCT && kinds[p + 2u] == WF_TOK_STAR ? 1u : 0u);
            if ((listed & 0xffu) != 0u && kinds[p] != WF_TOK_KW_TYPEDEF)
            {
                if (kinds[p] == WF_TOK_KW_STATIC && kinds[p + 1u] == WF_TOK_KW_INLINE)
                {
                    if (inl_gen == 0u)
                    {
                        if (BUSTER_UNLIKELY(eng->inl_prefix_gen == UINT32_MAX - 1u))
                        {
                            memset(eng->inl_prefixes, 0, sizeof(eng->inl_prefixes));
                            eng->inl_prefix_gen = 0u;
                        }
                        eng->inl_prefix_gen += 1u;
                        inl_gen = eng->inl_prefix_gen;
                    }
                    uint32_t cur = p;
                    const bool keep_going = wf_fs_inline_run(eng, &cur, limit, count, inl_gen);
                    p = cur;
                    next = keep_going ? cur : 0u;
                }
                else
                {
                    next = wf_fs_listed_decl(eng, p, count, NULL, 0u);
                }
                room = wf_fs_room(eng);
            }
        }
    }
    while (next != 0u && next < limit);
    return next != 0u ? next : p;
}
