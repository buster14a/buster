// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The declarations of system headers that wait for their names, in a process that compiles one file.
//
// A unit names few of the declarations that its headers hold: 88 of the 5,173 functions that <immintrin.h> gives radbin, 139 of the
// 2,205 prototypes of its other system headers. So the tokens of a header are split into declarations right behind the lexer, before one
// of their names is interned (wf_hx_stretch). A prototype, an inline function, or the call of a macro that stands for prototypes, like
// `__MATHCALL (acos,, (_Mdouble_ __x));`, leaves the stream there. Notes in the table of waiting #defines (intern.c) say which names it
// declares, and an item where its text stands. The first use of such a name asks for an identifier that isn't there yet, which finds the
// note (wf_hx_claim_cold). Before a tile is lowered, the declarations that were named are read from their text, with those that they name in
// turn, and join the tile where the header had them (wf_hx_fill_cold). So the lowering sees the tokens that it always saw, less the
// declarations whose names occur nowhere.
//
// What the reading of a header would have refused has to be refused still:
// - A declaration waits only in a form that surely compiles. The text in front of its name is read strictly once (wf_hx_learn_head_cold), and so
//   is the one behind its parameters. A header has few different ones, and the next declaration with the same text needs no look at them.
// - The parameters and the body, which nothing reads until the name is used, have to pass the check of neighbours (lower_token_pairs.c),
//   as in wf_structure_tile, and their brackets have to match.
// - Its type's name has to be a typedef where the declaration stands. The first use of each such name puts a token into the stream that
//   checks this when the lowering comes to it.
// - A unit that fails is compiled again with every declaration, so its messages are those that it always had.
//
// What a macro stands for is found out by expanding it once, with names that no program has for its arguments (wf_hx_class_cold,
// wf_hx_learn_form_cold). It holds until one of the names in it is defined or undefined (wf_hx_note_known_cold). A declaration is read
// later than it stood, so the macros of those names have to be again what they were there: past_id lists each of them with the time in
// which it held, and wf_hx_travel_cold goes back to an item's time and returns.
//
// A place in the stream is a token of the kind of `#pragma pack`, which can stand between any two declarations. BUSTER_WF_HX_* are its codes.
#pragma once

#include <buster/compiler/engine.h>

// C's keywords of up to eight bytes, by the upper bits of their hash. Place 0 is for the names that are none.
static const uint64_t wf_hx_word_key[512u] __attribute__((aligned(64))) = {
    [1] = UINT64_C(0x656c696872), // while
    [13] = UINT64_C(0x6b61657267), // break
    [22] = UINT64_C(0x64656e6769735f57), // __signed
    [28] = UINT64_C(0x656c6974616c6f7e), // volatile
    [41] = UINT64_C(0x666b), // if
    [46] = UINT64_C(0x6461657268745f57), // __thread
    [48] = UINT64_C(0x65736167), // case
    [55] = UINT64_C(0x636972656e654757), // _Generic
    [67] = UINT64_C(0x656e696c6e695f57), // __inline
    [82] = UINT64_C(0x746369727473657a), // restrict
    [96] = UINT64_C(0x6c6f6f425a), // _Bool
    [114] = UINT64_C(0x6f66), // do
    [129] = UINT64_C(0x656e696c6e6f), // inline
    [139] = UINT64_C(0x74616f6c63), // float
    [140] = UINT64_C(0x746c7561666563), // default
    [176] = UINT64_C(0x746375727475), // struct
    [188] = UINT64_C(0x5f5f6d73615f58), // __asm__
    [220] = UINT64_C(0x656c62756f62), // double
    [231] = UINT64_C(0x66656465707973), // typedef
    [232] = UINT64_C(0x676e6f68), // long
    [252] = UINT64_C(0x6f747565), // auto
    [277] = UINT64_C(0x74736e6f635f58), // __const
    [301] = UINT64_C(0x666f657a6975), // sizeof
    [305] = UINT64_C(0x65736c61), // else
    [316] = UINT64_C(0x6e6f696e70), // union
    [331] = UINT64_C(0x6d756e61), // enum
    [334] = UINT64_C(0x6e7275746574), // return
    [336] = UINT64_C(0x746e6a), // int
    [337] = UINT64_C(0x78656c706d6f4357), // _Complex
    [345] = UINT64_C(0x6f746f63), // goto
    [351] = UINT64_C(0x6e7265747863), // extern
    [376] = UINT64_C(0x64696f72), // void
    [395] = UINT64_C(0x6d73615f5a), // __asm
    [402] = UINT64_C(0x72616867), // char
    [405] = UINT64_C(0x666f6e67696c4157), // _Alignof
    [406] = UINT64_C(0x64656e676975), // signed
    [422] = UINT64_C(0x74736e6f66), // const
    [424] = UINT64_C(0x74726f6876), // short
    [425] = UINT64_C(0x73616e67696c4157), // _Alignas
    [440] = UINT64_C(0x686374697775), // switch
    [442] = UINT64_C(0x64656e6769736e7d), // unsigned
    [450] = UINT64_C(0x65756e69746e6f6b), // continue
    [460] = UINT64_C(0x726574736967657a), // register
    [462] = UINT64_C(0x636974617475), // static
    [464] = UINT64_C(0x666f657079745f57), // __typeof
    [492] = UINT64_C(0x726f65), // for
    [510] = UINT64_C(0x383231746e695f57), // __int128
};

static const uint8_t wf_hx_word_kind[512u] __attribute__((aligned(64))) = {
    [0] = WF_TOK_IDENT, [1] = WF_TOK_KW_WHILE, [13] = WF_TOK_KW_BREAK, [22] = WF_TOK_KW_SIGNED, [28] = WF_TOK_KW_VOLATILE, [41] = WF_TOK_KW_IF,
    [46] = WF_TOK_KW_THREAD_LOCAL, [48] = WF_TOK_KW_CASE, [55] = WF_TOK_KW_GENERIC, [67] = WF_TOK_KW_INLINE, [82] = WF_TOK_KW_RESTRICT,
    [96] = WF_TOK_KW_BOOL, [114] = WF_TOK_KW_DO, [129] = WF_TOK_KW_INLINE, [139] = WF_TOK_KW_FLOAT, [140] = WF_TOK_KW_DEFAULT,
    [176] = WF_TOK_KW_STRUCT, [188] = WF_TOK_KW_ASM, [220] = WF_TOK_KW_DOUBLE, [231] = WF_TOK_KW_TYPEDEF, [232] = WF_TOK_KW_LONG,
    [252] = WF_TOK_KW_AUTO, [277] = WF_TOK_KW_CONST, [301] = WF_TOK_KW_SIZEOF, [305] = WF_TOK_KW_ELSE, [316] = WF_TOK_KW_UNION,
    [331] = WF_TOK_KW_ENUM, [334] = WF_TOK_KW_RETURN, [336] = WF_TOK_KW_INT, [337] = WF_TOK_KW_COMPLEX, [345] = WF_TOK_KW_GOTO,
    [351] = WF_TOK_KW_EXTERN, [376] = WF_TOK_KW_VOID, [395] = WF_TOK_KW_ASM, [402] = WF_TOK_KW_CHAR, [405] = WF_TOK_KW_ALIGNOF,
    [406] = WF_TOK_KW_SIGNED, [422] = WF_TOK_KW_CONST, [424] = WF_TOK_KW_SHORT, [425] = WF_TOK_KW_ALIGNAS, [440] = WF_TOK_KW_SWITCH,
    [442] = WF_TOK_KW_UNSIGNED, [450] = WF_TOK_KW_CONTINUE, [460] = WF_TOK_KW_REGISTER, [462] = WF_TOK_KW_STATIC, [464] = WF_TOK_KW_TYPEOF,
    [492] = WF_TOK_KW_FOR, [510] = WF_TOK_KW_INT128,
};

// The keywords of more than eight bytes.
static const char* const wf_hx_long_words[] = {
    "_Static_assert", "__attribute__", "__extension__", "_Noreturn", "_Thread_local", "__builtin_va_start", "__builtin_va_arg",
    "__builtin_va_end", "__builtin_va_copy", "__builtin_offsetof", "__builtin_clzll", "__builtin_clz", "__builtin_ctz", "__builtin_ctzll",
    "__builtin_inff", "__builtin_inf", "__builtin_nanf", "__builtin_expect", "__builtin_bswap16", "__builtin_bswap32", "__builtin_bswap64",
    "__atomic_load_n", "__atomic_store_n", "__sync_synchronize", "__builtin_floor", "__builtin_ceil", "__atomic_exchange_n",
    "__atomic_compare_exchange_n", "__atomic_add_fetch", "__atomic_sub_fetch", "__atomic_fetch_add", "__atomic_fetch_sub", "__atomic_fetch_or",
    "__atomic_fetch_and", "__atomic_fetch_xor", "__restrict", "__restrict__", "__inline__", "__const__", "__signed__", "__volatile__",
    "__attribute", "__alignof__", "__volatile", "__builtin_huge_val", "__typeof__",
};

// Names that mean more than the token table says, or that the reader refuses. A declaration with one of them doesn't wait.
static const char* const wf_hx_stop_words[] = {
    "asm", "typeof", "_Atomic", "__auto_type", "_BitInt", "_Float16", "_Float128", "__float128", "_Decimal32", "_Decimal64", "_Decimal128",
    "__complex__", "__complex", "__real__", "__real", "__imag__", "__imag", "_Pragma", "__builtin_signbit", "__builtin_signbitf", "__builtin_signbitl",
};

#define BUSTER_WF_HX_NOW (UINT32_MAX - 1u) // at_clock while the macros are the present ones
#define BUSTER_WF_HX_STAND_IN 1u           // the first byte of a name that stands for a macro's argument: no program has one like it

static inline bool wf_hx_is_macro(const WfEngine* eng, uint32_t id)
{
    return ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u;
}

static inline void wf_hx_add_known(WfHx* hx, uint64_t hash)
{
    *wf_hx_known_word(hx, hash) |= wf_hx_known_bits(hash);
}

static inline void wf_hx_add_known_id(WfEngine* eng, uint32_t id)
{
    wf_hx_add_known(eng->hx, wf_hx_key(wf_ident_ptr(eng, id), eng->ident_str_len[id]).hash);
}

// Whether NAME, which stands for itself, is no identifier yet. wf_name_is_new says no where a table would have to be searched further.
BUSTER_WF_WARM_FE
static bool wf_hx_is_absent_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    return wf_lookup_ident_ro_len_hash(eng, name, len, hash) == 0u;
}

static inline __attribute__((always_inline)) bool wf_hx_is_new(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t* hash)
{
    return BUSTER_LIKELY(wf_name_is_new(eng, name, len, hash)) || wf_hx_is_absent_cold(eng, name, len, *hash);
}

static void wf_hx_filter_words(WfHx* hx, const char* const* words, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        uint8_t word[48] = { 0 };
        const uint32_t len = (uint32_t)strlen(words[i]);
        memcpy(word + 8u, words[i], len);
        hx->filter[wf_hx_key(word + 8u, len).hash >> 53] |= wf_hx_filter_bits(wf_hx_key(word + 8u, len).hash);
    }
}

BUSTER_WF_WARM_FE
static void wf_hx_filter_all_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    if (eng->pp_baked_lazy)
    {
        wf_materialize_baked_pp_cold(eng);
    }
    for (uint32_t mid = 1u; mid <= eng->macro_count; mid += 1u)
    {
        const uint32_t id = eng->macro_ident_id[mid];
        const uint64_t hash = wf_hx_key(wf_ident_ptr(eng, id), eng->ident_str_len[id]).hash;
        hx->filter[hash >> 53] |= wf_hx_filter_bits(hash);
    }
    for (uint32_t number = 1u; number <= eng->late_count; number += 1u)
    {
        const WfLateDef* const def = &eng->late_defs[number];
        if (def->len != 0u && (def->len & BUSTER_WF_HX_NOTE) == 0u)
        {
            const uint64_t hash = wf_hx_key(eng->src + def->name, def->len).hash;
            hx->filter[hash >> 53] |= wf_hx_filter_bits(hash);
        }
    }
    wf_hx_filter_words(hx, wf_hx_stop_words, sizeof(wf_hx_stop_words) / sizeof(wf_hx_stop_words[0]));
    wf_hx_filter_words(hx, wf_hx_long_words, sizeof(wf_hx_long_words) / sizeof(wf_hx_long_words[0]));
    hx->at_clock = BUSTER_WF_HX_NOW;
    hx->filtered = true;
}

// Writes the kinds of the names among the tokens at DATA and LENS that NAMES has the bits of. Returns those that may be macros or longer keywords,
// which are written as names. Four names a round, the last of them again and again when there are fewer: a header's lists of parameters differ in
// length, and a branch on it would be guessed wrong more often than not.
static inline __attribute__((always_inline)) uint64_t wf_hx_names(const WfHx* restrict hx, const uint8_t* restrict src, const uint32_t* restrict data,
                                                                 const uint8_t* restrict lens, uint64_t names, uint8_t* restrict kinds)
{
    uint64_t maybe = 0u;
    if (BUSTER_LIKELY(names != 0u))
    {
        const uint64_t last = UINT64_C(1) << (63u - (uint32_t)__builtin_clzll(names));
        do
        {
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                const uint32_t t = (uint32_t)_tzcnt_u64(names | last);
                names &= names - 1u;
                const uint32_t len = lens[t];
                const WfHxKey key = wf_hx_key(src + data[t], len);
                const uint32_t slot = (uint32_t)(key.hash >> 55);
                const uint32_t word = ((wf_hx_word_key[slot] == key.key) & (len <= 8u)) ? slot : 0u;
                kinds[t] = wf_hx_word_kind[word];
                maybe |= (uint64_t)wf_hx_filter_has(hx, key.hash) << t;
            }
        }
        while (names != 0u);
    }
    return maybe;
}

// ---------------------------------------------------------------------------
// Neighbours and brackets
// ---------------------------------------------------------------------------

// The place behind the bracket that closes the one at P, with the masks of the opening and the closing ones, or 64.
static inline __attribute__((always_inline)) uint32_t wf_hx_group_end(uint64_t open, uint64_t close, uint32_t p)
{
    const uint64_t behind = ~_bzhi_u64(~UINT64_C(0), p + 1u);
    uint64_t closes = close & behind;
    const uint64_t opens = open & behind;
    // The close that has as many closes before it as opens. Mostly it is the first one.
    while (closes != 0u && __builtin_popcountll(opens & (_blsi_u64(closes) - 1u)) != __builtin_popcountll(close & behind & (_blsi_u64(closes) - 1u)))
    {
        closes &= closes - 1u;
    }
    return closes != 0u ? (uint32_t)_tzcnt_u64(closes) + 1u : 64u;
}

