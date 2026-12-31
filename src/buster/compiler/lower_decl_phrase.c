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
            for (uint32_t i = q + 3u; i < end; i += 1u)
            {
                const uint32_t kind = kinds[i] == WF_TOK_IDENT ? wf_attr_kind(wf_ident_ptr(eng, datas[i]), eng->ident_str_len[datas[i]])
                                                               : (uint32_t)WF_ATTR_NONE;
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
                    else if (kind == WF_ATTR_VISIBILITY && kinds[i + 1u] == WF_TOK_LPAREN)
                    {
                        const uint32_t vid = wf_attr_str_arg_cold(eng, i + 2u, end);
                        const uint8_t* const vs = wf_ident_ptr(eng, vid);
                        const uint32_t vl = vid != 0u ? eng->ident_str_len[vid] : 0u;
                        const bool hidden = wf_attr_is(vs, vl, "hidden") || wf_attr_is(vs, vl, "internal");
                        const bool protect = wf_attr_is(vs, vl, "protected");
                        effect |= (hidden || protect || wf_attr_is(vs, vl, "default")) ? WF_AMEMO_VIS : WF_AMEMO_REFUSE;
                        vis = hidden ? STV_HIDDEN : (protect ? STV_PROTECTED : STV_DEFAULT);
                    }
                    else
                    {
                        effect |= WF_AMEMO_REFUSE;
                    }
                }
            }
            e->vis = vis;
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

// The type keywords in a declaration, one bit each and two for `long`: the index of wf_fs_type_of.
enum WfFsTypeWord
{
    WF_FS_TV = 1u,
    WF_FS_TC = 2u,
    WF_FS_TS = 4u,
    WF_FS_TI = 8u,
    WF_FS_TL = 16u,
    WF_FS_TU = 64u,
    WF_FS_TG = 128u,
    WF_FS_TF = 256u,
    WF_FS_TD = 512u,
    WF_FS_TB = 1024u,
};

// The type each valid mix of type keywords names, in any order, as an index of wf_fs_type; 0 for no such mix.
static const uint8_t wf_fs_type_of[2048] = {
    [WF_FS_TV] = 1u,
    [WF_FS_TC] = 2u,
    [WF_FS_TG | WF_FS_TC] = 3u,
    [WF_FS_TU | WF_FS_TC] = 4u,
    [WF_FS_TS] = 5u,
    [WF_FS_TS | WF_FS_TI] = 5u,
    [WF_FS_TG | WF_FS_TS] = 6u,
    [WF_FS_TG | WF_FS_TS | WF_FS_TI] = 6u,
    [WF_FS_TU | WF_FS_TS] = 7u,
    [WF_FS_TU | WF_FS_TS | WF_FS_TI] = 7u,
    [WF_FS_TI] = 8u,
    [WF_FS_TG] = 9u,
    [WF_FS_TG | WF_FS_TI] = 9u,
    [WF_FS_TU] = 10u,
    [WF_FS_TU | WF_FS_TI] = 10u,
    [WF_FS_TL] = 11u,
    [WF_FS_TL | WF_FS_TI] = 11u,
    [WF_FS_TG | WF_FS_TL] = 12u,
    [WF_FS_TG | WF_FS_TL | WF_FS_TI] = 12u,
    [WF_FS_TU | WF_FS_TL] = 13u,
    [WF_FS_TU | WF_FS_TL | WF_FS_TI] = 13u,
    [2u * WF_FS_TL] = 14u,
    [2u * WF_FS_TL | WF_FS_TI] = 14u,
    [WF_FS_TG | 2u * WF_FS_TL] = 15u,
    [WF_FS_TG | 2u * WF_FS_TL | WF_FS_TI] = 15u,
    [WF_FS_TU | 2u * WF_FS_TL] = 16u,
    [WF_FS_TU | 2u * WF_FS_TL | WF_FS_TI] = 16u,
    [WF_FS_TF] = 17u,
    [WF_FS_TD] = 18u,
    [WF_FS_TL | WF_FS_TD] = 19u,
    [WF_FS_TB] = 20u,
};

// The types, with a bit above the type word for BUSTER_WF_TYPE_MARK, `signed char`'s and `long long`'s. 0 is no type.
#define BUSTER_WF_FS_MARK (UINT32_C(1) << 24)
#define BUSTER_WF_FS_LONG (BUSTER_WF_LONG_IS_MARKED ? 2u | BUSTER_WF_FS_MARK : 3u)
#define BUSTER_WF_FS_LONG_LONG (BUSTER_WF_LONG_IS_MARKED ? 3u : 3u | BUSTER_WF_FS_MARK)
static const uint32_t wf_fs_type[21] = {
    [1] = BUSTER_WF_TY_VOID,
    [2] = 0u,
    [3] = 0u | BUSTER_WF_FS_MARK,
    [4] = 0u | BUSTER_WF_TY_UNSIGNED,
    [5] = 1u,
    [6] = 1u,
    [7] = 1u | BUSTER_WF_TY_UNSIGNED,
    [8] = 2u,
    [9] = 2u,
    [10] = 2u | BUSTER_WF_TY_UNSIGNED,
    [11] = BUSTER_WF_FS_LONG,
    [12] = BUSTER_WF_FS_LONG,
    [13] = BUSTER_WF_FS_LONG | BUSTER_WF_TY_UNSIGNED,
    [14] = BUSTER_WF_FS_LONG_LONG,
    [15] = BUSTER_WF_FS_LONG_LONG,
    [16] = BUSTER_WF_FS_LONG_LONG | BUSTER_WF_TY_UNSIGNED,
    [17] = 2u | BUSTER_WF_TY_FLOAT,
    [18] = 3u | BUSTER_WF_TY_FLOAT,
    [19] = BUSTER_WF_TARGET_LONG_DOUBLE_BYTES == 8u ? 3u | BUSTER_WF_TY_FLOAT | BUSTER_WF_FS_MARK : 1u | BUSTER_WF_TY_FLOAT,
    [20] = BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PUNSIGNED,
};

// The storage keywords in a declaration: the index of wf_fs_linkage.
enum WfFsStorageWord
{
    WF_FS_SS = 1u,
    WF_FS_SE = 2u,
    WF_FS_SI = 4u,
};

// The linkage bits of a function's binding, as wf_fn_decl_needs_extdef and wf_lower_tile have them.
static const uint64_t wf_fs_linkage[8] = {
    [0] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SE] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SE | WF_FS_SI] = BUSTER_WF_FUNC_EXTDEF_BIT,
    [WF_FS_SS] = BUSTER_WF_FUNC_STATIC_BIT,
    [WF_FS_SS | WF_FS_SE] = BUSTER_WF_FUNC_STATIC_BIT,
    [WF_FS_SS | WF_FS_SI] = BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT,
    [WF_FS_SS | WF_FS_SE | WF_FS_SI] = BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT,
};

