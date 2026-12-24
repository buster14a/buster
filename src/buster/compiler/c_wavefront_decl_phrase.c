// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// File-scope prototypes, simple typedefs, `extern` objects and inline functions, and the plain members of structs and
// unions, read from their token kinds (#5928).
// Included by c_wavefront_lower.c.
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
};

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
        const uint32_t end = wf_find_rparen_depth(tile->rparen_mask, pdepths, q + 2u, count, pdepths[q + 1u]);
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
    const uint32_t data_hi = _mm512_mask_cmpneq_epi32_mask((__mmask16)(e->data_mask >> 16),
                                                           _mm512_loadu_si512((const void*)(datas + q + 16u)),
                                                           _mm512_load_si512(e->data + 16u));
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
BUSTER_WF_WARM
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
            if (f.ok && is_call && !is_typedef)
            {
                // `(void)` binds the finished prototype unless the return type needs a signature. Any other parameters
                // wait for wf_materialize_fn_proto_cold.
                const bool special = wf_ty_is_float(f.type.word) || wf_ty_is_bool(f.type.word) || wf_ty_is_i128(f.type.word) || wf_ty_is_ldouble(f.type.word) ||
                                     ((f.type.word & BUSTER_WF_TY_STRUCT) != 0u && (f.type.word & BUSTER_WF_TY_PTR_MASK) == 0u);
                e->bind[0] = wf_bind_func(f.type.word, 0u, true, 0u) | wf_fs_linkage[storage];
                e->bind[1] = special ? e->bind[0] : (wf_bind_func(f.type.word, 0u, false, 0u) | wf_fs_linkage[storage]);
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
            else if (f.ok && before && last == WF_TOK_SEMI && (f.words >> WF_FS_WORD_STORAGE) == 0u)
            {
                e->use = WF_PHRASE_MEMBER;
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

// Reads the member that starts at p if it is a plain one: alone in its declaration, with a type that has its own word's
// alignment, and without attributes. Most of a header's are.
BUSTER_WF_WARM
static bool wf_fs_member(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit, WfFsMember* out)
{
    const __m128i k = _mm_loadl_epi64((const void*)(kinds + p));
    const uint32_t names = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_IDENT));
    const uint32_t stop = _tzcnt_u32(_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_SEMI)));
    const uint32_t name = (1u << (stop & 31u)) >> 1;
    bool ok = stop < 8u && (names & name & ~1u) != 0u && p + stop < limit;
    if (ok)
    {
        const uint32_t before = names & (name - 1u);
        const uint32_t stars = _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_STAR));
        const uint32_t tag = (_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_STRUCT)) | _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_UNION))) & 1u;
        WfType type;
        if (before != 0u)
        {
            // `T name;`, `T* name;` or `struct T* name;`: the type is what the name says, and a pointer to it for each star. A
            // tag that has no struct yet declares one.
            const uint32_t id = datas[p + _tzcnt_u32(before)];
            const WfBind bind = eng->binds[id];
            const uint32_t sid = eng->tag_struct_id[id] & 0x1fffu;
            const uint32_t word = wf_val_type(bind);
            type = tag != 0u ? wf_type_make(BUSTER_WF_TY_STRUCT | (sid << BUSTER_WF_TY_ID_SHIFT), 0u) :
                               wf_type_make(word, eng->ident_ty_extra[id] & BUSTER_WF_TYPE_CODE_MASK);
            ok = (tag != 0u ? sid != 0u : wf_bind_sym_kind(bind) == WF_SYM_TYPEDEF && !wf_bind_typedef_is_aligned(bind) && !wf_ty_is_fn_type(word) && word != BUSTER_WF_TY_AUTO_MARK) &&
                 before == 1u << tag && (stars | before | tag) == name - 1u &&
                 ((type.code & BUSTER_WF_TYPE_ROW) == 0u || (stars == 0u && wf_type_kind(eng, type) == WF_ROW_ENUM));
            for (uint32_t left = stars; ok && left != 0u; left &= left - 1u)
            {
                ok = !wf_type_pointer_is_cold(type);
                type = wf_type_make(wf_ty_ptr(type.word, 0u), wf_type_code_pointer(type.code));
            }
        }
        else
        {
            const WfPhraseMemo* const f = wf_fs_phrase(eng, _bzhi_u64((uint64_t)_mm_cvtsi128_si64(k), 8u * stop + 8u), 0u, 0u);
            type = wf_type_make(f->ty, f->code);
            ok = f->use == WF_PHRASE_MEMBER;
        }
        const bool pointer = (type.word & BUSTER_WF_TY_PTR_MASK) != 0u;
        ok = ok && (type.word & BUSTER_WF_TY_ARRAY) == 0u && (pointer || (type.word & BUSTER_WF_TY_VOID) == 0u);
        const uint32_t align = pointer || !ok ? 8u : wf_type_align(eng, type.word);
        const uint32_t size = pointer || !ok ? 8u : wf_type_byte_size_fast(eng, type.word);
        // One without a size is empty or incomplete.
        ok = ok && size != 0u;
        *out = (WfFsMember){
            .type = type,
            .size = size,
            .align = align,
            .name = datas[p + stop - 1u],
            .next = p + stop + 1u,
        };
    }
    return ok;
}