// Whether the brackets among the N tokens match. Those that stand next to each other and match go, until none are left.
static inline __attribute__((always_inline)) bool wf_hx_nested(const uint8_t* kinds, uint32_t n)
{
    uint8_t brackets[BUSTER_WF_HX_ITEM_TOKENS + 128u];
    uint32_t m = 0u;
    for (uint32_t i = 0u; i < n; i += 64u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + i));
        // The six brackets have the kinds 16 to 21, the opening ones even.
        const uint64_t some = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)), _mm512_set1_epi8(6)) & _bzhi_u64(~UINT64_C(0), n - i < 64u ? n - i : 64u);
        _mm512_storeu_si512((void*)(brackets + m), _mm512_maskz_compress_epi8((__mmask64)some, v));
        m += (uint32_t)__builtin_popcountll(some);
    }
    const __m512i one = _mm512_set1_epi8(1);
    const __m512i step = _mm512_load_si512((const void*)wf_shift1_64);
    __m512i v = _mm512_loadu_si512((const void*)brackets);
    bool more = m <= 64u && m != 0u;
    while (more)
    {
        const uint64_t in = _bzhi_u64(~UINT64_C(0), m);
        const uint64_t opens = (uint64_t)_mm512_testn_epi8_mask(v, one) & in;
        const uint64_t pairs = opens & (in >> 1) & (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_or_si512(v, one), _mm512_permutexvar_epi8(step, v));
        v = _mm512_maskz_compress_epi8((__mmask64)(in & ~(pairs | (pairs << 1))), v);
        m -= 2u * (uint32_t)__builtin_popcountll(pairs);
        more = pairs != 0u && m != 0u;
    }
    return m == 0u;
}

// Whether no neighbours among the N tokens at KINDS are a pair that no program holds, and none is a token that needs a check of its own. DATA and
// LENS are the lexer's, or NULL for tokens whose numbers are read.
static inline __attribute__((always_inline)) bool wf_hx_neighbours(const uint8_t* src, const uint8_t* kinds, const uint32_t* data, const uint8_t* lens, uint32_t n)
{
    uint64_t before = 0u;
    uint64_t bad = 0u;
    for (uint32_t c = 0u; c < n; c += 64u)
    {
        const uint32_t left = n - c;
        const uint64_t in = _bzhi_u64(~UINT64_C(0), left < 64u ? left : 64u);
        const uint64_t behind = _bzhi_u64(~UINT64_C(0), left - 1u < 64u ? left - 1u : 64u);
        const __m512i v0 = _mm512_maskz_loadu_epi8((__mmask64)in, (const void*)(kinds + c));
        const __m512i v1 = _mm512_maskz_loadu_epi8((__mmask64)behind, (const void*)(kinds + c + 1u));
        bad |= wf_pair_scan(v0, v1, &before) & behind;
        bad |= (uint64_t)_mm512_cmpge_epu8_mask(v0, _mm512_set1_epi8((char)0x80)) | (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_STR)) |
               (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_CHAR)) | (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_SPELL)) |
               (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_KW_ASM));
        const uint64_t numbers = (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_INT));
        if (data != NULL && numbers != 0u)
        {
            // The pieces of `1.5` are put together later. A number with a point waits when it has digits on both sides, and one with a sign in it
            // doesn't.
            const __m512i v2 = _mm512_loadu_si512((const void*)(kinds + c + 2u)); // behind the last token stand others, and nothing depends on them
            const uint64_t dots = (uint64_t)_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_DOT));
            const uint64_t tails = (uint64_t)_mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8((char)WF_TOK_INT));
            const uint64_t signs = (uint64_t)(_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_PLUS)) | _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_MINUS)));
            bad |= (numbers ^ tails) & dots;
            for (uint64_t m = numbers & signs; m != 0u; m &= m - 1u)
            {
                const uint32_t t = c + (uint32_t)_tzcnt_u64(m);
                const uint8_t letter = src[data[t] + lens[t] - 1u] | 0x20u;
                bad |= letter == 'e' || letter == 'p' ? 1u : 0u;
            }
        }
    }
    return bad == 0u;
}

// ---------------------------------------------------------------------------
// Macros
// ---------------------------------------------------------------------------

// Adds identifier ID, and all that it has or stands for when it is a macro, to the known names, and a bit for each to *uses. False when that can't
// be told.
BUSTER_WF_WARM_FE
static bool wf_hx_uses_cold(WfEngine* eng, uint32_t id, uint64_t* uses)
{
    uint32_t ids[BUSTER_WF_HX_USES];
    uint32_t count = 1u;
    bool ok = true;
    ids[0] = id;
    for (uint32_t next = 0u; next < count && ok; next += 1u)
    {
        const uint32_t d = ids[next];
        const uint32_t mid = wf_hx_is_macro(eng, d) ? wf_mid_of(eng, d) : 0u;
        wf_hx_add_known_id(eng, d);
        *uses |= UINT64_C(1) << (d & 63u);
        if (mid != 0u && eng->macros[mid].mac_kind == WF_MAC_LAZY)
        {
            wf_pp_parse_macro_body_cold(eng, mid, false);
        }
        const WfMacro* const m = &eng->macros[mid];
        const bool single = m->mac_kind == WF_MAC_SINGLE;
        const uint32_t tokens = mid == 0u || m->mac_kind == WF_MAC_EMPTY ? 0u : (single ? 1u : m->tok_count);
        ok = !eng->failed && (mid == 0u || (m->mac_kind != WF_MAC_LAZY && m->mac_kind != WF_MAC_DYNAMIC && m->mac_kind != WF_MAC_NONE));
        for (uint32_t i = 0u; i < tokens && ok; i += 1u)
        {
            const uint8_t kind = single ? m->single_kind : eng->pp_tok_kind[m->tok_start + i];
            const uint32_t data = single ? m->single_data : eng->pp_tok_data[m->tok_start + i];
            bool name = kind == WF_TOK_IDENT || kind == WF_TOK_MACRO_IDENT;
            ok = kind <= WF_TOK_KW_LAST || name || kind == WF_TOK_PP_PARAM || kind == WF_TOK_PP_PASTE || kind == WF_TOK_PP_STR;
            for (uint32_t k = 0u; k < count && name; k += 1u)
            {
                name = ids[k] != data;
            }
            if (name && ok)
            {
                ok = count < BUSTER_WF_HX_USES;
                ids[count & (BUSTER_WF_HX_USES - 1u)] = data;
                count += 1u;
            }
        }
    }
    return ok;
}

// The identifier that stands for a macro's argument number A. In an expansion it can be told from all others.
BUSTER_WF_WARM_FE
static uint32_t wf_hx_stand_in_cold(WfEngine* eng, uint32_t a)
{
    WfHx* const hx = eng->hx;
    if (hx->stand_ins == 0u)
    {
        for (uint32_t i = 0u; i < BUSTER_WF_HX_ARGS; i += 1u)
        {
            uint8_t name[64] = { 0 };
            name[8] = BUSTER_WF_HX_STAND_IN;
            name[9] = (uint8_t)(BUSTER_WF_HX_STAND_IN + 1u + i);
            const uint32_t id = wf_intern_one(eng, name + 8u, 2u, NULL);
            hx->stand_ins = i == 0u ? id : hx->stand_ins;
        }
    }
    return hx->stand_ins + a;
}

static inline bool wf_hx_is_stand_in(const WfHx* hx, uint32_t id)
{
    return id - hx->stand_ins < BUSTER_WF_HX_ARGS;
}

// Expands the N tokens. Returns how many there are then, or UINT32_MAX. hx->pasted has the names that were pasted.
BUSTER_WF_WARM_FE
static uint32_t wf_hx_expand_cold(WfEngine* eng, const WfPpTok* in, uint32_t n, WfPpTok* out, uint32_t cap)
{
    WfHx* const hx = eng->hx;
    bool cut = false;
    hx->pasted_count = 0u;
    hx->learning = true;
    const uint32_t count = wf_pp_expand_stream_cold(eng, in, n, out, cap, false, NULL, &cut);
    hx->learning = false;
    return cut || eng->failed || hx->pasted_count > BUSTER_WF_HX_PASTED ? UINT32_MAX : count;
}

// Whether the N tokens are attributes that only advise, and nothing else. A stand-in has to be inside of their parentheses.
BUSTER_WF_WARM_FE
static bool wf_hx_only_attributes_cold(const WfEngine* eng, const WfPpTok* toks, uint32_t n)
{
    bool ok = true;
    uint32_t depth = 0u;
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        const uint8_t kind = toks[i].kind;
        if (depth == 0u)
        {
            ok = kind == WF_TOK_KW_ATTRIBUTE && i + 2u < n && toks[i + 1u].kind == WF_TOK_LPAREN && toks[i + 2u].kind == WF_TOK_LPAREN;
            depth = 2u;
            i += 2u;
        }
        else if (kind == WF_TOK_LPAREN)
        {
            depth += 1u;
        }
        else if (kind == WF_TOK_RPAREN)
        {
            depth -= 1u;
        }
        else if (kind == WF_TOK_IDENT)
        {
            const uint32_t id = toks[i].data;
            const uint32_t acts = wf_hx_is_stand_in(eng->hx, id) ? (uint32_t)WF_ATTR_NONE : wf_attr_kind(wf_ident_ptr(eng, id), eng->ident_str_len[id]);
            ok = acts == WF_ATTR_NONE || acts == WF_ATTR_ALWAYS_INLINE || acts == WF_ATTR_NORETURN;
        }
        else
        {
            ok = kind == WF_TOK_COMMA || kind == WF_TOK_INT || kind == WF_TOK_STR || kind == WF_TOK_KW_CONST;
        }
    }
    return ok && depth == 0u;
}

// Whether the N tokens are an expression in parentheses, which can stand wherever the call of a function can, whatever its arguments are: each
// of them is between brackets and commas, as in the call.
BUSTER_WF_WARM_FE
static bool wf_hx_is_expression_cold(const WfEngine* eng, const WfPpTok* toks, uint32_t n)
{
    uint8_t kinds[BUSTER_WF_HX_ITEM_TOKENS + 64u];
    bool ok = n >= 2u && n <= BUSTER_WF_HX_ITEM_TOKENS && eng->hx->pasted_count == 0u && toks[0].kind == WF_TOK_LPAREN && toks[n - 1u].kind == WF_TOK_RPAREN;
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        kinds[i] = toks[i].kind;
        if (toks[i].kind == WF_TOK_IDENT && wf_hx_is_stand_in(eng->hx, toks[i].data))
        {
            const uint8_t a = toks[i - 1u].kind;
            const uint8_t b = toks[i + 1u].kind;
            ok = (a == WF_TOK_LPAREN || a == WF_TOK_COMMA) && (b == WF_TOK_RPAREN || b == WF_TOK_COMMA);
        }
        ok = ok && toks[i].kind != WF_TOK_SEMI;
    }
    if (ok)
    {
        memset(kinds + n, 0, 64u);
        ok = wf_hx_nested(kinds, n) && wf_hx_neighbours(eng->src, kinds, NULL, NULL, n);
    }
    return ok;
}

// What the name of LEN bytes at AT, which may be a macro, means for a declaration that has it.
BUSTER_WF_WARM_FE __attribute__((noinline))
static const WfHxClass* wf_hx_class_cold(WfEngine* eng, uint32_t at, uint32_t len, const WfHxKey* key)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const name = eng->src + at;
    WfHxClass c = { .key = key->key, .at = at, .len = len, .kind = WF_HX_NAME };
    hx->stat_learned += 1u;
    for (uint32_t i = 0u; i < sizeof(wf_hx_stop_words) / sizeof(wf_hx_stop_words[0]); i += 1u)
    {
        c.kind = strlen(wf_hx_stop_words[i]) == len && memcmp(wf_hx_stop_words[i], name, len) == 0 ? WF_HX_STOP : c.kind;
    }
    uint32_t hash = 0u;
    const uint32_t id = c.kind == WF_HX_NAME ? wf_lookup_ident_claim_src(eng, name, len, &hash) : 0u;
    const uint32_t mid = id != 0u && wf_hx_is_macro(eng, id) ? wf_mid_of(eng, id) : 0u;
    if (mid != 0u)
    {
        c.kind = WF_HX_STOP;
        if (eng->macros[mid].mac_kind == WF_MAC_LAZY && !eng->failed)
        {
            wf_pp_parse_macro_body_cold(eng, mid, false);
        }
        const WfMacro* const m = &eng->macros[mid];
        const bool call = m->mac_kind == WF_MAC_FUNC;
        const uint32_t args = call ? m->param_count : 0u;
        const bool more = (m->flags & (BUSTER_WF_MAC_VARIADIC | BUSTER_WF_MAC_GNU_VA)) != 0u;
        c.call = call;
        if (m->mac_kind != WF_MAC_DYNAMIC && args <= BUSTER_WF_HX_ARGS && !eng->failed)
        {
            WfPpTok in[24];
            WfPpTok out[256];
            uint32_t n = 0u;
            in[n++] = (WfPpTok){ .kind = WF_TOK_MACRO_IDENT, .data = id };
            if (call)
            {
                in[n++] = (WfPpTok){ .kind = WF_TOK_LPAREN, .len = 1u };
                for (uint32_t a = 0u; a < args; a += 1u)
                {
                    in[n] = (WfPpTok){ .kind = WF_TOK_COMMA, .len = 1u };
                    n += a != 0u ? 1u : 0u;
                    in[n++] = (WfPpTok){ .kind = WF_TOK_IDENT, .data = wf_hx_stand_in_cold(eng, a) };
                }
                in[n++] = (WfPpTok){ .kind = WF_TOK_RPAREN, .len = 1u };
            }
            const uint32_t count = wf_hx_expand_cold(eng, in, n, out, 256u);
            if (count != UINT32_MAX && wf_hx_uses_cold(eng, id, &c.uses))
            {
                const uint8_t a = out[0].kind;
                const uint8_t b = out[1].kind;
                c.commas = (uint8_t)(args != 0u ? args - 1u : 0u);
                c.more = more;
                if (wf_hx_only_attributes_cold(eng, out, count))
                {
                    c.kind = call ? WF_HX_CALL : (count == 0u ? WF_HX_EMPTY : WF_HX_GONE);
                }
                else if (count == 1u && !call && a < 128u)
                {
                    c.kind = WF_HX_ONE;
                    c.token = a;
                }
                else if (call && args != 0u && !more && wf_hx_is_expression_cold(eng, out, count))
                {
                    c.kind = WF_HX_EXPR;
                }
                else if (!call && (count == 2u || count == 3u))
                {
                    // `unsigned int`, `unsigned long int`: a whole type, like `_Bool`, next to which no other word may stand.
                    const bool sign = a == WF_TOK_KW_UNSIGNED || a == WF_TOK_KW_SIGNED;
                    const bool two = (sign && b >= WF_TOK_KW_CHAR && b <= WF_TOK_KW_LONG) || (a == WF_TOK_KW_LONG && b == WF_TOK_KW_INT);
                    const bool three = sign && (b == WF_TOK_KW_LONG || b == WF_TOK_KW_SHORT) && out[2].kind == WF_TOK_KW_INT;
                    c.kind = (count == 2u ? two : three) ? WF_HX_ONE : c.kind;
                    c.token = WF_TOK_KW_BOOL;
                }
            }
        }
    }
    for (uint32_t i = 0u; i < sizeof(wf_hx_long_words) / sizeof(wf_hx_long_words[0]) && c.kind == WF_HX_NAME; i += 1u)
    {
        if (strlen(wf_hx_long_words[i]) == len && memcmp(wf_hx_long_words[i], name, len) == 0)
        {
            c.kind = WF_HX_ONE;
            c.token = wf_kw_kind_for_eng(eng, wf_intern_one(eng, name, len, NULL));
        }
    }
    WfHxClass* const slot = wf_hx_class_slot(hx, key->hash);
    *slot = c;
    return slot;
}