// Where wf_fs_word_bit's bits stand. The ones from WF_FS_WORD_TYPE on are wf_fs_type_of's index, where a second `long`
// carries into WF_FS_WORD_LONG2, and the ones from WF_FS_WORD_STORAGE on are wf_fs_linkage's.
enum WfFsWord
{
    WF_FS_WORD_TYPE = 1u,
    WF_FS_WORD_LONG2 = 6u,
    WF_FS_WORD_STORAGE = 12u,
    WF_FS_WORD_TYPEDEF = 15u,
    WF_FS_WORD_NORETURN = 17u,
};

// One bit for each keyword in front of a name but the qualifiers, and bit 0 for a token that is none of them.
static const uint8_t wf_fs_word_bit[64] __attribute__((aligned(64))) = {
    [WF_TOK_KW_VOID - 64u] = 1u,
    [WF_TOK_KW_CHAR - 64u] = 2u,
    [WF_TOK_KW_SHORT - 64u] = 3u,
    [WF_TOK_KW_INT - 64u] = 4u,
    [WF_TOK_KW_LONG - 64u] = 5u,
    [WF_TOK_KW_UNSIGNED - 64u] = 7u,
    [WF_TOK_KW_SIGNED - 64u] = 8u,
    [WF_TOK_KW_FLOAT - 64u] = 9u,
    [WF_TOK_KW_DOUBLE - 64u] = 10u,
    [WF_TOK_KW_BOOL - 64u] = 11u,
    [WF_TOK_KW_STATIC - 64u] = 12u,
    [WF_TOK_KW_EXTERN - 64u] = 13u,
    [WF_TOK_KW_INLINE - 64u] = 14u,
    [WF_TOK_KW_TYPEDEF - 64u] = 15u,
    [WF_TOK_KW_EXTENSION - 64u] = 16u,
    [WF_TOK_KW_NORETURN - 64u] = 17u,
};

// What the tokens in front of a name say.
typedef struct WfFsPhrase WfFsPhrase;
struct WfFsPhrase
{
    WfType type;
    uint32_t words; // wf_fs_word_bit's bits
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
    // The table has the kinds from 64 to 127 alone.
    const uint32_t tabled = _mm_cmpeq_epi8_mask(_mm_and_si128(k, _mm_set1_epi8((char)0xc0)), _mm_set1_epi8(0x40));
    const __m512i bit = _mm512_permutexvar_epi8(_mm512_castsi128_si512(k), _mm512_load_si512(wf_fs_word_bit));
    const __m512i each = _mm512_maskz_sllv_epi64((__mmask8)keywords, _mm512_set1_epi64(1), _mm512_cvtepu8_epi64(_mm512_castsi512_si128(bit)));
    WfFsPhrase r;
    r.words = (uint32_t)_mm512_reduce_add_epi64(each);
    // The type: a mix of keywords, or one typedef.
    const uint32_t mix = (r.words >> WF_FS_WORD_TYPE) & 0x7ffu;
    const uint32_t kind = wf_fs_type_of[mix];
    const uint32_t named_ty = wf_val_type(named_bind);
    r.named = names != 0u;
    r.typed = r.named || mix != 0u;
    const bool plain_name = wf_bind_sym_kind(named_bind) == WF_SYM_TYPEDEF && !wf_bind_typedef_is_aligned(named_bind) && !wf_ty_is_fn_type(named_ty) &&
                            named_ty != BUSTER_WF_TY_AUTO_MARK;
    const uint32_t mark = (wf_fs_type[kind] & BUSTER_WF_FS_MARK) != 0u ? BUSTER_WF_TYPE_MARK : 0u;
    WfType type = wf_type_make(r.named ? named_ty : wf_fs_type[kind] & BUSTER_WF_TY_MASK, r.named ? named_ex & BUSTER_WF_TYPE_CODE_MASK : mark);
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
    // Each keyword once, `long` apart. `inline inline` is C, and rare enough for the general reading.
    const uint32_t once = (uint32_t)__builtin_popcount(r.words) + ((r.words >> WF_FS_WORD_LONG2) & 1u);
    r.ok = (keywords & ~tabled) == 0u && (r.words & 1u) == 0u && once == (uint32_t)__builtin_popcount(keywords) && (declarator & (keywords | names)) == 0u &&
           in_place && (restricts & ~declarator) == 0u && (tags == 0u || tags << 1 == names) &&
           (r.named ? plain_name && mix == 0u && (names & (names - 1u)) == 0u : kind != 0u);
    return r;
}