// Reads the attribute lists from q up to end, a function's `;`, and remembers whether they are to be ignored.
BUSTER_WF_COLD
static void wf_fs_learn_tail_cold(WfEngine* eng, uint32_t q, uint32_t end, uint32_t count, WfAttrMemo* e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t len = end - q;
    bool ok = true;
    uint32_t at = q;
    while (ok && at < end)
    {
        const WfAttrMemo* const m = kinds[at] == WF_TOK_KW_ATTRIBUTE ? wf_attr_memo(eng, kinds, datas, at, count) : NULL;
        ok = m != NULL && m->effect == 0u;
        at += ok ? m->len : 0u;
    }
    wf_attr_memo_keep(eng, q, len, ok && at == end ? 0u : WF_AMEMO_REFUSE, e);
}

// Whether the 1 to 31 tokens from q to end, a function's `;`, are attribute lists to ignore. Queued bodies come first, as
// in wf_lower_tile: they don't know the function's name.
static inline __attribute__((always_inline)) bool wf_fs_tail_ignored(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t q,
                                                                      uint32_t end, uint32_t count)
{
    static const uint32_t turns[16] __attribute__((aligned(64))) = { 0u, 5u, 10u, 15u, 20u, 25u, 30u, 3u, 8u, 13u, 18u, 23u, 28u, 1u, 6u, 11u };
    bool result = false;
    // `__asm__` renames the function.
    if (kinds[q] == WF_TOK_KW_ATTRIBUTE && eng->qfn_count == 0u)
    {
        const uint32_t len = end - q;
        const __m256i k = _mm256_maskz_loadu_epi8(_bzhi_u32(~UINT32_C(0), len), (const void*)(kinds + q));
        const __mmask32 valued = _mm256_cmplt_epu8_mask(_mm256_sub_epi8(k, _mm256_set1_epi8((char)WF_TOK_IDENT)),
                                                        _mm256_set1_epi8((char)(WF_TOK_SPELL - WF_TOK_IDENT + 1u)));
        const __m512i lo = _mm512_maskz_loadu_epi32((__mmask16)valued, (const void*)(datas + q));
        const __m512i hi = _mm512_maskz_loadu_epi32((__mmask16)(valued >> 16), (const void*)(datas + q + 16u));
        // The slot comes from the length and every value, each turned by its place.
        const __m512i turned = _mm512_rolv_epi32(_mm512_xor_si512(lo, _mm512_rol_epi32(hi, 17)), _mm512_load_si512(turns));
        const uint32_t sum = (uint32_t)_mm512_reduce_add_epi32(turned);
        WfAttrMemo* const e = &eng->tail_memos[_mm_crc32_u32(len, sum) & (BUSTER_WF_TAIL_MEMOS - 1u)];
        const uint32_t diff = (uint32_t)_mm256_cmpneq_epi8_mask(k, _mm256_load_si256((const __m256i*)e->kind)) |
                              (uint32_t)_mm512_cmpneq_epi32_mask(lo, _mm512_load_si512(e->data)) |
                              (uint32_t)_mm512_cmpneq_epi32_mask(hi, _mm512_load_si512(e->data + 16u));
        if (BUSTER_UNLIKELY(diff != 0u || !wf_attr_memo_holds(eng, e)))
        {
            wf_fs_learn_tail_cold(eng, q, end, count, e);
        }
        result = e->effect == 0u;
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

// Binds the function or typedef id, whose np parameter tokens stand at ps. The parameters are kept for every one; only a
// name that waits for them, wf_materialize_fn_proto_cold's, points there. The caller checked wf_fs_room.
static inline __attribute__((always_inline)) void wf_fs_bind_params(WfEngine* eng, const WfPhraseMemo* f, uint32_t id, const uint8_t* kinds,
                                                                     const uint32_t* datas, uint32_t ps, uint32_t np, uint32_t vis, uint64_t link)
{
    uint16_t two;
    memcpy(&two, kinds + ps, sizeof(two));
    const uint32_t none = two == (WF_TOK_KW_VOID | ((uint32_t)WF_TOK_RPAREN << 8)) ? 1u : 0u;
    const uint32_t pidx = eng->lazy_proto_count + 1u;
    const uint32_t off = eng->lazy_tok_used;
    _mm512_storeu_si512((void*)(eng->lazy_tok_k + off), _mm512_loadu_si512((const void*)(kinds + ps)));
    _mm512_storeu_si512((void*)(eng->lazy_tok_d + off), _mm512_loadu_si512((const void*)(datas + ps)));
    _mm512_storeu_si512((void*)(eng->lazy_tok_d + off + 16u), _mm512_loadu_si512((const void*)(datas + ps + 16u)));
    eng->lazy_protos[pidx] = (WfLazyProto){
        .tok_off = off,
        .tok_len = np,
        .ret_type = f->ty,
        .name_id = id,
    };
    eng->lazy_tok_used = off + np;
    eng->lazy_proto_count = pidx;
    eng->fn_proto_idx[id] = (uint16_t)(pidx & f->kept[none]);
    wf_fs_bind_new(eng, id, f->bind[none] | link, f->code, vis & f->fn_mask);
}

// How many more prototypes of up to 64 tokens the tables hold.
static inline __attribute__((always_inline)) uint32_t wf_fs_room(const WfEngine* eng)
{
    const uint32_t protos = eng->lazy_proto_cap > eng->lazy_proto_count + 1u ? eng->lazy_proto_cap - eng->lazy_proto_count - 1u : 0u;
    const uint32_t lists = (eng->lazy_tok_cap - eng->lazy_tok_used) / 64u;
    return protos < lists ? protos : lists;
}

// The number of a function's parameter tokens from ps on, up to its `)`. 32 or more if there are too many to keep, or a
// string or a brace among them, which wf_materialize_fn_proto_cold cannot read.
static inline __attribute__((always_inline)) uint32_t wf_fs_param_tokens(const WfTile* tile, const uint8_t* kinds, uint32_t ps)
{
    uint64_t closes;
    memcpy(&closes, (const uint8_t*)tile->rparen_p0_mask + (ps >> 3), sizeof(closes));
    const uint32_t np = (uint32_t)_tzcnt_u64(closes >> (ps & 7u));
    const __m512i params = _mm512_loadu_si512((const void*)(kinds + ps));
    const uint64_t odd = _mm512_cmpeq_epi8_mask(params, _mm512_set1_epi8((char)WF_TOK_LBRACE)) |
                         _mm512_cmpeq_epi8_mask(params, _mm512_set1_epi8((char)WF_TOK_STR));
    return _bzhi_u64(odd, np) == 0u ? np : 64u;
}

// Binds id, whose phrase f ends at q, to an `extern` object of f's type or an array of it. Returns the token after the
// declaration, or 0 to leave it to wf_lower_tile.
BUSTER_WF_WARM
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
        if ((type.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) != 0u)
        {
            // The size is of no use here, but a struct whose body still waits to be read is read for it.
            (void)wf_type_byte_size(eng, type.word);
        }
        wf_fs_bind_new(eng, id, wf_bind_sym(WF_SYM_GLOBAL_DATA, type.word), type.code, vis);
        wf_set_ident_sym_idx(eng, id, wf_add_sym_id(eng, id, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_OBJECT));
        next = end + 1u;
    }
    return next;
}