static inline const WfHxClass* wf_hx_class(WfEngine* eng, uint32_t at, uint32_t len)
{
    const uint8_t* const name = eng->src + at;
    const WfHxKey key = wf_hx_key(name, len);
    const WfHxClass* const slot = wf_hx_class_slot(eng->hx, key.hash);
    const bool same = slot->key == key.key && slot->len == len && (len <= 8u || wf_eq_bytes(eng->src + slot->at, name, len));
    return BUSTER_LIKELY(same) ? slot : wf_hx_class_cold(eng, at, len, &key);
}

// Something that depends on an identifier with one of the bits of USES may no longer hold.
BUSTER_WF_WARM_FE
static void wf_hx_drop_cold(WfHx* hx, uint64_t uses)
{
    const __m512i v = _mm512_set1_epi64((long long)uses);
    for (uint32_t i = 0u; i < BUSTER_WF_HX_TEXTS; i += 8u)
    {
        const uint32_t some = _mm512_test_epi64_mask(_mm512_load_si512((const void*)(hx->text_uses + i)), v);
        for (uint32_t m = some; m != 0u; m &= m - 1u)
        {
            hx->text_len[i + _tzcnt_u32(m)] = 0u;
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_HX_CLASSES; i += 1u)
    {
        hx->classes[i].len = (hx->classes[i].uses & uses) != 0u ? 0u : hx->classes[i].len;
    }
    for (uint32_t i = 0u; i < hx->form_count; i += 1u)
    {
        hx->form_key[i] = (hx->forms[i].uses & uses) != 0u ? 0u : hx->form_key[i];
    }
}

// A name on which something here depends changes: identifier ID becomes macro MID, or loses it (UNDEFINED), or its macro gets another definition
// (MID is 0). ID is 0 when a #define waits for the name.
BUSTER_WF_WARM_FE
static void wf_hx_note_known_cold(WfEngine* eng, uint32_t id, uint32_t mid, bool undefined)
{
    WfHx* const hx = eng->hx;
    wf_hx_drop_cold(hx, id != 0u ? UINT64_C(1) << (id & 63u) : ~UINT64_C(0));
    if (id == 0u)
    {
        memset(hx->text_len, 0, sizeof(hx->text_len));
        memset(hx->form_key, 0, sizeof(hx->form_key));
    }
    else if (hx->count != 0u)
    {
        // The macro's entry, when it has one that goes on.
        uint32_t i = hx->past_count;
        bool found = false;
        while (i != 0u && !found)
        {
            i -= 1u;
            found = hx->past_mid[i] == mid && hx->past_until[i] == UINT32_MAX;
        }
        if (mid == 0u || (found && !undefined) || hx->past_count == BUSTER_WF_HX_PAST || hx->clock >= UINT16_MAX)
        {
            // A second definition took the place of the first one, which waiting declarations may have seen.
#ifdef WF_HX_DEBUG
            fprintf(stderr, "HXC %.*s mid %u found %d past %u\n", (int)eng->ident_str_len[id], (const char*)wf_ident_ptr(eng, id), mid, found, hx->past_count);
#endif
            wf_fail_cold(eng, "a macro of waiting declarations changed");
        }
        else
        {
            hx->clock += 1u;
            if (!found)
            {
                i = hx->past_count;
                hx->past_count = i + 1u;
                hx->past_id[i] = id;
                hx->past_mid[i] = mid;
                hx->past_from[i] = undefined ? 0u : hx->clock;
            }
            hx->past_until[i] = undefined ? hx->clock : UINT32_MAX;
        }
    }
}

// Gives the known names the macros that they had at time CLOCK, or that they have now (BUSTER_WF_HX_NOW).
BUSTER_WF_WARM_FE
static void wf_hx_travel_cold(WfEngine* eng, uint32_t clock)
{
    WfHx* const hx = eng->hx;
    const __m512i there = _mm512_set1_epi32((int)clock);
    const __m512i here = _mm512_set1_epi32((int)hx->at_clock);
    // First those go that don't hold there, since the same name may have had another one.
    for (uint32_t back = 0u; back < 2u && clock != hx->at_clock; back += 1u)
    {
        for (uint32_t i = 0u; i < hx->past_count; i += 16u)
        {
            const uint32_t in = _bzhi_u32(0xffffu, hx->past_count - i < 16u ? hx->past_count - i : 16u);
            const __m512i from = _mm512_load_si512((const void*)(hx->past_from + i));
            const __m512i until = _mm512_load_si512((const void*)(hx->past_until + i));
            const uint32_t held = ~(uint32_t)_mm512_cmpgt_epu32_mask(from, here) & _mm512_cmpgt_epu32_mask(until, here);
            const uint32_t holds = ~(uint32_t)_mm512_cmpgt_epu32_mask(from, there) & _mm512_cmpgt_epu32_mask(until, there);
            for (uint32_t m = (back == 0u ? held & ~holds : holds & ~held) & in; m != 0u; m &= m - 1u)
            {
                const uint32_t id = hx->past_id[i + _tzcnt_u32(m)];
                const uint32_t mid = back == 0u ? 0u : hx->past_mid[i + _tzcnt_u32(m)];
                const uint64_t bit = UINT64_C(1) << (id & 63u);
                eng->macro_of_ident[id] = (uint16_t)mid;
                eng->is_macro_bits[id >> 6] = mid != 0u ? eng->is_macro_bits[id >> 6] | bit : eng->is_macro_bits[id >> 6] & ~bit;
                if (mid != 0u)
                {
                    wf_pp_sync_mac_fast(eng, mid, &eng->macros[mid]);
                }
                else
                {
                    wf_pp_mac_fast_id_clear_slot(eng, id);
                }
                wf_pp_bump_macro_ver(eng, id);
            }
        }
    }
    hx->at_clock = clock;
}

// A pragma that changes objects leaves CODE in the stream. A function waits only where no `#pragma pack` holds, and what waits has the default
// visibility: where a pragma gives another one, the unit is compiled again.
BUSTER_WF_WARM_FE
static void wf_hx_note_pragma_cold(WfEngine* eng, uint32_t code)
{
    const uint32_t op = code >> 16;
    const uint8_t value = (code & 0xffffu) != 0xffffu ? (uint8_t)code : eng->hx_pack;
    if ((code & BUSTER_WF_PRAGMA_VIS_BIT) != 0u)
    {
        eng->hx_on = eng->hx->count != 0u;
        if (eng->hx_on)
        {
            wf_fail_cold(eng, "a visibility for waiting declarations");
        }
    }
    else if ((code & BUSTER_WF_PRAGMA_WEAK_BIT) == 0u && op <= 2u)
    {
        if (op == 1u)
        {
            eng->hx_packs[eng->hx_pack_n & 15u] = eng->hx_pack;
            eng->hx_pack_n += 1u;
            eng->hx_pack = value;
        }
        else if (op == 2u)
        {
            eng->hx_pack_n -= eng->hx_pack_n != 0u ? 1u : 0u;
            eng->hx_pack = (code & 0xffffu) != 0xffffu ? value : eng->hx_packs[eng->hx_pack_n & 15u];
        }
        else
        {
            eng->hx_pack = value;
        }
    }
}

// ---------------------------------------------------------------------------
// The form of a declaration
// ---------------------------------------------------------------------------

// What a token can be in front of a declared name, a bit each.
#define BUSTER_WF_HX_WORD 1u
#define BUSTER_WF_HX_QUALIFIER 2u
#define BUSTER_WF_HX_STORAGE 4u
#define BUSTER_WF_HX_IDENT 8u
#define BUSTER_WF_HX_STAR 16u
#define BUSTER_WF_HX_TAG 32u
#define BUSTER_WF_HX_SIZE 64u
static const uint8_t wf_hx_head_class[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_HX_IDENT,
    [WF_TOK_INT] = BUSTER_WF_HX_SIZE,
    [WF_TOK_STAR] = BUSTER_WF_HX_STAR,
    [WF_TOK_KW_VOID ... WF_TOK_KW_SIGNED] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_BOOL] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_FLOAT] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_DOUBLE] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_INT128] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_CONST] = BUSTER_WF_HX_QUALIFIER,
    [WF_TOK_KW_VOLATILE] = BUSTER_WF_HX_QUALIFIER,
    [WF_TOK_KW_STRUCT] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_UNION] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_ENUM] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_TYPEDEF] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_STATIC] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_EXTERN] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_INLINE] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_NORETURN] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_EXTENSION] = BUSTER_WF_HX_STORAGE,
};

typedef struct WfHxHead WfHxHead;
struct WfHxHead
{
    uint32_t name;    // the declared name's place among the tokens, or 64 when the form isn't a known one
    uint32_t type;    // that of an identifier that names its type, or 64
    bool typedefs;
    bool externs;
    bool statics;
    bool inlines;
};

// The first N tokens of V, less those of the macros that stand for attributes, are what a declaration has in front of its parameters, its `[` or
// its `;`: storage classes and qualifiers, one type and its `*`s, and the declared name. `[3]` may follow the name.
static inline __attribute__((always_inline)) WfHxHead wf_hx_head(__m512i v, uint32_t n)
{
    const uint64_t in = _bzhi_u64(~UINT64_C(0), n);
    const __m512i cls = _mm512_permutex2var_epi8(_mm512_load_si512((const void*)wf_hx_head_class), v, _mm512_load_si512((const void*)(wf_hx_head_class + 64u)));
    const uint64_t word = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_WORD)) & in;
    const uint64_t qualifier = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_QUALIFIER)) & in;
    const uint64_t storage = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_STORAGE)) & in;
    const uint64_t ident = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_IDENT)) & in;
    const uint64_t star = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_STAR)) & in;
    const uint64_t tag = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_TAG)) & in;
    const uint64_t size = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_SIZE)) & in;
    const uint64_t open = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACKET)) & in;
    const uint64_t close = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RBRACKET)) & in;
    // The type is the first word, tag or identifier with the words or the tag's name behind it.
    const uint64_t first = _blsi_u64(word | tag | ident);
    const uint64_t typed = in & ~_blsmsk_u64(word | tag | ident); // the tokens behind the first of the type
    const uint64_t tag_name = (tag << 1) & ident;
    const uint64_t name = ident & typed & ~tag_name;
    // Words follow each other: `unsigned long int`, never `long long long` or anything with a name before it.
    const uint64_t apart = word & typed & ~(word << 1);
    const uint64_t three = word & (word << 1) & (word << 2);
    const uint64_t bad = (in & ~(word | qualifier | storage | ident | star | tag | size | open | close)) | (first == 0u ? 1u : 0u) | (tag & ~first) |
                         ((tag << 1) & ~ident) | apart | (star & ~typed) | (storage & typed) | (name & (name - 1u)) | (name == 0u ? 1u : 0u) |
                         ((name << 1) & in & ~open) | ((open << 1) & ~size) | (size & ~(open << 1)) | ((size << 1) & ~close) | (close & ~(size << 1)) |
                         (open & ~((name | close) << 1)) | ((close << 1) & in & ~open);
    bool ok = bad == 0u;
    if (BUSTER_UNLIKELY(three != 0u) && ok)
    {
        // The words that three or four in a row can be: `unsigned long int` and `long long int`, `unsigned long long`, `long unsigned int`,
        // `unsigned long long int`.
        const uint32_t at = (uint32_t)_tzcnt_u64(three) - 2u;
        const uint64_t some = word & ~_bzhi_u64(~UINT64_C(0), at);
        const uint64_t text = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_maskz_compress_epi8((__mmask64)some, v)));
        const uint32_t a = (uint32_t)(text & 0xffu);
        const uint32_t b = (uint32_t)((text >> 8) & 0xffu);
        const uint32_t c = (uint32_t)((text >> 16) & 0xffu);
        const bool sign = a == WF_TOK_KW_UNSIGNED || a == WF_TOK_KW_SIGNED;
        ok = (text >> 24) == 0u ? ((sign && (b == WF_TOK_KW_LONG || b == WF_TOK_KW_SHORT) && c == WF_TOK_KW_INT) || (sign && b == WF_TOK_KW_LONG && c == WF_TOK_KW_LONG) ||
                                   (a == WF_TOK_KW_LONG && b == WF_TOK_KW_LONG && c == WF_TOK_KW_INT) || (a == WF_TOK_KW_LONG && b == WF_TOK_KW_UNSIGNED && c == WF_TOK_KW_INT))
                                : sign && b == WF_TOK_KW_LONG && c == WF_TOK_KW_LONG && (text >> 24) == WF_TOK_KW_INT;
    }
    WfHxHead head;
    head.name = ok ? (uint32_t)_tzcnt_u64(name) : 64u;
    head.type = (first & ident) != 0u ? (uint32_t)_tzcnt_u64(first) : 64u;
    head.typedefs = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_TYPEDEF)) & in) != 0u;
    head.externs = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_EXTERN)) & in) != 0u;
    head.statics = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_STATIC)) & in) != 0u;
    head.inlines = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_INLINE)) & in) != 0u;
    return head;
}

enum WfHxVerdict : uint32_t
{
    WF_HX_WAITS,
    WF_HX_STAYS,   // it stays in the stream, and its brackets are its own
    WF_HX_UNKNOWN, // its form and its end aren't known, or the end isn't among the tokens
};

// A declaration as the splitter found it.
typedef struct WfHxFound WfHxFound;
struct WfHxFound
{
    uint32_t end;       // the first token behind it
    bool function;
    uint32_t notes;     // the names that it declares: their hashes and lengths
    uint32_t hash[BUSTER_WF_HX_NAMES];
    uint32_t len[BUSTER_WF_HX_NAMES];
    uint32_t types;     // the identifiers that have to be typedefs' names here
    uint32_t type[BUSTER_WF_HX_NAMES];
};

// What is known of a text: a bit for the two places where it was read, and for what it is there.
#define BUSTER_WF_HX_HEAD 1u     // it was read as what stands in front of a function's name
#define BUSTER_WF_HX_PROTOTYPE 2u
#define BUSTER_WF_HX_INLINE 4u   // ... and a body may follow
#define BUSTER_WF_HX_BEHIND_CALL 8u // it was read as what stands behind the parameters
#define BUSTER_WF_HX_TAIL 16u