// What a phrase has that needs the general reading: a pattern no tokens match.
static const WfPhraseMemo wf_fs_refused = {
    .around = UINT32_MAX,
    .around_mask = UINT32_MAX,
};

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
            const bool is_typedef = ((f.words >> WF_FS_WORD_TYPEDEF) & 1u) != 0u;
            const uint32_t storage = (f.words >> WF_FS_WORD_STORAGE) & 7u;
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
                const uint64_t link = wf_fs_linkage[storage] | (((f.words >> WF_FS_WORD_NORETURN) & 1u) != 0u ? BUSTER_WF_FUNC_NORETURN_BIT : 0u);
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
                     (f.words >> WF_FS_WORD_TYPEDEF) == 0u && f.type.word != BUSTER_WF_TY_VOID && (f.type.word & BUSTER_WF_TY_ARRAY) == 0u && !wf_ty_is_fn_type(f.type.word))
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
static inline __attribute__((always_inline)) const WfPhraseMemo* wf_fs_phrase(WfEngine* eng, uint64_t key, WfBind first_bind, uint16_t first_ex)
{
    WfPhraseMemo* const slot = &eng->phrase_memos[_mm_crc32_u64(first_bind, key) & (BUSTER_WF_PHRASE_MEMOS - 1u)];
    const WfPhraseMemo* f = slot;
    if (BUSTER_UNLIKELY(f->kinds != key || f->first_bind != first_bind || f->first_ex != first_ex))
    {
        f = wf_fs_learn_phrase(key, first_bind, first_ex, slot);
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
        eng->types->link_log[eng->link_log_count] = id | (vis << BUSTER_WF_LINK_LOG_VIS_SHIFT);
        eng->link_log_count += 1u;
        eng->types->ident_link[id] = (uint8_t)vis;
    }
    wf_fs_note_dirty(eng->bind_dirty_ids, &eng->bind_dirty_count, id, 1u);
    wf_fs_note_dirty(eng->ty_extra_dirty_ids, &eng->ty_extra_dirty_count, id, extra != 0u ? 1u : 0u);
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
// (wf_materialize_fn_proto_cold's) allocates a lazy_protos slot and advances lazy_tok_used. The caller checked wf_fs_room.
static inline __attribute__((always_inline)) void wf_fs_bind_params(WfEngine* eng, const WfPhraseMemo* f, uint32_t id, const uint8_t* kinds,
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
    eng->fn_proto_idx[id] = (uint16_t)(pidx & mask);
    WfBind bind = f->bind[none] | link;
    if (BUSTER_UNLIKELY(eng->has_half_float_typedef && wf_ty_hf_kind(eng, f->ty) != 0u))
    {
        bind |= UINT64_C(1) << 32;
    }
    wf_fs_bind_new(eng, id, bind, f->code, vis & f->fn_mask);
}

// How many more prototypes of up to 32 tokens the tables hold.
static inline __attribute__((always_inline)) uint32_t wf_fs_room(const WfEngine* eng)
{
    const uint32_t protos = eng->lazy_proto_cap > eng->lazy_proto_count + 1u ? eng->lazy_proto_cap - eng->lazy_proto_count - 1u : 0u;
    const uint32_t lists = eng->in_tile_lazy ? protos : (eng->lazy_tok_cap - eng->lazy_tok_used) / 32u;
    return protos < lists ? protos : lists;
}

// The number of a function's parameter tokens from ps on, up to its `)`. 32 or more if there are too many to keep, or a
// string or a brace among them, which wf_materialize_fn_proto_cold cannot read.
static inline __attribute__((always_inline)) uint32_t wf_fs_param_tokens(const WfTile* tile, const uint8_t* kinds, uint32_t ps)
{
    const __m256i params = _mm256_loadu_si256((const __m256i*)(const void*)(kinds + ps));
    const __m256i depths = _mm256_loadu_si256((const __m256i*)(const void*)(tile->paren_depth + ps));
    const __mmask32 close = _mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8(WF_TOK_RPAREN));
    const uint32_t np = (uint32_t)_tzcnt_u32((uint32_t)_mm256_mask_cmpeq_epi8_mask(close, depths, _mm256_setzero_si256()));
    const uint32_t odd = (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_LBRACE)) |
                         (uint32_t)_mm256_cmpeq_epi8_mask(params, _mm256_set1_epi8((char)WF_TOK_STR));
    return _bzhi_u32(odd, np) == 0u ? np : 64u;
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
            const uint32_t dim = n > 0 ? wf_array_dim(eng, n) : 0u;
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

// One span from the first parameter through the closing brace. Save up to 64 kinds
// and 32 values in two vector stores, within wf_inl_store_fits' 64-word pad.
// If the values need more space, leave both parts to their ordinary writers.
static inline bool wf_fs_store_span(WfEngine* eng, uint32_t ps, uint32_t span, uint32_t np, uint32_t* tok_off, uint32_t* data_off)
{
    const uint8_t* const k = eng->tile->kind + ps;
    const uint32_t* const d = eng->tile->data + ps;
    const __m512i vk = _mm512_loadu_si512(k);
    const uint64_t payload = wf_inl_span_mask(vk, span);
    const uint32_t count = (uint32_t)__builtin_popcountll(payload);
    const __m512i order = _mm512_load_si512(wf_iota64);
    const __m512i which = _mm512_maskz_compress_epi8(payload, order);
    const __m512i v0 = _mm512_maskz_loadu_epi32((__mmask16)payload, d);
    const __m512i v1 = _mm512_maskz_loadu_epi32((__mmask16)(payload >> 16), d + 16u);
    const __m512i v2 = _mm512_maskz_loadu_epi32((__mmask16)(payload >> 32), d + 32u);
    const __m512i v3 = _mm512_maskz_loadu_epi32((__mmask16)(payload >> 48), d + 48u);
    const __m512i bits = _mm512_or_si512(_mm512_or_si512(v0, v1), _mm512_or_si512(v2, v3));
    const bool fits = count <= 32u && _mm512_test_epi32_mask(bits, _mm512_set1_epi32(-65536)) == 0u;
    if (fits)
    {
        const uint32_t start = eng->inl_data_used;
        const uint32_t at = start + ((span + 3u) >> 2);
        uint8_t* const values = (uint8_t*)(eng->inl_data + at);
        _mm512_storeu_si512(eng->inl_data + start, vk);
        // Take bytes 0,1 of each dword into two vectors of 16-bit values.
        const __m512i low = _mm512_and_si512(order, _mm512_set1_epi8((char)0xfe));
        const __m512i pack = _mm512_add_epi8(low, order);
        const __m512i a = _mm512_permutex2var_epi8(v0, pack, v1);
        const __m512i b = _mm512_permutex2var_epi8(v2, pack, v3);
        // The compressed token numbers are word indices across a and b. Word
        // i needs the two byte indices 2*i and 2*i+1 in little-endian order.
        const __m512i word = _mm512_cvtepu8_epi16(_mm512_castsi512_si256(which));
        const __m512i base = _mm512_add_epi16(_mm512_slli_epi16(word, 9), _mm512_slli_epi16(word, 1));
        const __m512i pick = _mm512_add_epi16(base, _mm512_set1_epi16(256));
        _mm512_storeu_si512(values, _mm512_permutex2var_epi8(a, pick, b));
        *tok_off = start * 4u + np + 1u;
        *data_off = at;
        eng->inl_data_used = at + ((count + 1u) >> 1);
    }
    return fits;
}