// Binds the `extern` object, the inline function or the prototype at p, with a tag or attribute lists in front of its
// name, and returns the token after it. 0 leaves it to wf_lower_tile. An inline function's body is kept back until
// something names it, as wf_try_defer_inline_lazy_cold does.
BUSTER_WF_WARM
static uint32_t wf_fs_listed_decl(WfEngine* eng, uint32_t p, uint32_t count)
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
            const uint32_t tags = _bzhi_u32(_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_STRUCT)) |
                                                _mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_UNION)),
                                            n);
            more = ((lists >> (n & 31u)) & 1u) != 0u;
            const uint32_t taken = n + (more ? 0u : 1u);
            ok = n < 8u && len + taken <= 8u;
            if (ok && names != 0u && !has_name)
            {
                const uint32_t at = _tzcnt_u32(names);
                const uint32_t first = datas[q + at];
                const bool is_tag = ((tags << 1) >> at & 1u) != 0u;
                // A tag that has no struct yet declares one.
                const uint32_t sid = is_tag ? eng->tag_struct_id[first] : 0u;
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
    if (ok && (effect & ~(uint32_t)(WF_AMEMO_VIS | WF_AMEMO_INLINE)) == 0u)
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
        if (is_new && f->use == WF_PHRASE_OBJECT)
        {
            next = !made_inline ? wf_fs_extern_object(eng, f, id, q, count, vis) : 0u;
        }
        else if (is_new && f->use == WF_PHRASE_FUNCTION && ((around ^ f->around) & f->around_mask) == 0u)
        {
            const uint32_t ps = q + f->params_at;
            const uint32_t np = wf_fs_param_tokens(tile, kinds, ps);
            const uint32_t tail = ps + np + 1u;
            const uint32_t end = wf_next_bit_long(tile->top_end_mask, p, count);
            const uint32_t body = end + 1u - tail;
            const uint64_t local = BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT;
            if (np < 32u && wf_fs_room(eng) != 0u)
            {
                if (kinds[end] == WF_TOK_SEMI)
                {
                    if (!made_inline && (tail == end || (end - tail < 32u && wf_fs_tail_ignored(eng, kinds, datas, tail, end, count))))
                    {
                        wf_fs_bind_params(eng, f, id, kinds, datas, ps, np, vis, 0u);
                        next = end + 1u;
                    }
                }
                else if (kinds[tail] == WF_TOK_LBRACE && (f->bind[0] & local) == local && vis == STV_DEFAULT && np != 0u &&
                         !(np == 1u && kinds[ps] == WF_TOK_KW_VOID) && body < 4096u && !eng->emitting_deferred &&
                         !(eng->lazy_static_fns && eng->qfn_count != 0u) && eng->inl_defs != NULL && eng->inl_def_count < eng->inl_def_cap &&
                         wf_inl_store_fits(eng, body))
                {
                    uint32_t data_off = 0u;
                    const uint32_t tok_off = wf_inl_store_body(eng, tile, tail, body, &data_off);
                    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
                    defs[eng->inl_def_count] = (WfDeferredInline){
                        .name_id = id,
                        .ret_ty = f->ty,
                        .fn_flags = 1u,
                        .nparams = np,
                        .param_off = eng->lazy_tok_used,
                        .tok_off = tok_off,
                        .data_off = data_off,
                        .tok_count = body,
                        .inl_flags = BUSTER_WF_INL_PARAMS_LAZY | (eng->lazy_static_fns ? BUSTER_WF_INL_DATA_PACKED : 0u) |
                                     (made_inline ? BUSTER_WF_INL_ALWAYS : 0u),
                        .emitted = false,
                        .pad = 0u,
                        .pack = eng->pragma_pack,
                    };
                    eng->inl_def_count += 1u;
                    wf_fs_bind_params(eng, f, id, kinds, datas, ps, np, 0u,
                                      made_inline ? BUSTER_WF_FUNC_ALWAYS_INLINE_BIT : 0u);
                    next = end + 1u;
                }
            }
        }
    }
    return next;
}