// The place of TEXT, of up to 64 bytes with zeros behind them, among those that were read.
static inline __attribute__((always_inline)) uint32_t wf_hx_text_slot(__m512i text, uint32_t len)
{
    const __m512i a = _mm512_aesenc_epi128(text, _mm512_set1_epi64((long long)BUSTER_WF_HX_MULTIPLIER));
    const __m256i b = _mm256_xor_si256(_mm512_castsi512_si256(a), _mm512_extracti64x4_epi64(a, 1));
    const __m128i c = _mm_xor_si128(_mm256_castsi256_si128(b), _mm256_extracti128_si256(b, 1));
    return ((uint32_t)_mm_cvtsi128_si32(_mm_aesenc_si128(c, c)) + len) & (BUSTER_WF_HX_TEXTS - 1u);
}

// What is known of the LEN bytes at TEXT, or 0.
static inline __attribute__((always_inline)) uint32_t wf_hx_text_says(const WfHx* hx, const uint8_t* text, uint32_t len)
{
    const __m512i t = _mm512_maskz_loadu_epi8((__mmask64)_bzhi_u64(~UINT64_C(0), len < 64u ? len : 64u), (const void*)text);
    const uint32_t slot = wf_hx_text_slot(t, len);
    const bool same = (hx->text_len[slot] == len + 1u) & (_mm512_cmpneq_epi8_mask(t, _mm512_load_si512((const void*)hx->texts[slot])) == 0u);
    return same ? hx->text_says[slot] : 0u;
}

BUSTER_WF_WARM_FE
static void wf_hx_text_keep_cold(WfHx* hx, const uint8_t* text, uint32_t len, uint32_t says, uint64_t uses)
{
    if (len <= 64u)
    {
        const __m512i t = _mm512_maskz_loadu_epi8((__mmask64)_bzhi_u64(~UINT64_C(0), len), (const void*)text);
        const uint32_t slot = wf_hx_text_slot(t, len);
        const uint32_t known = wf_hx_text_says(hx, text, len);
        hx->text_len[slot] = (uint8_t)(len + 1u);
        hx->text_says[slot] = (uint8_t)(says | known);
        hx->text_uses[slot] = uses | (known != 0u ? hx->text_uses[slot] : 0u);
        _mm512_store_si512((void*)hx->texts[slot], t);
    }
}

// Reads the tokens [0, NAME] of a declaration, up to its function's name.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_learn_head_cold(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint32_t name, WfHxFound* found)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    uint8_t kinds[128];
    uint64_t uses = 0u;
    uint64_t gone = 0u;
    uint32_t says = BUSTER_WF_HX_HEAD;
    const __m512i v = _mm512_loadu_si512((const void*)raw);
    const uint64_t names = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_IDENT)) & _bzhi_u64(~UINT64_C(0), name);
    _mm512_storeu_si512((void*)kinds, v);
    memset(kinds + 64u, 0, 64u);
    const uint64_t maybe = wf_hx_names(hx, src, data, lens, names, kinds);
    bool ok = true;
    hx->stat_learned += 1u;
    for (uint64_t m = names; m != 0u && ok; m &= m - 1u)
    {
        const uint32_t t = (uint32_t)_tzcnt_u64(m);
        if (((maybe >> t) & 1u) != 0u)
        {
            const WfHxClass* const c = wf_hx_class(eng, data[t], lens[t]);
            ok = c->kind <= WF_HX_GONE || (c->call && raw[t + 1u] != WF_TOK_LPAREN);
            kinds[t] = c->kind == WF_HX_ONE ? c->token : kinds[t];
            gone |= c->kind == WF_HX_GONE || c->kind == WF_HX_EMPTY ? UINT64_C(1) << t : 0u;
            uses |= c->uses;
        }
        wf_hx_add_known(hx, wf_hx_key(src + data[t], lens[t]).hash);
    }
    if (ok)
    {
        const uint64_t keep = _bzhi_u64(~gone, name + 1u);
        const uint32_t n = (uint32_t)__builtin_popcountll(keep);
        const __m512i w = _mm512_maskz_compress_epi8((__mmask64)keep, _mm512_loadu_si512((const void*)kinds));
        const WfHxHead head = wf_hx_head(w, n);
        _mm512_storeu_si512((void*)kinds, w);
        ok = head.name == n - 1u && !head.typedefs && wf_hx_neighbours(src, kinds, NULL, NULL, n);
        says |= ok ? BUSTER_WF_HX_PROTOTYPE | (head.statics && head.inlines ? BUSTER_WF_HX_INLINE : 0u) : 0u;
        if (ok && head.type < 64u)
        {
            const uint32_t t = (uint32_t)_tzcnt_u64(_pdep_u64(UINT64_C(1) << head.type, keep));
            found->type[found->types] = wf_intern_one(eng, src + data[t], lens[t], NULL);
            found->types += 1u;
        }
    }
    wf_hx_text_keep_cold(hx, src + data[0], data[name] - data[0], says, uses);
    return says;
}

// Reads the tokens [AT, END) between a function's parameters and its `;`: attributes that only advise.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_learn_tail_cold(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint32_t at, uint32_t end)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    uint8_t kinds[128];
    uint64_t uses = 0u;
    const uint32_t start = data[at - 1u] + 1u;
    const uint64_t in = _bzhi_u64(~UINT64_C(0), end) & ~_bzhi_u64(~UINT64_C(0), at);
    const __m512i v = _mm512_loadu_si512((const void*)raw);
    const uint64_t names = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_IDENT)) & in;
    const uint64_t lparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & in;
    const uint64_t rparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RPAREN)) & in;
    _mm512_storeu_si512((void*)kinds, v);
    memset(kinds + 64u, 0, 64u);
    const uint64_t maybe = wf_hx_names(hx, src, data, lens, names, kinds);
    bool ok = true;
    hx->stat_learned += 1u;
    while (at < end && ok)
    {
        const WfHxClass* const c = ((maybe >> at) & 1u) != 0u ? wf_hx_class(eng, data[at], lens[at]) : NULL;
        const uint8_t kind = c != NULL && c->kind == WF_HX_ONE ? c->token : kinds[at];
        const bool call = c != NULL && c->kind == WF_HX_CALL;
        const uint32_t commas_of = call ? c->commas : 0u;
        const bool more = call && c->more;
        uses |= c != NULL ? c->uses : 0u;
        if (raw[at] == WF_TOK_IDENT)
        {
            wf_hx_add_known(hx, wf_hx_key(src + data[at], lens[at]).hash);
        }
        if (c != NULL && (c->kind == WF_HX_GONE || c->kind == WF_HX_EMPTY))
        {
            at += 1u;
        }
        else if ((call || kind == WF_TOK_KW_ATTRIBUTE) && raw[at + 1u] == WF_TOK_LPAREN)
        {
            const uint32_t e = wf_hx_group_end(lparen, rparen, at + 1u);
            uint32_t commas = 0u;
            uint32_t depth = 0u;
            ok = e <= end;
            for (uint32_t i = at + 1u; i < e && ok; i += 1u)
            {
                uint8_t k = kinds[i];
                if (((maybe >> i) & 1u) != 0u)
                {
                    const WfHxClass* const inner = wf_hx_class(eng, data[i], lens[i]);
                    ok = inner->kind == WF_HX_NAME || inner->kind == WF_HX_ONE;
                    k = inner->kind == WF_HX_ONE ? inner->token : k;
                    uses |= inner->uses;
                }
                depth += k == WF_TOK_LPAREN ? 1u : (k == WF_TOK_RPAREN ? UINT32_MAX : 0u);
                commas += k == WF_TOK_COMMA && depth == 1u ? 1u : 0u;
                ok = ok && (k == WF_TOK_LPAREN || k == WF_TOK_RPAREN || k == WF_TOK_COMMA || k == WF_TOK_INT || k == WF_TOK_STR || k == WF_TOK_IDENT || k == WF_TOK_KW_CONST);
                if (k == WF_TOK_IDENT && ok)
                {
                    const uint32_t acts = call ? (uint32_t)WF_ATTR_NONE : wf_attr_kind(src + data[i], lens[i]);
                    ok = acts == WF_ATTR_NONE || acts == WF_ATTR_ALWAYS_INLINE || acts == WF_ATTR_NORETURN;
                    wf_hx_add_known(hx, wf_hx_key(src + data[i], lens[i]).hash);
                }
            }
            // A macro's arguments go where the stand-ins went. Only their number has to be right.
            ok = ok && (call ? commas == commas_of || (more && commas > commas_of) : raw[at + 2u] == WF_TOK_LPAREN && raw[e - 2u] == WF_TOK_RPAREN);
            at = e;
        }
        else
        {
            ok = false;
        }
    }
    const uint32_t says = BUSTER_WF_HX_BEHIND_CALL | (ok ? BUSTER_WF_HX_TAIL : 0u);
    wf_hx_text_keep_cold(hx, src + start, data[end] - start, says, uses);
    return says;
}

// Whether the call of a macro at token T, before END, gives COMMAS + 1 arguments that an expression can hold.
BUSTER_WF_WARM_FE
static bool wf_hx_call_fits_cold(const uint8_t* raw, uint32_t t, uint32_t end, uint32_t commas)
{
    uint32_t depth = 0u;
    uint32_t p = t + 1u;
    bool ok = p < end && raw[p] == WF_TOK_LPAREN && raw[p + 1u] != WF_TOK_RPAREN;
    do
    {
        const uint8_t k = raw[p];
        depth += k == WF_TOK_LPAREN ? 1u : (k == WF_TOK_RPAREN ? UINT32_MAX : 0u);
        commas -= k == WF_TOK_COMMA && depth == 1u ? 1u : 0u;
        ok = ok && k != WF_TOK_LBRACE && k != WF_TOK_RBRACE && k != WF_TOK_SEMI;
        p += 1u;
    }
    while (ok && depth != 0u && p < end);
    return ok && depth == 0u && commas == 0u;
}

// The names MAYBE among the tokens from C on, of the parameters or the body before token END, may be macros. Writes the kinds of those that stand for
// one token. False when one of them stands for more, other than an expression.
BUSTER_WF_WARM_FE __attribute__((noinline))
static bool wf_hx_resolve_cold(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint64_t maybe, uint32_t c, uint32_t end, uint8_t* kinds)
{
    bool ok = true;
    while (maybe != 0u && ok)
    {
        const uint32_t t = c + (uint32_t)_tzcnt_u64(maybe);
        maybe &= maybe - 1u;
        const WfHxClass* const s = wf_hx_class(eng, data[t], lens[t]);
        ok = s->kind <= WF_HX_ONE || (s->call && raw[t + 1u] != WF_TOK_LPAREN) || (s->kind == WF_HX_EXPR && wf_hx_call_fits_cold(raw, t, end, s->commas));
        kinds[t] = s->kind == WF_HX_ONE ? s->token : kinds[t];
    }
    return ok;
}

// Whether the tokens [FROM, END) of a declaration, from its name or its parameters' `(` on, pass what is asked of a function that is never used. The first
// one has to stand for itself.
static inline __attribute__((always_inline)) bool wf_hx_inside(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint32_t from, uint32_t end)
{
    const uint8_t* const src = eng->src;
    uint8_t kinds[BUSTER_WF_HX_ITEM_TOKENS + 256u];
    bool ok = true;
    uint32_t c = from;
    do
    {
        const uint32_t left = end - c;
        const __m512i v = _mm512_loadu_si512((const void*)(raw + c));
        const uint64_t names = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_IDENT)) & _bzhi_u64(~UINT64_C(0), left < 64u ? left : 64u);
        _mm512_storeu_si512((void*)(kinds + c), v);
        const uint64_t maybe = wf_hx_names(eng->hx, src, data + c, lens + c, names, kinds + c);
        if (BUSTER_UNLIKELY(maybe != 0u))
        {
            ok = ok && wf_hx_resolve_cold(eng, raw, data, lens, maybe, c, end, kinds) && (c != from || (maybe & 1u) == 0u || wf_hx_class(eng, data[from], lens[from])->kind == WF_HX_NAME);
        }
        c += 64u;
    }
    while (c < end);
    return ok && kinds[from] == raw[from] && wf_hx_nested(kinds + from, end - from) && wf_hx_neighbours(src, kinds + from, data + from, lens + from, end - from);
}

// The place behind the `}` that closes the `{` at token AT, or 0 when it isn't among the LEFT tokens or too far away.
static inline __attribute__((always_inline)) uint32_t wf_hx_body_end(const uint8_t* raw, uint32_t at, uint32_t left)
{
    const uint32_t most = left < BUSTER_WF_HX_ITEM_TOKENS ? left : BUSTER_WF_HX_ITEM_TOKENS;
    uint32_t depth = 0u;
    uint32_t end = 0u;
    for (uint32_t t = at; t < most && end == 0u; t += 64u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(raw + t));
        const uint64_t in = _bzhi_u64(~UINT64_C(0), most - t < 64u ? most - t : 64u);
        const uint64_t opens = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACE)) & in;
        uint64_t closes = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RBRACE)) & in;
        uint32_t passed = 0u;
        while (closes != 0u && end == 0u)
        {
            const uint32_t p = (uint32_t)_tzcnt_u64(closes);
            passed += 1u;
            end = depth + (uint32_t)__builtin_popcountll(_bzhi_u64(opens, p)) == passed ? t + p + 1u : 0u;
            closes &= closes - 1u;
        }
        depth += (uint32_t)__builtin_popcountll(opens) - passed;
    }
    return end;
}

// ---------------------------------------------------------------------------
// Calls of macros that stand for declarations
// ---------------------------------------------------------------------------

// `M (a,, (int __x)) __wur;` as its tokens say.
typedef struct WfHxCall WfHxCall;
struct WfHxCall
{
    uint32_t args;
    uint32_t close; // the first token behind the `)`
    uint32_t stop;  // the `;`
    uint8_t kind[BUSTER_WF_HX_ARGS];
    uint8_t from[BUSTER_WF_HX_ARGS];
    uint8_t to[BUSTER_WF_HX_ARGS];
};