// Stores a deferred `static inline` function body and binds its name. `(void)` inlines consume no lazy_protos slot.
// The others leave a reference to the parameter list in the tile, the definition or lazy_tok (#6506).
// Returns 1 if a lazy_protos slot was consumed.
static inline __attribute__((always_inline)) uint32_t wf_fs_store_inline(
    WfEngine* eng, const WfTile* tile, const uint8_t* kinds, const uint32_t* datas, uint32_t id, uint32_t ty,
    uint16_t code, uint64_t bind0, uint64_t bind1, uint16_t kept1, uint32_t ps, uint32_t np, uint32_t tail,
    uint32_t body, bool made_inline)
{
    const bool is_void = np == 1u && kinds[ps] == WF_TOK_KW_VOID;
    bool share = false;
    uint32_t data_off = 0u;
    uint32_t tok_off;
    uint8_t base_inl = made_inline ? BUSTER_WF_INL_ALWAYS : 0u;
    if (eng->in_tile_lazy)
    {
        tok_off = tail;
        data_off = tail;
        base_inl |= BUSTER_WF_INL_IN_TILE;
        eng->has_in_tile_lazy = true;
    }
    else
    {
        share = eng->lazy_static_fns && !is_void && np + 1u + body <= 64u &&
                wf_fs_store_span(eng, ps, np + 1u + body, np, &tok_off, &data_off);
        if (!share)
        {
            tok_off = wf_inl_store_body(eng, tile, tail, body, &data_off);
        }
        base_inl |= eng->lazy_static_fns ? BUSTER_WF_INL_DATA_PACKED : 0u;
    }
    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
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
            .inl_flags = base_inl,
            .emitted = false,
            .fenv_access = eng->pragma_fenv_access,
            .pack = eng->pragma_pack,
            .tags_known = wf_tags_known(eng),
            .protos_known = wf_protos_known(eng),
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
        else if (share)
        {
            off = eng->inl_def_count | BUSTER_WF_LAZY_IN_DEF_BIT;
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
            .inl_flags = BUSTER_WF_INL_PARAMS_LAZY | base_inl,
            .emitted = false,
            .fenv_access = eng->pragma_fenv_access,
            .pack = eng->pragma_pack,
            .tags_known = wf_tags_known(eng),
            .protos_known = wf_protos_known(eng),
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
    if (ok && (effect & ~(uint32_t)(WF_AMEMO_VIS | WF_AMEMO_INLINE | WF_AMEMO_NORETURN)) == 0u)
    {
        const WfPhraseMemo* const f = wf_fs_phrase(eng, key, first_bind, first_ex);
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
            next = !made_inline && link == 0u ? wf_fs_extern_object(eng, f, id, q, count, vis) : 0u;
        }
        else if (is_new && f->use == WF_PHRASE_FUNCTION && ((around ^ f->around) & f->around_mask) == 0u)
        {
            const uint32_t ps = q + f->params_at;
            const uint32_t np = wf_fs_param_tokens(tile, kinds, ps);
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
                        wf_fs_bind_params(eng, f, id, kinds, datas, ps, np, vis, link);
                        next = end + 1u;
                    }
                }
                else if (end < count && kinds[end] == WF_TOK_RBRACE && kinds[tail] == WF_TOK_LBRACE && (f->bind[0] & local) == local &&
                         vis == STV_DEFAULT && np != 0u && (!(np == 1u && kinds[ps] == WF_TOK_KW_VOID) || f->kept[1] == 0u || f->code == 0u) &&
                         end + 1u - tail < 4096u && !eng->emitting_deferred && !(eng->lazy_static_fns && eng->qfn_count != 0u) &&
                         eng->inl_defs != NULL && eng->inl_def_count < eng->inl_def_cap &&
                         (eng->in_tile_lazy || wf_inl_store_fits(eng, end + 1u - tail)) && wf_inline_list_can_wait(eng, ps, np))
                {
                    // All hits on this prefix will have the same result type.
                    wf_check_definition_result(eng, f->ty);
                    const uint64_t extra_link = (made_inline ? BUSTER_WF_FUNC_ALWAYS_INLINE_BIT : 0u) | link;
                    const uint64_t bind0 = f->bind[0] | extra_link;
                    const uint64_t bind1 = f->bind[1] | extra_link;
                    (void)wf_fs_store_inline(eng, tile, kinds, datas, id, f->ty, f->code, bind0, bind1, f->kept[1], ps, np, tail, end + 1u - tail,
                                             made_inline);
                    if (out_prefix != NULL && f->around_mask == 0u && name > p && name - p <= 32u)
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
                            .plen = (uint8_t)plen,
                            .made_inline = made_inline ? 1u : 0u,
                        };
                    }
                    next = end + 1u;
                }
            }
        }
    }
    return next;
}