// Binds the declarations from p on that this file reads, each the first of its name, up to limit. Returns the first
// token of one left to wf_lower_tile, or a position from limit on.
BUSTER_WF_WARM
static uint32_t wf_fs_phrase_run(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t file_vis = eng->pragma_visibility;
    uint32_t room = wf_fs_room(eng);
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
        if (BUSTER_LIKELY(ends != 0u && kinds[end] == WF_TOK_SEMI && room != 0u))
        {
            // The first `(`, or the `;` that ends a typedef.
            const __m512i k = _mm512_loadu_si512((const void*)(kinds + b));
            const uint64_t stops = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LPAREN)) | (UINT64_C(1) << ((end - b) & 63u));
            const uint64_t names = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_IDENT));
            const uint32_t open = (uint32_t)_tzcnt_u64(stops);
            if (BUSTER_LIKELY(open < 8u && names != 0u))
            {
                uint64_t key;
                memcpy(&key, kinds + b, sizeof(key));
                const uint32_t first = datas[b + (uint32_t)_tzcnt_u64(names)];
                const WfPhraseMemo* const f = wf_fs_phrase(eng, _bzhi_u64(key, 8u * open + 8u), eng->binds[first], eng->ident_ty_extra[first]);
                const uint32_t at = b + open;
                uint32_t around;
                memcpy(&around, kinds + at, sizeof(around));
                if (BUSTER_LIKELY(((around ^ f->around) & f->around_mask) == 0u))
                {
                    const uint32_t id = datas[at + f->name_at];
                    // A function's parameters and the lists behind them. A typedef has neither.
                    const uint32_t ps = at + f->params_at;
                    const uint32_t close = wf_fs_param_tokens(tile, kinds, ps);
                    const uint32_t np = close & f->fn_mask;
                    const uint32_t tail = ps + close + 1u;
                    const uint32_t tail_len = (end - tail) & f->fn_mask;
                    if (BUSTER_LIKELY((np | tail_len) < 32u && eng->binds[id] == 0u && eng->ident_ty_extra[id] == 0u &&
                                      (tail_len == 0u || wf_fs_tail_ignored(eng, kinds, datas, tail, end, count))))
                    {
                        wf_fs_bind_params(eng, f, id, kinds, datas, ps, np, vis, 0u);
                        room -= 1u;
                        next = end + 1u;
                    }
                }
            }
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
                next = wf_fs_listed_decl(eng, p, count);
                room = wf_fs_room(eng);
            }
        }
    }
    while (next != 0u && next < limit);
    return next != 0u ? next : p;
}