// Splits the call that starts with token 0. False when its end isn't among the first 64 of the LEFT tokens, or it has too many arguments.
static inline __attribute__((always_inline)) bool wf_hx_split_call(const uint8_t* raw, uint32_t left, WfHxCall* call)
{
    const uint64_t in = _bzhi_u64(~UINT64_C(0), left < 64u ? left : 64u);
    const __m512i v = _mm512_loadu_si512((const void*)raw);
    const uint64_t lparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & in;
    const uint64_t rparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RPAREN)) & in;
    const uint64_t semi = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) & in;
    const uint64_t comma = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_COMMA)) & in;
    const uint32_t close = wf_hx_group_end(lparen, rparen, 1u);
    const uint32_t stop = close < 64u ? (uint32_t)_tzcnt_u64(semi & ~_bzhi_u64(~UINT64_C(0), close)) : 64u;
    bool ok = stop < 64u && (semi & _bzhi_u64(~UINT64_C(0), close)) == 0u;
    call->args = 0u;
    call->close = close;
    call->stop = stop;
    if (ok)
    {
        uint64_t groups = lparen & _bzhi_u64(~UINT64_C(0), close) & ~UINT64_C(3);
        uint64_t inner = 0u;
        while (groups != 0u)
        {
            const uint32_t p = (uint32_t)_tzcnt_u64(groups);
            const uint64_t group = _bzhi_u64(~UINT64_C(0), wf_hx_group_end(lparen, rparen, p)) & ~_bzhi_u64(~UINT64_C(0), p);
            inner |= group;
            groups &= ~group;
        }
        uint64_t ends = (comma & _bzhi_u64(~UINT64_C(0), close - 1u) & ~inner) | (UINT64_C(1) << (close - 1u));
        uint32_t from = 2u;
        ok = (uint32_t)__builtin_popcountll(ends) <= BUSTER_WF_HX_ARGS;
        for (uint32_t a = 0u; ends != 0u && ok; a += 1u)
        {
            const uint32_t to = (uint32_t)_tzcnt_u64(ends);
            ends &= ends - 1u;
            const bool group = to > from && raw[from] == WF_TOK_LPAREN && wf_hx_group_end(lparen, rparen, from) == to;
            const uint32_t kind = group ? WF_HX_ARG_GROUP : (to == from + 1u && raw[from] == WF_TOK_IDENT ? WF_HX_ARG_NAME : WF_HX_ARG_TEXT);
            call->kind[a] = (uint8_t)(to == from ? WF_HX_ARG_NONE : kind);
            call->from[a] = (uint8_t)from;
            call->to[a] = (uint8_t)to;
            call->args = a + 1u;
            from = to + 1u;
        }
    }
    return ok;
}

// The text of an argument, or of what stands between the call and its `;`.
static inline uint32_t wf_hx_text_end(const uint32_t* data, const uint8_t* lens, uint32_t token)
{
    return data[token] + lens[token];
}

// Whether the tokens' call is one like F's.
static inline __attribute__((always_inline)) bool wf_hx_form_fits(const WfEngine* eng, const WfHxForm* f, const WfHxCall* call, const uint32_t* data, const uint8_t* lens)
{
    const uint8_t* const src = eng->src;
    const uint32_t tail = data[call->close - 1u] + 1u;
    bool ok = f->args == call->args && f->len == lens[0] && wf_eq_bytes(src + f->at, src + data[0], f->len) && f->tail_len == data[call->stop] - tail &&
              wf_eq_bytes(src + f->tail_at, src + tail, f->tail_len);
    for (uint32_t a = 0u; a < f->args && ok; a += 1u)
    {
        ok = f->arg_kind[a] == call->kind[a];
        if (f->arg_kind[a] == WF_HX_ARG_TEXT)
        {
            const uint32_t at = data[call->from[a]];
            ok = call->kind[a] != WF_HX_ARG_NONE && f->arg_len[a] == wf_hx_text_end(data, lens, call->to[a] - 1u) - at && wf_eq_bytes(src + f->arg_at[a], src + at, f->arg_len[a]);
        }
    }
    return ok;
}

// Whether the name at token T is no keyword and no macro's.
static inline bool wf_hx_is_plain(WfEngine* eng, const uint32_t* data, const uint8_t* lens, uint32_t t)
{
    uint8_t kind = WF_TOK_IDENT;
    const uint64_t maybe = wf_hx_names(eng->hx, eng->src, data + t, lens + t, 1u, &kind);
    return kind == WF_TOK_IDENT && (maybe == 0u || wf_hx_class(eng, data[t], lens[t])->kind == WF_HX_NAME);
}

// Puts N's name for the argument of LEN bytes at ARG to OUT, which has room for 80 bytes. Returns its length.
static inline __attribute__((always_inline)) uint32_t wf_hx_make_name(const WfHxName* n, const uint8_t* arg, uint32_t len, uint8_t* out)
{
    _mm_storeu_si128((__m128i*)out, _mm_loadu_si128((const __m128i*)n->before));
    _mm256_storeu_si256((__m256i*)(out + n->before_len), _mm256_loadu_si256((const __m256i*)arg));
    _mm_storeu_si128((__m128i*)(out + n->before_len + len), _mm_loadu_si128((const __m128i*)n->behind));
    return n->before_len + len + n->behind_len;
}

// Whether NAME is a macro that stands for nothing.
BUSTER_WF_WARM_FE
static bool wf_hx_is_empty_cold(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    uint32_t hash = 0u;
    const uint32_t id = wf_lookup_ident_claim_src(eng, name, len, &hash);
    return id != 0u && wf_hx_is_macro(eng, id) && eng->macros[wf_mid_of(eng, id)].mac_kind == WF_MAC_EMPTY;
}

// Splits the name of identifier ID, which was pasted of a stand-in, at that. False when it has none, or two.
BUSTER_WF_WARM_FE
static bool wf_hx_split_name_cold(const WfEngine* eng, uint32_t id, WfHxName* n)
{
    const uint8_t* const name = wf_ident_ptr(eng, id);
    const uint32_t len = eng->ident_str_len[id];
    uint32_t at = 0u;
    while (at < len && name[at] != BUSTER_WF_HX_STAND_IN)
    {
        at += 1u;
    }
    const uint32_t behind = at + 2u;
    bool ok = behind <= len && at <= BUSTER_WF_HX_AFFIX && len - behind <= BUSTER_WF_HX_AFFIX;
    for (uint32_t i = behind; i < len && ok; i += 1u)
    {
        ok = name[i] != BUSTER_WF_HX_STAND_IN;
    }
    memset(n, 0, sizeof(*n));
    if (ok)
    {
        n->before_len = (uint8_t)at;
        n->behind_len = (uint8_t)(len - behind);
        n->arg = (uint8_t)(name[at + 1u] - BUSTER_WF_HX_STAND_IN - 1u);
        memcpy(n->before, name, at);
        memcpy(n->behind, name + behind, len - behind);
    }
    return ok;
}

// Reads the N tokens that a call and what stands behind it stand for, up to its `;`. ids has the identifiers of F's names. Returns the number of the
// argument that has to be the same text each time, or BUSTER_WF_HX_ARGS. Without a name in F the call stays.
BUSTER_WF_WARM_FE
static uint32_t wf_hx_read_form_cold(WfEngine* eng, WfHxForm* f, uint32_t* ids, const WfPpTok* toks, uint32_t n, WfHxFound* found)
{
    const WfHx* const hx = eng->hx;
    uint8_t kinds[512 + 128];
    uint32_t text = BUSTER_WF_HX_ARGS;
    uint32_t declared = 0u;
    bool ok = n != 0u && n <= 512u;
    memset(kinds, 0, sizeof(kinds));
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        kinds[i] = toks[i].kind;
        const uint32_t a = kinds[i] == WF_TOK_IDENT ? toks[i].data - hx->stand_ins : BUSTER_WF_HX_ARGS;
        // A list of parameters stands behind a name, in parentheses. An argument that goes elsewhere is a text.
        if (a < BUSTER_WF_HX_ARGS && f->arg_kind[a] == WF_HX_ARG_GROUP)
        {
            text = !(i >= 2u && toks[i - 2u].kind == WF_TOK_IDENT && toks[i - 1u].kind == WF_TOK_LPAREN && toks[i + 1u].kind == WF_TOK_RPAREN) ? a : text;
        }
    }
    uint32_t t = 0u;
    while (t < n && ok && text == BUSTER_WF_HX_ARGS)
    {
        uint32_t p = t;
        while (p < n && kinds[p] != WF_TOK_LPAREN && kinds[p] != WF_TOK_SEMI)
        {
            p += 1u;
        }
        ok = p < n && kinds[p] == WF_TOK_LPAREN && p - t >= 2u && p - t <= 64u;
        uint32_t e = p;
        uint32_t depth = 0u;
        do
        {
            depth += kinds[e] == WF_TOK_LPAREN ? 1u : (kinds[e] == WF_TOK_RPAREN ? UINT32_MAX : 0u);
            e += 1u;
        }
        while (ok && depth != 0u && e < n);
        uint32_t q = e;
        while (q < n && kinds[q] != WF_TOK_SEMI)
        {
            q += 1u;
        }
        ok = ok && depth == 0u && q < n;
        if (ok)
        {
            const uint32_t words = p - t;
            const WfHxHead head = wf_hx_head(_mm512_maskz_loadu_epi8((__mmask64)_bzhi_u64(~UINT64_C(0), words), (const void*)(kinds + t)), words);
            uint32_t name = 0u;
            while (name < f->names && (f->name[name].made == WF_HX_MADE_EMPTY || ids[name] != toks[p - 1u].data))
            {
                name += 1u;
            }
            ok = head.name == words - 1u && !head.typedefs && name < f->names && found->types < BUSTER_WF_HX_NAMES && wf_hx_neighbours(eng->src, kinds + t, NULL, NULL, words) &&
                 wf_hx_nested(kinds + p, e - p) && wf_hx_neighbours(eng->src, kinds + p, NULL, NULL, e - p) && wf_hx_only_attributes_cold(eng, toks + e, q - e);
            if (ok)
            {
                f->name[name].made = WF_HX_MADE_DECLARED;
                declared += 1u;
                if (head.type < 64u)
                {
                    const uint32_t type = toks[t + head.type].data;
                    text = wf_hx_is_stand_in(hx, type) ? type - hx->stand_ins : text;
                    found->type[found->types] = type;
                    found->types += 1u;
                }
            }
        }
        t = q + 1u;
    }
    f->names = ok && declared != 0u ? f->names : 0u;
    return ok ? text : BUSTER_WF_HX_ARGS;
}

// Finds out what a call like the one at token 0 stands for, by expanding it with stand-ins for its names and lists of parameters.
BUSTER_WF_WARM_FE __attribute__((noinline))
static WfHxForm* wf_hx_learn_form_cold(WfEngine* eng, const uint32_t* data, const uint8_t* lens, const WfHxCall* call, uint64_t key, WfHxFound* found)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    const uint32_t tail = data[call->close - 1u] + 1u;
    WfHxForm f = { .at = data[0], .len = lens[0], .args = call->args, .tail_at = tail, .tail_len = data[call->stop] - tail };
    uint32_t hash = 0u;
    uint32_t text = BUSTER_WF_HX_ARGS;
    const uint32_t id = wf_lookup_ident_claim_src(eng, src + data[0], lens[0], &hash);
    bool ok = id != 0u && wf_hx_is_macro(eng, id) && wf_hx_uses_cold(eng, id, &f.uses) && eng->macros[wf_mid_of(eng, id)].mac_kind == WF_MAC_FUNC;
    hx->stat_learned += 1u;
    for (uint32_t a = 0u; a < f.args; a += 1u)
    {
        const uint32_t from = call->from[a];
        const bool none = call->kind[a] == WF_HX_ARG_NONE;
        f.arg_kind[a] = call->kind[a] == WF_HX_ARG_NAME && !wf_hx_is_plain(eng, data, lens, from) ? (uint8_t)WF_HX_ARG_TEXT : call->kind[a];
        f.arg_at[a] = none ? 0u : data[from];
        f.arg_len[a] = none ? 0u : wf_hx_text_end(data, lens, call->to[a] - 1u) - data[from];
    }
    do
    {
        WfPpTok in[256];
        WfPpTok out[512];
        uint32_t ids[BUSTER_WF_HX_NAMES] = { 0 };
        uint32_t n = 2u;
        if (text < BUSTER_WF_HX_ARGS)
        {
            f.arg_kind[text] = WF_HX_ARG_TEXT;
            text = BUSTER_WF_HX_ARGS;
        }
        f.names = 0u;
        found->types = 0u;
        in[0] = (WfPpTok){ .kind = WF_TOK_MACRO_IDENT, .data = id };
        in[1] = (WfPpTok){ .kind = WF_TOK_LPAREN, .len = 1u };
        for (uint32_t a = 0u; a <= f.args && ok; a += 1u)
        {
            // The last round is for what stands behind the call.
            const bool last = a == f.args;
            const uint32_t kind = last ? (uint32_t)WF_HX_ARG_TEXT : f.arg_kind[a];
            if (a != 0u)
            {
                in[n++] = (WfPpTok){ .kind = last ? WF_TOK_RPAREN : WF_TOK_COMMA, .len = 1u };
            }
            if (kind == WF_HX_ARG_NAME)
            {
                in[n++] = (WfPpTok){ .kind = WF_TOK_IDENT, .data = wf_hx_stand_in_cold(eng, a) };
            }
            else if (kind == WF_HX_ARG_GROUP)
            {
                in[n++] = (WfPpTok){ .kind = WF_TOK_LPAREN, .len = 1u };
                in[n++] = (WfPpTok){ .kind = WF_TOK_IDENT, .data = wf_hx_stand_in_cold(eng, a) };
                in[n++] = (WfPpTok){ .kind = WF_TOK_RPAREN, .len = 1u };
            }
            else if (kind == WF_HX_ARG_TEXT && (last ? f.tail_len : f.arg_len[a]) != 0u)
            {
                const uint32_t at = last ? f.tail_at : f.arg_at[a];
                const uint32_t room = 200u - n;
                const uint32_t some = wf_pp_lex_buffer_cold(eng, src + at, last ? f.tail_len : f.arg_len[a], at, false, in + n, room);
                ok = some < room && !eng->failed;
                for (uint32_t i = 0u; i < some && ok; i += 1u)
                {
                    const uint8_t k = in[n + i].kind;
                    ok = k != WF_TOK_IDENT && k != WF_TOK_MACRO_IDENT ? k <= WF_TOK_KW_LAST : wf_hx_uses_cold(eng, in[n + i].data, &f.uses);
                }
                n += some;
            }
            ok = ok && n < 180u;
        }
        (void)wf_hx_stand_in_cold(eng, 0u);
        in[n++] = (WfPpTok){ .kind = WF_TOK_SEMI, .len = 1u };
        uint32_t count = ok ? wf_hx_expand_cold(eng, in, n, out, 500u) : UINT32_MAX;
        ok = count != UINT32_MAX;
        // The names that it makes: of a stand-in alone, and those that it pastes.
        const uint32_t pasted = ok ? hx->pasted_count : 0u;
        for (uint32_t i = 0u; i < f.args + pasted && ok; i += 1u)
        {
            const uint32_t made = i < f.args ? hx->stand_ins + i : hx->pasted[i - f.args];
            uint32_t same = 0u;
            while (same < f.names && ids[same] != made)
            {
                same += 1u;
            }
            if ((i >= f.args || f.arg_kind[i] == WF_HX_ARG_NAME) && same == f.names)
            {
                WfHxName name;
                const bool split = wf_hx_split_name_cold(eng, made, &name);
                if (split && f.names < BUSTER_WF_HX_NAMES && f.arg_kind[name.arg] == WF_HX_ARG_NAME && f.arg_len[name.arg] <= 32u)
                {
                    // Of this call's argument it may make a macro's name, like the __DECL_SIMD_acos of <math.h>.
                    uint8_t real[96] = { 0 };
                    const uint32_t len = wf_hx_make_name(&name, src + f.arg_at[name.arg], f.arg_len[name.arg], real + 8u);
                    const WfHxKey k = wf_hx_key(real + 8u, len);
                    name.made = WF_HX_MADE_PLAIN;
                    if (wf_hx_filter_has(hx, k.hash))
                    {
                        name.made = wf_hx_is_empty_cold(eng, real + 8u, len) ? (uint8_t)WF_HX_MADE_EMPTY : name.made;
                    }
                    ids[f.names] = made;
                    f.name[f.names] = name;
                    f.names += 1u;
                }
                else
                {
                    ok = !split && memchr(wf_ident_ptr(eng, made), BUSTER_WF_HX_STAND_IN, eng->ident_str_len[made]) == NULL && wf_hx_uses_cold(eng, made, &f.uses);
                }
            }
        }
        // What is a macro that stands for nothing isn't there.
        uint32_t w = 0u;
        for (uint32_t i = 0u; i < count && ok; i += 1u)
        {
            bool gone = false;
            for (uint32_t k = 0u; k < f.names && out[i].kind == WF_TOK_IDENT; k += 1u)
            {
                gone = gone || (ids[k] == out[i].data && f.name[k].made == WF_HX_MADE_EMPTY);
            }
            out[w] = out[i];
            w += gone ? 0u : 1u;
        }
        out[w] = (WfPpTok){ .kind = 0u };
        text = ok ? wf_hx_read_form_cold(eng, &f, ids, out, w, found) : BUSTER_WF_HX_ARGS;
        f.names = ok ? f.names : 0u;
    }
    while (text < BUSTER_WF_HX_ARGS && !eng->failed);
    uint32_t slot = 0u;
    while (slot < hx->form_count && hx->form_key[slot] != 0u)
    {
        slot += 1u;
    }
    if (slot == hx->form_count)
    {
        slot = hx->form_count < BUSTER_WF_HX_FORMS ? slot : hx->stat_learned & (BUSTER_WF_HX_FORMS - 1u);
        hx->form_count += hx->form_count < BUSTER_WF_HX_FORMS ? 1u : 0u;
    }
    hx->forms[slot] = f;
    hx->form_key[slot] = key;
    found->types = f.names != 0u ? found->types : 0u;
    return &hx->forms[slot];
}