// The only new bindings inside this loop are the inline names
// themselves, all fresh. A list of the same kinds and payloads has
// the same record-completeness and parameter-name checks.
static inline bool wf_fs_checked_list(const WfEngine* eng, uint32_t* slots, uint32_t ps, uint32_t n)
{
    const uint32_t* const d = eng->tile->data + ps;
    const uint8_t* const k = eng->tile->kind + ps;
    // Mix the first and last type of a list of named parameters.
    // Only the two masked comparisons below can prove a match.
    const uint32_t h = _mm_crc32_u32(_mm_crc32_u32(n, d[0]), d[n > 1u ? n - 2u : 0u]);
    const uint32_t slot = h & 127u;
    const uint32_t saved = slots[slot];
    const uint32_t p = saved >> 5;
    bool ok = false;
    if (n <= 16u && (saved & 31u) == n)
    {
        const __mmask16 m = (__mmask16)_bzhi_u32(65535u, n);
        const __m256i prev = _mm256_loadu_si256((const void*)(eng->tile->kind + p));
        const uint32_t kd = _mm256_mask_cmpneq_epi8_mask(m, _mm256_loadu_si256((const void*)k), prev);
        const __mmask16 payload = (__mmask16)wf_inl_span_mask(_mm512_loadu_si512(k), n);
        const uint32_t dd = _mm512_mask_cmpneq_epi32_mask(payload, _mm512_loadu_si512(d), _mm512_loadu_si512(eng->tile->data + p));
        ok = (kd | dd) == 0u;
    }
    if (!ok)
    {
        ok = wf_inline_list_can_wait(eng, ps, n);
        if (n <= 16u && ok)
        {
            _Static_assert(BUSTER_WF_TILE_MAX <= (UINT32_MAX >> 5), "a list position and a five-bit length");
            slots[slot] = (ps << 5) | n;
        }
    }
    return ok;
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
    if (BUSTER_UNLIKELY(eng->lazy_static_fns && eng->qfn_count != 0u))
    {
        keep_going = false;
    }
    else
    {
        uint32_t room = wf_fs_room(eng);
        uint32_t slots[128] = { 0 };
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
                    const uint32_t np = wf_fs_param_tokens(tile, kinds, ps);
                    const uint32_t tail = ps + np + 1u;
                    if (BUSTER_LIKELY(id != 0u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u && np < 32u &&
                                      kinds[tail] == WF_TOK_LBRACE && room != 0u && eng->inl_def_count < eng->inl_def_cap))
                    {
                        const uint32_t end = wf_next_close_top(tile, tail + 1u, count);
                        const uint32_t body = end + 1u - tail;
                        const bool is_void = np == 1u && kinds[ps] == WF_TOK_KW_VOID;
                        if (BUSTER_LIKELY(end < count && kinds[end] == WF_TOK_RBRACE && body < 4096u &&
                                          (in_tile || wf_inl_store_fits(eng, body)) &&
                                          np != 0u && (!is_void || c->kept1 == 0u || c->code == 0u) && wf_fs_checked_list(eng, slots, ps, np)))
                        {
                            room -= wf_fs_store_inline(eng, tile, kinds, datas, id, c->ty, c->code, c->bind[0], c->bind[1], c->kept1, ps, np, tail,
                                                       body, c->made_inline != 0u);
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

// Read a run of new struct and union definitions. With a matching
// forward typedef, one reservation and one tag binding serve both
// declarations. Reuse the checked tail of each 64-token block. Keep
// only bodies, in order, and publish each typedef before the next one.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_record_run(WfEngine* eng, uint32_t p, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const data = tile->data;
    const bool borrow = eng->in_tile_lazy;
    uint32_t next = 0u;
    uint32_t safe = 0u;
    while (p < limit && eng->struct_count + 1u < eng->struct_cap && eng->local_scope_depth == 0u)
    {
        const bool alias = kinds[p] == WF_TOK_KW_TYPEDEF;
        const uint32_t q = p + (uint32_t)alias;
        const uint8_t kind = kinds[q];
        if ((kind != WF_TOK_KW_STRUCT && kind != WF_TOK_KW_UNION) || kinds[q + 1u] != WF_TOK_IDENT)
        {
            break;
        }
        const uint32_t tid = data[q + 1u];
        const bool pair = alias && kinds[q + 2u] == WF_TOK_IDENT && kinds[q + 3u] == WF_TOK_SEMI &&
                          kinds[q + 4u] == kind && kinds[q + 5u] == WF_TOK_IDENT && data[q + 5u] == tid;
        const uint32_t open = q + (pair ? 6u : 2u);
        if (open + 1u >= limit || kinds[open] != WF_TOK_LBRACE || tile->brace_depth[open] != 1u ||
            tid == 0u || eng->tag_struct_id[tid] != 0u)
        {
            break;
        }
        const uint32_t body = open + 1u;
        const uint32_t close = wf_next_close_top(tile, body, limit);
        const uint32_t semi = close + 1u + (uint32_t)(alias && !pair);
        const uint32_t name = pair ? q + 2u : close + 1u;
        const uint32_t id = alias && semi < limit && kinds[name] == WF_TOK_IDENT ? data[name] : 0u;
        if (semi >= limit || kinds[close] != WF_TOK_RBRACE || kinds[semi] != WF_TOK_SEMI ||
            (alias && (id == 0u || eng->binds[id] != 0u || eng->ident_ty_extra[id] != 0u)))
        {
            break;
        }
        if (safe < close)
        {
            safe = wf_record_limit(tile, body > safe ? body : safe, close);
        }
        if (safe < close || (!borrow && close + 1u - body > eng->lazy_tok_cap - eng->lazy_tok_used))
        {
            break;
        }
        const uint32_t sid = wf_new_struct_sid(eng);
        wf_keep_record(eng, sid, body, close + 1u - body, 0u, 0u, kind == WF_TOK_KW_UNION, false);
        wf_set_tag_struct_id(eng, tid, wf_tag_pack_record(sid, kind == WF_TOK_KW_UNION));
        if (alias)
        {
            const uint32_t word = BUSTER_WF_TY_STRUCT | (sid << BUSTER_WF_TY_ID_SHIFT);
            wf_fs_bind_new(eng, id, wf_bind_sym(WF_SYM_TYPEDEF, word), 0u, 0u);
        }
        next = semi + 1u;
        p = next;
    }
    return next;
}

// Build the eight function bindings and return the mask of the contiguous
// prefix that was fresh. Each type is a scalar, a record or one pointer to
// either. An already visible typedef is the only name any result can read.
static inline __attribute__((always_inline)) uint32_t wf_fs_bind_columns(WfEngine* eng, uint32_t n, __m512i ty, __m512i codes,
                                                                         __m512i ids, uint32_t local, uint32_t omit)
{
    const __m512i upper = _mm512_mask_blend_epi64((__mmask8)local,
                                                  _mm512_set1_epi64((long long)wf_fs_linkage[0]),
                                                  _mm512_set1_epi64((long long)wf_fs_linkage[WF_FS_SS]));
    const __m512i lower = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(_mm512_slli_epi32(ty, 8)));
    // As in wf_bind_func, only a fully bound (void) function needs
    // the narrow result bit here. The other results await a signature.
    const uint32_t narrow = omit & ~_mm512_test_epi32_mask(ty, _mm512_set1_epi32((int)~(BUSTER_WF_TY_UNSIGNED | 1u)));
    const __m512i full = _mm512_set1_epi64((long long)wf_bind_func(0u, 0u, true, 0u));
    const __m512i ordinary = _mm512_set1_epi64(WF_SYM_FUNC);
    const __m512i small = _mm512_set1_epi64((long long)wf_bind_func(0u, 0u, false, 0u));
    const __m512i flags = _mm512_mask_blend_epi64((__mmask8)omit, full, _mm512_mask_blend_epi64((__mmask8)narrow, ordinary, small));
    // Publish in order. A repeated name in this block must see the earlier binding.
    WfBind bindings[8];
    uint32_t code[16], name[16];
    _mm512_storeu_si512(bindings, _mm512_or_si512(upper, _mm512_or_si512(lower, flags)));
    _mm512_storeu_si512(code, codes);
    _mm512_storeu_si512(name, ids);
    uint32_t pi = eng->lazy_proto_count + 1u;
    uint32_t active = 0u;
    for (uint32_t i = 0u; i < n; ++i)
    {
        const uint32_t id = name[i];
        if (eng->binds[id] != 0u || eng->ident_ty_extra[id] != 0u)
        {
            break;
        }
        const uint32_t keep = ((omit >> i) & 1u) ^ 1u;
        eng->fn_proto_idx[id] = (uint16_t)(pi & (0u - keep));
        pi += keep;
        eng->binds[id] = bindings[i];
        if (BUSTER_UNLIKELY(code[i] != 0u))
        {
            wf_fs_note_dirty(eng->ty_extra_dirty_ids, &eng->ty_extra_dirty_count, id, 1u);
            eng->ident_ty_extra[id] = (uint16_t)code[i];
        }
        active += 1u;
    }
    const uint32_t sent = (1u << active) - 1u;
    // At 4097 the next unit will clear the entire table.
    const uint32_t before = eng->bind_dirty_count;
    if (before <= 4096u)
    {
        if (before + active <= 4096u)
        {
            _mm512_mask_storeu_epi32(eng->bind_dirty_ids + before, (__mmask16)sent, ids);
        }
        eng->bind_dirty_count = before + active > 4096u ? 4097u : before + active;
    }
    return sent;
}

_Static_assert(sizeof(WfLazyProto) == 16u && offsetof(WfLazyProto, tok_off) == 0u && offsetof(WfLazyProto, tok_len) == 4u &&
               offsetof(WfLazyProto, ret_type) == 8u && offsetof(WfLazyProto, name_id) == 12u, "wf_fs_save_columns interleaves four words");

// Zip offsets with lengths and types with names. Each set bit in keep
// selects all four words of a prototype. The caller reserved eight slots.
static inline __attribute__((always_inline)) void wf_fs_save_columns(WfEngine* eng, uint32_t keep, __m512i offsets,
                                                                     __m512i lens, __m512i ty, __m512i ids)
{
    const uint32_t first = eng->lazy_proto_count + 1u;
    const __m512i zip = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
    const __m512i loc = _mm512_permutex2var_epi32(offsets, zip, lens);
    const __m512i decl = _mm512_permutex2var_epi32(ty, zip, ids);
    const __m512i low = _mm512_permutex2var_epi64(loc, _mm512_setr_epi64(0, 8, 1, 9, 2, 10, 3, 11), decl);
    const uint32_t save = _pdep_u32(keep, 0x11111111u) * 15u;
    _mm512_storeu_si512(eng->lazy_protos + first, _mm512_maskz_compress_epi32((__mmask16)save, low));
    if ((save >> 16) != 0u)
    {
        const __m512i high = _mm512_permutex2var_epi64(loc, _mm512_setr_epi64(4, 12, 5, 13, 6, 14, 7, 15), decl);
        const uint32_t at = first + (uint32_t)__builtin_popcount(keep & 15u);
        _mm512_storeu_si512(eng->lazy_protos + at, _mm512_maskz_compress_epi32((__mmask16)(save >> 16), high));
    }
}

// One block of parentheses, terminators and exceptions for a group of
// declarations. Every ')' at depth zero must immediately precede the
// declaration's ';'. Leave the first unrecognized declaration untouched.
BUSTER_WF_WARM_FE
static uint32_t wf_fs_proto_blocks(WfEngine* eng, uint32_t p, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const k = tile->kind;
    const uint32_t* const data = tile->data;
    // Two prototypes need at least ten tokens. Eight slots also
    // guarantee space for a 64-token copy when the tile will roll.
    uint32_t room = wf_fs_room(eng);
    while (p + 9u < limit && room >= 8u)
    {
        uint64_t ends;
        memcpy(&ends, (const uint8_t*)tile->top_end_mask + (p >> 3), sizeof(ends));
        ends >>= p & 7u;
        const __m512i vk = _mm512_loadu_si512(k + p);
        const __m512i depth = _mm512_loadu_si512(tile->paren_depth + p);
        const uint64_t parens = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RPAREN));
        // The group needs at least two declarations ending in ');'.
        // Check the existing boundary bits before preparing the columns.
        if (__builtin_popcountll(ends & (parens << 1)) < 2)
        {
            break;
        }
        const uint64_t closes = _mm512_mask_cmpeq_epi8_mask(parens, depth, _mm512_setzero_si512());
        const uint64_t opens = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LPAREN));
        const uint64_t names = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_IDENT));
        const uint64_t statics = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_KW_STATIC));
        const uint64_t storage = statics | _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_KW_EXTERN));
        const uint64_t stars = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_STAR));
        const uint64_t tabled = _mm512_cmpeq_epi8_mask(_mm512_and_si512(vk, _mm512_set1_epi8((char)0xc0)), _mm512_set1_epi8(0x40));
        const __m512i table = _mm512_permutexvar_epi8(vk, _mm512_load_si512(wf_param_primitives));
        const uint64_t bases = names | (tabled & ~_mm512_cmpeq_epi8_mask(table, _mm512_setzero_si512()));
        // Match [static|extern] type [*] name ( at each start. The
        // parentheses index supplies each list's end, even with nested
        // declarators. Strings and braces still need the ordinary path.
        const uint64_t heads = names & (opens >> 1);
        const uint64_t plain = bases & ((heads >> 1) | ((heads >> 2) & (stars >> 1)));
        const uint64_t begins = (ends << 1) | 1u;
        const uint64_t semis = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_SEMI));
        const uint64_t bad = (ends & ~semis) | (ends ^ (closes << 1)) | (begins & ~(plain | (storage & (plain >> 1)))) |
                             _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_STR)) |
                             _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LBRACE));
        ends &= (bad & (0u - bad)) - 1u;
        ends = p + 64u <= limit ? ends : _bzhi_u64(ends, limit - p);
        ends = _pdep_u64(0xffu, ends); // at most eight bindings
        const uint32_t n = (uint32_t)__builtin_popcountll(ends);
        if (n < 2u)
        {
            break;
        }
        // Compact one lane per declaration. Check lengths and resolve
        // all the result types before publishing any of their names.
        const uint64_t starts = _bzhi_u64(begins, 63u - (uint32_t)_lzcnt_u64(ends));
        const uint64_t types = (starts & ~storage) | ((starts & storage) << 1);
        const uint64_t name_pos = ((types << 1) & ~stars) | ((types << 2) & (stars << 1));
        const uint64_t param_pos = name_pos << 2;
        const uint32_t live = (1u << n) - 1u;
        const uint32_t named = (uint32_t)_pext_u64(names, types);
        const uint32_t ptrs = (uint32_t)_pext_u64(stars >> 1, types);
        const uint32_t local = (uint32_t)_pext_u64(statics, starts);
        const __m512i zero = _mm512_setzero_si512();
        const __m512i order = _mm512_load_si512(wf_iota64);
        const __m512i picks = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_maskz_compress_epi8(name_pos, order)));
        const __m512i last = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_maskz_compress_epi8(ends, order)));
        const __m512i lens = _mm512_sub_epi32(_mm512_sub_epi32(last, picks), _mm512_set1_epi32(3));
        if ((_mm512_test_epi32_mask(lens, _mm512_set1_epi32(-32)) & live) != 0u)
        {
            break;
        }
        __m512i base = zero;
        __m512i codes = zero;
        uint32_t records = 0u;
        if (named != 0u)
        {
            const __m512i pos = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_maskz_compress_epi8(types, order)));
            const __m512i keys = _mm512_mask_i32gather_epi32(zero, (__mmask16)named, pos, data + p, 4);
            if (wf_named_columns(eng, keys, named, &base, &codes, &records) != 0u)
            {
                break;
            }
        }
        const __m512i tags = _mm512_maskz_compress_epi8(types, table);
        const __m512i raw = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(tags));
        const uint32_t voids = _mm512_cmpeq_epi32_mask(raw, _mm512_set1_epi32(255)) & ~named;
        const __m512i t = _mm512_mask_mov_epi32(base, (__mmask16)(live & ~named), _mm512_sub_epi32(raw, _mm512_set1_epi32(1)));
        const __m512i ty = wf_param_pointers(_mm512_mask_set1_epi32(t, (__mmask16)voids, BUSTER_WF_TY_VOID), ptrs, voids);
        const uint32_t special = (records | _mm512_test_epi32_mask(t, _mm512_set1_epi32(BUSTER_WF_TY_FLOAT))) & ~ptrs & ~voids;
        const uint64_t no_args = (ends >> 2) & param_pos & _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_KW_VOID));
        const uint32_t omit = (uint32_t)_pext_u64(no_args, param_pos) & ~special;
        const __m512i ids = _mm512_mask_i32gather_epi32(zero, (__mmask16)live, picks, data + p, 4);
        const uint32_t sent = wf_fs_bind_columns(eng, n, ty, codes, ids, local, omit);
        if (sent == 0u)
        {
            break;
        }
        const uint64_t accepted = sent == live ? ends : _pdep_u64(sent, ends);
        const uint32_t start = 64u - (uint32_t)_lzcnt_u64(accepted);
        __m512i offsets;
        if (eng->in_tile_lazy)
        {
            offsets = _mm512_add_epi32(picks, _mm512_set1_epi32((int)((p + 2u) | BUSTER_WF_LAZY_IN_TILE_BIT)));
            eng->has_in_tile_lazy = true;
        }
        else
        {
            // Subtracting the starts from the closing parentheses
            // selects all parameter tokens at once. Omit a plain (void)
            // and stop at the first uncommitted declaration.
            const uint64_t lists = ((ends >> 1) - param_pos) & ~_pdep_u64(omit, param_pos);
            const uint64_t take = _bzhi_u64(lists, start);
            const uint32_t off = eng->lazy_tok_used;
            const __m512i rank = _mm512_maskz_compress_epi8(param_pos, wf_token_ranks(take));
            offsets = _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(rank)), _mm512_set1_epi32((int)off));
            _mm512_storeu_si512(eng->lazy_tok_k + off, _mm512_maskz_compress_epi8(take, vk));
            eng->lazy_tok_used += wf_compress_words(eng->lazy_tok_d + off, data + p, take);
        }
        const uint32_t keep = sent & ~omit;
        wf_fs_save_columns(eng, keep, offsets, lens, ty, ids);
        const uint32_t stored = (uint32_t)__builtin_popcount(keep);
        eng->lazy_proto_count += stored;
        room -= stored;
        p += start;
        if (sent != live)
        {
            break;
        }
    }
    return p;
}

// A run of pointer typedefs shares its return type and declarator.
// The prefix cannot contain any names. Compare all its kinds on each
// repetition, then bind fresh names in order with the usual interner.
// The parameters can depend on any earlier typedef in the run.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_fs_alias_run(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t open)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const __m128i prefix = _mm_loadu_si128((const void*)(kinds + p));
    const uint32_t parens = WF_TOK_LPAREN | (WF_TOK_STAR << 8) | (WF_TOK_IDENT << 16) | (WF_TOK_RPAREN << 24);
    uint32_t around;
    memcpy(&around, kinds + p + open, sizeof(around));
    uint32_t next = 0u;
    if (around == parens && kinds[p + open + 4u] == WF_TOK_LPAREN)
    {
        const WfFsPhrase f = wf_fs_read_phrase((uint64_t)_mm_cvtsi128_si64(prefix), open, 0u, 0u);
        if (f.ok && !f.named && (f.words >> WF_FS_WORD_STORAGE) == (1u << (WF_FS_WORD_TYPEDEF - WF_FS_WORD_STORAGE)))
        {
            const uint32_t span = open + 5u;
            const uint32_t cover = (1u << span) - 1u;
            do
            {
                const uint32_t id = tile->data[p + open + 2u];
                const uint32_t ps = p + span;
                uint64_t ends;
                memcpy(&ends, (const uint8_t*)tile->top_end_mask + (p >> 3), sizeof(ends));
                const uint32_t end = p + (uint32_t)_tzcnt_u64(ends >> (p & 7u));
                if (end <= ps || end >= limit || kinds[end] != WF_TOK_SEMI || kinds[end - 1u] != WF_TOK_RPAREN ||
                    id == 0u || eng->binds[id] != 0u || eng->ident_ty_extra[id] != 0u)
                {
                    break;
                }
                uint32_t words[16];
                const uint32_t np = wf_fnptr_columns(eng, ps, end - ps - 1u, words);
                if (np == 0u)
                {
                    break;
                }
                const uint32_t ptr = wf_ty_fnptr_from_params_cold(eng, f.type.word, words, np, false, false);
                const WfType fn = wf_type_function_of(eng, f.type, ptr);
                const WfType alias = wf_type_pointer_to(eng, fn);
                wf_fs_bind_new(eng, id, wf_bind_typedef(eng, alias, 0u), alias.code, 0u);
                next = end + 1u;
                p = next;
            }
            while (p < limit && !eng->failed && (_mm_cmpeq_epi8_mask(prefix, _mm_loadu_si128((const void*)(kinds + p))) & cover) == cover);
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
        if (BUSTER_LIKELY(ends != 0u && kinds[end] == WF_TOK_SEMI))
        {
            // The first `(`, or the `;` that ends a typedef.
            const __m128i k = _mm_loadu_si128((const __m128i*)(const void*)(kinds + b));
            const uint32_t lp = (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_LPAREN));
            const uint64_t stops = (uint64_t)(lp & 0xffu) | (UINT64_C(1) << ((end - b) & 63u));
            const uint32_t names = (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_IDENT));
            const uint32_t open = (uint32_t)_tzcnt_u64(stops);
            if (BUSTER_LIKELY(open < 8u && names != 0u))
            {
                const uint64_t key = (uint64_t)_mm_cvtsi128_si64(k);
                const uint32_t first = datas[b + (uint32_t)_tzcnt_u32(names)];
                const WfPhraseMemo* const f = wf_fs_phrase(eng, _bzhi_u64(key, 8u * open + 8u), eng->binds[first], eng->ident_ty_extra[first]);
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
                        const uint32_t close = wf_fs_param_tokens(tile, kinds, ps);
                        const uint32_t tail = ps + close + 1u;
                        const uint32_t tail_len = end - tail;
                        // `noreturn` in a list behind it goes the longer way, too.
                        if (BUSTER_LIKELY((close | tail_len) < 32u && wf_fs_room(eng) != 0u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u &&
                                          (tail_len == 0u || wf_fs_tail_effect(eng, kinds, datas, tail, end, count) == 0u)))
                        {
                            wf_fs_bind_params(eng, f, id, kinds, datas, ps, close, vis, 0u);
                            next = end + 1u;
                            if (BUSTER_UNLIKELY((tail_len | f->around_mask | file_vis) == 0u && __builtin_popcountll(ends) >= 4 &&
                                                kinds[end + 1u] != WF_TOK_KW_TYPEDEF && kinds[end + 1u] != WF_TOK_KW_ATTRIBUTE))
                            {
                                next = wf_fs_proto_blocks(eng, next, limit);
                            }
                        }
                    }
                    else if (BUSTER_LIKELY(eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u))
                    {
                        wf_fs_bind_new(eng, id, f->bind[0], f->code, 0u);
                        next = end + 1u;
                    }
                }
            }
        }
        if (BUSTER_UNLIKELY(next == 0u))
        {
            // Try runs of records and function pointer typedefs. Objects,
            // inline functions and attribute lists use wf_fs_listed_decl.
            const __m128i k8 = _mm_loadl_epi64((const __m128i*)(const void*)(kinds + p));
            const uint32_t listed = _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_EXTERN)) |
                                    _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_INLINE)) |
                                    _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8((char)WF_TOK_KW_ATTRIBUTE)) |
                                    (kinds[p] == WF_TOK_KW_STRUCT && kinds[p + 2u] == WF_TOK_STAR ? 1u : 0u);
            const uint32_t lps = _mm_cmpeq_epi8_mask(k8, _mm_set1_epi8(WF_TOK_LPAREN));
            const bool alias = kinds[p] == WF_TOK_KW_TYPEDEF;
            const uint32_t q = p + (uint32_t)alias;
            const uint8_t tag = kinds[q];
            // Only a definition or its forward typedef can start a run.
            // In the latter case the opening brace follows "T; struct S".
            if ((tag == WF_TOK_KW_STRUCT || tag == WF_TOK_KW_UNION) &&
                (kinds[q + 2u] == WF_TOK_LBRACE || (alias && kinds[q + 6u] == WF_TOK_LBRACE)))
            {
                next = wf_fs_record_run(eng, p, limit);
            }
            else if (alias && (lps & 0xffu) != 0u)
            {
                next = wf_fs_alias_run(eng, p, limit, (uint32_t)_tzcnt_u32(lps));
            }
            if (next == 0u && (listed & 0xffu) != 0u && !alias)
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
            }
        }
    }
    while (next != 0u && next < limit);
    return next != 0u ? next : p;
}