// Reads a declaration that is the call of a macro, `__MATHCALL (acos,, (_Mdouble_ __x));`.
BUSTER_WF_WARM_FE __attribute__((noinline))
static enum WfHxVerdict wf_hx_call(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint32_t left, WfHxFound* found)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    enum WfHxVerdict verdict = WF_HX_UNKNOWN;
    WfHxCall call;
    const WfHxKey key = wf_hx_key(src + data[0], lens[0]);
    if (wf_hx_filter_has(hx, key.hash) && wf_hx_split_call(raw, left, &call))
    {
        const __m512i v = _mm512_set1_epi64((long long)key.key);
        const WfHxForm* f = NULL;
        for (uint32_t i = 0u; i < hx->form_count && f == NULL; i += 8u)
        {
            for (uint32_t m = _mm512_cmpeq_epi64_mask(_mm512_load_si512((const void*)(hx->form_key + i)), v); m != 0u && f == NULL; m &= m - 1u)
            {
                const WfHxForm* const some = &hx->forms[i + _tzcnt_u32(m)];
                f = wf_hx_form_fits(eng, some, &call, data, lens) ? some : NULL;
            }
        }
        f = f != NULL ? f : wf_hx_learn_form_cold(eng, data, lens, &call, key.key, found);
        bool ok = f->names != 0u && !eng->failed;
        for (uint32_t a = 0u; a < f->args && ok; a += 1u)
        {
            const uint32_t from = call.from[a];
            ok = f->arg_kind[a] == WF_HX_ARG_NAME ? lens[from] <= 32u && wf_hx_is_plain(eng, data, lens, from) : ok;
            ok = f->arg_kind[a] == WF_HX_ARG_GROUP ? wf_hx_inside(eng, raw, data, lens, from, call.to[a]) : ok;
        }
        for (uint32_t i = 0u; i < f->names && ok; i += 1u)
        {
            const WfHxName* const n = &f->name[i];
            const uint32_t arg = call.from[n->arg];
            uint8_t name[96];
            _mm_storeu_si128((__m128i*)name, _mm_setzero_si128());
            const uint32_t len = wf_hx_make_name(n, src + data[arg], lens[arg], name + 8u);
            const WfHxKey k = wf_hx_key(name + 8u, len);
            wf_hx_add_known(hx, k.hash);
            if (n->made == WF_HX_MADE_EMPTY)
            {
                ok = wf_hx_is_empty_cold(eng, name + 8u, len);
            }
            else
            {
                ok = !wf_hx_filter_has(hx, k.hash);
                if (n->made == WF_HX_MADE_DECLARED && ok)
                {
                    ok = wf_hx_is_new(eng, name + 8u, len, &found->hash[found->notes]);
                    found->len[found->notes] = len;
                    found->notes += 1u;
                }
            }
#ifdef WF_HX_DEBUG
            if (!ok) { fprintf(stderr, "HXN %.*s made %u filter %d\n", (int)len, (const char*)name + 8, n->made, wf_hx_filter_has(hx, k.hash)); }
#endif
        }
#ifdef WF_HX_DEBUG
        fprintf(stderr, "HXF %.*s names %u ok %d", (int)(data[call.stop] - data[0]), (const char*)src + data[0], f->names, ok);
        for (uint32_t i = 0u; i < f->names; i += 1u) { fprintf(stderr, " [%.*s|%u|%.*s %u]", f->name[i].before_len, (const char*)f->name[i].before, f->name[i].arg, f->name[i].behind_len, (const char*)f->name[i].behind, f->name[i].made); }
        fprintf(stderr, " .\n");
#endif
        found->end = call.stop + 1u;
        verdict = ok ? WF_HX_WAITS : WF_HX_STAYS;
    }
    return verdict;
}

// ---------------------------------------------------------------------------
// Behind the lexer
// ---------------------------------------------------------------------------

// Reads the declaration that starts at token 0 of LEFT: a prototype, an inline function, or a macro's call.
BUSTER_WF_WARM_FE __attribute__((noinline))
static enum WfHxVerdict wf_hx_declaration(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint32_t left, WfHxFound* found)
{
    const WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    const uint64_t in = _bzhi_u64(~UINT64_C(0), left < 64u ? left : 64u);
    const __m512i v = _mm512_loadu_si512((const void*)raw);
    const uint64_t lparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & in;
    const uint64_t rparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RPAREN)) & in;
    const uint64_t bodies = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACE)) & in;
    const uint64_t stops = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) & in) | bodies;
    const uint32_t open = (uint32_t)_tzcnt_u64(lparen | stops);
    enum WfHxVerdict verdict = WF_HX_UNKNOWN;
    found->notes = 0u;
    found->types = 0u;
    found->function = false;
    if (raw[0] != WF_TOK_IDENT || open - 1u >= 63u || ((lparen >> open) & 1u) == 0u || raw[open - 1u] != WF_TOK_IDENT)
    {
        // No function's.
    }
    else if (open == 1u)
    {
        verdict = wf_hx_call(eng, raw, data, lens, left, found);
    }
    else
    {
        const uint32_t name = open - 1u;
        const uint32_t close = wf_hx_group_end(lparen, rparen, open);
        const uint32_t stop = close < 64u ? (uint32_t)_tzcnt_u64(stops & ~_bzhi_u64(~UINT64_C(0), close)) : 64u;
        if (BUSTER_LIKELY(stop < 64u))
        {
            const uint32_t behind = data[close - 1u] + 1u;
            uint32_t head = wf_hx_text_says(hx, src + data[0], data[name] - data[0]);
            uint32_t tail = wf_hx_text_says(hx, src + behind, data[stop] - behind);
            if (BUSTER_UNLIKELY((head & BUSTER_WF_HX_HEAD) == 0u))
            {
                head = wf_hx_learn_head_cold(eng, raw, data, lens, name, found);
            }
            if (BUSTER_UNLIKELY((tail & BUSTER_WF_HX_BEHIND_CALL) == 0u))
            {
                tail = wf_hx_learn_tail_cold(eng, raw, data, lens, close, stop);
            }
            const bool function = ((bodies >> stop) & 1u) != 0u;
            const uint32_t end = function ? wf_hx_body_end(raw, stop, left) : stop + 1u;
            const bool form = function ? (head & BUSTER_WF_HX_INLINE) != 0u && stop == close && eng->hx_pack == 0u && end != 0u : (head & BUSTER_WF_HX_PROTOTYPE) != 0u;
#ifdef WF_HX_DEBUG
            fprintf(stderr, "HXD %.*s head %u tail %u form %d inside %d new %d\n", (int)(data[stop] - data[0]), (const char*)src + data[0], head, tail, form, form && wf_hx_inside(eng, raw, data, lens, name, function ? end : close), (int)wf_name_is_new(eng, src + data[name], lens[name], &found->hash[0]));
#endif
            if (form && (tail & BUSTER_WF_HX_TAIL) != 0u && wf_hx_inside(eng, raw, data, lens, name, function ? end : close) && !eng->failed)
            {
                verdict = wf_hx_is_new(eng, src + data[name], lens[name], &found->hash[0]) ? WF_HX_WAITS : WF_HX_STAYS;
                found->len[0] = lens[name];
                found->notes = 1u;
                found->function = function;
                found->end = end;
            }
        }
    }
    return verdict;
}

// A declaration of another form stays. It ends at a `;` outside of its brackets, or with a function's body. What its macros stand for isn't known
// here. They are taken to have as many opening brackets as closing ones, which wf_hx_check_places_cold sees to once they were expanded. *depth: how
// many brackets are open before token I, and before COUNT when there is no end.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_other(const uint8_t* kinds, uint32_t i, uint32_t count, uint32_t* depth)
{
    uint32_t end = 0u;
    uint32_t open = *depth;
    bool body = false;
    for (uint32_t c = i; c < count && end == 0u; c += 64u)
    {
        const uint32_t n = count - c < 64u ? count - c : 64u;
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + c));
        // The six brackets have the kinds 16 to 21, the opening ones even, and `;` comes next.
        uint64_t stops = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)), _mm512_set1_epi8(7)) & _bzhi_u64(~UINT64_C(0), n);
        while (stops != 0u && end == 0u)
        {
            const uint32_t p = c + (uint32_t)_tzcnt_u64(stops);
            const uint8_t k = kinds[p];
            stops &= stops - 1u;
            if (k == WF_TOK_SEMI)
            {
                end = open == 0u ? p + 1u : 0u;
            }
            else if ((k & 1u) == 0u)
            {
                body = open == 0u ? k == WF_TOK_LBRACE && p > i && kinds[p - 1u] == WF_TOK_RPAREN : body;
                open += 1u;
            }
            else
            {
                open -= open != 0u ? 1u : 0u;
                end = open == 0u && k == WF_TOK_RBRACE && body ? p + 1u : 0u;
            }
        }
    }
    *depth = open;
    return end;
}

// Whether the `}` before END closes a function's body, behind which a new declaration starts.
BUSTER_WF_WARM_FE
static bool wf_hx_ends_body_cold(const uint8_t* kinds, uint32_t end)
{
    uint32_t depth = 0u;
    uint32_t p = end;
    bool found = false;
    while (p != 0u && !found)
    {
        p -= 1u;
        depth += kinds[p] == WF_TOK_RBRACE ? 1u : (kinds[p] == WF_TOK_LBRACE ? UINT32_MAX : 0u);
        found = depth == 0u;
    }
    bool body = found && p != 0u && kinds[p - 1u] == WF_TOK_RPAREN;
    bool more = body;
    while (more)
    {
        // Behind the parameters attributes may stand. `struct __attribute__((packed)) {` has nothing but those.
        uint32_t parens = 0u;
        do
        {
            p -= 1u;
            parens += kinds[p] == WF_TOK_RPAREN ? 1u : (kinds[p] == WF_TOK_LPAREN ? UINT32_MAX : 0u);
        }
        while (p != 0u && parens != 0u);
        more = p != 0u && kinds[p - 1u] == WF_TOK_KW_ATTRIBUTE;
        p -= more ? 1u : 0u;
        body = !more || (p != 0u && kinds[p - 1u] == WF_TOK_RPAREN);
        more = more && body;
    }
    return body;
}

// Where the lexer's round starts: 1 between two declarations, 2 inside of one, 3 where that isn't known. The brackets of the tile's tokens that were seen
// are counted once.
BUSTER_WF_WARM_FE
static uint8_t wf_hx_start(WfEngine* eng)
{
    const uint8_t* const k = eng->tile->kind_buf0;
    uint32_t end = eng->hx_fill;
    int32_t depth = eng->hx_depth;
    for (uint32_t i = eng->hx_seen; i < end; i += 64u)
    {
        const uint32_t n = end - i < 64u ? end - i : 64u;
        const __m512i v = _mm512_sub_epi8(_mm512_loadu_si512((const void*)(k + i)), _mm512_set1_epi8((char)WF_TOK_LPAREN));
        const uint64_t brackets = (uint64_t)_mm512_cmplt_epu8_mask(v, _mm512_set1_epi8(6)) & _bzhi_u64(~UINT64_C(0), n);
        const uint64_t closes = (uint64_t)_mm512_test_epi8_mask(v, _mm512_set1_epi8(1));
        depth += (int32_t)__builtin_popcountll(brackets & ~closes) - (int32_t)__builtin_popcountll(brackets & closes);
    }
    eng->hx_seen = end;
    eng->hx_depth = depth;
    while (end != 0u && k[end - 1u] == WF_TOK_PRAGMA_PACK)
    {
        end -= 1u;
    }
    const bool known = depth >= 0 && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail;
    const bool between = depth == 0 && (end == 0u || k[end - 1u] == WF_TOK_SEMI || (k[end - 1u] == WF_TOK_RBRACE && wf_hx_ends_body_cold(k, end)));
    eng->hx_open = known && !between ? (uint32_t)depth : 0u;
    return known ? (between ? 1u : 2u) : 3u;
}

// Whether the text that the lexer reads is a system header's.
static inline __attribute__((always_inline)) bool wf_hx_here(const WfEngine* eng)
{
    return eng->hx_on && eng->inc_depth != 0u && wf_dep_dir_is_sys(eng, eng->inc_stack[eng->inc_depth].dir_idx) && eng->tile->kind == eng->tile->alt_kind;
}