// A run of static definitions with pending prototypes (#6506). Column
// zero holds the result and function name. Capture the parameter words
// while their typedefs are visible. Only a use builds a call signature.
// wf_flush_queued_fns moves the words to the deferred definition or
// lowers the body. A type row, a new tag or a parameter adjustment still
// needs wf_parse_fn_params_cold.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_fs_queue_run(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    while (p < limit && kinds[p] == WF_TOK_KW_STATIC &&
           eng->qfn_count < BUSTER_WF_MAX_QFN && eng->qfn_pused + BUSTER_WF_MAX_PARAMS <= BUSTER_WF_MAX_QFN_PARAMS)
    {
        const uint32_t first = p + 1u;
        const __m256i k = _mm256_loadu_si256((const void*)(kinds + first));
        const uint32_t n = _tzcnt_u32(_mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8(WF_TOK_RPAREN)));
        const uint32_t body = first + n + 1u;
        if (n < 5u || n > 31u || body >= limit || kinds[body] != WF_TOK_LBRACE)
        {
            break;
        }
        WfParamColumns c;
        const uint32_t np = wf_param_columns(eng, first, n, true, &c);
        if (np == 0u)
        {
            break;
        }
        const uint32_t ty = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(c.types));
        const uint32_t named = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(c.idents));
        const uint32_t id = named & BUSTER_WF_PARAM_ID_MASK;
        const uint32_t pi = eng->fn_proto_idx[id];
        if (pi == 0u || eng->ident_sym_idx[id] != 0u || eng->ident_ty_extra[id] != (named >> BUSTER_WF_PARAM_CODE_SHIFT) ||
            eng->binds[id] != (wf_bind_func(ty, 0u, true, 0u) | BUSTER_WF_FUNC_STATIC_BIT) ||
            eng->lazy_protos[pi].tok_len == 0u || (eng->lazy_protos[pi].tok_off & BUSTER_WF_LAZY_IN_DEF_BIT) != 0u ||
            eng->lazy_protos[pi].ret_type != ty)
        {
            break;
        }
        // Keep the old prototype until the ordinary redeclaration test proves that
        // the lists agree. Anything requiring a composite type goes to wf_lower_tile.
        const uint32_t ps = first + _tzcnt_u32(_mm256_cmpeq_epi8_mask(k, _mm256_set1_epi8(WF_TOK_LPAREN))) + 1u;
        if (wf_params_read_alike(eng, pi, ps, body - ps - 1u) != WF_ALIKE)
        {
            break;
        }
        WfFnParamRes pr;
        wf_classify_columns(&c, np, ty, true, &pr);
        if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
        {
            wf_check_definition_result(eng, ty);
            (void)wf_ret_struct_needs_full(eng, ty);
        }
        const uint32_t at = eng->qfn_pused;
        const uint32_t end = wf_next_close_top(tile, body + 1u, count);
        const __mmask16 params = (__mmask16)(c.live >> 1);
        _mm512_mask_storeu_epi32(eng->qfn_pids + at, params, _mm512_alignr_epi32(c.idents, c.idents, 1));
        _mm512_mask_storeu_epi32(eng->qfn_ptys + at, params, _mm512_alignr_epi32(c.types, c.types, 1));
        if (c.records != 0u)
        {
            wf_check_definition_params(eng, eng->qfn_ptys + at, np);
        }
        eng->lazy_protos[pi].tok_off = at | BUSTER_WF_LAZY_QUEUE;
        eng->lazy_protos[pi].tok_len = np | (pr.p64_mask << BUSTER_WF_LAZY_P64_SHIFT) |
                                       (pr.has_special || pr.record_sig ? BUSTER_WF_LAZY_SIG_BIT : 0u);
        eng->qfn_pused += np;
        eng->qfn[eng->qfn_count++] = (WfFnJob){
            .name_id = id,
            .ret_ty = ty,
            .fn_flags = (np << 2) | (pr.has_special ? 2u : 0u) | 1u,
            .body_start = body,
            .body_end = end,
            .p_off = at,
            .nparams = (uint8_t)np,
            .tags_known = wf_tags_known(eng),
            .protos_known = wf_protos_known(eng),
        };
        p = end < count ? end + 1u : count;
    }
    return p;
}