// Puts a code into the stream: behind the lexer's tokens [start, OUT), or behind the tile's when there are none. Returns where the next token goes.
static inline uint32_t wf_hx_put(WfEngine* eng, uint32_t out, uint32_t code)
{
    WfTile* const tile = eng->tile;
    eng->hx->places += 1u;
    if (out == eng->lex_start_count)
    {
        tile->kind_buf0[eng->hx_fill] = WF_TOK_PRAGMA_PACK;
        tile->base_data[eng->hx_fill] = code;
        eng->hx_fill += 1u;
    }
    else
    {
        tile->kind[out] = WF_TOK_PRAGMA_PACK;
        tile->tok_len[out] = 0u;
        tile->data[out] = code;
        out += 1u;
    }
    return out;
}

// Takes the declarations that can wait out of the lexer's COUNT tokens, those behind eng->hx_from. PARTS: the last one may go on in the text that
// follows, which the lexer then reads again from its start. Returns how many tokens are left.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_stretch(WfEngine* eng, uint32_t count, bool parts)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    uint8_t* const kinds = tile->kind;
    uint32_t* const data = tile->data;
    uint8_t* const lens = tile->tok_len;
    if (BUSTER_UNLIKELY(!hx->filtered))
    {
        wf_hx_filter_all_cold(eng);
    }
    if (eng->hx_state == 0u)
    {
        eng->hx_state = wf_hx_start(eng);
    }
    const uint32_t from = eng->hx_from;
    uint32_t i = from;
    uint32_t out = from;
    bool more = eng->hx_state != 3u;
    while (i < count && more)
    {
        WfHxFound f;
        enum WfHxVerdict verdict = eng->hx_state == 1u ? wf_hx_declaration(eng, kinds + i, data + i, lens + i, count - i, &f) : WF_HX_UNKNOWN;
        const uint32_t start = data[i];
        const uint32_t number = hx->count + 1u;
        if (verdict == WF_HX_WAITS)
        {
            const uint32_t end = data[i + f.end - 1u] + 1u;
            verdict = start >= eng->cur_src_start && start < end && end <= eng->cur_src_end && number < BUSTER_WF_HX_MAX_ITEMS ? WF_HX_WAITS : WF_HX_STAYS;
            for (uint32_t k = 0u; k < f.types && verdict == WF_HX_WAITS; k += 1u)
            {
                if (wf_bind_sym_kind(eng->binds[f.type[k]]) != WF_SYM_TYPEDEF)
                {
                    out = wf_hx_put(eng, out, BUSTER_WF_HX_TYPE | f.type[k]);
                    hx->open = false;
                }
            }
            if (BUSTER_LIKELY(verdict == WF_HX_WAITS))
            {
                if (!hx->open)
                {
                    out = wf_hx_put(eng, out, BUSTER_WF_HX_PLACE | number);
                    hx->open = true;
                }
                hx->items[number] = (WfHxItem){ .start = start, .end = end, .macros = (uint16_t)eng->macro_count, .clock = (uint16_t)hx->clock, .functions = 2u * hx->functions + (f.function ? 1u : 0u) };
                hx->functions += f.function ? 1u : 0u;
#ifdef WF_HX_DEBUG
                fprintf(stderr, "\x01I%u\x02%.*s\x03", number, (int)(end - start), (const char*)eng->src + start);
#endif
                hx->count = number;
                for (uint32_t k = 0u; k < f.notes; k += 1u)
                {
                    if (BUSTER_UNLIKELY(!wf_late_note(eng, 0u, f.len[k] | BUSTER_WF_HX_NOTE, f.hash[k], number)))
                    {
                        wf_fail_cold(eng, "too many waiting declarations");
                    }
                }
                i += f.end;
            }
        }
        if (verdict == WF_HX_UNKNOWN && eng->hx_state == 1u && kinds[i] == WF_TOK_IDENT && wf_hx_filter_has(hx, wf_hx_key(eng->src + data[i], lens[i]).hash) &&
            wf_hx_class(eng, data[i], lens[i])->kind == WF_HX_EMPTY)
        {
            // A macro that stands for nothing, like __BEGIN_DECLS, is gone where it stands before a declaration.
            i += 1u;
        }
        else if (verdict != WF_HX_WAITS)
        {
            // With its form known, its end is too. Else it is looked for, and may lie behind the lexer's tokens.
            uint32_t end = verdict == WF_HX_STAYS ? i + f.end : wf_hx_other(kinds, i, count, &eng->hx_open);
            const bool again = end == 0u && parts && i > from;
            hx->stat_stays += again ? 0u : 1u;
            if (BUSTER_UNLIKELY(again))
            {
                eng->lex_pos = start;
                eng->hx_open = 0u;
                eng->hx_state = 1u;
                more = false;
            }
            else
            {
                eng->hx_state = end != 0u ? 1u : 2u;
                end = end != 0u ? end : count;
                const uint32_t n = end - i;
                if (out != i)
                {
                    memmove(kinds + out, kinds + i, n);
                    memmove(lens + out, lens + i, n);
                    memmove(data + out, data + i, (size_t)n * sizeof(uint32_t));
                }
                out += n;
                hx->open = false;
                i = end;
            }
        }
        more = more && !eng->failed;
    }
    if (i < count && eng->hx_state == 3u)
    {
        out = count;
        hx->open = false;
    }
    eng->hx_from = out;
    tile->count = out;
    return out;
}

// A name that is no identifier yet is used: the declarations that wait under it are needed. Another name with the same hash and length brings one
// that isn't, which changes nothing.
BUSTER_WF_WARM_FE
static void wf_hx_claim_cold(WfEngine* eng, uint32_t len, uint32_t hash)
{
    WfHx* const hx = eng->hx;
    const __m512i tag = _mm512_set1_epi32((int)(hash & 0xffff0000u));
    uint32_t row = hash & eng->late_row_mask;
    bool more = true;
    while (more)
    {
        const uint32_t* const words = eng->late_rows + (size_t)row * 16u;
        const __m512i v = _mm512_load_si512((const void*)words);
        const __mmask16 used = _mm512_test_epi32_mask(v, v);
        uint32_t same = _mm512_mask_cmpeq_epi32_mask(used, _mm512_and_si512(v, _mm512_set1_epi32((int)0xffff0000)), tag);
        while (same != 0u)
        {
            WfLateDef* const def = &eng->late_defs[words[_tzcnt_u32(same)] & 0xffffu];
            if (def->hash == hash && def->len == (len | BUSTER_WF_HX_NOTE))
            {
                const uint32_t number = def->end;
                const uint64_t bit = UINT64_C(1) << (number & 63u);
                const bool first = (hx->taken[number >> 6] & bit) == 0u;
                def->len = 0u;
                eng->late_live -= 1u;
                hx->taken[number >> 6] |= bit;
                hx->asked[number >> 6] |= first ? bit : 0u;
                hx->need_count += first ? 1u : 0u;
            }
            same &= same - 1u;
        }
        more = used == 0xffffu;
        row = (row + 1u) & eng->late_row_mask;
    }
}

// ---------------------------------------------------------------------------
// Before a tile is lowered
// ---------------------------------------------------------------------------

// `__builtin_f` stands for f, too.
BUSTER_WF_WARM_FE
static void wf_hx_builtins_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    const uint32_t end = eng->ident_count;
    for (uint32_t id = hx->named + 1u; id <= end; id += 1u)
    {
        const uint8_t* const name = wf_ident_ptr(eng, id);
        const uint32_t len = eng->ident_str_len[id];
        uint64_t first;
        memcpy(&first, name, sizeof(first));
        if (BUSTER_UNLIKELY(first == UINT64_C(0x69746c6975625f5f)) && len > 10u && len <= 66u && name[8] == 'n' && name[9] == '_')
        {
            uint32_t hash = 0u;
            if (wf_hx_is_new(eng, name + 10u, len - 10u, &hash) && wf_bloom_has(eng, hash))
            {
                wf_hx_claim_cold(eng, len - 10u, hash);
            }
        }
    }
    hx->named = end;
}

// Reads the text of the declarations that were asked for, and of those that they name in turn, into hx->kinds and hx->data, with the macros that
// there were where each stands. Each item then has its tokens' place there and their number.
BUSTER_WF_WARM_FE
static void wf_hx_read_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    const uint64_t lex_pos = eng->lex_pos;
    const uint32_t src_start = eng->cur_src_start;
    const uint32_t src_end = eng->cur_src_end;
    const uint32_t lex_start = eng->lex_start_count;
    const uint32_t spill = eng->pp_spill_tail;
    const bool stopped = eng->lex_stopped_at_dir;
    const bool raw_init = eng->lex_in_raw_init;
    const bool raw_comma = eng->lex_raw_need_comma;
    const bool saw_char = tile->saw_char;
    const uint32_t cap = tile->cap;
    uint8_t* const own_kind = tile->kind;
    uint32_t* const own_data = tile->data;
    const uint32_t own_count = tile->count;
    const uint32_t room = (tile->raw_cap < cap ? tile->raw_cap : cap) - 128u;
    const uint32_t words = (hx->count >> 6) + 1u;
    uint32_t asked = hx->need_count;
    uint32_t total = 0u;
    while (asked != 0u && !eng->failed)
    {
        // In the order of the text, in which the macros change little from one to the next.
        uint32_t count = 0u;
        const uint32_t before = hx->need_count;
        if (asked > BUSTER_WF_HX_MAX_NEED)
        {
            wf_fail_cold(eng, "too many waiting declarations are named");
        }
        for (uint32_t w = 0u; w < words && !eng->failed; w += 1u)
        {
            uint64_t m = hx->asked[w];
            hx->asked[w] = 0u;
            hx->needed[w] |= m;
            while (m != 0u)
            {
                hx->need[count] = (w << 6) + (uint32_t)_tzcnt_u64(m);
                count += 1u;
                m &= m - 1u;
            }
        }
        uint32_t done = 0u;
        while (done < count && !eng->failed)
        {
            bool chars = false;
            uint32_t n = 0u;
            bool more = true;
            const uint32_t first = done;
            const uint32_t clock = hx->items[hx->need[done]].clock;
            tile->kind = tile->alt_kind;
            tile->data = tile->alt_data;
            eng->lex_start_count = 0u;
            eng->lex_in_raw_init = false;
            eng->lex_raw_need_comma = false;
            while (more)
            {
                const WfHxItem* const item = &hx->items[hx->need[done]];
                const uint32_t len = item->end - item->start;
                more = n + len / 2u + 32u < room && item->clock == clock;
                if (more)
                {
                    // The lexer reads on behind the end, where zeros have to be. The next text goes over them.
                    const uint32_t at = wf_src_arena_alloc_cold(eng, len + 384u);
                    if (!eng->failed)
                    {
                        memcpy(eng->src_arena + at, eng->src + item->start, len);
                        memset(eng->src_arena + at + len, 0, 384u);
                        eng->src_arena_used = at + len;
                        eng->cur_src_start = at;
                        eng->cur_src_end = at + len;
                        eng->lex_pos = at;
                        eng->lex_stopped_at_dir = false;
                        tile->count = n;
                        n = wf_lex_tile_core(eng, n, room, &chars);
                        if (eng->lex_pos < eng->cur_src_end)
                        {
                            wf_fail_cold(eng, "a waiting declaration has too many tokens");
                        }
                        tile->kind[n] = WF_TOK_PRAGMA_PACK;
                        tile->tok_len[n] = 0u;
                        tile->data[n] = BUSTER_WF_HX_PLACE | hx->need[done];
                        n += 1u;
                    }
                    done += 1u;
                    more = done < count && !eng->failed;
                }
            }
            if (done == first && !eng->failed)
            {
                wf_fail_cold(eng, "a waiting declaration is too long");
            }
            if (!eng->failed)
            {
                tile->count = n;
                tile->saw_char = chars;
                memset(tile->kind + n, 0, BUSTER_WF_TILE_PAD);
                wf_intern_tile(eng, 0u);
                n = tile->count;
                wf_hx_travel_cold(eng, clock);
                // A name is a macro's when it has one there, and one that didn't come behind the item: those have higher numbers.
                uint32_t macros = UINT32_MAX;
                for (uint32_t w = (n + 63u) >> 6; w > 0u;)
                {
                    w -= 1u;
                    const uint32_t base = w << 6;
                    const __m512i v = _mm512_loadu_si512((const void*)(tile->kind + base));
                    uint64_t m = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT)) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_IDENT)) |
                                            _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK))) &
                                 _bzhi_u64(~UINT64_C(0), n - base < 64u ? n - base : 64u);
                    while (m != 0u)
                    {
                        const uint32_t t = base + 63u - (uint32_t)__builtin_clzll(m);
                        const uint32_t id = tile->data[t];
                        m &= ~(UINT64_C(1) << (t - base));
                        if (tile->kind[t] == WF_TOK_PRAGMA_PACK)
                        {
                            macros = hx->items[id & BUSTER_WF_HX_NUMBER].macros;
                        }
                        else
                        {
                            const bool macro = wf_hx_is_macro(eng, id) && wf_mid_of(eng, id) <= macros;
                            tile->kind[t] = macro ? (uint8_t)WF_TOK_MACRO_IDENT : (tile->kind[t] == WF_TOK_MACRO_IDENT ? wf_kw_kind_for_eng(eng, id) : tile->kind[t]);
                        }
                    }
                }
                uint8_t* const raw_kind = tile->kind;
                uint32_t* const raw_data = tile->data;
                tile->kind = hx->kinds;
                tile->data = hx->data;
                tile->cap = BUSTER_WF_HX_TOKENS;
                total = wf_pp_expand_raw_to_tile(eng, raw_kind, raw_data, n, 0u, total, total, true);
                tile->cap = cap;
                if (eng->pp_spill_tail != spill || eng->pp_deferred_macro)
                {
                    wf_fail_cold(eng, "waiting declarations have too many tokens");
                }
            }
        }
        asked = hx->need_count - before;
    }
    wf_hx_travel_cold(eng, BUSTER_WF_HX_NOW);
    hx->tokens = total;
    uint32_t start = 0u;
    for (uint32_t i = 0u; i < total && !eng->failed; i += 64u)
    {
        const uint32_t in = total - i < 64u ? total - i : 64u;
        for (uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_load_si512((const void*)(hx->kinds + i)), _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) & _bzhi_u64(~UINT64_C(0), in); m != 0u;
             m &= m - 1u)
        {
            const uint32_t t = i + (uint32_t)_tzcnt_u64(m);
            const uint32_t number = hx->data[t] & BUSTER_WF_HX_NUMBER;
            hx->items[number].start = start;
            hx->items[number].end = t - start;
            hx->stat_taken += 1u;
            start = t + 1u;
        }
    }
    tile->kind = own_kind;
    tile->data = own_data;
    tile->count = own_count;
    tile->saw_char = saw_char;
    eng->lex_pos = lex_pos;
    eng->cur_src_start = src_start;
    eng->cur_src_end = src_end;
    eng->lex_start_count = lex_start;
    eng->lex_stopped_at_dir = stopped;
    eng->lex_in_raw_init = raw_init;
    eng->lex_raw_need_comma = raw_comma;
}

// The next needed item from FROM on and before END, or END.
static inline uint32_t wf_hx_next_needed(const WfHx* hx, uint32_t from, uint32_t end)
{
    uint32_t w = from >> 6;
    uint64_t m = from < end ? hx->needed[w] & (~UINT64_C(0) << (from & 63u)) : 0u;
    while (m == 0u && (w + 1u) << 6 < end)
    {
        w += 1u;
        m = hx->needed[w];
    }
    const uint32_t r = m != 0u ? (w << 6) + (uint32_t)_tzcnt_u64(m) : end;
    return r < end ? r : end;
}

// The splitter took each place for one between two declarations, whatever the macros before it stand for. Now they are expanded.
BUSTER_WF_WARM_FE
static void wf_hx_check_places_cold(WfEngine* eng, uint32_t n)
{
    const WfHx* const hx = eng->hx;
    const uint8_t* const k = eng->tile->kind;
    int32_t depth = 0;
    uint32_t at = 0u;
    bool ok = true;
    for (uint32_t j = 0u; j < n && ok; j += 1u)
    {
        uint32_t place = hx->place_at[j];
        while (at < place)
        {
            const uint32_t in = place - at < 64u ? place - at : 64u;
            const __m512i v = _mm512_sub_epi8(_mm512_loadu_si512((const void*)(k + at)), _mm512_set1_epi8((char)WF_TOK_LPAREN));
            const uint64_t brackets = (uint64_t)_mm512_cmplt_epu8_mask(v, _mm512_set1_epi8(6)) & _bzhi_u64(~UINT64_C(0), in);
            const uint64_t closes = (uint64_t)_mm512_test_epi8_mask(v, _mm512_set1_epi8(1));
            depth += (int32_t)__builtin_popcountll(brackets & ~closes) - (int32_t)__builtin_popcountll(brackets & closes);
            at += in;
        }
        while (place != 0u && k[place - 1u] == WF_TOK_PRAGMA_PACK)
        {
            place -= 1u;
        }
        ok = depth == 0 && (place == 0u || k[place - 1u] == WF_TOK_SEMI || (k[place - 1u] == WF_TOK_RBRACE && wf_hx_ends_body_cold(k, place)));
    }
    if (!ok)
    {
        wf_fail_cold(eng, "a declaration waits inside of another one");
    }
}

// Writes the needed items of [FIRST, LAST) behind each other. NUMBERED: a function gets the place among the kept ones that its header gave it.
static uint32_t wf_hx_write_items(const WfHx* hx, uint8_t* kinds, uint32_t* data, uint32_t at, uint32_t first, uint32_t last, bool numbered)
{
    for (uint32_t k = wf_hx_next_needed(hx, first, last); k < last; k = wf_hx_next_needed(hx, k + 1u, last))
    {
        const WfHxItem* const item = &hx->items[k];
        const bool function = numbered && (item->functions & 1u) != 0u;
        if (function)
        {
            kinds[at] = WF_TOK_PRAGMA_PACK;
            data[at] = BUSTER_WF_HX_FUNCTION | k;
            at += 1u;
        }
        memcpy(kinds + at, hx->kinds + item->start, item->end);
        memcpy(data + at, hx->data + item->start, (size_t)item->end * sizeof(uint32_t));
        at += item->end;
        if (function)
        {
            kinds[at] = WF_TOK_PRAGMA_PACK;
            data[at] = BUSTER_WF_HX_BEHIND;
            at += 1u;
        }
    }
    return at;
}

// How many tokens wf_hx_write_items writes.
static uint32_t wf_hx_count_items(const WfHx* hx, uint32_t first, uint32_t last, bool numbered)
{
    uint32_t n = 0u;
    for (uint32_t k = wf_hx_next_needed(hx, first, last); k < last; k = wf_hx_next_needed(hx, k + 1u, last))
    {
        n += hx->items[k].end + (numbered && (hx->items[k].functions & 1u) != 0u ? 2u : 0u);
    }
    return n;
}

// Lowers the needed items before LAST, whose places were in the tiles before this one, as a tile of their own. The tile itself may start in the
// middle of an initializer.
BUSTER_WF_WARM_FE
static void wf_hx_lower_earlier_cold(WfEngine* eng, uint32_t last)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    const uint32_t n = wf_hx_count_items(hx, 1u, last, true);
    if (n != 0u)
    {
        const uint32_t at = (hx->tokens + BUSTER_WF_TILE_PAD + 63u) & ~63u;
        if (at + n + 256u > BUSTER_WF_HX_TOKENS)
        {
            wf_fail_cold(eng, "waiting declarations have too many tokens");
        }
        else
        {
            uint8_t* const own_kind = tile->kind;
            uint32_t* const own_data = tile->data;
            const uint32_t own_count = tile->count;
            const bool in_initializer = eng->stream_init.active;
            const uint32_t end = wf_hx_write_items(hx, hx->kinds, hx->data, at, 1u, last, true);
            memset(hx->kinds + end, 0, BUSTER_WF_TILE_PAD);
            tile->kind = hx->kinds + at;
            tile->data = hx->data + at;
            tile->count = end - at;
            eng->stream_init.active = false;
            eng->carry_brace = 0u;
            eng->carry_paren = 0u;
            wf_structure_tile(eng);
            // They are whole, as the last ones of a unit are.
            if (wf_lower_tile(eng, true) != tile->count)
            {
                wf_fail_cold(eng, "a waiting declaration isn't whole");
            }
            eng->stream_init.active = in_initializer;
            tile->kind = own_kind;
            tile->data = own_data;
            tile->count = own_count;
        }
    }
}

// Puts the declarations that the tile's tokens [0, END) name where the headers had them, and takes the places' codes out. In a unit that goes on
// behind this tile the functions that wait get their numbers among the kept ones, which are emitted in that order. Returns the new end.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_fill_cold(WfEngine* eng, uint32_t end, bool goes_on)
{
    WfHx* const hx = eng->hx;
    wf_hx_builtins_cold(eng);
    if (hx->need_count != 0u)
    {
        wf_hx_read_cold(eng);
    }
    uint32_t result = end;
    if (!eng->failed && (hx->need_count != 0u || hx->places != 0u))
    {
        WfTile* const tile = eng->tile;
        const uint32_t items = hx->count + 1u;
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < end && hx->places != 0u; i += 64u)
        {
            const uint32_t in = end - i < 64u ? end - i : 64u;
            for (uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(tile->kind + i)), _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) & _bzhi_u64(~UINT64_C(0), in);
                 m != 0u; m &= m - 1u)
            {
                const uint32_t t = i + (uint32_t)_tzcnt_u64(m);
                if ((tile->data[t] & (BUSTER_WF_HX_CODE_KIND | 0xc0000000u)) == BUSTER_WF_HX_PLACE)
                {
                    if (n < BUSTER_WF_HX_MAX_RUNS)
                    {
                        hx->place_at[n] = t;
                        n += 1u;
                    }
                    else
                    {
                        wf_fail_cold(eng, "too many places of waiting declarations");
                    }
                }
            }
        }
        wf_hx_check_places_cold(eng, n);
        // The codes that the tile before left over, and the items whose places it and those before it had.
        uint32_t lead = 0u;
        while (lead < end && !eng->failed && tile->kind[lead] == WF_TOK_PRAGMA_PACK && (tile->data[lead] & 0xe0000000u) == BUSTER_WF_HX_CODE &&
               (tile->data[lead] & BUSTER_WF_HX_CODE_KIND) != BUSTER_WF_HX_PLACE)
        {
            wf_hx_apply_cold(eng, tile->data[lead]);
            lead += 1u;
        }
        if (!eng->failed && hx->need_count != 0u)
        {
            wf_hx_lower_earlier_cold(eng, n != 0u ? tile->data[hx->place_at[0]] & BUSTER_WF_HX_NUMBER : items);
        }
        // Where the tokens behind each place go. Those that move down move at once, from the front.
        uint32_t to = lead != 0u ? 0u : (n != 0u ? hx->place_at[0] : end);
        uint32_t plans = 0u;
        if (lead != 0u)
        {
            hx->plans[0] = (WfHxPlan){ .first = 1u, .last = 1u, .from = lead, .n = (n != 0u ? hx->place_at[0] : end) - lead, .to = 0u, .more = 0u, .run = UINT32_MAX };
            to = hx->plans[0].n;
            plans = 1u;
        }
        for (uint32_t j = 0u; j < n && !eng->failed; j += 1u)
        {
            const uint32_t place = hx->place_at[j];
            const uint32_t first = tile->data[place] & BUSTER_WF_HX_NUMBER;
            const uint32_t last = j + 1u < n ? tile->data[hx->place_at[j + 1u]] & BUSTER_WF_HX_NUMBER : items;
            const uint32_t functions = (last < items ? hx->items[last].functions >> 1 : hx->functions) - (hx->items[first].functions >> 1);
            const bool numbered = goes_on && functions != 0u;
            WfHxPlan* const plan = &hx->plans[plans];
            plans += 1u;
            *plan = (WfHxPlan){
                .first = first,
                .last = last,
                .from = place + 1u,
                .n = (j + 1u < n ? hx->place_at[j + 1u] : end) - place - 1u,
                .to = to,
                .more = wf_hx_count_items(hx, first, last, goes_on) + (numbered ? 1u : 0u),
                .run = UINT32_MAX,
            };
            if (numbered)
            {
                plan->run = hx->run_count;
                hx->runs[hx->run_count] = (WfHxRun){ .item = first, .items = last, .function = hx->items[first].functions >> 1, .functions = functions };
                hx->run_count += 1u;
                if (hx->run_count == BUSTER_WF_HX_MAX_RUNS)
                {
                    wf_fail_cold(eng, "too many runs of waiting functions");
                }
            }
            to += plan->more + plan->n;
        }
        result = to;
        if (result + 4096u > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "waiting declarations exceed the tile's capacity");
        }
        if (!eng->failed)
        {
            wf_tile_need(eng, result + 128u);
            uint8_t* const tk = tile->kind;
            uint32_t* const td = tile->data;
            for (uint32_t j = 0u; j < plans; j += 1u)
            {
                const WfHxPlan* const p = &hx->plans[j];
                if (p->to + p->more < p->from)
                {
                    memmove(tk + p->to + p->more, tk + p->from, p->n);
                    memmove(td + p->to + p->more, td + p->from, (size_t)p->n * sizeof(uint32_t));
                }
            }
            for (uint32_t j = plans; j > 0u;)
            {
                j -= 1u;
                const WfHxPlan* const p = &hx->plans[j];
                if (p->to + p->more > p->from)
                {
                    memmove(tk + p->to + p->more, tk + p->from, p->n);
                    memmove(td + p->to + p->more, td + p->from, (size_t)p->n * sizeof(uint32_t));
                }
                uint32_t t = p->to;
                if (p->run != UINT32_MAX)
                {
                    tk[t] = WF_TOK_PRAGMA_PACK;
                    td[t] = BUSTER_WF_HX_RUN | p->run;
                    t += 1u;
                }
                (void)wf_hx_write_items(hx, tk, td, t, p->first, p->last, goes_on);
            }
        }
        if (hx->need_count != 0u)
        {
            memset(hx->needed, 0, (size_t)((items >> 6) + 1u) * sizeof(uint64_t));
        }
        hx->need_count = 0u;
        hx->places = 0u;
    }
    hx->open = false;
    return result;
}

// The lowering comes to one of this file's codes.
BUSTER_WF_WARM_FE
static void wf_hx_apply_cold(WfEngine* eng, uint32_t code)
{
    WfHx* const hx = eng->hx;
    const uint32_t number = code & BUSTER_WF_HX_NUMBER;
    const uint32_t kind = code & BUSTER_WF_HX_CODE_KIND;
    if (kind == BUSTER_WF_HX_RUN)
    {
        WfHxRun* const run = &hx->runs[number];
        run->base = eng->inl_def_count;
        if (eng->inl_def_count + run->functions >= eng->inl_def_cap)
        {
            (void)wf_grow_cold(eng, WF_TABLE_INL_DEF, eng->inl_def_count + run->functions + 1u);
        }
        if (eng->inl_def_count + run->functions >= eng->inl_def_cap)
        {
            wf_fail_cold(eng, "too many waiting functions");
        }
        else
        {
            eng->inl_def_count += run->functions;
        }
    }
    else if (kind == BUSTER_WF_HX_FUNCTION)
    {
        // The last run that starts at the item or before it.
        uint32_t low = 0u;
        uint32_t high = hx->run_count;
        while (high - low > 1u)
        {
            const uint32_t middle = (low + high) / 2u;
            low = hx->runs[middle].item <= number ? middle : low;
            high = hx->runs[middle].item <= number ? high : middle;
        }
        hx->kept = eng->inl_def_count;
        hx->pack = eng->pragma_pack;
        eng->pragma_pack = 0u;
        eng->inl_def_count = hx->runs[low].base + (hx->items[number].functions >> 1) - hx->runs[low].function;
    }
    else if (kind == BUSTER_WF_HX_BEHIND)
    {
        eng->inl_def_count = hx->kept;
        eng->pragma_pack = hx->pack;
    }
    else if (kind == BUSTER_WF_HX_TYPE && wf_bind_sym_kind(eng->binds[number]) != WF_SYM_TYPEDEF)
    {
#ifdef WF_HX_DEBUG
        fprintf(stderr, "HXT type %.*s\n", (int)eng->ident_str_len[number], (const char*)wf_ident_ptr(eng, number));
#endif
        wf_fail_cold(eng, "the type of a waiting declaration isn't known");
    }
}

// Whether a unit that failed has to be compiled again, with every declaration.
static inline bool wf_hx_waited(const WfEngine* eng)
{
    return eng->hx_on && eng->hx->count != 0u;
}

// The unit starts.
static inline void wf_hx_begin_unit(WfEngine* eng, bool on)
{
    eng->hx_on = false;
    if (on)
    {
        if (eng->hx == NULL)
        {
            void* const p = mmap(NULL, sizeof(WfHx), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (p != MAP_FAILED)
            {
                (void)madvise(p, sizeof(WfHx), MADV_NOHUGEPAGE);
                eng->hx = (WfHx*)p;
            }
        }
        else if (eng->hx->filtered)
        {
            (void)madvise(eng->hx, sizeof(WfHx), MADV_DONTNEED);
        }
        eng->hx_on = eng->hx != NULL;
        eng->hx_seen = 0u;
        eng->hx_depth = 0;
        eng->hx_pack = 0u;
        eng->hx_pack_n = 0u;
    }
}
