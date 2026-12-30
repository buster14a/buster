// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The interner (#5103): gives each name an identifier's number and a kind, a block of tokens at a time (wf_intern_tile).
//   - wf_intern_block_scan queues the tokens by the length of their name.
//   - wf_intern_batch_t1s_4w (at most 8 bytes, sets of four), wf_intern_batch_t1_2w (9 to 24, sets of two) and wf_intern_batch_t1l (longer)
//     hash the names of a queue 64 at a time and look for each in its home set. A name that isn't there leaves its token with kind 0.
//   - wf_intern_missed collects those tokens, and the names are found elsewhere or get identifiers, in the order of the tokens
//     (wf_intern_short_misses, wf_intern_medium_misses).
// No branch depends on a name in any of that but for the few that take the slow way. A set that no cache has costs more than all else, so the
// hashes of many names are ready before the first look-up, and no step asks for a set that it might do without. A name stays where src has it
// first in a process that compiles one file (BUSTER_WF_IDENT_SRC_BIT); else it goes to str_pool.
#pragma once

#include <buster/compiler/engine.h>

#if !BUSTER_WF_CXX // C++'s are cxx_words
static const char* const wf_keywords[BUSTER_WF_KW_COUNT] = {
    "void",
    "char",
    "short",
    "int",
    "long",
    "unsigned",
    "signed",
    "struct",
    "union",
    "enum",
    "typedef",
    "static",
    "extern",
    "const",
    "volatile",
    "inline",
    "restrict",
    "return",
    "if",
    "else",
    "while",
    "for",
    "do",
    "break",
    "continue",
    "switch",
    "case",
    "default",
    "sizeof",
    "goto",
    "_Bool",
    "float",
    "double",
    "auto",
    "register",
    "_Alignof",
    "_Generic",
    "_Static_assert",
    "__attribute__",
    "__extension__",
    "__asm__",
    "__int128",
    "_Complex",
    "_Noreturn",
    "_Thread_local",
    "_Alignas",
    "__typeof",
    "__builtin_va_start",
    "__builtin_va_arg",
    "__builtin_va_end",
    "__builtin_va_copy",
    "__builtin_offsetof",
    "__builtin_clzll",
    "__builtin_clz",
    "__builtin_ctz",
    "__builtin_ctzll",
    "__builtin_inff",
    "__builtin_inf",
    "__builtin_nanf",
    "__builtin_expect",
    "__builtin_bswap16",
    "__builtin_bswap32",
    "__builtin_bswap64",
    "__atomic_load_n",
    "__atomic_store_n",
    "__sync_synchronize",
    "__builtin_floor",
    "__builtin_ceil",
    "__atomic_exchange_n",
    "__atomic_compare_exchange_n",
    "__atomic_add_fetch",
    "__atomic_sub_fetch",
    "__atomic_fetch_add",
    "__atomic_fetch_sub",
    "__atomic_fetch_or",
    "__atomic_fetch_and",
    "__atomic_fetch_xor",
    // Canonical aliases mapping straight to their primary keyword token kind:
    "__restrict",
    "__restrict__",
    "__inline",
    "__inline__",
    "__const",
    "__const__",
    "__signed__",
    "__volatile__",
    "__attribute",
    "__alignof__",
    "__asm",
    "__signed",
    "__volatile",
    "__builtin_huge_val",
    "__typeof__",
    "__thread",
};

// The kind that each predefined identifier has as a word, less WF_TOK_IDENT, which is that of all others. `asm` and `typeof` are GNU's
// alternate spellings only in the GNU modes; ISO C17 keeps them ordinary identifiers. The two IEEE binary128 spellings are type names that
// gcc and clang reserve, GNU's __complex__ and __complex are spellings of `_Complex` in every mode, and its __real__ and __imag__, or the
// short forms, are operators in every mode: a keyword's kind lets every type parser diagnose the former (#5600, #5562) and expressions take
// the latter as unary operators (#5562). `_Atomic` has the kind of `auto` (BUSTER_WF_ATOMIC_KW_ID).
#define BUSTER_WF_IDENT_KINDS (BUSTER_WF_FIRST_WORD_ID + BUSTER_WF_WORD_COUNT)
#define BUSTER_WF_WORD_KINDS(ASM_KIND, TYPEOF_KIND) \
    { \
        [1u] = WF_TOK_KW_VOID - WF_TOK_IDENT, \
        [2u] = WF_TOK_KW_CHAR - WF_TOK_IDENT, \
        [3u] = WF_TOK_KW_SHORT - WF_TOK_IDENT, \
        [4u] = WF_TOK_KW_INT - WF_TOK_IDENT, \
        [5u] = WF_TOK_KW_LONG - WF_TOK_IDENT, \
        [6u] = WF_TOK_KW_UNSIGNED - WF_TOK_IDENT, \
        [7u] = WF_TOK_KW_SIGNED - WF_TOK_IDENT, \
        [8u] = WF_TOK_KW_STRUCT - WF_TOK_IDENT, \
        [9u] = WF_TOK_KW_UNION - WF_TOK_IDENT, \
        [10u] = WF_TOK_KW_ENUM - WF_TOK_IDENT, \
        [11u] = WF_TOK_KW_TYPEDEF - WF_TOK_IDENT, \
        [12u] = WF_TOK_KW_STATIC - WF_TOK_IDENT, \
        [13u] = WF_TOK_KW_EXTERN - WF_TOK_IDENT, \
        [14u] = WF_TOK_KW_CONST - WF_TOK_IDENT, \
        [15u] = WF_TOK_KW_VOLATILE - WF_TOK_IDENT, \
        [16u] = WF_TOK_KW_INLINE - WF_TOK_IDENT, \
        [17u] = WF_TOK_KW_RESTRICT - WF_TOK_IDENT, \
        [18u] = WF_TOK_KW_RETURN - WF_TOK_IDENT, \
        [19u] = WF_TOK_KW_IF - WF_TOK_IDENT, \
        [20u] = WF_TOK_KW_ELSE - WF_TOK_IDENT, \
        [21u] = WF_TOK_KW_WHILE - WF_TOK_IDENT, \
        [22u] = WF_TOK_KW_FOR - WF_TOK_IDENT, \
        [23u] = WF_TOK_KW_DO - WF_TOK_IDENT, \
        [24u] = WF_TOK_KW_BREAK - WF_TOK_IDENT, \
        [25u] = WF_TOK_KW_CONTINUE - WF_TOK_IDENT, \
        [26u] = WF_TOK_KW_SWITCH - WF_TOK_IDENT, \
        [27u] = WF_TOK_KW_CASE - WF_TOK_IDENT, \
        [28u] = WF_TOK_KW_DEFAULT - WF_TOK_IDENT, \
        [29u] = WF_TOK_KW_SIZEOF - WF_TOK_IDENT, \
        [30u] = WF_TOK_KW_GOTO - WF_TOK_IDENT, \
        [31u] = WF_TOK_KW_BOOL - WF_TOK_IDENT, \
        [32u] = WF_TOK_KW_FLOAT - WF_TOK_IDENT, \
        [33u] = WF_TOK_KW_DOUBLE - WF_TOK_IDENT, \
        [34u] = WF_TOK_KW_AUTO - WF_TOK_IDENT, \
        [35u] = WF_TOK_KW_REGISTER - WF_TOK_IDENT, \
        [36u] = WF_TOK_KW_ALIGNOF - WF_TOK_IDENT, \
        [37u] = WF_TOK_KW_GENERIC - WF_TOK_IDENT, \
        [38u] = WF_TOK_KW_STATIC_ASSERT - WF_TOK_IDENT, \
        [39u] = WF_TOK_KW_ATTRIBUTE - WF_TOK_IDENT, \
        [40u] = WF_TOK_KW_EXTENSION - WF_TOK_IDENT, \
        [41u] = WF_TOK_KW_ASM - WF_TOK_IDENT, \
        [42u] = WF_TOK_KW_INT128 - WF_TOK_IDENT, \
        [43u] = WF_TOK_KW_COMPLEX - WF_TOK_IDENT, \
        [44u] = WF_TOK_KW_NORETURN - WF_TOK_IDENT, \
        [45u] = WF_TOK_KW_THREAD_LOCAL - WF_TOK_IDENT, \
        [46u] = WF_TOK_KW_ALIGNAS - WF_TOK_IDENT, \
        [47u] = WF_TOK_KW_TYPEOF - WF_TOK_IDENT, \
        [48u] = WF_TOK_KW_BUILTIN_VA_START - WF_TOK_IDENT, \
        [49u] = WF_TOK_KW_BUILTIN_VA_ARG - WF_TOK_IDENT, \
        [50u] = WF_TOK_KW_BUILTIN_VA_END - WF_TOK_IDENT, \
        [51u] = WF_TOK_KW_BUILTIN_VA_COPY - WF_TOK_IDENT, \
        [52u] = WF_TOK_KW_BUILTIN_OFFSETOF - WF_TOK_IDENT, \
        [53u] = WF_TOK_KW_BUILTIN_CLZLL - WF_TOK_IDENT, \
        [54u] = WF_TOK_KW_BUILTIN_CLZ - WF_TOK_IDENT, \
        [55u] = WF_TOK_KW_BUILTIN_CTZ - WF_TOK_IDENT, \
        [56u] = WF_TOK_KW_BUILTIN_CTZLL - WF_TOK_IDENT, \
        [57u] = WF_TOK_KW_BUILTIN_INFF - WF_TOK_IDENT, \
        [58u] = WF_TOK_KW_BUILTIN_INF - WF_TOK_IDENT, \
        [59u] = WF_TOK_KW_BUILTIN_NANF - WF_TOK_IDENT, \
        [60u] = WF_TOK_KW_BUILTIN_EXPECT - WF_TOK_IDENT, \
        [61u] = WF_TOK_KW_BUILTIN_BSWAP16 - WF_TOK_IDENT, \
        [62u] = WF_TOK_KW_BUILTIN_BSWAP32 - WF_TOK_IDENT, \
        [63u] = WF_TOK_KW_BUILTIN_BSWAP64 - WF_TOK_IDENT, \
        [64u] = WF_TOK_KW_ATOMIC_LOAD_N - WF_TOK_IDENT, \
        [65u] = WF_TOK_KW_ATOMIC_STORE_N - WF_TOK_IDENT, \
        [66u] = WF_TOK_KW_SYNC_SYNCHRONIZE - WF_TOK_IDENT, \
        [67u] = WF_TOK_KW_BUILTIN_FLOOR - WF_TOK_IDENT, \
        [68u] = WF_TOK_KW_BUILTIN_CEIL - WF_TOK_IDENT, \
        [69u] = WF_TOK_KW_ATOMIC_EXCHANGE_N - WF_TOK_IDENT, \
        [70u] = WF_TOK_KW_ATOMIC_CMPXCHG_N - WF_TOK_IDENT, \
        [71u] = WF_TOK_KW_ATOMIC_ADD_FETCH - WF_TOK_IDENT, \
        [72u] = WF_TOK_KW_ATOMIC_SUB_FETCH - WF_TOK_IDENT, \
        [73u] = WF_TOK_KW_ATOMIC_FETCH_ADD - WF_TOK_IDENT, \
        [74u] = WF_TOK_KW_ATOMIC_FETCH_SUB - WF_TOK_IDENT, \
        [75u] = WF_TOK_KW_ATOMIC_FETCH_OR - WF_TOK_IDENT, \
        [76u] = WF_TOK_KW_ATOMIC_FETCH_AND - WF_TOK_IDENT, \
        [77u] = WF_TOK_KW_ATOMIC_FETCH_XOR - WF_TOK_IDENT, \
        [78u] = WF_TOK_KW_RESTRICT - WF_TOK_IDENT, \
        [79u] = WF_TOK_KW_RESTRICT - WF_TOK_IDENT, \
        [80u] = WF_TOK_KW_INLINE - WF_TOK_IDENT, \
        [81u] = WF_TOK_KW_INLINE - WF_TOK_IDENT, \
        [82u] = WF_TOK_KW_CONST - WF_TOK_IDENT, \
        [83u] = WF_TOK_KW_CONST - WF_TOK_IDENT, \
        [84u] = WF_TOK_KW_SIGNED - WF_TOK_IDENT, \
        [85u] = WF_TOK_KW_VOLATILE - WF_TOK_IDENT, \
        [86u] = WF_TOK_KW_ATTRIBUTE - WF_TOK_IDENT, \
        [87u] = WF_TOK_KW_ALIGNOF - WF_TOK_IDENT, \
        [88u] = WF_TOK_KW_ASM - WF_TOK_IDENT, \
        [89u] = WF_TOK_KW_SIGNED - WF_TOK_IDENT, \
        [90u] = WF_TOK_KW_VOLATILE - WF_TOK_IDENT, \
        [91u] = WF_TOK_KW_BUILTIN_INF - WF_TOK_IDENT, \
        [92u] = WF_TOK_KW_TYPEOF - WF_TOK_IDENT, \
        [93u] = WF_TOK_KW_THREAD_LOCAL - WF_TOK_IDENT, \
        [BUSTER_WF_ASM_KW_ID] = (ASM_KIND) - WF_TOK_IDENT, \
        [BUSTER_WF_ATOMIC_KW_ID] = WF_TOK_KW_AUTO - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 0u] = WF_TOK_KW_FLOAT128 - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 1u] = WF_TOK_KW_FLOAT128 - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 2u] = WF_TOK_KW_COMPLEX - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 3u] = WF_TOK_KW_COMPLEX - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 4u] = WF_TOK_KW_REAL - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 5u] = WF_TOK_KW_REAL - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 6u] = WF_TOK_KW_IMAG - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 7u] = WF_TOK_KW_IMAG - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 8u] = (TYPEOF_KIND) - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 9u] = WF_TOK_KW_BUILTIN_SIGNBIT - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 10u] = WF_TOK_KW_BUILTIN_SIGNBITF - WF_TOK_IDENT, \
        [BUSTER_WF_FIRST_WORD_ID + 11u] = WF_TOK_KW_BUILTIN_SIGNBITL - WF_TOK_IDENT, \
    }
static const uint8_t wf_ident_kinds[2][BUSTER_WF_IDENT_KINDS] = {
    BUSTER_WF_WORD_KINDS(WF_TOK_KW_ASM, WF_TOK_KW_TYPEOF),
    BUSTER_WF_WORD_KINDS(WF_TOK_IDENT, WF_TOK_IDENT), // ISO C17
};
#undef BUSTER_WF_WORD_KINDS

#endif

#if BUSTER_WF_CXX
static inline uint8_t wf_kw_kind_for_eng(const WfEngine* eng, uint32_t id)
{
    return id <= BUSTER_CXX_WORD_COUNT ? eng->cxx.kind_of_word[id] : (uint8_t)WF_TOK_IDENT;
}

static inline bool wf_tok_is_typeof_unqual(const WfEngine* eng, uint32_t id)
{
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(id);
    return false;
}
#else
// Keyword ID's kind in the GNU modes.
static inline uint8_t wf_word_kind(uint32_t id)
{
    return (uint8_t)(wf_ident_kinds[0][id] + WF_TOK_IDENT);
}

static inline uint8_t wf_kw_kind_for_eng(const WfEngine* eng, uint32_t id)
{
    uint8_t kind = (uint8_t)(wf_ident_kinds[eng->pp_strict_ansi][id < BUSTER_WF_IDENT_KINDS ? id : 0u] + WF_TOK_IDENT);
    if (BUSTER_UNLIKELY(id == BUSTER_WF_TYPEOF_KW_ID && wf_c23_typeof_enabled(eng)))
    {
        kind = WF_TOK_KW_TYPEOF;
    }
    else if (BUSTER_UNLIKELY(id >= BUSTER_WF_IDENT_KINDS && id <= eng->ident_count))
    {
        const uint32_t len = eng->ident_str_len[id];
        const uint8_t* const name = wf_ident_ptr(eng, id);
        if ((len == 13u && wf_c23_typeof_enabled(eng) && memcmp(name, "typeof_unqual", 13u) == 0) ||
            (len == 15u && memcmp(name, "__typeof_unqual", 15u) == 0) ||
            (len == 17u && memcmp(name, "__typeof_unqual__", 17u) == 0))
        {
            kind = WF_TOK_KW_TYPEOF;
        }
    }
    if (BUSTER_UNLIKELY(id > BUSTER_WF_KW_COUNT && id <= eng->ident_count && kind == WF_TOK_IDENT && wf_c23_keywords_enabled(eng)))
    {
        const uint32_t len = eng->ident_str_len[id];
        if (len == 4u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            if (memcmp(name, "bool", 4u) == 0)
            {
                kind = WF_TOK_KW_BOOL;
            }
            else if (memcmp(name, "true", 4u) == 0)
            {
                kind = WF_TOK_KW_TRUE;
            }
        }
        else if (len == 5u && memcmp(wf_ident_ptr(eng, id), "false", 5u) == 0)
        {
            kind = WF_TOK_KW_FALSE;
        }
        else if (len == 7u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            if (memcmp(name, "alignas", 7u) == 0)
            {
                kind = WF_TOK_KW_ALIGNAS;
            }
            else if (memcmp(name, "alignof", 7u) == 0)
            {
                kind = WF_TOK_KW_ALIGNOF;
            }
        }
        else if (len == 12u && memcmp(wf_ident_ptr(eng, id), "thread_local", 12u) == 0)
        {
            kind = WF_TOK_KW_THREAD_LOCAL;
        }
        else if (len == 13u && memcmp(wf_ident_ptr(eng, id), "static_assert", 13u) == 0)
        {
            kind = WF_TOK_KW_STATIC_ASSERT;
        }
    }
    return kind;
}

// Whether the WF_TOK_KW_TYPEOF token with identifier id is a typeof_unqual spelling (#6765).
static inline bool wf_tok_is_typeof_unqual(const WfEngine* eng, uint32_t id)
{
    bool result = false;
    if (id > BUSTER_WF_KW_COUNT && id <= eng->ident_count)
    {
        const uint32_t len = eng->ident_str_len[id];
        if (len == 13u || len == 15u || len == 17u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            result = (len == 13u && memcmp(name, "typeof_unqual", 13u) == 0) ||
                     (len == 15u && memcmp(name, "__typeof_unqual", 15u) == 0) ||
                     (len == 17u && memcmp(name, "__typeof_unqual__", 17u) == 0);
        }
    }
    return result;
}
#endif

static const uint8_t wf_len_mask24[25][32] __attribute__((aligned(64))) = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

// Safe ONLY on eng->src (guaranteed BUSTER_WF_SRC_PAD = 256 zero bytes past end).
static inline __attribute__((always_inline)) __m256i wf_load_key24_src(const uint8_t* p, uint32_t len)
{
    return _mm256_and_si256(_mm256_loadu_si256((const __m256i*)p),
                            _mm256_load_si256((const __m256i*)wf_len_mask24[len]));
}

// ASan-safe bounded loader for arbitrary pointers (str_pool, literals, hdr_pool->strs, etc.).
static inline __attribute__((always_inline)) __m256i wf_load_key24_safe(const uint8_t* p, uint32_t len)
{
    return _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << len) - 1u), p);
}

static inline __attribute__((always_inline)) uint64_t wf_t1_hash24_ymm(__m256i vk)
{
    const __m128i lo = _mm256_castsi256_si128(vk);
    const __m128i hi = _mm256_extracti128_si256(vk, 1);
    const __m128i seed = _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15));
    // Fold hi (bytes 16..23) into lo BEFORE Round 1 so every byte of 17..24B identifiers gets full
    // 2-round AES diffusion into the low 32-bit bucket index (with hi also as Round 1 key preventing cancellation).
    const __m128i h1 = _mm_aesenc_si128(_mm_add_epi64(lo, hi), hi);
    const __m128i h2 = _mm_aesenc_si128(h1, seed);
    return (uint64_t)_mm_cvtsi128_si64(h2);
}

static inline uint32_t wf_h64_to_l2(uint64_t h)
{
    return (uint32_t)h | 0x80000000u;
}

static inline __attribute__((always_inline)) uint64_t wf_load_key8_src(const uint8_t* p, uint32_t len)
{
    uint64_t raw = 0u;
    memcpy(&raw, p, sizeof(raw));
    return _bzhi_u64(raw, len << 3);
}

static inline __attribute__((always_inline)) uint64_t wf_load_key8_safe(const uint8_t* p, uint32_t len)
{
    return (uint64_t)_mm_cvtsi128_si64(_mm_maskz_loadu_epi8((__mmask16)((1u << len) - 1u), p));
}

static inline __attribute__((always_inline)) uint32_t wf_t1s_hash8(uint64_t k)
{
    return (uint32_t)((k * UINT64_C(0x9e3779b97f4a7c15)) >> 32);
}

static inline uint32_t wf_hash_24_u32(const uint8_t* p, uint32_t len)
{
    uint32_t result;
    if (BUSTER_LIKELY(len <= 8u))
    {
        result = wf_t1s_hash8(wf_load_key8_safe(p, len));
    }
    else
    {
        result = wf_h64_to_l2(wf_t1_hash24_ymm(wf_load_key24_safe(p, len)));
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_hash_gt64_cold(const uint8_t* p, uint32_t len)
{
    uint64_t h = (uint64_t)len * UINT64_C(0x9e3779b97f4a7c15);
    uint32_t i = 0u;
    while (i + 8u <= len)
    {
        uint64_t w = 0;
        memcpy(&w, p + i, 8u);
        h = (h ^ w ^ (w >> 32)) * UINT64_C(0x517cc1b727220a95);
        i += 8u;
    }
    if (i < len)
    {
        uint64_t w = 0;
        memcpy(&w, p + i, len - i);
        h = (h ^ w ^ (w >> 32)) * UINT64_C(0x94d049bb133111eb);
    }
    h ^= h >> 33;
    return (uint32_t)(h >> 31) | 0x80000000u;
}

static inline __attribute__((always_inline)) uint32_t wf_t1l_hash_zmm(__m512i v)
{
    const __m512i k1 = _mm512_set_epi64(
        (long long)UINT64_C(0x6c62272e07bb0142), (long long)UINT64_C(0x62b821756295c58d),
        (long long)UINT64_C(0x517cc1b727220a95), (long long)UINT64_C(0x9e3779b97f4a7c15),
        (long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0xbf58476d1ce4e5b9),
        (long long)UINT64_C(0x2545f4914f6cdd1d), (long long)UINT64_C(0x9e3779b185ebca87));
    const __m512i r1 = _mm512_aesenc_epi128(_mm512_xor_si512(v, k1), k1);
    const __m256i m2 = _mm256_xor_si256(_mm512_castsi512_si256(r1), _mm512_extracti64x4_epi64(r1, 1));
    const __m128i m1 = _mm_xor_si128(_mm256_castsi256_si128(m2), _mm256_extracti128_si256(m2, 1));
    const __m128i h2 = _mm_aesenc_si128(m1, _mm512_castsi512_si128(k1));
    return wf_h64_to_l2((uint64_t)_mm_cvtsi128_si64(h2));
}

static inline __attribute__((always_inline)) uint32_t wf_hash_long(const uint8_t* p, uint32_t len)
{
    uint32_t result;
    if (BUSTER_LIKELY(len <= 64u))
    {
        const __mmask64 km = len == 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << len) - 1u);
        result = wf_t1l_hash_zmm(_mm512_maskz_loadu_epi8(km, p));
    }
    else
    {
        result = wf_hash_gt64_cold(p, len);
    }
    return result;
}

static inline uint32_t wf_bake_ident(const WfEngine* eng, uint32_t id, uint8_t* out_kind)
{
    uint8_t k = wf_kw_kind_for_eng(eng, id);
    if (BUSTER_UNLIKELY(eng->has_macros && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)))
    {
        k = WF_TOK_MACRO_IDENT;
    }
    *out_kind = k;
    return id;
}

// The start of one of the queues of a block's tokens (WfQueue).
static inline __attribute__((always_inline)) uint16_t* wf_queue(const WfEngine* eng, WfTileWork* work, WfQueue queue)
{
    return (uint16_t*)(void*)(work->queues + (size_t)queue * 2u * (eng->intern_block + BUSTER_WF_INTERN_SLACK));
}

// The lengths that go with WF_QUEUE_SHORT, or with WF_QUEUE_MEDIUM.
static inline __attribute__((always_inline)) uint8_t* wf_queue_lens(const WfEngine* eng, WfTileWork* work, bool medium)
{
    return (uint8_t*)wf_queue(eng, work, WF_QUEUE_LENS) + (medium ? eng->intern_block + BUSTER_WF_INTERN_SLACK : 0u);
}

static inline uint8_t wf_t1_store_kind(const WfEngine* eng, uint32_t id, uint8_t baked_k)
{
    uint8_t result;
    if (BUSTER_UNLIKELY(eng->batch_ident_persist))
    {
        result = wf_kw_kind_for_eng(eng, id);
    }
    else
    {
        result = baked_k;
    }
    return result;
}

static inline __attribute__((always_inline)) uint8_t wf_batch_tag_macro_kind(
    const uint64_t* restrict mac_bits, uint32_t id, uint8_t base_k)
{
    const uint32_t safe_id = id & (BUSTER_WF_MAX_IDENTS - 1u);
    const uint64_t word = mac_bits[safe_id >> 6];
    return ((word >> (safe_id & 63u)) & 1u) != 0u ? (uint8_t)WF_TOK_MACRO_IDENT : base_k;
}

static inline bool wf_id_needs_dyn_line(const WfEngine* eng, uint32_t d, uint8_t kd)
{
    bool result;
    bool done = false;
    if (BUSTER_LIKELY(kd != WF_TOK_MACRO_IDENT))
    {
        result = false;
    }
    else
    {
        if (BUSTER_UNLIKELY(eng->line_ident_id != 0u && d == eng->line_ident_id))
        {
            result = true;
        }
        else
        {
            if (BUSTER_UNLIKELY(eng->pp_has_line_macros))
            {
                const uint32_t mid = d < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[d] : 0u;
                if (mid != 0u && (eng->macros[mid].flags & BUSTER_WF_MAC_HAS_LINE) != 0u)
                {
                    result = true;
                    done = true;
                }
            }
            if (!done)
            {
                result = false;
            }
        }
    }
    return result;
}

static inline uint32_t wf_bloom_word(uint32_t hash)
{
    return hash & 511u;
}

static inline uint64_t wf_bloom_mask(uint32_t hash)
{
    return (UINT64_C(1) << ((hash >> 9) & 63u)) |
           (UINT64_C(1) << ((hash >> 15) & 63u)) |
           (UINT64_C(1) << ((hash >> 21) & 63u));
}

BUSTER_WF_PRESERVE_FE_COLD
static bool wf_eq_bytes_long_cold(const uint8_t* a, const uint8_t* b, uint32_t len)
{
    return memcmp(a, b, len) == 0;
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_copy_bytes_long_cold(uint8_t* dst, const uint8_t* src, uint32_t len)
{
    memcpy(dst, src, len);
}

static inline bool wf_eq_bytes(const uint8_t* a, const uint8_t* b, uint32_t len)
{
    bool result;
    if (BUSTER_LIKELY(len <= 32u))
    {
        const __mmask32 km = len == 32u ? ~(__mmask32)0 : (__mmask32)((UINT32_C(1) << len) - 1u);
        const __m256i va = _mm256_maskz_loadu_epi8(km, a);
        const __m256i vb = _mm256_maskz_loadu_epi8(km, b);
        result = _mm256_cmpneq_epi8_mask(va, vb) == 0u;
    }
    else
    {
        if (BUSTER_LIKELY(len <= 64u))
        {
            const __mmask64 km = len == 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << len) - 1u);
            const __m512i va = _mm512_maskz_loadu_epi8(km, a);
            const __m512i vb = _mm512_maskz_loadu_epi8(km, b);
            result = _mm512_cmpneq_epi8_mask(va, vb) == 0u;
        }
        else
        {
            result = wf_eq_bytes_long_cold(a, b, len);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) void wf_t1l_evict_zmm(WfEngine* eng, uint32_t hash)
{
    eng->t1_long[hash & eng->t1l_mask].gen = 0u;
}

static inline __attribute__((always_inline)) void wf_t1l_install_zmm(
    WfEngine* eng, uint32_t hash, __m512i vk, uint32_t data, uint8_t kind)
{
    kind = wf_t1_store_kind(eng, data, kind);
    const uint32_t sl0 = hash & eng->t1l_mask;
    const uint16_t t1_gen = eng->t1_gen;
    const uint64_t dk_g = (uint64_t)data | ((uint64_t)kind << 32) | ((uint64_t)t1_gen << 48);
    const __m512i entry = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)dk_g));
    _mm512_store_si512((void*)(eng->t1_long + sl0), entry);
}

// ---------------------------------------------------------------------------
// The #defines that wait
// ---------------------------------------------------------------------------
// Most macros of a header are never used. Where a process compiles one file (late_on), a #define whose name was not met before only notes its
// name's hash and its line (wf_late_define). The name's first use puts the macro into the tables (wf_late_take): a token, which finds
// no identifier with that name, or a condition that needs the value. So a name that is an identifier never waits. #ifdef, `defined` and
// #undef need no more than the note (wf_late_find).

// The first free word of the row that a hash belongs to, or of a row behind it.
static inline __attribute__((always_inline)) uint32_t* wf_late_free_word(uint32_t* rows, uint32_t mask, uint32_t hash)
{
    uint32_t row = hash & mask;
    __m512i v = _mm512_load_si512((const void*)(rows + (size_t)row * 16u));
    while (BUSTER_UNLIKELY(_mm512_testn_epi32_mask(v, v) == 0u))
    {
        row = (row + 1u) & mask;
        v = _mm512_load_si512((const void*)(rows + (size_t)row * 16u));
    }
    return rows + (size_t)row * 16u + _tzcnt_u32(_mm512_testn_epi32_mask(v, v));
}

// The number of the last #define of a name with this hash if it waits, or 0.
BUSTER_WF_WARM_FE
static uint32_t wf_late_find(const WfEngine* restrict eng, const uint8_t* restrict name, uint32_t len, uint32_t hash)
{
    const __m512i tag = _mm512_set1_epi32((int)(hash & 0xffff0000u));
    uint32_t found = 0u;
    uint32_t row = hash & eng->late_row_mask;
    bool more = eng->late_live != 0u;
    while (more)
    {
        const uint32_t* const words = eng->late_rows + (size_t)row * 16u;
        const __m512i v = _mm512_load_si512((const void*)words);
        const __mmask16 used = _mm512_test_epi32_mask(v, v);
        uint32_t same = _mm512_mask_cmpeq_epi32_mask(used, _mm512_and_si512(v, _mm512_set1_epi32((int)0xffff0000)), tag);
        while (same != 0u)
        {
            const uint32_t number = words[_tzcnt_u32(same)] & 0xffffu;
            const WfLateDef* const def = &eng->late_defs[number];
            found = def->hash == hash && def->len == len && wf_eq_bytes(eng->src + def->name, name, len) ? number : found;
            same &= same - 1u;
        }
        more = used == 0xffffu;
        row = (row + 1u) & eng->late_row_mask;
    }
    return found;
}

// Notes that there is an identifier with this hash, now or since before.
static inline __attribute__((always_inline)) void wf_note_named(WfEngine* eng, uint32_t hash)
{
    if (eng->late_cap != 0u)
    {
        eng->named_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
    }
}

static inline __attribute__((always_inline)) bool wf_bloom_has(const WfEngine* eng, uint32_t hash)
{
    const uint64_t bits = wf_bloom_mask(hash);
    return (eng->defined_bloom[wf_bloom_word(hash)] & bits) == bits;
}

BUSTER_WF_WARM_FE static bool wf_late_claim_named(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash);

// For a name that is no identifier yet: if a #define of it waits, puts the macro into the tables, which makes the identifier, and
// returns true.
static inline __attribute__((always_inline)) bool wf_late_claim(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    return BUSTER_UNLIKELY(eng->late_live != 0u) && wf_bloom_has(eng, hash) && wf_late_claim_named(eng, name, len, hash);
}

// The same for a name that lies in a register.
static inline bool wf_late_claim_key(WfEngine* eng, __m256i key, uint32_t len, uint32_t hash)
{
    uint8_t name[32] __attribute__((aligned(32)));
    _mm256_store_si256((__m256i*)name, key);
    return wf_late_claim(eng, name, len, hash);
}

// A value that the compiler has to load here: it would rather make a branch of a choice than load both sides.
static inline __attribute__((always_inline)) uint64_t wf_loaded(uint64_t value)
{
    __asm__("" : "+r"(value));
    return value;
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
_Static_assert(BUSTER_WF_BAKED_IDENT_COUNT + 1u == BUSTER_WF_IDENT_KINDS && BUSTER_WF_BAKED_IDENT_COUNT < 512u, "each predefined identifier has a kind, and nine bits hold it");

// The predefined identifier that alone can have a name with this hash, or 0. It is another name once in 128 times.
static inline __attribute__((always_inline)) uint32_t wf_baked_candidate(uint32_t hash)
{
    const uint32_t row = wf_baked_id_ht[(hash * wf_baked_id_factor[hash & 127u]) >> 23];
    return (row >> 9) == ((hash >> 8) & 127u) ? row & 511u : 0u;
}
#endif

// While the predefined names wait in the baked table (id_lazy_mode 1), whether that one doesn't have a name, by its hash. A snapshot's
// names need a look at the spelling.
static inline bool wf_name_not_baked(const WfEngine* eng, uint32_t hash)
{
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    return eng->id_lazy_mode == 0u || (eng->id_lazy_mode == 1u && wf_baked_candidate(hash) == 0u);
#else
    BUSTER_UNUSED(hash);
    return eng->id_lazy_mode == 0u;
#endif
}

// Whether a name that no table has is an identifier like any other, by its hash: not predefined, and without a #define that waits. False
// may be wrong, true is right.
static inline __attribute__((always_inline)) bool wf_name_is_plain(const WfEngine* eng, uint32_t hash)
{
    return (BUSTER_LIKELY(eng->id_lazy_mode == 0u) || wf_name_not_baked(eng, hash)) && !(eng->late_live != 0u && wf_bloom_has(eng, hash));
}

// The predefined identifier with this name while the tables don't have them all yet (id_lazy_mode), or 0: the baked table has it, or the
// snapshot that a batch has made of its predefined names.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_lazy_id_lookup_cold(const WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t hash)
{
    const uint16_t* const str_len = eng->ident_str_len;
    uint32_t result = 0u;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    if (eng->id_lazy_mode == 1u)
    {
        const uint32_t id = wf_baked_candidate(hash);
        result = id != 0u && (uint32_t)str_len[id] == len && wf_eq_bytes(wf_ident_ptr(eng, id), p, len) ? id : 0u;
    }
    else
#endif
    if (eng->id_lazy_mode == 2u && eng->predef_snap != NULL)
    {
        const uint16_t* const table = eng->predef_snap->id_ht;
        uint32_t at = hash & 2047u;
        while (result == 0u && table[at] != 0u)
        {
            const uint32_t id = table[at];
            result = (uint32_t)str_len[id] == len && wf_eq_bytes(wf_ident_ptr(eng, id), p, len) ? id : 0u;
            at = (at + 1u) & 2047u;
        }
    }
    return result;
}

// Zeroed memory for a hash table that has outgrown its place. *OWN says that it is a mapping of its own.
BUSTER_WF_COLD
static void* wf_hash_table_alloc_cold(WfEngine* eng, uint64_t bytes, bool* own)
{
    void* result = NULL;
    *own = !eng->grow_in_front || bytes >= BUSTER_WF_HUGE_PAGE;
    if (!*own)
    {
        result = wf_grow_alloc_cold(eng, bytes);
    }
    else
    {
        void* const raw = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        result = raw != MAP_FAILED ? raw : NULL;
        if (result != NULL && bytes >= BUSTER_WF_HUGE_PAGE)
        {
            (void)madvise(raw, bytes, MADV_HUGEPAGE);
            volatile uint8_t* const p = (volatile uint8_t*)raw;
            for (uint64_t off = 0u; off < bytes; off += BUSTER_WF_HUGE_PAGE)
            {
                p[off] = 0u;
            }
            p[bytes - 1u] = 0u;
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_t1_grow_cold(WfEngine* eng)
{
    const uint32_t old_shift = eng->t1_shift;
    const uint32_t new_shift = old_shift + 1u;
    if (new_shift > 20u)
    {
        wf_fail_cold(eng, "T1 ident table capacity exceeded");
    }
    else
    {
        const uint32_t old_nsets = 1u << old_shift;
        const uint32_t new_nsets = 1u << new_shift;
        const uint32_t new_mask = new_nsets - 1u;
        const uint64_t new_bytes = (uint64_t)new_nsets * sizeof(WfT1Set);
        bool own = false;
        void* const raw = wf_hash_table_alloc_cold(eng, new_bytes, &own);
        if (raw == NULL)
        {
            wf_fail_cold(eng, "T1 ident table grow mmap failed");
        }
        else
        {
            WfT1Set* const new_sets = (WfT1Set*)raw;
            const WfT1Set* const old_sets = eng->t1_sets;
            const uint16_t t1_gen = eng->t1_gen;
            const __m256i vmask_key24 = _mm256_setr_epi64x(-1LL, -1LL, -1LL, 0LL);

            for (uint32_t s = 0u; s < old_nsets; s += 1u)
            {
                for (uint32_t w = 0u; w < 2u; w += 1u)
                {
                    const WfT1Entry* const e = &old_sets[s].w[w];
                    if ((e->gen & 0x7fffu) == t1_gen)
                    {
                        const __m256i vk = _mm256_and_si256(_mm256_load_si256((const __m256i*)e), vmask_key24);
                        uint32_t dst_idx = (uint32_t)wf_t1_hash24_ymm(vk) & new_mask;
                        for (;;)
                        {
                            WfT1Set* const ds = new_sets + dst_idx;
                            if (ds->w[0].gen == 0u)
                            {
                                ds->w[0] = *e;
                                break;
                            }
                            if (ds->w[1].gen == 0u)
                            {
                                ds->w[1] = *e;
                                break;
                            }
                            dst_idx = (dst_idx + 1u) & new_mask;
                        }
                    }
                }
            }

            if (eng->t1_heap && eng->t1_sets != NULL)
            {
                (void)munmap(eng->t1_sets, eng->t1_heap_bytes);
            }
            eng->t1_sets = new_sets;
            eng->t1_shift = new_shift;
            eng->t1_mask = new_mask;
            eng->t1_grow_limit = (uint32_t)(((uint64_t)new_nsets * 2u * BUSTER_WF_T1_GROW_PCT) / 100u);
            eng->t1_heap = own;
            eng->t1_heap_bytes = new_bytes;
        }
    }
}

// Room for NEED identifiers, whose bits stand 64 in a word.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_ident_cold(WfEngine* eng, uint32_t need)
{
    const bool ok = wf_grow_cold(eng, WF_TABLE_IDENT, need);
    const uint32_t words = (eng->ident_cap + 63u) / 64u;
    return ok && (words <= eng->ident_word_cap || wf_grow_cold(eng, WF_TABLE_IDENT_WORD, words));
}

// Room for NEED bytes of strings. Behind the last pool stand the labels, which are written from its end down.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_str_pool_cold(WfEngine* eng, uint32_t need)
{
    const bool ok = wf_grow_cold(eng, WF_TABLE_STR_POOL, need);
    if (ok && eng->str_pool_cap == BUSTER_WF_STR_POOL_MOST)
    {
        eng->asm_str_top = BUSTER_WF_STR_POOL_MOST + BUSTER_WF_STR_POOL_LABELS - 64u;
    }
    return ok;
}

// Finds a name of 9 to 24 bytes, or makes its identifier, whatever there is to do for that: the table may be full, and the name a macro's.
// Invariant: w[0] is always filled before w[1], and the first free place ends the search.
BUSTER_WF_PRESERVE_FE_COLD
static WfT1Entry* wf_t1_intern_24_slow_cold(WfEngine* restrict eng, uint32_t len, __m256i vk, uint64_t h64)
{
    const uint16_t t1_gen = eng->t1_gen;
    const __m256i vmask24 = _mm256_setr_epi64x(-1LL, -1LL, -1LL, 0LL);

    WfT1Entry* result = NULL;
    bool done = false;
    while (!done)
    {
        WfT1Set* const sets = eng->t1_sets;
        const uint32_t mask = eng->t1_mask;
        uint32_t idx = (uint32_t)h64 & mask;
        bool retry = false;

        for (uint32_t probe = 0u; !done && !retry && probe <= mask; probe += 1u)
        {
            WfT1Set* const st = sets + idx;
            WfT1Entry* empty_slot = NULL;
            if ((st->w[0].gen & 0x7fffu) != t1_gen)
            {
                empty_slot = &st->w[0];
            }
            else if (_mm256_testz_si256(_mm256_xor_si256(_mm256_load_si256((const __m256i*)&st->w[0]), vk), vmask24) != 0)
            {
                result = &st->w[0];
                done = true;
            }
            else if ((st->w[1].gen & 0x7fffu) != t1_gen)
            {
                empty_slot = &st->w[1];
            }
            else if (_mm256_testz_si256(_mm256_xor_si256(_mm256_load_si256((const __m256i*)&st->w[1]), vk), vmask24) != 0)
            {
                result = &st->w[1];
                done = true;
            }
            else
            {
                idx = (idx + 1u) & mask;
            }

            if (empty_slot != NULL && BUSTER_UNLIKELY(eng->t1_used >= eng->t1_grow_limit))
            {
                wf_t1_grow_cold(eng);
                done = eng->failed;
                retry = !eng->failed;
            }
            else if (empty_slot != NULL && BUSTER_UNLIKELY(eng->late_live != 0u) && wf_late_claim_key(eng, vk, len, wf_h64_to_l2(h64)))
            {
                retry = true;
            }
            else if (empty_slot != NULL)
            {
                uint32_t id = 0u;
                const bool plain = wf_name_is_plain(eng, wf_h64_to_l2(h64));
                if (BUSTER_UNLIKELY(!plain && eng->id_lazy_mode != 0u))
                {
                    uint8_t kbuf[32] __attribute__((aligned(32)));
                    _mm256_store_si256((__m256i*)kbuf, vk);
                    id = wf_lazy_id_lookup_cold(eng, kbuf, len, (uint32_t)h64);
                }
                uint8_t k = WF_TOK_IDENT;
                uint16_t egen = t1_gen;
                bool exhausted = false;
                if (BUSTER_UNLIKELY(id != 0u))
                {
                    (void)wf_bake_ident(eng, id, &k);
                    if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, id, k)))
                    {
                        egen = (uint16_t)(t1_gen | 0x8000u);
                    }
                    k = wf_t1_store_kind(eng, id, k);
                }
                else
                {
                    const uint32_t new_id = eng->ident_count + 1u;
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
                    {
                        (void)wf_grow_ident_cold(eng, eng->ident_count + 1u);
                    }
                    if (BUSTER_UNLIKELY(eng->str_pool_used + len + 64u > eng->str_pool_cap))
                    {
                        (void)wf_grow_str_pool_cold(eng, eng->str_pool_used + len + 64u);
                    }
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap || eng->str_pool_used + len + 64u > eng->str_pool_cap))
                    {
                        wf_fail_cold(eng, "ident table exhausted");
                        exhausted = true;
                    }
                    else
                    {
                        const uint32_t soff = eng->str_pool_used;
                        uint8_t* const pool = eng->str_pool;
                        _mm256_storeu_si256((__m256i*)(pool + soff), vk);
                        pool[soff + len] = 0;
                        eng->str_pool_used = soff + len + 1u;
                        eng->ident_count = new_id;
                        eng->ident_str_off[new_id] = soff;
                        eng->ident_str_len[new_id] = (uint16_t)len;
                        wf_note_named(eng, wf_h64_to_l2(h64));
                        id = new_id;
                        k = BUSTER_LIKELY(plain) ? (uint8_t)WF_TOK_IDENT : wf_kw_kind_for_eng(eng, id);
                    }
                }
                if (!exhausted)
                {
                    const uint64_t dk = (uint64_t)id | ((uint64_t)k << 32) | ((uint64_t)len << 40) | ((uint64_t)egen << 48);
                    _mm256_store_si256((__m256i*)empty_slot, _mm256_insert_epi64(vk, (long long)dk, 3));
                    eng->t1_used += 1u;
                    result = empty_slot;
                }
                done = true;
            }
        }
        if (!done && !retry)
        {
            wf_t1_grow_cold(eng);
            done = eng->failed;
        }
    }
    return result;
}

// Where a name of 9 to 24 bytes is in its home set, or would go. Of each of the two entries there are four bits: three parts of the name and
// that it is in use. An entry has the name if they are all set, for which the addition carries the first three into the last, and it is free
// if the last is not. The first of these bits, 3 or 7, is the place.
typedef struct WfT1Place WfT1Place;
struct WfT1Place
{
    WfT1Entry* entry; // if `found`
    bool found;       // the set has the name or a free place
    bool is_new;      // it has not the name
};

static inline __attribute__((always_inline)) WfT1Place wf_t1_home_place(const WfEngine* eng, __m256i key, uint32_t hash)
{
    const uint64_t gen = (uint64_t)eng->t1_gen << 48;
    WfT1Set* const set = eng->t1_sets + (hash & eng->t1_mask);
    const __m512i want = _mm512_broadcast_i64x4(_mm256_blend_epi32(key, _mm256_set1_epi64x((long long)gen), 0xc0));
    const __m512i compared = _mm512_broadcast_i64x4(_mm256_setr_epi64x(-1, -1, -1, (long long)UINT64_C(0x7fff000000000000)));
    const uint32_t same = (uint32_t)_mm512_testn_epi64_mask(_mm512_xor_si512(_mm512_load_si512((const void*)set), want), compared);
    const uint32_t held = ((same & 0x77u) + 0x11u) & same;
    const uint32_t places = (held | ~same) & 0x88u;
    const uint32_t place = _tzcnt_u32(places);
    return (WfT1Place){
        .entry = (WfT1Entry*)((uint8_t*)set + (size_t)place * 8u - 24u),
        .found = places != 0u,
        .is_new = ((held >> (place & 31u)) & 1u) == 0u,
    };
}

// Whether there is room for one more name of at most 24 bytes in the tables of identifiers, and in the one with USED places of MOST.
static inline __attribute__((always_inline)) bool wf_name_fits(const WfEngine* eng, uint32_t used, uint32_t most)
{
    return (eng->ident_count + 1u < eng->ident_cap) & (used < most) & (eng->str_pool_used + 96u <= eng->str_pool_cap);
}

// Writes the next identifier, whose name is the LEN bytes of KEY with the hash HASH, and counts it if it IS_NEW. Returns its number.
static inline __attribute__((always_inline)) uint32_t wf_put_ident(WfEngine* eng, __m256i key, uint32_t len, uint32_t hash, bool is_new)
{
    wf_note_named(eng, hash);
    const uint32_t id = eng->ident_count + 1u;
    const uint32_t at = eng->str_pool_used;
    _mm256_storeu_si256((__m256i*)(eng->str_pool + at), key); // with a zero behind it
    eng->ident_str_off[id] = at;
    eng->ident_str_len[id] = (uint16_t)len;
    eng->str_pool_used = at + (is_new ? len + 1u : 0u);
    eng->ident_count += is_new;
    return id;
}

// Finds a name of 9 to 24 bytes or makes its identifier. As in wf_intern_medium_misses both are one path without a branch.
BUSTER_WF_PRESERVE_WARM_FE
static WfT1Entry* wf_t1_intern_24_entry_cold(WfEngine* restrict eng, uint32_t len, __m256i vk, uint64_t h64)
{
    const uint32_t hash = wf_h64_to_l2(h64);
    const WfT1Place place = wf_t1_home_place(eng, vk, hash);
    WfT1Entry* result = place.entry;
    if (BUSTER_LIKELY(place.found & (!place.is_new | wf_name_is_plain(eng, hash)) & wf_name_fits(eng, eng->t1_used, eng->t1_grow_limit)))
    {
        const uint64_t old = wf_loaded(_mm_cvtsi128_si64(_mm_loadl_epi64((const __m128i*)&place.entry->data)));
        const uint64_t fresh = wf_put_ident(eng, vk, len, hash, place.is_new) | ((uint64_t)WF_TOK_IDENT << 32) | ((uint64_t)eng->t1_gen << 48);
        const uint64_t entry = __builtin_unpredictable(place.is_new) ? fresh : old;
        eng->t1_used += place.is_new;
        _mm256_store_si256((__m256i*)result, _mm256_blend_epi32(vk, _mm256_set1_epi64x((long long)entry), 0xc0));
    }
    else
    {
        result = wf_t1_intern_24_slow_cold(eng, len, vk, h64);
    }
    return result;
}

// The identifier with a name of 9 to 24 bytes, or 0. While the predefined names are in no table (id_lazy_mode), theirs are looked for, too.
BUSTER_WF_WARM_FE
static uint32_t wf_t1_lookup_ro(const WfEngine* restrict eng, __m256i vk, const uint8_t* restrict p, uint32_t len, uint64_t h64)
{
    uint32_t hash = wf_h64_to_l2(h64);
    WfT1Place place = wf_t1_home_place(eng, vk, hash);
    while (BUSTER_UNLIKELY(!place.found))
    {
        hash += 1u;
        place = wf_t1_home_place(eng, vk, hash);
    }
    const uint32_t held = wf_loaded(place.entry->data);
    uint32_t result = __builtin_unpredictable(place.is_new) ? 0u : held;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    if (eng->id_lazy_mode == 1u)
    {
        const uint32_t baked = wf_baked_candidate(wf_h64_to_l2(h64));
        const __m256i name = wf_load_key24_src(eng->str_pool + eng->ident_str_off[baked], len);
        const bool same = (_mm256_cmpneq_epi8_mask(name, vk) == 0u) & (eng->ident_str_len[baked] == len);
        result = __builtin_unpredictable((result == 0u) & same) ? baked : result;
    }
    else
#endif
    if (BUSTER_UNLIKELY(result == 0u && eng->id_lazy_mode != 0u))
    {
        result = wf_lazy_id_lookup_cold(eng, p, len, wf_h64_to_l2(h64));
    }
    return result;
}

// In-place T1 kind/dyn_line update (inserts if only in lazy table; NEVER clears gen to 0!).
BUSTER_WF_PRESERVE_WARM_FE
static void wf_t1_update_kind(WfEngine* restrict eng, __m256i vk, uint64_t h64, uint32_t len, uint32_t id, uint8_t kind, bool dyn_line)
{
    kind = wf_t1_store_kind(eng, id, kind);
    const uint16_t t1_gen = eng->t1_gen;
    const uint16_t egen = (uint16_t)(t1_gen | (dyn_line ? 0x8000u : 0u));
    const __m256i vmask24 = _mm256_setr_epi64x(-1LL, -1LL, -1LL, 0LL);

    bool done = false;
    while (!done)
    {
        WfT1Set* const sets = eng->t1_sets;
        const uint32_t mask = eng->t1_mask;
        uint32_t idx = (uint32_t)h64 & mask;
        bool retry = false;

        for (uint32_t probe = 0u; !done && !retry && probe <= mask; probe += 1u)
        {
            WfT1Set* const st = sets + idx;
            for (uint32_t w = 0u; !done && !retry && w < 2u; w += 1u)
            {
                WfT1Entry* const e = &st->w[w];
                if ((e->gen & 0x7fffu) == t1_gen)
                {
                    if (_mm256_testz_si256(_mm256_xor_si256(_mm256_load_si256((const __m256i*)e), vk), vmask24) != 0)
                    {
                        e->data = id;
                        e->kind = kind;
                        e->len = (uint8_t)len;
                        e->gen = egen;
                        done = true;
                    }
                }
                else if (BUSTER_UNLIKELY(eng->t1_used >= eng->t1_grow_limit))
                {
                    wf_t1_grow_cold(eng);
                    done = eng->failed;
                    retry = !eng->failed;
                }
                else
                {
                    const uint64_t dk = (uint64_t)id | ((uint64_t)kind << 32) | ((uint64_t)len << 40) | ((uint64_t)egen << 48);
                    _mm256_store_si256((__m256i*)e, _mm256_insert_epi64(vk, (long long)dk, 3));
                    eng->t1_used += 1u;
                    done = true;
                }
            }
            idx = (idx + 1u) & mask;
        }
        if (!done && !retry)
        {
            wf_t1_grow_cold(eng);
            done = eng->failed;
        }
    }
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_t1s_grow_cold(WfEngine* eng)
{
    const uint32_t old_shift = eng->t1s_shift;
    const uint32_t new_shift = old_shift + 1u;
    if (new_shift > 20u)
    {
        wf_fail_cold(eng, "T1S ident table capacity exceeded");
    }
    else
    {
        const uint32_t old_nsets = 1u << old_shift;
        const uint32_t new_nsets = 1u << new_shift;
        const uint32_t new_mask = new_nsets - 1u;
        const uint32_t rsh = 32u - new_shift;
        const uint64_t new_bytes = (uint64_t)new_nsets * sizeof(WfT1Set8);
        bool own = false;
        void* const raw = wf_hash_table_alloc_cold(eng, new_bytes, &own);
        if (raw == NULL)
        {
            wf_fail_cold(eng, "T1S ident table grow mmap failed");
        }
        else
        {
            WfT1Set8* const old_sets = eng->t1s_sets;
            WfT1Set8* const new_sets = (WfT1Set8*)raw;
            for (uint32_t s = 0u; s < old_nsets; s += 1u)
            {
                for (uint32_t w = 0u; w < 4u; w += 1u)
                {
                    const uint64_t kw = old_sets[s].k[w];
                    if (kw == 0u)
                    {
                        continue;
                    }
                    const uint64_t k_clean = kw & ~UINT64_C(0x80);
                    uint32_t dst = (wf_t1s_hash8(k_clean) >> rsh) & new_mask;
                    for (;;)
                    {
                        WfT1Set8* const ds = new_sets + dst;
                        uint32_t dw = 0u;
                        while (dw < 4u && ds->k[dw] != 0u)
                        {
                            dw += 1u;
                        }
                        if (dw < 4u)
                        {
                            ds->k[dw] = kw;
                            ds->dk[dw] = old_sets[s].dk[w];
                            break;
                        }
                        dst = (dst + 1u) & new_mask;
                    }
                }
            }
            if (eng->t1s_heap)
            {
                (void)munmap(old_sets, eng->t1s_heap_bytes);
            }
            eng->t1s_sets = new_sets;
            eng->t1s_shift = new_shift;
            eng->t1s_mask = new_mask;
            eng->t1s_grow_limit = (uint32_t)(((uint64_t)new_nsets * 4u * 3u) / 4u);
            eng->t1s_heap = own;
            eng->t1s_heap_bytes = new_bytes;
            eng->t1s_dirty_count = 2049u;
        }
    }
}

// Notes in LIST, which has NOTED of MOST entries, that a unit uses set SET, if FIRST says that it is the first to. The next unit's reset clears the
// sets of the list and no others, so whoever fills a set's first place has to call this. MOST + 2 stands for a list that is full, as that of
// the short names always is where no unit follows, and where a set's number may not fit into an entry. Then the list's page isn't touched.
static inline __attribute__((always_inline)) void wf_note_set(uint16_t* list, uint32_t* noted, uint32_t most, uint32_t set, bool first)
{
    const uint32_t at = *noted;
    if (at <= most)
    {
        list[at] = (uint16_t)set;
        *noted = at + first <= most ? at + first : most + 2u;
    }
}

static inline __attribute__((always_inline)) void wf_note_t1s_set(WfEngine* eng, uint32_t set, bool first)
{
    wf_note_set(eng->t1s_dirty_sets, &eng->t1s_dirty_count, 2047u, set, first);
}

static inline __attribute__((always_inline)) void wf_note_l2_set(WfEngine* eng, uint32_t set, bool first)
{
    wf_note_set(eng->l2_dirty_sets, &eng->l2_dirty_count, 4095u, set, first);
}

// Finds a name of at most 8 bytes, or makes its identifier, whatever there is to do for that. Returns its entry, with the highest bit set for
// a macro that needs its line.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_t1s_intern_8_slow_cold(WfEngine* restrict eng, uint32_t len, uint64_t k, uint32_t h32)
{
    uint64_t result = 0u;
    bool done = false;
    while (!done)
    {
        WfT1Set8* const sets = eng->t1s_sets;
        const uint32_t mask = eng->t1s_mask;
        const uint32_t rsh = 32u - eng->t1s_shift;
        uint32_t sidx = (h32 >> rsh) & mask;
        bool retry = false;

        for (uint32_t probe = 0u; !done && !retry && probe <= mask; probe += 1u)
        {
            WfT1Set8* const st = sets + sidx;
            uint32_t ew = 4u;
            bool hit = false;
            for (uint32_t w = 0u; !hit && w < 4u; w += 1u)
            {
                const uint64_t kw = st->k[w];
                if (kw == 0u)
                {
                    ew = w;
                    hit = true;
                }
                else if ((kw & ~UINT64_C(0x80)) == k)
                {
                    result = st->dk[w] | ((kw & UINT64_C(0x80)) << 56);
                    hit = true;
                    done = true;
                }
            }
            if (!done && ew == 4u)
            {
                sidx = (sidx + 1u) & mask;
            }
            else if (!done && BUSTER_UNLIKELY(eng->t1s_used >= eng->t1s_grow_limit))
            {
                wf_t1s_grow_cold(eng);
                done = eng->failed;
                retry = !eng->failed;
            }
            else if (!done && BUSTER_UNLIKELY(eng->late_live != 0u) && wf_late_claim_key(eng, _mm256_zextsi128_si256(_mm_cvtsi64_si128((long long)k)), len, h32))
            {
                retry = true;
            }
            else if (!done)
            {
                uint32_t id = 0u;
                const bool plain = wf_name_is_plain(eng, h32);
                if (BUSTER_UNLIKELY(!plain && eng->id_lazy_mode != 0u))
                {
                    uint8_t kbuf[8];
                    memcpy(kbuf, &k, sizeof(kbuf));
                    id = wf_lazy_id_lookup_cold(eng, kbuf, len, h32);
                }
                uint8_t kd = WF_TOK_IDENT;
                uint64_t kstore = k;
                bool exhausted = false;
                if (BUSTER_UNLIKELY(id != 0u))
                {
                    (void)wf_bake_ident(eng, id, &kd);
                    if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, id, kd)))
                    {
                        kstore = k | UINT64_C(0x80);
                    }
                    kd = wf_t1_store_kind(eng, id, kd);
                }
                else
                {
                    const uint32_t new_id = eng->ident_count + 1u;
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
                    {
                        (void)wf_grow_ident_cold(eng, eng->ident_count + 1u);
                    }
                    if (BUSTER_UNLIKELY(eng->str_pool_used + len + 64u > eng->str_pool_cap))
                    {
                        (void)wf_grow_str_pool_cold(eng, eng->str_pool_used + len + 64u);
                    }
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap || eng->str_pool_used + len + 64u > eng->str_pool_cap))
                    {
                        wf_fail_cold(eng, "ident table exhausted");
                        exhausted = true;
                    }
                    else
                    {
                        const uint32_t soff = eng->str_pool_used;
                        uint8_t* const pool = eng->str_pool;
                        memcpy(pool + soff, &k, 8u);
                        pool[soff + len] = 0;
                        eng->str_pool_used = soff + len + 1u;
                        eng->ident_count = new_id;
                        wf_note_named(eng, h32);
                        eng->ident_str_off[new_id] = soff;
                        eng->ident_str_len[new_id] = (uint16_t)len;
                        id = new_id;
                        kd = BUSTER_LIKELY(plain) ? (uint8_t)WF_TOK_IDENT : wf_kw_kind_for_eng(eng, id);
                    }
                }
                if (!exhausted)
                {
                    wf_note_t1s_set(eng, sidx, ew == 0u);
                    st->k[ew] = kstore;
                    st->dk[ew] = (uint64_t)id | ((uint64_t)kd << 32) | ((uint64_t)len << 40);
                    eng->t1s_used += 1u;
                    result = (uint64_t)id | ((uint64_t)kd << 32) | ((kstore & UINT64_C(0x80)) << 56);
                }
                done = true;
            }
        }
        if (!done && !retry)
        {
            wf_t1s_grow_cold(eng);
            done = eng->failed;
        }
    }
    return result;
}

// Where a name of at most 8 bytes is in its home set, or would go. The four keys of the set are compared twice at once, with the name and
// with 0: the first bit that is set, 0 to 3, is the name's place, or it is the first free one's, 4 to 7. A set with the name of a macro that
// needs its line, which has 0x80 in its key, is left to the slow way.
typedef struct WfT1sPlace WfT1sPlace;
struct WfT1sPlace
{
    WfT1Set8* set;
    uint32_t bit;
    bool found;
};

static inline __attribute__((always_inline)) WfT1sPlace wf_t1s_home_place(const WfEngine* eng, uint64_t key, uint32_t hash)
{
    WfT1Set8* const set = eng->t1s_sets + ((hash >> (32u - eng->t1s_shift)) & eng->t1s_mask);
    const __m512i twice = _mm512_broadcast_i64x4(_mm256_load_si256((const __m256i*)set->k));
    const uint32_t bits = (uint32_t)_mm512_cmpeq_epi64_mask(twice, _mm512_maskz_mov_epi64(0x0f, _mm512_set1_epi64((long long)key)));
    return (WfT1sPlace){
        .set = set,
        .bit = _tzcnt_u32(bits),
        .found = (bits != 0u) & (_mm512_test_epi64_mask(twice, _mm512_set1_epi64(0x80)) == 0u),
    };
}

// Finds a name of at most 8 bytes or makes its identifier, as wf_t1_intern_24_entry_cold does. Returns its entry, with the highest bit set
// for a macro that needs its line.
BUSTER_WF_WARM_FE
static uint64_t wf_t1s_intern_8_cold(WfEngine* restrict eng, uint32_t len, uint64_t k, uint32_t h32)
{
    const WfT1sPlace place = wf_t1s_home_place(eng, k, h32);
    const bool is_new = (place.bit & 4u) != 0u;
    uint64_t result;
    if (BUSTER_LIKELY(place.found & (!is_new | wf_name_is_plain(eng, h32)) & wf_name_fits(eng, eng->t1s_used, eng->t1s_grow_limit)))
    {
        const uint64_t old = wf_loaded(place.set->dk[place.bit & 3u]);
        const uint64_t fresh = wf_put_ident(eng, _mm256_zextsi128_si256(_mm_cvtsi64_si128((long long)k)), len, h32, is_new) | ((uint64_t)WF_TOK_IDENT << 32);
        result = __builtin_unpredictable(is_new) ? fresh : old;
        eng->t1s_used += is_new;
        place.set->k[place.bit & 3u] = k;
        place.set->dk[place.bit & 3u] = result;
        wf_note_t1s_set(eng, (uint32_t)(place.set - eng->t1s_sets), place.bit == 4u);
    }
    else
    {
        result = wf_t1s_intern_8_slow_cold(eng, len, k, h32);
    }
    return result;
}

// The identifier with a name of at most 8 bytes, or 0, as wf_t1_lookup_ro has the longer ones.
BUSTER_WF_WARM_FE
static uint32_t wf_t1s_lookup_ro(const WfEngine* restrict eng, uint64_t k, const uint8_t* restrict p, uint32_t len, uint32_t h32)
{
    uint32_t result = 0u;
    const uint32_t mask = eng->t1s_mask;
    uint32_t at = (h32 >> (32u - eng->t1s_shift)) & mask;
    bool more = true;
    while (more)
    {
        const WfT1Set8* const set = eng->t1s_sets + at;
        const __m256i keys = _mm256_load_si256((const __m256i*)set->k);
        const uint32_t held = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_and_si256(_mm256_xor_si256(keys, _mm256_set1_epi64x((long long)k)), _mm256_set1_epi64x(~0x80ll)), _mm256_setzero_si256());
        const uint32_t id = wf_loaded((uint32_t)set->dk[_tzcnt_u32(held) & 3u]);
        result = __builtin_unpredictable(held != 0u) ? id : 0u;
        more = (held | (uint32_t)_mm256_cmpeq_epi64_mask(keys, _mm256_setzero_si256())) == 0u;
        at = (at + 1u) & mask;
    }
    if (BUSTER_UNLIKELY(result == 0u && eng->id_lazy_mode != 0u))
    {
        result = wf_lazy_id_lookup_cold(eng, p, len, h32);
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_t1s_update_kind(WfEngine* restrict eng, uint64_t k, uint32_t h32, uint32_t len, uint32_t id, uint8_t kind, bool dyn_line)
{
    kind = wf_t1_store_kind(eng, id, kind);
    const uint64_t kstore = dyn_line ? (k | UINT64_C(0x80)) : k;
    const uint64_t dk = (uint64_t)id | ((uint64_t)kind << 32) | ((uint64_t)len << 40);
    bool done = false;
    while (!done)
    {
        WfT1Set8* const sets = eng->t1s_sets;
        const uint32_t mask = eng->t1s_mask;
        uint32_t sidx = (h32 >> (32u - eng->t1s_shift)) & mask;
        bool retry = false;
        for (uint32_t probe = 0u; !done && !retry && probe <= mask; probe += 1u)
        {
            WfT1Set8* const st = sets + sidx;
            for (uint32_t w = 0u; !done && !retry && w < 4u; w += 1u)
            {
                const uint64_t kw = st->k[w];
                if (kw != 0u)
                {
                    if ((kw & ~UINT64_C(0x80)) == k)
                    {
                        st->k[w] = kstore;
                        st->dk[w] = dk;
                        done = true;
                    }
                }
                else if (BUSTER_UNLIKELY(eng->t1s_used >= eng->t1s_grow_limit))
                {
                    wf_t1s_grow_cold(eng);
                    done = eng->failed;
                    retry = !eng->failed;
                }
                else
                {
                    wf_note_t1s_set(eng, sidx, w == 0u);
                    st->k[w] = kstore;
                    st->dk[w] = dk;
                    eng->t1s_used += 1u;
                    done = true;
                }
            }
            sidx = (sidx + 1u) & mask;
        }
        if (!done && !retry)
        {
            wf_t1s_grow_cold(eng);
            done = eng->failed;
        }
    }
}


BUSTER_WF_PRESERVE_FE_COLD
static void wf_caches_install_baked(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t data, uint8_t kind)
{
    if (len >= 1u && len <= 8u)
    {
        const uint64_t k = wf_load_key8_safe(p, len);
        const uint32_t h32 = wf_t1s_hash8(k);
        const bool dyn = wf_id_needs_dyn_line(eng, data, kind);
        wf_t1s_update_kind(eng, k, h32, len, data, kind, dyn);
    }
    else if (len <= 24u)
    {
        const __m256i vk = wf_load_key24_safe(p, len);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        const bool dyn = wf_id_needs_dyn_line(eng, data, kind);
        wf_t1_update_kind(eng, vk, h64, len, data, kind, dyn);
    }
    else if (len > 24u && len <= 56u)
    {
        const __mmask64 km = (__mmask64)((UINT64_C(1) << len) - 1u);
        const __m512i vk = _mm512_maskz_loadu_epi8(km, p);
        const uint32_t hash = wf_t1l_hash_zmm(vk);
        if (wf_id_needs_dyn_line(eng, data, kind))
        {
            wf_t1l_evict_zmm(eng, hash);
        }
        else
        {
            wf_t1l_install_zmm(eng, hash, vk, data, kind);
        }
    }
}

// Doubles the >24B identifier table on demand (compact 32 KiB start on small/medium tiers, #5349, and C++ clang tables).
BUSTER_WF_COLD
static bool wf_l2_grow_cold(WfEngine* eng)
{
    bool ok = false;
    const uint32_t sets = eng->l2_mask + 1u;
    const uint32_t new_sets = sets * 2u;
    if (new_sets > sets)
    {
        const uint32_t mask = new_sets - 1u;
        WfL2Set* const to = (WfL2Set*)wf_grow_alloc_cold(eng, (uint64_t)new_sets * sizeof(WfL2Set));
        if (to != NULL)
        {
            for (uint32_t i = 0u; i < sets * 8u; i += 1u)
            {
                const WfL2Set* const from = &eng->l2_idents[i >> 3];
                const uint32_t hash = from->hash[i & 7u];
                if (hash != 0u)
                {
                    uint32_t at = hash & mask;
                    uint32_t empty = (uint32_t)_mm256_testn_epi32_mask(_mm256_load_si256((const __m256i*)to[at].hash), _mm256_set1_epi32(-1));
                    while (empty == 0u)
                    {
                        at = (at + 1u) & mask;
                        empty = (uint32_t)_mm256_testn_epi32_mask(_mm256_load_si256((const __m256i*)to[at].hash), _mm256_set1_epi32(-1));
                    }
                    const uint32_t w = (uint32_t)_tzcnt_u32(empty);
                    to[at].hash[w] = hash;
                    to[at].id_len[w] = from->id_len[i & 7u];
                }
            }
#if BUSTER_WF_CHECK_TABLES
            wf_check_leave(eng->l2_idents, (uint64_t)sets * sizeof(WfL2Set));
#endif
            eng->l2_idents = to;
            eng->l2_mask = mask;
            eng->l2_dirty_count = 4097u;
            ok = true;
        }
    }
    return ok;
}

// Finds a name of more than 24 bytes, or makes its identifier, whatever there is to do for that. Returns its number and, for MODE 1, above
// that its kind.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_intern_l2_slow_cold(WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash, uint32_t mode)
{
    uint64_t result;
    bool done = false;
    const __m256i vhash = _mm256_set1_epi32((int)hash);
    const __m256i vzero = _mm256_setzero_si256();
    (void)wf_late_claim(eng, p, len, hash);
    if (BUSTER_UNLIKELY(eng->l2_used >= (eng->l2_mask + 1u) * 6u))
    {
        (void)wf_l2_grow_cold(eng);
    }
    const uint32_t l2_mask = eng->l2_mask;
    WfL2Set* const restrict l2_base = eng->l2_idents;
    uint32_t* restrict str_off = eng->ident_str_off;
    uint8_t* restrict pool = eng->str_pool;
    uint32_t set_idx = hash & BUSTER_WF_L2_MASK;
    uint32_t found_id = 0u;

    for (uint32_t probe = 0u; probe <= l2_mask && found_id == 0u; probe += 1u)
    {
        WfL2Set* const set = l2_base + set_idx;
        const __m256i h8 = _mm256_load_si256((const __m256i*)set->hash);
        uint32_t eq = (uint32_t)_mm256_cmpeq_epi32_mask(h8, vhash);
        while (eq != 0u)
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            eq &= eq - 1u;
            const uint32_t il = set->id_len[w];
            const uint32_t cid = il & 0xfffffu;
            const uint32_t clen = il >> 20;
            if (clen == len || (BUSTER_UNLIKELY(len >= 4095u) && clen == 4095u && eng->ident_str_len[cid] == len))
            {
                if (wf_eq_bytes(wf_ident_ptr(eng, cid), p, len))
                {
                    found_id = cid;
                    break;
                }
            }
        }
        if (found_id == 0u)
        {
            const uint32_t empty = (uint32_t)_mm256_cmpeq_epi32_mask(h8, vzero);
            if (empty != 0u)
            {
                const uint32_t w = (uint32_t)__builtin_ctz(empty);
                uint32_t ins_id = 0u;
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u && !wf_name_not_baked(eng, hash)))
                {
                    ins_id = wf_lazy_id_lookup_cold(eng, p, len, hash);
                }
                if (ins_id != 0u)
                {
                    set->hash[w] = hash;
                    eng->l2_used += 1u;
                    wf_note_l2_set(eng, set_idx, w == 0u);
                    const uint32_t plen = len < 4095u ? len : 4095u;
                    set->id_len[w] = (plen << 20) | (ins_id & 0xfffffu);
                    found_id = ins_id;
                }
                else
                {
                    const uint32_t new_id = eng->ident_count + 1u;
                    const uint64_t src_bound = (eng->src != NULL && eng->src == eng->src_arena)
                                                   ? (uint64_t)eng->src_arena_used
                                                   : eng->src_len;
                    const uintptr_t p_src_off = eng->src != NULL ? ((uintptr_t)p - (uintptr_t)eng->src) : (uintptr_t)UINT64_MAX;
                    const bool zc_src = (!eng->batch_mode && !eng->batch_ident_persist &&
                                         p_src_off >= (uintptr_t)eng->src_piece && p_src_off < (uintptr_t)src_bound && (uint64_t)p_src_off + len <= src_bound &&
                                         p_src_off < (uintptr_t)BUSTER_WF_IDENT_SRC_BIT);
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
                    {
                        if (wf_grow_ident_cold(eng, eng->ident_count + 1u))
                        {
                            str_off = eng->ident_str_off;
                        }
                    }
                    if (BUSTER_UNLIKELY(!zc_src && eng->str_pool_used + len + 64u > eng->str_pool_cap))
                    {
                        if (wf_grow_str_pool_cold(eng, eng->str_pool_used + len + 64u))
                        {
                            pool = eng->str_pool;
                        }
                    }
                    if (new_id < eng->ident_cap && len <= UINT16_MAX && (zc_src || eng->str_pool_used + len + 64u <= eng->str_pool_cap))
                    {
                        if (zc_src)
                        {
                            str_off[new_id] = BUSTER_WF_IDENT_SRC_BIT | (uint32_t)p_src_off;
                        }
                        else
                        {
                            const uint32_t soff = eng->str_pool_used;
                            if (BUSTER_LIKELY(len <= 32u))
                            {
                                const __mmask32 km = len == 32u ? ~(__mmask32)0 : (__mmask32)((UINT32_C(1) << len) - 1u);
                                _mm256_storeu_si256((__m256i*)(pool + soff), _mm256_maskz_loadu_epi8(km, p));
                            }
                            else if (BUSTER_LIKELY(len <= 64u))
                            {
                                const __mmask64 km = len == 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << len) - 1u);
                                _mm512_storeu_si512((void*)(pool + soff), _mm512_maskz_loadu_epi8(km, p));
                            }
                            else
                            {
                                wf_copy_bytes_long_cold(pool + soff, p, len);
                            }
                            pool[soff + len] = 0;
                            eng->str_pool_used = soff + len + 1u;
                            str_off[new_id] = soff;
                        }
                        eng->ident_count = new_id;
                        wf_note_named(eng, hash);
                        eng->ident_str_len[new_id] = (uint16_t)len;
                        set->hash[w] = hash;
                        eng->l2_used += 1u;
                        wf_note_l2_set(eng, set_idx, w == 0u);
                        const uint32_t plen = len < 4095u ? len : 4095u;
                        set->id_len[w] = (plen << 20) | (new_id & 0xfffffu);
                        if (BUSTER_LIKELY(mode != 0u && new_id > BUSTER_WF_ASM_KW_ID))
                        {
                            result = (uint64_t)new_id | ((uint64_t)WF_TOK_IDENT << 32);
                            done = true;
                            break;
                        }
                        found_id = new_id;
                    }
                    else
                    {
                        // Its length is kept in 16 bits.
                        wf_fail_cold(eng, len <= UINT16_MAX ? "ident table exhausted" : "an identifier or a number has more than 65535 characters");
                        break;
                    }
                }
            }
            else
            {
                set_idx = (set_idx + 1u) & BUSTER_WF_L2_MASK;
            }
        }
    }
    if (!done)
    {
        if (BUSTER_UNLIKELY(found_id == 0u))
        {
            wf_fail_cold(eng, "ident table exhausted");
            result = 0u;
        }
        else
        {
            if (mode != 0u)
            {
                uint8_t k = WF_TOK_IDENT;
                const uint32_t d = wf_bake_ident(eng, found_id, &k);
                result = (uint64_t)d | ((uint64_t)k << 32);
            }
            else
            {
                result = (uint64_t)found_id;
            }
        }
    }
    return result;
}

// Finds a name of more than 24 bytes or makes its identifier, as wf_t1_intern_24_entry_cold does for a shorter one. A set has eight hashes and
// eight identifiers with their lengths. If one of the hashes is the name's, its identifier's name is compared, 64 bytes at once, and what is
// longer goes the slow way, as another name with the same hash does.
BUSTER_WF_WARM_FE
static uint64_t wf_intern_l2(WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash, uint32_t mode)
{
    const uint32_t at = hash & eng->l2_mask;
    WfL2Set* const set = eng->l2_idents + at;
    const __m256i hashes = _mm256_load_si256((const __m256i*)set->hash);
    const uint32_t held = (uint32_t)_mm256_cmpeq_epi32_mask(hashes, _mm256_set1_epi32((int)hash));
    const uint32_t places = held | (uint32_t)_mm256_testn_epi32_mask(hashes, hashes) << 8;
    const uint32_t place = _tzcnt_u32(places);
    const uint32_t way = place & 7u;
    const bool is_new = (place & 8u) != 0u;
    const uint32_t old = wf_loaded(set->id_len[way]);
    const __mmask64 bytes = _cvtu64_mask64(_bzhi_u64(UINT64_MAX, len < 64u ? len : 64u));
    const __m512i name = _mm512_maskz_loadu_epi8(bytes, p);
    const uint8_t* const old_name = wf_ident_ptr(eng, is_new ? 0u : old & 0xfffffu);
    const bool other = (_mm512_cmpneq_epi8_mask(name, _mm512_maskz_loadu_epi8(bytes, old_name)) != 0u) | (old >> 20 != len);
    const uint32_t id = eng->ident_count + 1u;
    const bool room = (id < eng->ident_cap) & (eng->str_pool_used + 192u <= eng->str_pool_cap) & (eng->l2_used < (eng->l2_mask + 1u) * 6u);
    uint64_t result;
    if (BUSTER_LIKELY((places != 0u) & (len <= 64u) & room & (is_new ? wf_name_is_plain(eng, hash) : !other)))
    {
        const uintptr_t src_off = (uintptr_t)p - (uintptr_t)eng->src;
        const uint32_t pool = eng->str_pool_used;
        // A process that compiles one file leaves the name in src, if it is there.
        const bool in_src = eng->names_in_src && src_off >= eng->src_piece && src_off + len <= (eng->src == eng->src_arena ? (uint64_t)eng->src_arena_used : eng->src_len);
        if (!in_src)
        {
            _mm512_storeu_si512((void*)(eng->str_pool + pool), name);
            eng->str_pool[pool + len] = 0u;
            eng->str_pool_used = pool + (is_new ? len + 1u : 0u);
        }
        eng->ident_str_off[id] = in_src ? BUSTER_WF_IDENT_SRC_BIT | (uint32_t)src_off : pool;
        eng->ident_str_len[id] = (uint16_t)len;
        eng->ident_count += is_new;
        wf_note_named(eng, hash);
        eng->l2_used += is_new;
        const uint32_t entry = __builtin_unpredictable(is_new) ? len << 20 | id : old;
        set->hash[way] = hash;
        set->id_len[way] = entry;
        wf_note_l2_set(eng, at, place == 8u);
        const uint32_t found = entry & 0xfffffu;
        const uint64_t macro = (eng->is_macro_bits[found >> 6] >> (found & 63u)) & eng->has_macros;
        const uint64_t kind = wf_kw_kind_for_eng(eng, found);
        const uint64_t above = (__builtin_unpredictable(macro != 0u) ? (uint64_t)WF_TOK_MACRO_IDENT : kind) << 32;
        result = found | (mode != 0u ? above : 0u);
    }
    else
    {
        result = wf_intern_l2_slow_cold(eng, p, len, hash, mode);
    }
    return result;
}

BUSTER_WF_COLD
static void wf_populate_t1_l2_from_pool_cold(WfEngine* eng, uint32_t max_id)
{
    eng->id_lazy_mode = 0u;
    const uint16_t* const str_len = eng->ident_str_len;
    WfL2Set* l2_base = eng->l2_idents;
    if (eng->warm_reset_count == 0u)
    {
        // Write-fault fresh MADV_HUGEPAGE hot_slab and l2_idents THPs before the first read probe so Linux maps
        // writable zeroed THPs directly instead of read-faulting the shared huge zero page then COW-splitting (#5279).
        if (eng->t1s_used == 0u)
        {
            const uint64_t t1s_bytes = ((uint64_t)1u << eng->t1s_shift) * sizeof(WfT1Set8);
            volatile uint8_t* const p = (volatile uint8_t*)eng->t1s_sets;
            for (uint64_t off = 0u; off < t1s_bytes; off += BUSTER_WF_HUGE_PAGE)
            {
                p[off] = 0u;
            }
            if (t1s_bytes >= BUSTER_WF_HUGE_PAGE)
            {
                p[t1s_bytes - 1u] = 0u;
            }
        }
        if (eng->t1_used == 0u)
        {
            const uint64_t t1_bytes = ((uint64_t)1u << eng->t1_shift) * sizeof(WfT1Set);
            volatile uint8_t* const p = (volatile uint8_t*)eng->t1_sets;
            for (uint64_t off = 0u; off < t1_bytes; off += BUSTER_WF_HUGE_PAGE)
            {
                p[off] = 0u;
            }
            if (t1_bytes >= BUSTER_WF_HUGE_PAGE)
            {
                p[t1_bytes - 1u] = 0u;
            }
        }
        if (eng->l2_dirty_count == 0u)
        {
            volatile uint8_t* const p = (volatile uint8_t*)l2_base;
            p[0] = 0u;
        }
    }
    for (uint32_t id = 1u; id <= max_id; id += 1u)
    {
        const uint8_t* const p = wf_ident_ptr(eng, id);
        const uint32_t len = (uint32_t)str_len[id];
        uint8_t k = WF_TOK_IDENT;
        (void)wf_bake_ident(eng, id, &k);
        const uint8_t sk = wf_t1_store_kind(eng, id, k);
        if (BUSTER_LIKELY(len >= 1u && len <= 8u))
        {
            const uint64_t k8 = wf_load_key8_safe(p, len);
            const uint32_t h32 = wf_t1s_hash8(k8);
            const bool dyn = wf_id_needs_dyn_line(eng, id, k);
            wf_t1s_update_kind(eng, k8, h32, len, id, sk, dyn);
        }
        else if (len <= 24u)
        {
            const __m256i vk = wf_load_key24_safe(p, len);
            const uint64_t h64 = wf_t1_hash24_ymm(vk);
            const bool dyn = wf_id_needs_dyn_line(eng, id, k);
            wf_t1_update_kind(eng, vk, h64, len, id, sk, dyn);
        }
        else if (len > 24u)
        {
            if (BUSTER_UNLIKELY(eng->l2_used >= (eng->l2_mask + 1u) * 6u) && wf_l2_grow_cold(eng))
            {
                l2_base = eng->l2_idents;
            }
            const uint32_t hash = wf_hash_long(p, len);
            if (BUSTER_UNLIKELY(eng->batch_ident_persist && len <= 56u))
            {
                wf_t1l_evict_zmm(eng, hash);
            }
            uint32_t set_idx = hash & BUSTER_WF_L2_MASK;
            bool already = false;
            const uint32_t l2_sets = eng->l2_mask + 1u;
            for (uint32_t probe = 0u; probe < l2_sets && !already; probe += 1u)
            {
                WfL2Set* const set = l2_base + set_idx;
                uint32_t w = 0u;
                while (w < 8u && set->hash[w] != 0u)
                {
                    if ((set->id_len[w] & 0xfffffu) == id)
                    {
                        already = true;
                        break;
                    }
                    w += 1u;
                }
                if (!already && w < 8u)
                {
                    set->hash[w] = hash;
                    const uint32_t plen = len < 4095u ? len : 4095u;
                    set->id_len[w] = (plen << 20) | (id & 0xfffffu);
                    eng->l2_used += 1u;
                    wf_note_l2_set(eng, set_idx, w == 0u);
                    break;
                }
                set_idx = (set_idx + 1u) & BUSTER_WF_L2_MASK;
            }
        }
    }
}

static inline uint32_t wf_intern_one(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t* out_hash)
{
    uint32_t result;
    if (BUSTER_LIKELY(len >= 1u && len <= 8u))
    {
        const uint64_t k = wf_load_key8_safe(p, len);
        const uint32_t h32 = wf_t1s_hash8(k);
        if (out_hash != NULL)
        {
            *out_hash = h32;
        }
        result = (uint32_t)wf_t1s_intern_8_cold(eng, len, k, h32);
    }
    else if (BUSTER_LIKELY(len <= 24u))
    {
        const __m256i vk = wf_load_key24_safe(p, len);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        if (out_hash != NULL)
        {
            *out_hash = wf_h64_to_l2(h64);
        }
        WfT1Entry* const e = wf_t1_intern_24_entry_cold(eng, len, vk, h64);
        result = e != NULL ? e->data : 0u;
    }
    else
    {
        const uint32_t hash = wf_hash_long(p, len);
        if (out_hash != NULL)
        {
            *out_hash = hash;
        }
        result = (uint32_t)wf_intern_l2(eng, p, len, hash, 0u);
    }
    return result;
}

// Read-only L2 8-way AVX2 lookup exclusively for >24B identifiers.
BUSTER_WF_WARM_FE
static uint32_t wf_lookup_ident_ro_hash(const WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash)
{
    uint32_t result;
    bool done = false;
    const __m256i vhash = _mm256_set1_epi32((int)hash);
    const __m256i vzero = _mm256_setzero_si256();
    const WfL2Set* const restrict l2_base = eng->l2_idents;
    uint32_t set_idx = hash & BUSTER_WF_L2_MASK;
    uint32_t found_id = 0u;
    const uint32_t l2_sets = eng->l2_mask + 1u;
    for (uint32_t probe = 0u; probe < l2_sets && found_id == 0u; probe += 1u)
    {
        const WfL2Set* const set = l2_base + set_idx;
        const __m256i h8 = _mm256_load_si256((const __m256i*)set->hash);
        uint32_t eq = (uint32_t)_mm256_cmpeq_epi32_mask(h8, vhash);
        while (eq != 0u)
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            eq &= eq - 1u;
            const uint32_t il = set->id_len[w];
            const uint32_t cid = il & 0xfffffu;
            const uint32_t clen = il >> 20;
            if (clen == len || (BUSTER_UNLIKELY(len >= 4095u) && clen == 4095u && eng->ident_str_len[cid] == len))
            {
                if (wf_eq_bytes(wf_ident_ptr(eng, cid), p, len))
                {
                    found_id = cid;
                    break;
                }
            }
        }
        if (found_id == 0u)
        {
            if (_mm256_cmpeq_epi32_mask(h8, vzero) != 0)
            {
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u && !wf_name_not_baked(eng, hash)))
                {
                    result = wf_lazy_id_lookup_cold(eng, p, len, hash);
                    done = true;
                    break;
                }
                break;
            }
            set_idx = (set_idx + 1u) & BUSTER_WF_L2_MASK;
        }
    }
    if (!done)
    {
        result = found_id;
    }
    return result;
}

static inline uint32_t wf_lookup_ident_ro_len_hash(const WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t hash)
{
    uint32_t result;
    if (BUSTER_LIKELY(len >= 1u && len <= 8u))
    {
        result = wf_t1s_lookup_ro(eng, wf_load_key8_safe(p, len), p, len, hash);
    }
    else if (BUSTER_LIKELY(len <= 24u))
    {
        const __m256i vk = wf_load_key24_safe(p, len);
        result = wf_t1_lookup_ro(eng, vk, p, len, (uint64_t)hash);
    }
    else
    {
        result = wf_lookup_ident_ro_hash(eng, p, len, hash);
    }
    return result;
}

static inline uint32_t wf_intern_len_hash(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t hash)
{
    uint32_t result;
    if (BUSTER_LIKELY(len >= 1u && len <= 8u))
    {
        result = (uint32_t)wf_t1s_intern_8_cold(eng, len, wf_load_key8_safe(p, len), hash);
    }
    else if (BUSTER_LIKELY(len <= 24u))
    {
        const __m256i vk = wf_load_key24_safe(p, len);
        WfT1Entry* const e = wf_t1_intern_24_entry_cold(eng, len, vk, (uint64_t)hash);
        result = e != NULL ? e->data : 0u;
    }
    else
    {
        result = (uint32_t)wf_intern_l2(eng, p, len, hash, 0u);
    }
    return result;
}

BUSTER_WF_WARM_FE static void wf_hdr_rec_dep_cold(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t hash, uint8_t kind, uint64_t def_hash);
BUSTER_WF_WARM_FE static void wf_hdr_rec_mac_eff_cold(WfEngine* eng, uint32_t id, const uint8_t* name, uint32_t name_len, uint8_t eff_kind, uint32_t val_a, uint32_t val_b, uint64_t def_hash);

static inline uint64_t wf_hash_bytes64(const uint8_t* p, uint32_t len)
{
    uint64_t h0 = UINT64_C(0xcbf29ce484222325) ^ ((uint64_t)len * UINT64_C(0x9e3779b97f4a7c15));
    uint64_t h1 = UINT64_C(0x94d049bb133111eb) ^ (uint64_t)len;
    uint32_t i = 0u;
    while (i + 16u <= len)
    {
        uint64_t w0;
        uint64_t w1;
        memcpy(&w0, p + i, 8u);
        memcpy(&w1, p + i + 8u, 8u);
        h0 = _mm_crc32_u64(h0, w0);
        h1 = _mm_crc32_u64(h1, w1);
        i += 16u;
    }
    if (i + 8u <= len)
    {
        uint64_t w0;
        memcpy(&w0, p + i, 8u);
        h0 = _mm_crc32_u64(h0, w0);
        i += 8u;
    }
    if (i < len)
    {
        // Caller passes eng->src + after_name (256B padded).
        uint64_t w0;
        memcpy(&w0, p + i, 8u);
        h1 = _mm_crc32_u64(h1, _bzhi_u64(w0, (len - i) << 3));
    }
    const uint64_t m = h0 ^ (h1 * UINT64_C(0x9e3779b97f4a7c15));
    return m ^ (m >> 32);
}

static inline __attribute__((always_inline)) uint32_t wf_lookup_ident_bloom_hit_src(
    WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t* out_hash)
{
    uint32_t result;
    if (name_len <= 8u)
    {
        const uint64_t k = wf_load_key8_src(name, name_len);
        const uint32_t hash = wf_t1s_hash8(k);
        *out_hash = hash;
        const uint64_t bm = wf_bloom_mask(hash);
        if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
        {
            result = 0u;
        }
        else
        {
            result = wf_t1s_lookup_ro(eng, k, name, name_len, hash);
        }
    }
    else
    {
        if (BUSTER_LIKELY(name_len <= 24u))
        {
            const __m256i vk = wf_load_key24_src(name, name_len);
            const uint64_t h64 = wf_t1_hash24_ymm(vk);
            const uint32_t hash = wf_h64_to_l2(h64);
            *out_hash = hash;
            const uint64_t bm = wf_bloom_mask(hash);
            if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
            {
                result = 0u;
            }
            else
            {
                result = wf_t1_lookup_ro(eng, vk, name, name_len, h64);
            }
        }
        else
        {
            if (BUSTER_LIKELY(name_len <= 56u))
            {
                const __m512i vk = _mm512_maskz_mov_epi8((__mmask64)((UINT64_C(1) << name_len) - 1u), _mm512_loadu_si512((const void*)name));
                const uint32_t hash = wf_t1l_hash_zmm(vk);
                *out_hash = hash;
                const uint64_t bm = wf_bloom_mask(hash);
                if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
                {
                    result = 0u;
                }
                else
                {
                    const uint32_t sl0 = hash & eng->t1l_mask;
                    const WfT1LongEntry* const el0 = eng->t1_long + sl0;
                    const __m512i ev = _mm512_load_si512((const void*)el0);
                    const __m512i vk_g = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)((uint64_t)eng->t1_gen << 48)));
                    const __m512i diff = _mm512_xor_si512(ev, vk_g);
                    const __m512i mask = _mm512_setr_epi64(-1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
                    if (BUSTER_LIKELY(_mm512_test_epi64_mask(diff, mask) == 0u))
                    {
                        result = el0->data;
                    }
                    else
                    {
                        result = wf_lookup_ident_ro_hash(eng, name, name_len, hash);
                    }
                }
            }
            else
            {
                const uint32_t hash = wf_hash_long(name, name_len);
                *out_hash = hash;
                const uint64_t bm = wf_bloom_mask(hash);
                if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
                {
                    result = 0u;
                }
                else
                {
                    result = wf_lookup_ident_ro_hash(eng, name, name_len, hash);
                }
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_lookup_ident_bloom_hit(
    WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t* out_hash)
{
    uint32_t result;
    if (BUSTER_LIKELY(name_len <= 8u))
    {
        const uint64_t k = wf_load_key8_safe(name, name_len);
        const uint32_t hash = wf_t1s_hash8(k);
        *out_hash = hash;
        const uint64_t bm = wf_bloom_mask(hash);
        if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
        {
            result = 0u;
        }
        else
        {
            result = wf_t1s_lookup_ro(eng, k, name, name_len, hash);
        }
    }
    else
    {
        if (BUSTER_LIKELY(name_len <= 24u))
        {
            const __m256i vk = wf_load_key24_safe(name, name_len);
            const uint64_t h64 = wf_t1_hash24_ymm(vk);
            const uint32_t hash = wf_h64_to_l2(h64);
            *out_hash = hash;
            const uint64_t bm = wf_bloom_mask(hash);
            if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
            {
                result = 0u;
            }
            else
            {
                result = wf_t1_lookup_ro(eng, vk, name, name_len, h64);
            }
        }
        else
        {
            if (BUSTER_LIKELY(name_len <= 56u))
            {
                const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << name_len) - 1u), name);
                const uint32_t hash = wf_t1l_hash_zmm(vk);
                *out_hash = hash;
                const uint64_t bm = wf_bloom_mask(hash);
                if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
                {
                    result = 0u;
                }
                else
                {
                    const uint32_t sl0 = hash & eng->t1l_mask;
                    const WfT1LongEntry* const el0 = eng->t1_long + sl0;
                    const __m512i ev = _mm512_load_si512((const void*)el0);
                    const __m512i vk_g = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)((uint64_t)eng->t1_gen << 48)));
                    const __m512i diff = _mm512_xor_si512(ev, vk_g);
                    const __m512i mask = _mm512_setr_epi64(-1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
                    if (BUSTER_LIKELY(_mm512_test_epi64_mask(diff, mask) == 0u))
                    {
                        result = el0->data;
                    }
                    else
                    {
                        result = wf_lookup_ident_ro_hash(eng, name, name_len, hash);
                    }
                }
            }
            else
            {
                const uint32_t hash = wf_hash_long(name, name_len);
                *out_hash = hash;
                const uint64_t bm = wf_bloom_mask(hash);
                if (BUSTER_LIKELY((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm))
                {
                    result = 0u;
                }
                else
                {
                    result = wf_lookup_ident_ro_hash(eng, name, name_len, hash);
                }
            }
        }
    }
    return result;
}

// The same lookups for what needs the macro itself: if its #define waits, it enters the tables first.
static inline __attribute__((always_inline)) uint32_t wf_lookup_ident_claim_src(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t* out_hash)
{
    const uint32_t id = wf_lookup_ident_bloom_hit_src(eng, name, name_len, out_hash);
    return id == 0u && wf_late_claim(eng, name, name_len, *out_hash) ? wf_lookup_ident_ro_len_hash(eng, name, name_len, *out_hash) : id;
}

static inline __attribute__((always_inline)) uint32_t wf_lookup_ident_claim(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t* out_hash)
{
    const uint32_t id = wf_lookup_ident_bloom_hit(eng, name, name_len, out_hash);
    return id == 0u && wf_late_claim(eng, name, name_len, *out_hash) ? wf_lookup_ident_ro_len_hash(eng, name, name_len, *out_hash) : id;
}

// Whether a #define of a name that is no identifier waits, which makes the name defined.
static inline __attribute__((always_inline)) bool wf_late_waits(const WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    return BUSTER_UNLIKELY(eng->late_live != 0u) && wf_bloom_has(eng, hash) && wf_late_find(eng, name, len, hash) != 0u;
}

BUSTER_WF_WARM_FE
static bool wf_is_macro_defined_src(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    bool res = false;
    uint32_t hash = 0u;
    if (name_len > 0u)
    {
        if (eng->has_defines)
        {
            const uint32_t id = wf_lookup_ident_bloom_hit_src(eng, name, name_len, &hash);
            res = id != 0u ? ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u : wf_late_waits(eng, name, name_len, hash);
        }
        if (BUSTER_UNLIKELY(eng->hdr_rec_active))
        {
            if (hash == 0u)
            {
                hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
            }
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, res ? 2u : 0u, 0u);
        }
    }
    return res;
}

BUSTER_WF_WARM_FE
static bool wf_is_macro_defined(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    bool res = false;
    uint32_t hash = 0u;
    if (name_len > 0u)
    {
        if (eng->has_defines)
        {
            const uint32_t id = wf_lookup_ident_bloom_hit(eng, name, name_len, &hash);
            res = id != 0u ? ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u : wf_late_waits(eng, name, name_len, hash);
        }
        if (BUSTER_UNLIKELY(eng->hdr_rec_active))
        {
            if (hash == 0u)
            {
                hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
            }
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, res ? 2u : 0u, 0u);
        }
    }
    return res;
}

BUSTER_WF_WARM_FE
static bool wf_try_get_macro_int_exact(WfEngine* eng, const uint8_t* name, uint32_t name_len, int64_t* out_val)
{
    bool result;
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    if (name_len == 0u || BUSTER_UNLIKELY(name_len == 7u && memcmp(name, "defined", 7u) == 0))
    {
        result = false;
    }
    else
    {
        if (!eng->has_defines)
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                const uint32_t hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
                wf_hdr_rec_dep_cold(eng, name, name_len, hash, 0u, 0u);
            }
            *out_val = 0;
            result = true;
#if !BUSTER_WF_CXX
            if (BUSTER_UNLIKELY(wf_c23_keywords_enabled(eng) && name_len == 4u && memcmp(name, "true", 4u) == 0))
            {
                *out_val = 1;
            }
#endif
        }
        else
        {
            uint32_t hash = 0u;
            const uint32_t id = wf_lookup_ident_claim_src(eng, name, name_len, &hash);
            if (id == 0u || (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) == 0u))
            {
                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    wf_hdr_rec_dep_cold(eng, name, name_len, hash, 0u, 0u);
                }
                *out_val = 0;
                result = true;
#if BUSTER_WF_CXX
                result = !(name_len <= BUSTER_CXX_IF_WORD_BYTES && cxx_text_if_word(eng, name, name_len) != 0u);
#else
                if (BUSTER_UNLIKELY(wf_c23_keywords_enabled(eng) && name_len == 4u && memcmp(name, "true", 4u) == 0))
                {
                    *out_val = 1;
                }
#endif
            }
            else
            {
                if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) == 0u)
                {
                    result = false;
                }
                else
                {
                    const uint32_t mid = wf_mid_of(eng, id);
                    if (mid == 0u)
                    {
                        result = false;
                    }
                    else
                    {
                        const WfMacro* const m = &eng->macros[mid];
                        if (m->mac_kind == WF_MAC_SINGLE && m->single_kind == WF_TOK_INT && (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u)
                        {
                            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                            {
                                wf_hdr_rec_dep_cold(eng, name, name_len, hash, 1u, eng->macro_def_hash[mid]);
                            }
                            *out_val = m->const_int_val;
                            result = true;
                        }
                        else
                        {
                            result = false;
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_define_tag_name_cold(
    WfEngine* restrict eng, const uint8_t* restrict name, uint32_t nlen, uint32_t hash, uint32_t id, bool dyn)
{
    if (nlen <= 8u)
    {
        const uint64_t k8 = wf_load_key8_src(name, nlen);
        wf_t1s_update_kind(eng, k8, hash, nlen, id, WF_TOK_MACRO_IDENT, dyn);
    }
    else if (nlen > 24u && nlen <= 56u)
    {
        if (dyn)
        {
            wf_t1l_evict_zmm(eng, hash);
        }
        else
        {
            const __m512i vkl = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << nlen) - 1u), name);
            wf_t1l_install_zmm(eng, hash, vkl, id, WF_TOK_MACRO_IDENT);
        }
    }
}

BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline))
static void wf_def_tag_dyn_persist_cold(
    WfEngine* restrict eng, const uint8_t* restrict name, uint32_t nlen, uint32_t hash, uint32_t id, WfT1Entry* t1e)
{
    eng->batch_has_dyn_line_override = true;
    const uint8_t tk = wf_kw_kind_for_eng(eng, id);
    if (t1e != NULL)
    {
        t1e->kind = tk;
        t1e->gen = (uint16_t)(eng->t1_gen | 0x8000u);
    }
    else if (nlen <= 8u)
    {
        const uint64_t k8 = wf_load_key8_src(name, nlen);
        wf_t1s_update_kind(eng, k8, hash, nlen, id, tk, true);
    }
    else if (nlen <= 24u)
    {
        const __m256i vk = wf_load_key24_src(name, nlen);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        wf_t1_update_kind(eng, vk, h64, nlen, id, tk, true);
    }
    else if (nlen <= 56u)
    {
        wf_t1l_evict_zmm(eng, hash);
    }
}

static const uint64_t wf_def_mask24_gen15_arr[8] __attribute__((aligned(64))) = {
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0x7fff000000000000),
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0xffffffffffffffff),
    UINT64_C(0x7fff000000000000),
};

static const uint64_t wf_def_clr80_arr[4] __attribute__((aligned(32))) = {
    ~UINT64_C(0x80),
    ~UINT64_C(0x80),
    ~UINT64_C(0x80),
    ~UINT64_C(0x80),
};

_Static_assert(sizeof(WfMacro) == 48u, "WfMacro size");
_Static_assert(offsetof(WfMacro, ident_id) == 0u, "WfMacro.ident_id");
_Static_assert(offsetof(WfMacro, mac_kind) == 4u, "WfMacro.mac_kind");
_Static_assert(offsetof(WfMacro, single_kind) == 5u, "WfMacro.single_kind");
_Static_assert(offsetof(WfMacro, flags) == 6u, "WfMacro.flags");
_Static_assert(offsetof(WfMacro, dyn_kind) == 7u, "WfMacro.dyn_kind");
_Static_assert(offsetof(WfMacro, single_data) == 8u, "WfMacro.single_data");
_Static_assert(offsetof(WfMacro, single_len) == 12u, "WfMacro.single_len");
_Static_assert(offsetof(WfMacro, param_start) == 16u, "WfMacro.param_start");
_Static_assert(offsetof(WfMacro, tok_start) == 20u, "WfMacro.tok_start");
_Static_assert(offsetof(WfMacro, tok_count) == 24u, "WfMacro.tok_count");
_Static_assert(offsetof(WfMacro, const_int_val) == 32u, "WfMacro.const_int_val");
_Static_assert(WF_MAC_SINGLE == WF_MAC_EMPTY + 1u, "WF_MAC_SINGLE");

static const uint64_t wf_def_mw0_hi[2] = {
    ((uint64_t)WF_MAC_EMPTY << 32) | ((uint64_t)BUSTER_WF_MAC_ALWAYS_PLAIN << 48),
    ((uint64_t)WF_MAC_SINGLE << 32) | ((uint64_t)WF_TOK_INT << 40) |
        ((uint64_t)(BUSTER_WF_MAC_ALWAYS_PLAIN | BUSTER_WF_MAC_HAS_INT) << 48),
};

BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline))
static void wf_def_note_mac_mut_cold(WfEngine* eng, uint32_t mid, uint32_t id)
{
    wf_note_mac_mut(eng, mid, id);
}

BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline))
static void wf_def_bump_mac_ver_cold(WfEngine* eng, uint32_t id)
{
    wf_pp_bump_macro_ver(eng, id);
}

// Fast inline #define name interning (#5271, #5490 M3b): prioritizes 9..24B T1M (71-74% of #define names) with
// 2-way AVX-512 probe + inline zero-copy/str_pool insert, plus 4-way AVX2 T1S hit. Reuses precomputed hash
// `pre_h64` for 1..24B names (zero AES re-hash from batched streaks) and preserves #5233 Part C's
// batch_ident_persist invariant (stores WF_TOK_IDENT and skips T1 kind mutation when persist != 0).
static inline __attribute__((always_inline)) uint32_t wf_define_intern_impl(
    WfEngine* restrict eng, const uint8_t* restrict name, uint32_t nlen, bool has_h64, uint64_t pre_h64, bool tag_now,
    uint32_t* restrict out_hash, WfT1Entry** restrict out_t1e, bool* restrict out_tagged)
{
    uint32_t hash = 0u;
    uint32_t id = 0u;
    WfT1Entry* t1e = NULL;
    bool tagged = false;
    if (BUSTER_LIKELY((nlen - 9u) <= 15u))
    {
        const __m256i vk = wf_load_key24_src(name, nlen);
        const uint64_t h64 = has_h64 ? pre_h64 : wf_t1_hash24_ymm(vk);
        hash = wf_h64_to_l2(h64);
        const uint16_t t1_gen = eng->t1_gen;
        const uint64_t gen_hi = (uint64_t)t1_gen << 48;
        WfT1Set* const setp = (WfT1Set*)((const uint8_t*)eng->t1_sets + (((uint32_t)h64 & eng->t1_mask) << 6));
        const __m512i vset = _mm512_load_si512((const void*)setp);
        const __m512i vk2 = _mm512_broadcast_i64x4(_mm256_insert_epi64(vk, (long long)gen_hi, 3));
        const __m512i vmask = _mm512_load_si512((const void*)wf_def_mask24_gen15_arr);
        const uint32_t d = (uint32_t)_mm512_test_epi64_mask(_mm512_xor_si512(vset, vk2), vmask);
        const uint32_t m0 = d & 0x0fu;
        const uint32_t m1 = d >> 4;
        const uint32_t w0_hit = (uint32_t)(m0 == 0u);
        const uint32_t w1_hit = (uint32_t)(m1 == 0u);
        if (BUSTER_LIKELY((w0_hit | w1_hit) != 0u))
        {
            t1e = &setp->w[w1_hit];
            id = t1e->data;
            if (tag_now && id >= 1u && id < BUSTER_WF_MAX_IDENTS)
            {
                const bool dyn = (eng->line_ident_id != 0u && id == eng->line_ident_id);
                t1e->kind = WF_TOK_MACRO_IDENT;
                t1e->gen = (uint16_t)(t1_gen | (dyn ? 0x8000u : 0u));
                tagged = true;
            }
        }
        else
        {
            const uintptr_t src_off = (uintptr_t)name - (uintptr_t)eng->src;
            const bool can_zc = eng->id_lazy_mode == 0u && !eng->batch_mode && !eng->batch_ident_persist &&
                                src_off < (uintptr_t)eng->cur_src_end && src_off < (uintptr_t)BUSTER_WF_IDENT_SRC_BIT;
            if (BUSTER_LIKELY(((m0 & 8u) | (m1 & 8u)) != 0u) &&
                BUSTER_LIKELY(wf_name_not_baked(eng, hash) && eng->late_live == 0u &&
                              eng->ident_count + 1u < eng->ident_cap &&
                              eng->ident_count >= BUSTER_WF_ASM_KW_ID &&
                              eng->t1_used + 1u < eng->t1_grow_limit &&
                              (can_zc || eng->str_pool_used + 96u <= eng->str_pool_cap)))
            {
                const uint32_t ins_w = (uint32_t)((m0 & 8u) == 0u);
                const uint32_t new_id = eng->ident_count + 1u;
                if (can_zc)
                {
                    eng->ident_str_off[new_id] = BUSTER_WF_IDENT_SRC_BIT | (uint32_t)src_off;
                }
                else
                {
                    const uint32_t soff = eng->str_pool_used;
                    uint8_t* const pool = eng->str_pool;
                    _mm256_storeu_si256((__m256i*)(pool + soff), vk);
                    pool[soff + nlen] = 0u;
                    eng->str_pool_used = soff + nlen + 1u;
                    eng->ident_str_off[new_id] = soff;
                }
                eng->ident_count = new_id;
                wf_note_named(eng, hash);
                eng->ident_str_len[new_id] = (uint16_t)nlen;
                WfT1Entry* const dst = &setp->w[ins_w];
                const uint64_t tk = tag_now ? (uint64_t)WF_TOK_MACRO_IDENT : (uint64_t)wf_kw_kind_for_eng(eng, new_id);
                const uint64_t dk = (uint64_t)new_id | (tk << 32) | ((uint64_t)nlen << 40) | gen_hi;
                _mm256_store_si256((__m256i*)dst, _mm256_insert_epi64(vk, (long long)dk, 3));
                eng->t1_used += 1u;
                t1e = dst;
                id = new_id;
                tagged = tag_now;
            }
            else
            {
                t1e = wf_t1_intern_24_entry_cold(eng, nlen, vk, h64);
                id = t1e != NULL ? t1e->data : 0u;
            }
        }
    }
    else if (nlen >= 1u && nlen <= 8u)
    {
        const uint64_t k8 = wf_load_key8_src(name, nlen);
        hash = has_h64 ? (uint32_t)pre_h64 : wf_t1s_hash8(k8);
        WfT1Set8* const setp = eng->t1s_sets + ((hash >> (32u - eng->t1s_shift)) & eng->t1s_mask);
        const __m256i vk4 = _mm256_load_si256((const __m256i*)setp->k);
        const __m256i vclr = _mm256_load_si256((const __m256i*)wf_def_clr80_arr);
        const uint32_t mh = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_and_si256(vk4, vclr), _mm256_set1_epi64x((long long)k8));
        if (BUSTER_LIKELY(mh != 0u))
        {
            const uint32_t w = (uint32_t)_tzcnt_u32(mh);
            id = (uint32_t)setp->dk[w];
            if (tag_now && id >= 1u && id < BUSTER_WF_MAX_IDENTS)
            {
                const bool dyn = (eng->line_ident_id != 0u && id == eng->line_ident_id);
                setp->k[w] = dyn ? (k8 | UINT64_C(0x80)) : k8;
                setp->dk[w] = (uint64_t)id | ((uint64_t)WF_TOK_MACRO_IDENT << 32) | ((uint64_t)nlen << 40);
                tagged = true;
            }
        }
        else
        {
            id = (uint32_t)wf_t1s_intern_8_cold(eng, nlen, k8, hash);
        }
    }
    else if (nlen > 24u)
    {
        hash = wf_hash_long(name, nlen);
        id = (uint32_t)wf_intern_l2(eng, name, nlen, hash, 0u);
    }
    *out_hash = hash;
    *out_t1e = t1e;
    *out_tagged = tagged;
    return id;
}

static inline __attribute__((always_inline)) uint32_t wf_define_intern_fast(
    WfEngine* restrict eng, const uint8_t* restrict name, uint32_t nlen, bool tag_now,
    uint32_t* restrict out_hash, WfT1Entry** restrict out_t1e, bool* restrict out_tagged)
{
    return wf_define_intern_impl(eng, name, nlen, false, 0u, tag_now, out_hash, out_t1e, out_tagged);
}

// Shared SIMD macro-table commit helper for EMPTY, INT, and plain WF_MAC_LAZY (#5490 M3a/M3b).
static inline __attribute__((always_inline)) void wf_def_commit_macro(
    WfEngine* restrict eng, uint32_t id, uint32_t hash, const uint8_t* restrict name, uint32_t name_len,
    uint32_t dkind, uint32_t va, uint32_t vb, uint32_t mid_hwm, bool track_dh)
{
    bool done = false;
    uint32_t mid = 0u;
    if (BUSTER_UNLIKELY(id == eng->defined_ident_id || id == eng->va_args_ident_id))
    {
        wf_fail_cold(eng, id == eng->defined_ident_id ? "'defined' cannot be used as a macro name"
                                                      : "__VA_ARGS__ can only appear in the expansion of a C99 variadic macro");
        done = true;
    }
    else
    {
        wf_dm_touch(eng, id);
        mid = wf_mid_of(eng, id);
    }
    if (BUSTER_LIKELY(!done && mid == 0u))
    {
        if (BUSTER_UNLIKELY(eng->macro_count + eng->macro_waits + 1u >= eng->macro_cap))
        {
            (void)wf_grow_cold(eng, WF_TABLE_MACRO, eng->macro_count + eng->macro_waits + 2u);
        }
        if (BUSTER_UNLIKELY(eng->macro_count + eng->macro_waits + 1u >= eng->macro_cap))
        {
            wf_fail_cold(eng, "macro table capacity exceeded");
            done = true;
        }
        else
        {
            mid = eng->macro_count + 1u;
            eng->macro_count = mid;
            eng->macro_of_ident[id] = (uint16_t)mid;
            eng->macro_ident_id[mid] = id;
        }
    }
    else if (BUSTER_UNLIKELY(!done))
    {
        if (BUSTER_UNLIKELY(eng->pp_strict_ansi && !eng->pp_allow_redef && eng->macros[mid].mac_kind != WF_MAC_NONE))
        {
            wf_pp_check_redef_fast_cold(eng, mid, dkind, va, vb);
        }
        if (BUSTER_UNLIKELY(eng->failed))
        {
            done = true;
        }
        else if (BUSTER_UNLIKELY(eng->pp_strict_ansi && mid < BUSTER_WF_MAX_MACROS))
        {
            eng->macro_raw_span[mid] = 0u;
        }
    }
    if (BUSTER_LIKELY(!done))
    {
        uint8_t* const mp = (uint8_t*)&eng->macros[mid];
        uint64_t mf64 = 0u;
        if (BUSTER_LIKELY(dkind != BUSTER_WF_DEF_KIND_LAZY))
        {
            const uint32_t is_int = (uint32_t)(dkind == BUSTER_WF_DEF_KIND_INT);
            const uint64_t mw0 = (uint64_t)id | wf_def_mw0_hi[is_int];
            const uint64_t mw1 = (uint64_t)va | ((uint64_t)(is_int << 2) << 32);
            _mm_storeu_si128((__m128i*)mp, _mm_set_epi64x((long long)mw1, (long long)mw0));
            _mm_storeu_si128((__m128i*)(mp + 16), _mm_setzero_si128());
            _mm_storeu_si128((__m128i*)(mp + 32), _mm_set_epi64x(0LL, (long long)(int64_t)(int32_t)va));
            const uint64_t mf_int = UINT64_C(2) | ((uint64_t)WF_TOK_INT << 8) | (UINT64_C(4) << 16) | ((uint64_t)va << 32);
            mf64 = is_int != 0u ? mf_int : UINT64_C(1);
        }
        else
        {
            const uint64_t mw0 = (uint64_t)id | ((uint64_t)WF_MAC_LAZY << 32);
            _mm_storeu_si128((__m128i*)mp, _mm_set_epi64x(0LL, (long long)mw0));
            _mm_storeu_si128((__m128i*)(mp + 16), _mm_set_epi32(0, (int)vb, (int)va, 0));
            _mm_storeu_si128((__m128i*)(mp + 32), _mm_setzero_si128());
            mf64 = 0u;
        }
        if (BUSTER_UNLIKELY(((mid <= mid_hwm) | (id <= eng->snap_id_hwm)) != 0))
        {
            wf_def_note_mac_mut_cold(eng, mid, id);
        }
        memcpy(&eng->mac_fast[mid], &mf64, sizeof(mf64));
        memcpy(&eng->mac_fast_id[id], &mf64, sizeof(mf64));
        eng->macro_pdep[mid] = 0u;
        if (track_dh)
        {
            uint64_t dh = 0u;
            uint8_t eff_k = 1u;
            uint32_t eff_a = 0u;
            uint32_t eff_b = 0u;
            if (dkind == BUSTER_WF_DEF_KIND_INT)
            {
                dh = (UINT64_C(0x2222000000000000) | ((uint64_t)WF_TOK_INT << 32) | (uint64_t)va) *
                     UINT64_C(0x9e3779b97f4a7c15);
                eff_k = 2u;
                eff_a = (uint32_t)WF_TOK_INT;
                eff_b = va;
            }
            else if (dkind == BUSTER_WF_DEF_KIND_EMPTY)
            {
                dh = UINT64_C(0x1111111111111111);
            }
            else
            {
                dh = wf_hash_bytes64(eng->src + va, vb);
                eff_k = 3u;
                eff_a = va;
                eff_b = vb;
            }
            eng->macro_def_hash[mid] = dh;
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                wf_hdr_rec_mac_eff_cold(eng, id, name, name_len, eff_k, eff_a, eff_b, dh);
            }
        }
        if (eng->pp_plans_noted || eng->hdr_pool == NULL)
        {
            if (BUSTER_LIKELY(!eng->pp_plans_noted))
            {
                eng->ident_mac_ver[id] += 1u;
            }
            else
            {
                wf_def_bump_mac_ver_cold(eng, id);
            }
        }
        const uint64_t id_bit = UINT64_C(1) << (id & 63u);
        eng->is_macro_bits[id >> 6] |= id_bit;
        eng->is_defined_bits[id >> 6] |= id_bit;
        eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
#if !BUSTER_WF_CXX
        if (BUSTER_UNLIKELY(id > BUSTER_WF_KW_COUNT && wf_kw_kind_for_eng(eng, id) == WF_TOK_KW_TYPEOF))
        {
            wf_note_typeof_mac_id_cold(eng, id);
        }
#endif
    }
}

BUSTER_WF_WARM_FE __attribute__((noinline))
static void wf_register_define_prehashed(
    WfEngine* restrict eng, const uint8_t* restrict name, uint64_t pre_h64, uint32_t va, uint64_t meta)
{
    const uint32_t name_len = (uint32_t)meta;
    const uint32_t dkind = (uint32_t)((meta >> 32) & 0xffu);
    const uint32_t vb = (uint32_t)(meta >> 40);
    uint32_t hash = 0u;
    WfT1Entry* t1e = NULL;
    bool t1_tagged = false;
    const bool persist = eng->batch_ident_persist;
    const uint32_t id = wf_define_intern_impl(eng, name, name_len, true, pre_h64, !persist, &hash, &t1e, &t1_tagged);
    if (BUSTER_LIKELY(id >= 1u && id < BUSTER_WF_MAX_IDENTS))
    {
        wf_def_commit_macro(eng, id, hash, name, name_len, dkind, va, vb, eng->snap_mac_hwm, eng->batch_mode);
        eng->has_macros = true;
        eng->has_defines = true;
        if (!persist && !t1_tagged)
        {
            const bool dyn = (eng->line_ident_id != 0u && id == eng->line_ident_id);
            if (BUSTER_LIKELY(t1e != NULL))
            {
                t1e->kind = WF_TOK_MACRO_IDENT;
                t1e->gen = (uint16_t)(eng->t1_gen | (dyn ? 0x8000u : 0u));
            }
            else
            {
                wf_define_tag_name_cold(eng, name, name_len, hash, id, dyn);
            }
        }
        else if (BUSTER_UNLIKELY(persist && eng->line_ident_id != 0u && id == eng->line_ident_id))
        {
            wf_def_tag_dyn_persist_cold(eng, name, name_len, hash, id, t1e);
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_register_define_ex(
    WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t dkind, uint32_t va, uint32_t vb)
{
    uint64_t h64 = 0u;
    if (BUSTER_LIKELY((name_len - 9u) <= 15u))
    {
        h64 = wf_t1_hash24_ymm(wf_load_key24_src(name, name_len));
    }
    else if (name_len >= 1u && name_len <= 8u)
    {
        h64 = (uint64_t)wf_t1s_hash8(wf_load_key8_src(name, name_len));
    }
    const uint64_t meta = (uint64_t)name_len | ((uint64_t)(dkind & 0xffu) << 32) | ((uint64_t)vb << 40);
    wf_register_define_prehashed(eng, name, h64, va, meta);
}

BUSTER_WF_WARM_FE
static void wf_register_define(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint8_t val_kind, uint32_t val_data)
{
    wf_register_define_ex(eng, name, name_len, val_kind != 0u ? BUSTER_WF_DEF_KIND_INT : BUSTER_WF_DEF_KIND_EMPTY, val_data, 0u);
}

BUSTER_WF_WARM_FE
static void wf_register_define_empty(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    wf_register_define_ex(eng, name, name_len, BUSTER_WF_DEF_KIND_EMPTY, 0u, 0u);
}

BUSTER_WF_WARM_FE
static void wf_register_define_lazy(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t tok_start, uint32_t tok_count)
{
    wf_register_define_ex(eng, name, name_len, BUSTER_WF_DEF_KIND_LAZY, tok_start, tok_count);
}

// Compact 2-phase fused 8-wide batched #define streak handler (#5490 M3b): replaces wf_prefetch_define_burst_leaf,
// fixes #5271's batch_ident_persist bypass (86.5% of musl >=4 streaks), uses 160B SoA staging, hashes each name ONCE
// while overlapping T1M/T1S L1D prefetches in Phase A (including <=64B complex defines via BUSTER_WF_DEF_KIND_FULL so
// streaks never abort or double-parse), then dispatches register-only 5-arg wf_register_define_prehashed in order.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint64_t wf_define_streak_batch(WfEngine* restrict eng, uint64_t pos0, uint64_t hp0)
{
    const uint8_t* const restrict src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;

    uint64_t cur_pos = pos0;
    uint64_t cur_hp = hp0;
    bool streak_alive = (pos0 < len);
    uint64_t b_h64[BUSTER_WF_DEF_BATCH_MAX];
    uint32_t b_q[BUSTER_WF_DEF_BATCH_MAX];
    uint32_t b_va[BUSTER_WF_DEF_BATCH_MAX];
    uint32_t b_meta[BUSTER_WF_DEF_BATCH_MAX];

    while (streak_alive && !eng->failed)
    {
        const uint8_t* const restrict t1_base = (const uint8_t*)eng->t1_sets;
        const uint32_t t1_mask = eng->t1_mask;
        const WfT1Set8* const restrict t1s_sets = eng->t1s_sets;
        const uint32_t t1s_mask = eng->t1s_mask;
        const uint32_t t1s_rshift = 32u - eng->t1s_shift;
        uint32_t n = 0u;

        // Phase A: Parse, classify, hash ONCE, and issue T0 prefetches for up to 8 consecutive <=64B #defines.
#pragma clang loop vectorize(disable) unroll(disable)
        while (n < BUSTER_WF_DEF_BATCH_MAX)
        {
            uint64_t q = cur_hp + 7u;
            if (BUSTER_UNLIKELY(q < len && (src[q] == ' ' || src[q] == '\t')))
            {
                while (q < len && (src[q] == ' ' || src[q] == '\t'))
                {
                    q += 1u;
                }
            }
            if (BUSTER_UNLIKELY(q >= len))
            {
                streak_alive = false;
                break;
            }
            const __m512i v = _mm512_loadu_si512((const void*)(src + q));
            const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
            const __mmask64 m_bs = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            const __mmask64 m_cr = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r'));
            if (BUSTER_UNLIKELY(!wf_newline_before_backslash(m_nl, (uint64_t)_kor_mask64(m_bs, m_cr))))
            {
                streak_alive = false;
                break;
            }
            const uint32_t nl_off = (uint32_t)__builtin_ctzll(m_nl);
            if (BUSTER_UNLIKELY(q + nl_off >= len))
            {
                streak_alive = false;
                break;
            }
            const uint64_t is_id_start = (uint64_t)wf_name_start_mask(v);
            const uint64_t stop = ~(uint64_t)wf_name_mask(v);
            const uint32_t nlen = (uint32_t)_tzcnt_u64(stop);
            if (BUSTER_UNLIKELY((is_id_start & 1u) == 0u)) // no name, or one that is no identifier (#6340)
            {
                streak_alive = false;
                break;
            }

            const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
            if (BUSTER_UNLIKELY(wf_line_has_unclosed_bc(v, m_nl, m_sl)))
            {
                streak_alive = false;
                break;
            }

            uint64_t h64 = 0u;
            if (BUSTER_LIKELY((nlen - 9u) <= 15u))
            {
                const __m256i vk = _mm256_and_si256(_mm512_castsi512_si256(v),
                                                    _mm256_load_si256((const __m256i*)wf_len_mask24[nlen]));
                h64 = wf_t1_hash24_ymm(vk);
                _mm_prefetch((const char*)(t1_base + (((uint32_t)h64 & t1_mask) << 6)), _MM_HINT_T0);
            }
            else if (nlen <= 8u)
            {
                const uint64_t k8 = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(v)) &
                                    (UINT64_MAX >> ((8u - nlen) << 3));
                const uint32_t h32 = wf_t1s_hash8(k8);
                h64 = (uint64_t)h32;
                _mm_prefetch((const char*)(t1s_sets + ((h32 >> t1s_rshift) & t1s_mask)), _MM_HINT_T0);
            }

            uint32_t dkind = 0u;
            uint32_t dva = 0u;
            uint32_t dvb = 0u;
            if (!wf_classify_define_le64(src + q, v, stop, m_sl, is_id_start, nlen, nl_off, q, &dkind, &dva, &dvb))
            {
                dkind = BUSTER_WF_DEF_KIND_FULL;
                dva = 0u;
                dvb = nl_off + 1u;
            }

            b_h64[n] = h64;
            b_q[n] = (uint32_t)q;
            b_va[n] = dva;
            b_meta[n] = (nlen & 0xffu) | (dkind << 8) | (dvb << 16);
            n += 1u;

            const uint64_t next = q + nl_off + 1u;
            cur_pos = next;
            if (BUSTER_UNLIKELY(next >= len))
            {
                streak_alive = false;
                break;
            }
            const uint64_t np = next + (uint64_t)(src[next] == '\n');
            uint64_t w8 = 0u;
            memcpy(&w8, src + np, sizeof(w8));
            const uint8_t c7 = (uint8_t)(w8 >> 56);
            if (BUSTER_LIKELY((w8 & UINT64_C(0x00ffffffffffffff)) == UINT64_C(0x00656e6966656423) &&
                              (c7 == ' ' || c7 == '\t') && np + 8u <= len))
            {
                cur_pos = np;
                cur_hp = np + 1u;
            }
            else if (np < len && src[np] == '#' && (src[np + 1u] == ' ' || src[np + 1u] == '\t'))
            {
                const uint64_t next_hp = wf_skip_htab_simd16(src, np + 1u, len);
                if (next_hp + 7u <= len && memcmp(src + next_hp, "define", 6u) == 0 &&
                    (src[next_hp + 6u] == ' ' || src[next_hp + 6u] == '\t'))
                {
                    cur_pos = np;
                    cur_hp = next_hp;
                }
                else
                {
                    streak_alive = false;
                    break;
                }
            }
            else
            {
                streak_alive = false;
                break;
            }
        }

        if (n == 0u)
        {
            break;
        }

        // Phase B: Intern (reusing Phase A's prehashed T1M/T1S hash, zero re-hash) and commit in strict source order.
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t i = 0u; i < n && !eng->failed; i += 1u)
        {
            const uint32_t meta = b_meta[i];
            const uint32_t nlen = meta & 0xffu;
            const uint32_t dkind = (meta >> 8) & 0xffu;
            const uint32_t vb = meta >> 16;
            if (BUSTER_LIKELY(dkind != BUSTER_WF_DEF_KIND_FULL))
            {
                const uint64_t pmeta = (uint64_t)nlen | ((uint64_t)dkind << 32) | ((uint64_t)vb << 40);
                wf_register_define_prehashed(eng, src + b_q[i], b_h64[i], b_va[i], pmeta);
            }
            else
            {
                const uint64_t qi = (uint64_t)b_q[i];
                wf_pp_define_full_cold(eng, qi, nlen, qi + nlen, qi + (uint64_t)vb);
            }
        }
    }
    return cur_pos;
}

// Doubles the room for waiting #defines. False at the 65,535 that a row's words can name.
BUSTER_WF_COLD
static bool wf_late_grow_cold(WfEngine* eng)
{
    const uint32_t cap = eng->late_cap * 2u;
    const uint32_t rows = cap / 8u;
    bool ok = cap <= 65536u;
    if (ok)
    {
        WfLateDef* const defs = (WfLateDef*)wf_grow_alloc_cold(eng, (uint64_t)cap * sizeof(WfLateDef));
        uint32_t* const words = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)rows * 64u);
        ok = defs != NULL && words != NULL;
        if (ok)
        {
            memcpy(defs, eng->late_defs, (size_t)(eng->late_count + 1u) * sizeof(WfLateDef));
            for (uint32_t number = 1u; number <= eng->late_count; number += 1u)
            {
                *wf_late_free_word(words, rows - 1u, defs[number].hash) = (defs[number].hash & 0xffff0000u) | number;
            }
            eng->late_defs = defs;
            eng->late_rows = words;
            eng->late_cap = cap;
            eng->late_row_mask = rows - 1u;
        }
    }
    return ok;
}

// Notes the #define of a name that is no identifier and that none waits for. Returns false if there is no room.
static inline __attribute__((always_inline)) bool wf_late_note(WfEngine* restrict eng, uint64_t name, uint32_t len, uint32_t hash, uint64_t end)
{
    const uint32_t number = eng->late_count + 1u;
    const bool room = BUSTER_LIKELY(number < eng->late_cap) || wf_late_grow_cold(eng);
    if (room)
    {
        eng->late_count = number;
        eng->late_live += 1u;
        *wf_late_free_word(eng->late_rows, eng->late_row_mask, hash) = (hash & 0xffff0000u) | number;
        _mm_store_si128((__m128i*)&eng->late_defs[number], _mm_set_epi64x((long long)(end | (uint64_t)len << 32), (long long)(hash | name << 32)));
        eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
        eng->named_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
    }
    return room;
}

// wf_name_is_new by the tables: whether no #define of the name waits, and neither the tables that a name of that length goes to hold it nor a set of
// theirs is full. Each asks for a line that a process touches for the first time, and most often there.
BUSTER_WF_WARM_FE
static bool wf_name_is_new_warm(const WfEngine* restrict eng, const uint8_t* restrict name, uint32_t len, uint32_t hash)
{
    bool fresh;
    if (len <= 8u)
    {
        const uint64_t key = wf_load_key8_src(name, len);
        const __m256i keys = _mm256_load_si256((const __m256i*)eng->t1s_sets[(hash >> (32u - eng->t1s_shift)) & eng->t1s_mask].k);
        const uint32_t held = _mm256_cmpeq_epi64_mask(_mm256_and_si256(keys, _mm256_load_si256((const __m256i*)wf_def_clr80_arr)), _mm256_set1_epi64x((long long)key));
        fresh = held == 0u && _mm256_testn_epi64_mask(keys, keys) != 0u;
    }
    else if (len <= 24u)
    {
        const __m256i key = wf_load_key24_src(name, len);
        const __m512i set = _mm512_load_si512((const void*)(eng->t1_sets + ((uint32_t)wf_t1_hash24_ymm(key) & eng->t1_mask)));
        const __m512i two = _mm512_broadcast_i64x4(_mm256_insert_epi64(key, (long long)((uint64_t)eng->t1_gen << 48), 3));
        const uint32_t differ = _mm512_test_epi64_mask(_mm512_xor_si512(set, two), _mm512_load_si512((const void*)wf_def_mask24_gen15_arr));
        // Neither way holds the name, and one is free, where a search for it would end.
        fresh = differ > 0x0fu && (differ & 0x0fu) != 0u && (differ & 0x88u) != 0u;
    }
    else
    {
        const __m256i hashes = _mm256_load_si256((const __m256i*)eng->l2_idents[hash & BUSTER_WF_L2_MASK].hash);
        fresh = _mm256_cmpeq_epi32_mask(hashes, _mm256_set1_epi32((int)hash)) == 0u && _mm256_testn_epi32_mask(hashes, hashes) != 0u;
    }
    // The #define of a name that waits already goes the ordinary way, which first takes the waiting one and then compares the two.
    return fresh && wf_name_not_baked(eng, hash) && (!wf_bloom_has(eng, hash) || wf_late_find(eng, name, len, hash) == 0u);
}

// Whether the 1 to 56 bytes at src[name] are certainly no identifier's name yet, nor that of a #define that waits. *out_hash is their hash as in defined_bloom.
static inline __attribute__((always_inline)) bool wf_name_is_new(const WfEngine* restrict eng, const uint8_t* restrict name, uint32_t len, uint32_t* restrict out_hash)
{
    uint32_t hash;
    if (BUSTER_LIKELY(len <= 24u))
    {
        // Names of up to 8 bytes have a hash of their own. Both are made, and the length takes one.
        const __m256i key = wf_load_key24_src(name, len);
        const __m128i both = _mm_insert_epi32(_mm_cvtsi32_si128((int)wf_t1s_hash8((uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(key)))),
                                              (int)wf_h64_to_l2(wf_t1_hash24_ymm(key)), 1);
        hash = (uint32_t)_mm_cvtsi128_si32(_mm_maskz_compress_epi32((__mmask8)(len <= 8u ? 1u : 2u), both));
    }
    else
    {
        hash = wf_hash_long(name, len);
    }
    // Nearly every name is new. The filter of all names met, those of waiting #defines too, says so without their tables, as does the table of the
    // predefined ones, which names of this process may still have to come from.
    const uint64_t bits = wf_bloom_mask(hash);
    bool fresh = (eng->named_bloom[wf_bloom_word(hash)] & bits) != bits;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    fresh &= wf_baked_candidate(hash) == 0u;
#endif
    *out_hash = hash;
    return BUSTER_LIKELY(fresh) || wf_name_is_new_warm(eng, name, len, hash);
}

BUSTER_WF_WARM_FE static void wf_pp_params_check(WfEngine* eng, uint64_t p, uint64_t next);
BUSTER_WF_WARM_FE static bool wf_pp_define_rare(WfEngine* eng, uint64_t p, uint64_t end);

// The place behind a #define's line that is longer than a vector, or has a comment, a splice, a '#', a '%' or a `__V`, after the checks that
// wf_pp_define_full_cold makes for it. 0 leaves the line to wf_handle_directive.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint64_t wf_late_line(WfEngine* eng, uint64_t name, uint32_t len)
{
    const uint8_t* const src = eng->src;
    const uint64_t limit = (uint64_t)eng->cur_src_end;
    const uint64_t after = name + len;
    const __m512i v = _mm512_loadu_si512((const void*)(src + name));
    const uint64_t newline = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
    const uint64_t splice = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
    const uint64_t slash = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
    const uint64_t returns = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')) & _blsmsk_u64(newline);
    const bool fits = wf_newline_before_backslash(newline, splice);
    uint64_t end = 0u;
    if (returns != 0u)
    {
        // A carriage return that is alone ends the line (#6654): wf_handle_directive knows.
    }
    else if (fits)
    {
        end = wf_line_has_unclosed_bc(v, newline, slash) ? 0u : name + _tzcnt_u64(newline) + 1u;
    }
    else if (src[after] != '\\')
    {
        end = wf_warp_directive_line(eng, after, limit);
    }
    if (end > limit || end <= after || src[end - 1u] != '\n')
    {
        end = 0u;
    }
    else
    {
        if (src[after] == '(')
        {
            wf_pp_params_check(eng, after + 1u, end);
        }
        (void)wf_pp_define_rare(eng, after, end);
    }
    return end;
}

// What wf_late_define asks of a byte: 1 a blank, 2 a V, 4 in a name, 8 at a name's start, 16 a mark that wf_late_line looks at (a carriage return,
// too, which ends the line if it is alone), 32 a slash, 64 a star and 128 a `_`.
static const uint8_t wf_late_class[128] __attribute__((aligned(64))) = {
    ['\t'] = 1, [' '] = 1, ['\r'] = 16, ['#'] = 16, ['%'] = 16, ['\\'] = 16, ['/'] = 32, ['*'] = 64, ['$'] = 12, ['_'] = 140,
    ['0' ... '9'] = 4,
    ['A' ... 'U'] = 12, ['V'] = 14, ['W' ... 'Z'] = 12,
    ['a' ... 'z'] = 12,
};

// Lets the #define at src[pos], whose directive's name is at src[hp], wait for its name's first use, and those on the lines behind it.
// Returns the place behind the last one, or pos if the first can't wait: its name is an identifier, or its line needs
// wf_handle_directive.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint64_t wf_late_define(WfEngine* restrict eng, uint64_t pos, uint64_t hp)
{
    const uint8_t* const restrict src = eng->src;
    const uint64_t limit = (uint64_t)eng->cur_src_end;
    uint64_t result = pos;
    bool more = true;
    while (more)
    {
        more = false;
        const uint64_t at = hp + 6u;
        const __m512i v = _mm512_loadu_si512((const void*)(src + at));
        const __m512i kinds = _mm512_maskz_permutex2var_epi8(~_mm512_movepi8_mask(v), _mm512_load_si512((const void*)wf_late_class), v,
                                                             _mm512_load_si512((const void*)(wf_late_class + 64u)));
        // From the text itself: the next line's place hangs on it, and the table would make that wait.
        const uint64_t newline = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
        const uint64_t line = _blsmsk_u64(newline);
        // One comment that ends on the line is as good as none: the line's slashes are its first and its last character.
        const uint64_t slashes = (uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(32)) & line;
        const uint64_t stars = (uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(64)) & line;
        const uint64_t comment = _blsi_u64(slashes & (stars >> 1));
        const uint64_t behind = _blsr_u64(slashes);
        // A `__V` may be the start of a __VA_ARGS__ that has no place in the text.
        const uint64_t under = (uint64_t)_mm512_movepi8_mask(kinds);
        const uint64_t odd = (uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(16)) | ((uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(2)) & (under << 1) & (under << 2));
        const uint64_t marks = (odd & line) | (_blsi_u64(slashes) ^ comment) |
                               (behind & ~((stars & ~(comment << 1)) << 1)) | _blsr_u64(behind) | (behind != 0u ? 0u : comment);
        const uint32_t skip = (uint32_t)_tzcnt_u64(~(uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(1))) & 63u;
        const uint32_t len = (uint32_t)_tzcnt_u64(~((uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(4)) >> skip));
        const uint64_t starts = (uint64_t)_mm512_test_epi8_mask(kinds, _mm512_set1_epi8(8)) >> skip;
        const uint64_t name = at + skip;
        uint64_t end = at + _tzcnt_u64(newline) + 1u;
        uint64_t next = end + ((newline >> 1u >> (_tzcnt_u64(newline) & 63u)) & 1u); // past one empty line
        if (BUSTER_LIKELY((starts & 1u) != 0u && len <= 56u))
        {
            if (BUSTER_UNLIKELY(marks != 0u || newline == 0u))
            {
                end = wf_late_line(eng, name, len);
                next = end + (uint64_t)(src[end] == '\n');
            }
            else if (src[name + len] == '(')
            {
                wf_pp_params_check(eng, name + len + 1u, end);
            }
            uint32_t hash = 0u;
            if (BUSTER_LIKELY(end != 0u && end <= limit) && wf_name_is_new(eng, src + name, len, &hash) && wf_late_note(eng, name, len, hash, end))
            {
                result = end;
                uint64_t word = 0u;
                memcpy(&word, src + next, sizeof(word));
                if (BUSTER_LIKELY(word == UINT64_C(0x20656e6966656423)))
                {
                    hp = next + 1u;
                    more = hp + 7u <= limit && !eng->failed;
                }
                else if (word >> 8 != 0u && src[next] == '#')
                {
                    // Blanks before `define`, or a tab behind it.
                    const __m128i text = _mm_loadu_si128((const __m128i*)(src + next + 1u));
                    const uint32_t blanks = (uint32_t)_mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(text, _mm_set1_epi8(' ')), _mm_cmpeq_epi8(text, _mm_set1_epi8('\t'))));
                    hp = next + 1u + _tzcnt_u32(~blanks);
                    memcpy(&word, src + hp, sizeof(word));
                    const uint8_t behind = (uint8_t)(word >> 48);
                    more = _bzhi_u64(word, 48u) == UINT64_C(0x656e69666564) && (behind == ' ' || behind == '\t') && hp + 7u <= limit && !eng->failed;
                }
            }
        }
    }
    if (result != pos)
    {
        eng->has_macros = true;
        eng->has_defines = true;
    }
    return result;
}

// Puts the macro of a waiting #define into the tables, as wf_handle_directive would have done at its line.
BUSTER_WF_WARM_FE __attribute__((noinline))
static void wf_late_take(WfEngine* eng, uint32_t number)
{
    const WfLateDef def = eng->late_defs[number];
    const uint32_t live = eng->late_live - 1u;
    const uint32_t len = def.len;
    const uint64_t name = def.name;
    const uint8_t* const line = eng->src + name;
    eng->late_defs[number].len = 0u;
    eng->late_live = 0u; // nothing below looks for a waiting #define
    const __m512i v = _mm512_loadu_si512((const void*)line);
    const uint64_t newline = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
    const uint64_t splice = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
    const uint64_t stop = ~(uint64_t)wf_name_mask(v);
    bool done = false;
    if (BUSTER_LIKELY(wf_newline_before_backslash(newline, splice)))
    {
        const uint64_t slash = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
        uint32_t kind = 0u;
        uint32_t a = 0u;
        uint32_t b = 0u;
        done = wf_classify_define_le64(line, v, stop, slash, (uint64_t)wf_name_start_mask(v), len, (uint32_t)_tzcnt_u64(newline), name, &kind, &a, &b);
        if (done)
        {
            wf_register_define_ex(eng, line, len, kind, a, b);
        }
    }
    else
    {
        uint64_t next = 0u;
        done = wf_define_long_int(eng, name, len, v, stop, (uint64_t)def.end, &next);
    }
    if (!done)
    {
        wf_pp_define_full_cold(eng, name, len, name + len, (uint64_t)def.end);
    }
    eng->late_live = live;
}

BUSTER_WF_WARM_FE
static bool wf_late_claim_named(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    const uint32_t number = wf_late_find(eng, name, len, hash);
    if (number != 0u)
    {
        wf_late_take(eng, number);
    }
    return number != 0u;
}

BUSTER_WF_WARM_FE
static void wf_unregister_define(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    if (name_len != 0u)
    {
        if (BUSTER_UNLIKELY(name_len == 7u && memcmp(name, "defined", 7u) == 0))
        {
            wf_fail_cold(eng, "'defined' cannot be used as a macro name");
        }
        else if (BUSTER_UNLIKELY(name_len == 11u && memcmp(name, "__VA_ARGS__", 11u) == 0))
        {
            wf_fail_cold(eng, "__VA_ARGS__ can only appear in the expansion of a C99 variadic macro");
        }
        else
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                const uint32_t rh = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
                const uint32_t rid = wf_lookup_ident_ro_len_hash(eng, name, name_len, rh);
                wf_hdr_rec_mac_eff_cold(eng, rid, name, name_len, 0u, 0u, 0u, 0u);
            }
            if (eng->has_defines)
            {
                uint32_t hash = 0u;
                const uint32_t id = wf_lookup_ident_bloom_hit_src(eng, name, name_len, &hash);
                if (id >= 1u && id < BUSTER_WF_MAX_IDENTS)
                {
                    wf_note_snap_id(eng, id);
                    const uint64_t bit = UINT64_C(1) << (id & 63u);
                    const bool was_def = (eng->is_defined_bits[id >> 6] & bit) != 0u;
                    eng->is_defined_bits[id >> 6] &= ~bit;
                    if (eng->has_macros && ((eng->is_macro_bits[id >> 6] & bit) != 0u))
                    {
                        wf_dm_forget(eng, id);
                        const uint32_t old_mid = eng->macro_of_ident[id];
                        wf_note_mac_mut(eng, old_mid, id);
                        if (old_mid != 0u && old_mid < BUSTER_WF_MAX_MACROS)
                        {
                            eng->mac_fast[old_mid].fast_tag = 0u;
                        }
                        wf_pp_mac_fast_id_clear_slot(eng, id);
                        eng->is_macro_bits[id >> 6] &= ~bit;
                        eng->macro_of_ident[id] = 0u;
                        wf_pp_bump_macro_ver(eng, id);
                        if (!eng->batch_ident_persist)
                        {
                            const uint8_t base_k = wf_kw_kind_for_eng(eng, id);
                            wf_caches_install_baked(eng, name, name_len, id, base_k);
                        }
                    }
                    else if (BUSTER_UNLIKELY(was_def))
                    {
                        wf_dm_touch(eng, id);
                    }
                }
                else if (eng->late_live != 0u && wf_bloom_has(eng, hash))
                {
                    for (uint32_t number = wf_late_find(eng, name, name_len, hash); number != 0u; number = wf_late_find(eng, name, name_len, hash))
                    {
                        eng->late_defs[number].len = 0u;
                        eng->late_live -= 1u;
                    }
                }
            }
        }
    }
}

// The number of a name that the lowering needs: a library function's, or one in an attribute's string. In the pipe the front end's thread has the
// tables and gives out the numbers, and between two tiles its engine does both for this thread, too.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_lower_name_cold(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    WfEngine* const names = eng->pipe_active ? eng->pipe_front : eng;
    if (eng->pipe_active)
    {
        (void)pthread_mutex_lock(eng->pipe_lock);
    }
    const uint32_t id = wf_intern_one(names, name, len, NULL);
    if (eng->pipe_active)
    {
        eng->ident_count = names->ident_count;
        (void)pthread_mutex_unlock(eng->pipe_lock);
    }
    return id;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static void wf_seed_keywords(WfEngine* eng)
{
#if BUSTER_WF_CXX
    cxx_seed_words(eng);
#else
    for (uint32_t i = 0u; i < BUSTER_WF_KW_COUNT; i += 1u)
    {
        const uint32_t len = (uint32_t)strlen(wf_keywords[i]);
        const uint32_t id = wf_intern_one(eng, (const uint8_t*)wf_keywords[i], len, NULL);
        uint8_t k = WF_TOK_IDENT;
        const uint32_t d = wf_bake_ident(eng, id, &k);
        wf_caches_install_baked(eng, (const uint8_t*)wf_keywords[i], len, d, k);
    }

    // Register SysV x86-64 __builtin_va_list as typedef struct { u32 gp, fp; void *ovf, *reg; }[1] (24 bytes).
    if (eng->struct_count == 0u)
    {
        eng->struct_count = 1u;
        eng->structs[1] = (WfStructInfo){ .size = 24u, .align = 8u, .first_field = 0u, .last_field = 0u, .complete = true };
    }
    if (eng->arr_count == 0u)
    {
        eng->arr_count = 1u;
        eng->arr_info[1] = (WfArrayInfo){
            .total_bytes = 24u,
            .elem_stride = 24u,
            .elem_type = BUSTER_WF_TY_STRUCT | (1u << BUSTER_WF_TY_ID_SHIFT),
            .elem_count = 1u,
        };
    }
    eng->va_list_type = 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) |
                        BUSTER_WF_TY_ARRAY | (1u << BUSTER_WF_TY_ID_SHIFT);
    {
        static const char va_name[] = "__builtin_va_list";
        const uint32_t vlen = (uint32_t)sizeof(va_name) - 1u;
        const uint32_t vid = wf_intern_one(eng, (const uint8_t*)va_name, vlen, NULL);
        wf_set_bind(eng, vid, wf_bind_sym(WF_SYM_TYPEDEF, eng->va_list_type));
    }
    // Pre-register GNU/Clang x86-64 built-in 128-bit integer typedefs.
    {
        static const struct
        {
            const char* name;
            bool is_uns;
        } i128_defs[2] = {
            { "__int128_t", false },
            { "__uint128_t", true },
        };
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            const uint32_t ilen = (uint32_t)strlen(i128_defs[i].name);
            const uint32_t iid = wf_intern_one(eng, (const uint8_t*)i128_defs[i].name, ilen, NULL);
            wf_set_bind(eng, iid, wf_bind_sym(WF_SYM_TYPEDEF, wf_ty_i128(i128_defs[i].is_uns)));
        }
    }
#endif
}

BUSTER_WF_PRESERVE_COLD
static void wf_tile_record_dyn_line_cold(WfEngine* eng, uint32_t full_idx, uint32_t src_off)
{
    WfTile* const tile = eng->tile;
    if (tile->dyn_line_count >= BUSTER_WF_MAX_DYN_LINE)
    {
        wf_fail_cold(eng, "tile dyn_line capacity exceeded");
    }
    else
    {
        uint32_t ins = tile->dyn_line_count++;
        while (ins > 0u && tile->dyn_line_idx[ins - 1u] > full_idx)
        {
            tile->dyn_line_idx[ins] = tile->dyn_line_idx[ins - 1u];
            tile->dyn_line_off[ins] = tile->dyn_line_off[ins - 1u];
            ins -= 1u;
        }
        tile->dyn_line_idx[ins] = full_idx;
        tile->dyn_line_off[ins] = src_off;
    }
}

// Eight names of 1 to 8 bytes: the tokens at AT, whose lengths are in LENS. Writes the bytes of each with zeros behind them, and its hash,
// whose top bits are its home set.
static inline __attribute__((always_inline)) __m512i wf_short_keys(const uint8_t* restrict src, const uint32_t* restrict datas, const uint16_t* restrict at, const uint8_t* restrict lens, uint64_t* restrict keys)
{
    const __m128i raw0 = _mm_castps_si128(_mm_loadh_pi(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(src + datas[at[0]]))), (const __m64*)(src + datas[at[1]])));
    const __m128i raw1 = _mm_castps_si128(_mm_loadh_pi(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(src + datas[at[2]]))), (const __m64*)(src + datas[at[3]])));
    const __m128i raw2 = _mm_castps_si128(_mm_loadh_pi(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(src + datas[at[4]]))), (const __m64*)(src + datas[at[5]])));
    const __m128i raw3 = _mm_castps_si128(_mm_loadh_pi(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(src + datas[at[6]]))), (const __m64*)(src + datas[at[7]])));
    const __m256i raw01 = _mm256_inserti128_si256(_mm256_castsi128_si256(raw0), raw1, 1);
    const __m256i raw23 = _mm256_inserti128_si256(_mm256_castsi128_si256(raw2), raw3, 1);
    const __m512i raw = _mm512_inserti64x4(_mm512_castsi256_si512(raw01), raw23, 1);
    const __m512i bits = _mm512_slli_epi64(_mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)lens)), 3);
    const __m512i key = _mm512_andnot_si512(_mm512_sllv_epi64(_mm512_set1_epi64(-1), bits), raw);
    _mm512_store_si512((void*)keys, key);
    return _mm512_mullo_epi64(key, _mm512_set1_epi64((long long)UINT64_C(0x9e3779b97f4a7c15)));
}

// The same for four names of 9 to 24 bytes, whose keys take 32 bytes each. Returns the four hashes, as wf_t1_hash24_ymm has them.
static inline __attribute__((always_inline)) __m128i wf_medium_keys(const uint8_t* restrict src, const uint32_t* restrict datas, const uint16_t* restrict at, const uint8_t* restrict lens, __m512i* restrict keys)
{
    const __m512i in_first = _mm512_mask_mov_epi8(_mm512_setzero_si512(), UINT64_C(0xffffffff00000000), _mm512_set1_epi8(1)); // which of four lengths a byte asks for
    const __m512i in_second = _mm512_add_epi8(in_first, _mm512_set1_epi8(2));
    const __m512i byte_of_name = _mm512_and_si512(_mm512_load_si512((const void*)wf_iota64), _mm512_set1_epi8(31));
    const __m512i seed = _mm512_broadcast_i32x4(_mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15)));
    const __m512i raw01 = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_loadu_si256((const __m256i*)(src + datas[at[0]]))), _mm256_loadu_si256((const __m256i*)(src + datas[at[1]])), 1);
    const __m512i raw23 = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_loadu_si256((const __m256i*)(src + datas[at[2]]))), _mm256_loadu_si256((const __m256i*)(src + datas[at[3]])), 1);
    const __m512i four_lens = _mm512_castsi128_si512(_mm_loadu_si32(lens));
    const __m512i key01 = _mm512_maskz_mov_epi8(_mm512_cmplt_epu8_mask(byte_of_name, _mm512_permutexvar_epi8(in_first, four_lens)), raw01);
    const __m512i key23 = _mm512_maskz_mov_epi8(_mm512_cmplt_epu8_mask(byte_of_name, _mm512_permutexvar_epi8(in_second, four_lens)), raw23);
    _mm512_store_si512((void*)keys, key01);
    _mm512_store_si512((void*)(keys + 1), key23);
    const __m512i low = _mm512_shuffle_i64x2(key01, key23, 0x88);
    const __m512i high = _mm512_shuffle_i64x2(key01, key23, 0xdd);
    const __m512i mixed = _mm512_aesenc_epi128(_mm512_aesenc_epi128(_mm512_add_epi64(low, high), high), seed);
    return _mm512_castsi512_si128(_mm512_permutexvar_epi32(_mm512_setr_epi32(0, 4, 8, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), mixed));
}

// ---------------------------------------------------------------------------
// Names that a batch did not find
// ---------------------------------------------------------------------------
// A batch looks each name up in its home set, and a name that isn't there leaves its token with kind 0, so that no branch depends on a
// name. Of those tokens most have a new name, and many of the others one that got its identifier earlier in the same block. Both come to
// one place of the home set, the name's own or the first free one, and it gets what it had or a new entry. So that is one path without a
// branch: the number behind the last identifier is written in any case, and only a new name counts it. What is rare takes the way that
// looks at everything (wf_intern_miss_slow): a home set full of other names, and a macro's name.

// Where the identifiers of new names go while a list is resolved. There is room for the whole list.
typedef struct WfNewIdents WfNewIdents;
struct WfNewIdents
{
    uint64_t next;  // the entry of the next one: its number, and WF_TOK_IDENT and what else each entry has above that
    uint32_t bytes; // of the pool that are taken
    uint32_t* offs;
    uint16_t* lens;
    uint8_t* pool;
};

static inline __attribute__((always_inline)) WfNewIdents wf_new_idents_begin(const WfEngine* eng, uint64_t above)
{
    return (WfNewIdents){
        .next = ((uint64_t)WF_TOK_IDENT << 32 | above) + eng->ident_count + 1u,
        .bytes = eng->str_pool_used,
        .offs = eng->ident_str_off,
        .lens = eng->ident_str_len,
        .pool = eng->str_pool,
    };
}

// Returns how many new ones there were.
static inline __attribute__((always_inline)) uint32_t wf_new_idents_end(WfEngine* restrict eng, const WfNewIdents* restrict to, bool in_src)
{
    const uint32_t count = (uint32_t)to->next - 1u;
    const uint32_t made = count - eng->ident_count;
    eng->ident_count = count;
    if (!in_src)
    {
        eng->str_pool_used = to->bytes;
    }
    return made;
}

// Writes the next identifier, whose name is the LEN bytes of KEY at src[src_off], and counts it if COUNTED. A process that compiles one file
// leaves the names in src (IN_SRC); else they go to the pool. Returns its entry.
static inline __attribute__((always_inline)) uint64_t wf_new_idents_put(WfNewIdents* restrict to, __m256i key, uint32_t len, uint32_t src_off, bool counted, bool in_src)
{
    const uint64_t entry = to->next;
    const uint32_t id = (uint32_t)entry;
    if (in_src)
    {
        to->offs[id] = BUSTER_WF_IDENT_SRC_BIT | src_off;
    }
    else
    {
        to->offs[id] = to->bytes;
        _mm256_storeu_si256((__m256i*)(to->pool + to->bytes), key); // with a zero behind it
        to->bytes += counted ? len + 1u : 0u;
    }
    to->lens[id] = (uint16_t)len;
    to->next = entry + counted;
    return entry;
}

// The predefined names that a small process has not met yet are in no table (id_lazy_mode 1). One that is no macro then gets the entry that
// wf_baked_short_entry or wf_baked_medium_entry has for it. With the highest bit set, or if the filter of the macros' names has it, the name
// goes the slow way: a predefined macro, or one whose #define waits.

// For eight names with the hashes HASH: which bits the filter has of a macro's name (wf_bloom_mask).
static inline __attribute__((always_inline)) __m512i wf_bloom_masks(__m512i hash)
{
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i bit = _mm512_set1_epi64(63);
    const __m512i first = _mm512_sllv_epi64(one, _mm512_and_si512(_mm512_srli_epi64(hash, 9), bit));
    const __m512i second = _mm512_sllv_epi64(one, _mm512_and_si512(_mm512_srli_epi64(hash, 15), bit));
    const __m512i third = _mm512_sllv_epi64(one, _mm512_and_si512(_mm512_srli_epi64(hash, 21), bit));
    return _mm512_ternarylogic_epi64(first, second, third, 0xfe);
}

// The rows of eight names of at most 8 bytes.
static inline __attribute__((always_inline)) __m512i wf_baked_short_places(__m512i keys)
{
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    return _mm512_srli_epi64(_mm512_mullo_epi64(keys, _mm512_set1_epi64((long long)BUSTER_WF_BAKED_SHORT_FACTOR)), 56);
#else
    BUSTER_UNUSED(keys);
    return _mm512_setzero_si512();
#endif
}

static inline __attribute__((always_inline)) uint64_t wf_baked_short(uint64_t place, uint64_t key)
{
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    const uint64_t* const row = wf_baked_short_entry[wf_baked_short_map[place]];
    const uint64_t entry = wf_loaded(row[1]);
    return __builtin_unpredictable(row[0] == key) ? entry : 0u;
#else
    BUSTER_UNUSED(place);
    BUSTER_UNUSED(key);
    return 0u;
#endif
}

// The same for four names of 9 to 24 bytes.
static inline __attribute__((always_inline)) __m128i wf_baked_medium_places(__m128i hashes)
{
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    return _mm_srli_epi32(_mm_mullo_epi32(hashes, _mm_set1_epi32((int)(uint32_t)BUSTER_WF_BAKED_MEDIUM_FACTOR)), 24);
#else
    BUSTER_UNUSED(hashes);
    return _mm_setzero_si128();
#endif
}

static inline __attribute__((always_inline)) uint64_t wf_baked_medium(uint32_t place, __m256i key)
{
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    const uint64_t* const row = wf_baked_medium_entry[wf_baked_medium_map[place]];
    const uint64_t entry = wf_loaded(row[3]);
    return __builtin_unpredictable((uint32_t)_mm256_cmpeq_epi64_mask(key, _mm256_load_si256((const __m256i*)row)) == 7u) ? entry : 0u;
#else
    BUSTER_UNUSED(place);
    BUSTER_UNUSED(key);
    return 0u;
#endif
}

// Gives token AT its name's entry, whose highest bit says that the name is a macro that needs its line.
static inline __attribute__((always_inline)) void wf_intern_give(WfEngine* eng, uint32_t at, uint32_t src_off, uint64_t entry)
{
    eng->tile->data[at] = (uint32_t)entry;
    eng->tile->kind[at] = (uint8_t)(entry >> 32);
    if (BUSTER_UNLIKELY((int64_t)entry < 0))
    {
        wf_tile_record_dyn_line_cold(eng, at, src_off);
    }
}

// The name of token AT at src[src_off], of at most 24 bytes, whatever there is to do for it.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_miss_slow(WfEngine* eng, uint32_t at, uint32_t src_off)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const name = eng->src + src_off;
    const uint32_t len = tile->tok_len[at];
    uint64_t entry = 0u;
    if (len <= 8u)
    {
        const uint64_t key = wf_load_key8_src(name, len);
        entry = wf_t1s_intern_8_slow_cold(eng, len, key, wf_t1s_hash8(key));
    }
    else
    {
        const __m256i key = wf_load_key24_src(name, len);
        const WfT1Entry* const found = wf_t1_intern_24_slow_cold(eng, len, key, wf_t1_hash24_ymm(key));
        if (found != NULL)
        {
            memcpy(&entry, &found->data, sizeof(entry));
        }
    }
    wf_intern_give(eng, at, src_off, entry);
}

// Finds or makes the name KEY of at most 8 bytes, at src[src_off], whose home set is full of others and which is no macro that waits. It
// comes to the front of its home set, as names are used again soon after, and what stood there last takes its place in a set behind. The
// tables have room. Returns its entry.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint64_t wf_intern_short_far(WfEngine* restrict eng, uint64_t key, uint32_t hash, uint32_t len, uint32_t src_off)
{
    const uint32_t mask = eng->t1s_mask;
    const uint32_t home = (hash >> (32u - eng->t1s_shift)) & mask;
    uint32_t at = home;
    uint32_t places = 0u;
    while (places == 0u)
    {
        at = (at + 1u) & mask;
        const __m256i keys = _mm256_load_si256((const __m256i*)eng->t1s_sets[at].k);
        const uint32_t held = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_and_si256(_mm256_xor_si256(keys, _mm256_set1_epi64x((long long)key)), _mm256_set1_epi64x(~0x80ll)), _mm256_setzero_si256());
        places = held | (uint32_t)_mm256_cmpeq_epi64_mask(keys, _mm256_setzero_si256()) << 4;
    }
    WfT1Set8* const set = eng->t1s_sets + at;
    const uint32_t place = _tzcnt_u32(places);
    const bool is_new = place >= 4u;
    const uint32_t way = place & 3u;
    const uint64_t old_key = set->k[way];
    const uint64_t old = set->dk[way];
    uint64_t entry = old | (old_key & 0x80u) << 56;
    if (is_new)
    {
        WfNewIdents to = wf_new_idents_begin(eng, 0u);
        entry = wf_new_idents_put(&to, _mm256_zextsi128_si256(_mm_cvtsi64_si128((long long)key)), len, src_off, true, eng->names_in_src);
        eng->t1s_used += wf_new_idents_end(eng, &to, eng->names_in_src);
        wf_note_named(eng, hash);
        wf_note_t1s_set(eng, at, way == 0u);
    }
    // A macro that needs its line keeps its place, where no look-up of eight names at once finds it.
    if (is_new || old_key == key)
    {
        WfT1Set8* const front = eng->t1s_sets + home;
        set->k[way] = front->k[3];
        set->dk[way] = front->dk[3];
        _mm256_store_si256((__m256i*)front->k, _mm256_insert_epi64(_mm256_permute4x64_epi64(_mm256_load_si256((const __m256i*)front->k), 0x90), (long long)key, 0));
        _mm256_store_si256((__m256i*)front->dk, _mm256_insert_epi64(_mm256_permute4x64_epi64(_mm256_load_si256((const __m256i*)front->dk), 0x90), (long long)entry, 0));
    }
    return entry;
}

// The COUNT names of 1 to 8 bytes in the queue of short names. The caller has made room for them. IN_SRC is for a process that compiles one
// file, WAITS for one whose predefined names or #defines wait for their first use. With TAG a name gets the kind of a macro if it is one now,
// as a batch of files needs it, whose identifiers last longer than their macros.
static inline __attribute__((always_inline)) void wf_intern_short_misses(WfEngine* restrict eng, uint32_t seg_base, uint32_t count, bool in_src, bool waits, bool tag)
{
    WfTile* const restrict tile = eng->tile;
    WfTileWork* const restrict work = tile->work;
    uint32_t* const restrict datas = tile->data + seg_base;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint16_t* const restrict list = wf_queue(eng, work, WF_QUEUE_SHORT);
    const uint8_t* const restrict lens = wf_queue_lens(eng, work, false);
    uint64_t* const restrict keys = work->group;
    uint64_t* const restrict hashes = keys + 8u;
    uint64_t* const restrict filters = keys + 16u;
    uint64_t* const restrict rows = keys + 24u;
    uint8_t* sets = (uint8_t*)eng->t1s_sets;
    uint32_t shift = 58u - eng->t1s_shift; // the set's number times 64, with bits below it
    // Whether #defines may wait. Then the filter of the macros' names is asked for theirs, and each name of the list is noted (wf_note_named).
    // Else both filters stay out, whose pages a small process may not have touched.
    const bool notes = waits && eng->late_cap != 0u;
    WfNewIdents to = wf_new_idents_begin(eng, 0u);
    uint32_t known = 0u; // predefined names that got their place
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint64_t j = 0u; j < count; j += 1u)
    {
        const uint64_t q = j & 7u;
        if (q == 0u)
        {
            const __m512i hash = wf_short_keys(eng->src, datas, list + j, lens + j, keys);
            _mm512_store_si512((void*)hashes, hash);
            if (waits)
            {
                _mm512_store_si512((void*)filters, wf_bloom_masks(_mm512_srli_epi64(hash, 32)));
                _mm512_store_si512((void*)rows, wf_baked_short_places(_mm512_load_si512((const void*)keys)));
            }
        }
        const uint32_t idx = list[j];
        const uint32_t src_off = datas[idx];
        const uint64_t place_bits = hashes[q] >> shift;
        WfT1Set8* const set = (WfT1Set8*)(sets + (place_bits & ~UINT64_C(63)));
        // The four keys of the set twice, against the name and against 0: the first bit that is set, 0 to 3, is the name's place, or it is
        // the first free one's, 4 to 7. A set with the name of a macro that needs its line (0x80) goes the slow way.
        const __m512i whole = _mm512_load_si512((const void*)set);
        const __m512i twice = _mm512_shuffle_i64x2(whole, whole, 0x44);
        const uint32_t places = (uint32_t)_mm512_cmpeq_epi64_mask(twice, _mm512_maskz_mov_epi64(0x0f, _mm512_set1_epi64((long long)keys[q])));
        bool special = _mm512_test_epi64_mask(twice, _mm512_set1_epi64(0x80)) != 0u;
        const uint32_t place = _tzcnt_u32(places);
        const bool is_new = (place & 4u) != 0u;
        uint64_t baked = 0u;
        if (waits)
        {
            baked = wf_baked_short(rows[q], keys[q]);
            const bool absent = (places & 0x0fu) == 0u;
            special |= absent & ((int64_t)baked < 0);
            if (notes)
            {
                special |= absent & ((~eng->defined_bloom[(hashes[q] >> 32) & 511u] & filters[q]) == 0u);
            }
        }
        if (BUSTER_UNLIKELY((places == 0u) | special))
        {
            eng->t1s_used += wf_new_idents_end(eng, &to, in_src) + known;
            known = 0u;
            if (!special && baked == 0u)
            {
                wf_intern_give(eng, seg_base + idx, src_off, wf_intern_short_far(eng, keys[q], (uint32_t)(hashes[q] >> 32), lens[j], src_off));
            }
            else
            {
                wf_intern_miss_slow(eng, seg_base + idx, src_off);
            }
            sets = (uint8_t*)eng->t1s_sets;
            shift = 58u - eng->t1s_shift;
            to = wf_new_idents_begin(eng, 0u);
        }
        else
        {
            const uint64_t k = keys[q];
            const uint64_t old = wf_loaded(set->dk[place & 3u]);
            uint64_t fresh = wf_new_idents_put(&to, _mm256_zextsi128_si256(_mm_cvtsi64_si128((long long)k)), lens[j], src_off, is_new & (baked == 0u), in_src);
            if (waits)
            {
                if (BUSTER_LIKELY(notes))
                {
                    eng->named_bloom[(hashes[q] >> 32) & 511u] |= filters[q];
                }
                known += is_new & (baked != 0u);
                fresh = __builtin_unpredictable(baked != 0u) ? baked : fresh;
            }
            const uint64_t entry = __builtin_unpredictable(is_new) ? fresh : old;
            // The whole set is written, as the next name may ask for it at once: a load has to wait for a narrower store before it.
            const uint32_t way = 1u << (place & 3u);
            const __m512i with_key = _mm512_mask_mov_epi64(whole, (__mmask8)way, _mm512_set1_epi64((long long)k));
            _mm512_store_si512((void*)set, _mm512_mask_mov_epi64(with_key, (__mmask8)(way << 4), _mm512_set1_epi64((long long)entry)));
            datas[idx] = (uint32_t)entry;
            kinds[idx] = (uint8_t)(entry >> 32);
            if (!in_src)
            {
                wf_note_t1s_set(eng, (uint32_t)(place_bits >> 6), place == 4u);
            }
        }
        if (tag)
        {
            kinds[idx] = wf_batch_tag_macro_kind(eng->is_macro_bits, datas[idx], kinds[idx]);
        }
    }
    eng->t1s_used += wf_new_idents_end(eng, &to, in_src) + known;
}

BUSTER_WF_WARM_FE
static void wf_intern_t1s_miss_ctx(WfEngine* restrict eng, uint32_t seg_base, uint32_t count)
{
    wf_intern_short_misses(eng, seg_base, count, true, false, false);
}

BUSTER_WF_WARM_FE
static void wf_intern_t1s_miss_small(WfEngine* restrict eng, uint32_t seg_base, uint32_t count)
{
    wf_intern_short_misses(eng, seg_base, count, true, true, false);
}

BUSTER_WF_WARM_FE
static void wf_intern_t1s_miss_mac(WfEngine* restrict eng, uint32_t seg_base, uint32_t count, bool tag)
{
    wf_intern_short_misses(eng, seg_base, count, false, false, tag);
}

// How many names get their hashes before the first of them is looked up. A set that no cache has takes as long as some hundred
// instructions, and a loop that only looks up asks for more sets in that time.
#define BUSTER_WF_GROUP_NAMES 64u
_Static_assert(BUSTER_WF_GROUP_NAMES * (sizeof(__m256i) + sizeof(uint32_t)) <= 2u * 2u * (BUSTER_WF_INTERN_SMALL_BLK + BUSTER_WF_INTERN_SLACK), "WF_QUEUE_KEYS and the room behind it");
_Static_assert(BUSTER_WF_GROUP_NAMES * 2u * sizeof(uint64_t) == sizeof(((WfTileWork*)NULL)->short_keys), "the names and where their sets are");

// The names of 1 to 8 bytes at the COUNT tokens in IDXS, whose lengths are in LENS, eight at a time. A name whose home set has it gets its
// identifier and kind; with TAG the kind of a macro if it is one now. Any other keeps its place in src and gets kind 0, by which
// wf_intern_missed finds it. No branch and no list depends on a name. Behind the last one its group is filled with it again, which changes
// nothing.
static inline __attribute__((always_inline)) void wf_intern_t1s_batch(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count, bool tag)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint8_t* const restrict sets = (const uint8_t*)eng->t1s_sets;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;
    uint64_t* const restrict keys = tile->work->short_keys;
    uint64_t* const restrict places = keys + BUSTER_WF_GROUP_NAMES;
    const __m512i shift = _mm512_set1_epi64((long long)(58u - eng->t1s_shift)); // the set's number times 64, with bits below it
    const __m512i whole_sets = _mm512_set1_epi64(~63ll);
    _mm_storeu_si128((__m128i*)(idxs + count), _mm_set1_epi16((short)idxs[count - 1u]));
    _mm_storel_epi64((__m128i*)(lens + count), _mm_set1_epi8((char)lens[count - 1u]));
    for (uint32_t base = 0u; base < count; base += BUSTER_WF_GROUP_NAMES)
    {
        const uint32_t n = count - base < BUSTER_WF_GROUP_NAMES ? count - base : BUSTER_WF_GROUP_NAMES;
        const uint16_t* const restrict at = idxs + base;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t j = 0u; j < n; j += 8u)
        {
            const __m512i hash = wf_short_keys(src, datas, at + j, lens + base + j, keys + j);
            _mm512_store_si512((void*)(places + j), _mm512_and_si512(_mm512_srlv_epi64(hash, shift), whole_sets));
        }
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t j = 0u; j < n; j += 8u)
        {
#pragma clang loop unroll(full)
            for (uint32_t q = j; q < j + 8u; q += 1u)
            {
                const uint32_t idx = at[q];
                const WfT1Set8* const set = (const WfT1Set8*)(sets + places[q]);
                const __mmask8 held = _mm256_cmpeq_epi64_mask(_mm256_load_si256((const __m256i*)set->k), _mm256_set1_epi64x((long long)keys[q]));
                const __m256i found = _mm256_load_si256((const __m256i*)set->dk);
                if (tag)
                {
                    const __m128i entry = _mm256_castsi256_si128(_mm256_maskz_compress_epi64(held, found));
                    const uint32_t id = (uint32_t)_mm_cvtsi128_si32(entry); // 0, which is no macro, if it isn't there
                    const uint32_t off = datas[idx];
                    datas[idx] = __builtin_unpredictable(id != 0u) ? id : off;
                    kinds[idx] = wf_batch_tag_macro_kind(mac_bits, id, (uint8_t)_mm_extract_epi8(entry, 4));
                }
                else
                {
                    const __m256i none = _mm256_zextsi128_si256(_mm_cvtsi32_si128((int)datas[idx]));
                    const __m128i entry = _mm256_castsi256_si128(_mm256_mask_compress_epi64(none, held, found));
                    datas[idx] = (uint32_t)_mm_cvtsi128_si32(entry);
                    kinds[idx] = (uint8_t)_mm_extract_epi8(entry, 4);
                }
            }
        }
    }
}

BUSTER_WF_HOT_FE
static void wf_intern_batch_t1s_4w(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count)
{
    wf_intern_t1s_batch(eng, seg_base, idxs, lens, count, false);
}

// For a batch of files, whose identifiers last longer than their macros.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_batch_t1s_4w_mac(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count)
{
    wf_intern_t1s_batch(eng, seg_base, idxs, lens, count, true);
}

// Finds or makes the name KEY of 9 to 24 bytes, at src[src_off], whose home set is full of others and which is no macro that waits. It
// comes to the front of its home set, as names are used again soon after, and what stood there last takes its place in a set behind. The
// tables have room. Returns its entry.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint64_t wf_intern_medium_far(WfEngine* restrict eng, __m256i key, uint32_t hash, uint32_t len, uint32_t src_off)
{
    WfT1Entry* const home = eng->t1_sets[hash & eng->t1_mask].w;
    uint32_t at = hash + 1u;
    WfT1Place place = wf_t1_home_place(eng, key, at);
    while (BUSTER_UNLIKELY(!place.found))
    {
        at += 1u;
        place = wf_t1_home_place(eng, key, at);
    }
    const uint32_t id = eng->ident_count + 1u;
    const __m256i old = _mm256_load_si256((const __m256i*)place.entry);
    const uint64_t dk = (uint64_t)id | ((uint64_t)WF_TOK_IDENT << 32) | ((uint64_t)eng->t1_gen << 48);
    const __m256i fresh = _mm256_blend_epi32(key, _mm256_set1_epi64x((long long)dk), 0xc0);
    const __m256i entry = _mm256_blendv_epi8(old, fresh, _mm256_set1_epi64x(-(long long)place.is_new));
    const uint32_t pool = eng->str_pool_used;
    if (!eng->names_in_src)
    {
        _mm256_storeu_si256((__m256i*)(eng->str_pool + pool), key);
        eng->str_pool_used = pool + (place.is_new ? len + 1u : 0u);
    }
    eng->ident_str_off[id] = eng->names_in_src ? BUSTER_WF_IDENT_SRC_BIT | src_off : pool;
    eng->ident_str_len[id] = (uint16_t)len;
    eng->ident_count += place.is_new;
    wf_note_named(eng, hash);
    eng->t1_used += place.is_new;
    const __m256i first = _mm256_load_si256((const __m256i*)home);
    const __m256i second = _mm256_load_si256((const __m256i*)(home + 1));
    _mm256_store_si256((__m256i*)place.entry, second);
    _mm256_store_si256((__m256i*)(home + 1), first);
    _mm256_store_si256((__m256i*)home, entry);
    return (uint64_t)_mm256_extract_epi64(entry, 3);
}

// The same for the names of 9 to 24 bytes in the queue of medium names.
static inline __attribute__((always_inline)) void wf_intern_medium_misses(WfEngine* restrict eng, uint32_t seg_base, uint32_t count, bool in_src, bool waits, bool tag)
{
    WfTile* const restrict tile = eng->tile;
    WfTileWork* const restrict work = tile->work;
    uint32_t* const restrict datas = tile->data + seg_base;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint16_t* const restrict list = wf_queue(eng, work, WF_QUEUE_MEDIUM);
    const uint8_t* const restrict lens = wf_queue_lens(eng, work, true);
    __m256i* const restrict keys = (__m256i*)work->group;
    uint64_t* const restrict filters = (uint64_t*)(keys + 4);
    uint32_t* const restrict hashes = (uint32_t*)(keys + 5);
    uint32_t* const restrict rows = hashes + 4u;
    const uint64_t gen = (uint64_t)eng->t1_gen << 48;
    const __m512i in_use = _mm512_broadcast_i64x4(_mm256_setr_epi64x(0, 0, 0, (long long)gen));
    const __m512i key_gen = _mm512_broadcast_i64x4(_mm256_setr_epi64x(-1, -1, -1, (long long)UINT64_C(0x7fff000000000000)));
    WfT1Set* sets = eng->t1_sets;
    uint32_t mask = eng->t1_mask;
    const bool notes = waits && eng->late_cap != 0u;
    const bool by_table = waits && (eng->pp_baked_lazy || !notes); // the filter doesn't have the predefined macros, or isn't asked
    WfNewIdents to = wf_new_idents_begin(eng, gen);
    uint32_t known = 0u; // predefined names that got their place
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint64_t j = 0u; j < count; j += 1u)
    {
        const uint64_t q = j & 3u;
        if (q == 0u)
        {
            const __m128i hash = wf_medium_keys(eng->src, datas, list + j, lens + j, (__m512i*)keys);
            _mm_store_si128((__m128i*)hashes, hash);
            if (waits)
            {
                _mm256_store_si256((__m256i*)filters, _mm512_castsi512_si256(wf_bloom_masks(_mm512_castsi256_si512(_mm256_cvtepu32_epi64(hash)))));
                _mm_store_si128((__m128i*)rows, wf_baked_medium_places(hash));
            }
        }
        const uint32_t idx = list[j];
        const uint32_t src_off = datas[idx];
        const uint32_t hash = hashes[q];
        const __m256i key = _mm256_load_si256(keys + q);
        WfT1Set* const set = sets + (hash & mask);
        // Of each entry four bits: three parts of the name and that it is in use. An entry has the name if they are all set, for which the
        // addition carries the first three into the last, and it is free if the last is not. The first of these bits, 3 or 7, is the place.
        const __m512i whole = _mm512_load_si512((const void*)set);
        const __m512i differ = _mm512_ternarylogic_epi64(whole, _mm512_broadcast_i64x4(key), in_use, 0x96);
        const uint32_t same = (uint32_t)_mm512_testn_epi64_mask(differ, key_gen);
        const uint32_t held = ((same & 0x77u) + 0x11u) & same;
        const uint32_t places = (held | ~same) & 0x88u;
        const uint32_t place = _tzcnt_u32(places);
        const bool is_new = ((held >> (place & 31u)) & 1u) == 0u;
        bool special = false;
        uint64_t baked = 0u;
        if (waits)
        {
            baked = wf_baked_medium(rows[q], key);
            const bool absent = (held & 0x88u) == 0u;
            if (notes)
            {
                special = absent & ((~eng->defined_bloom[hash & 511u] & filters[q]) == 0u);
            }
            if (by_table)
            {
                special |= absent & (baked == 0u) & !wf_name_not_baked(eng, hash);
            }
        }
        if (BUSTER_UNLIKELY((places == 0u) | special))
        {
            eng->t1_used += wf_new_idents_end(eng, &to, in_src) + known;
            known = 0u;
            if (!special && baked == 0u)
            {
                wf_intern_give(eng, seg_base + idx, src_off, wf_intern_medium_far(eng, key, hash, lens[j], src_off));
            }
            else
            {
                wf_intern_miss_slow(eng, seg_base + idx, src_off);
                sets = eng->t1_sets;
                mask = eng->t1_mask;
            }
            to = wf_new_idents_begin(eng, gen);
        }
        else
        {
            uint64_t old;
            memcpy(&old, (const uint8_t*)set + (size_t)place * 8u, sizeof(old));
            old = wf_loaded(old);
            uint64_t fresh = wf_new_idents_put(&to, key, lens[j], src_off, is_new & (baked == 0u), in_src);
            if (waits)
            {
                if (BUSTER_LIKELY(notes))
                {
                    eng->named_bloom[hash & 511u] |= filters[q];
                }
                known += is_new & (baked != 0u);
                fresh = __builtin_unpredictable(baked != 0u) ? baked | gen : fresh;
            }
            const uint64_t entry = __builtin_unpredictable(is_new) ? fresh : old;
            // The whole set, as in wf_intern_short_misses: bit `place` is the entry's last word, and the name has the three before it.
            const __m512i with_key = _mm512_mask_mov_epi64(whole, (__mmask8)(7u << (place & 4u)), _mm512_broadcast_i64x4(key));
            _mm512_store_si512((void*)set, _mm512_mask_mov_epi64(with_key, (__mmask8)(1u << (place & 7u)), _mm512_set1_epi64((long long)entry)));
            datas[idx] = (uint32_t)entry;
            kinds[idx] = (uint8_t)(entry >> 32);
            if (BUSTER_UNLIKELY((int64_t)entry < 0))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
            }
        }
        if (tag)
        {
            kinds[idx] = wf_batch_tag_macro_kind(eng->is_macro_bits, datas[idx], kinds[idx]);
        }
    }
    eng->t1_used += wf_new_idents_end(eng, &to, in_src) + known;
}

BUSTER_WF_WARM_FE
static void wf_intern_resolve_t1_mask_cold(WfEngine* restrict eng, uint32_t seg_base, uint32_t count)
{
    wf_intern_medium_misses(eng, seg_base, count, true, false, false);
}

BUSTER_WF_WARM_FE
static void wf_intern_t1m_miss_small(WfEngine* restrict eng, uint32_t seg_base, uint32_t count)
{
    wf_intern_medium_misses(eng, seg_base, count, true, true, false);
}

BUSTER_WF_WARM_FE
static void wf_intern_t1m_miss_mac(WfEngine* restrict eng, uint32_t seg_base, uint32_t count, bool tag)
{
    wf_intern_medium_misses(eng, seg_base, count, false, false, tag);
}

// The names of a list one by one, where a table has to grow or a batch is not as wf_intern_missed has it.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_intern_misses_slow_cold(WfEngine* eng, uint32_t seg_base, const uint16_t* list, uint32_t count, bool tag)
{
    WfTile* const tile = eng->tile;
    for (uint32_t i = 0u; i < count && !eng->failed; i += 1u)
    {
        const uint32_t at = seg_base + list[i];
        wf_intern_miss_slow(eng, at, tile->data[at]);
        if (tag)
        {
            tile->kind[at] = wf_batch_tag_macro_kind(eng->is_macro_bits, tile->data[at], tile->kind[at]);
        }
    }
}

static inline __attribute__((always_inline)) uint32_t wf_emit_idx_zmm(uint16_t* restrict dst, uint32_t n, __mmask64 km, __m512i vi64, __m512i vbase)
{
    const uint32_t c = (uint32_t)__builtin_popcountll((uint64_t)km);
    const __m512i v = _mm512_maskz_compress_epi8(km, vi64);
    _mm512_storeu_si512((void*)(dst + n), _mm512_or_si512(vbase, _mm512_cvtepu8_epi16(_mm512_castsi512_si256(v))));
    if (BUSTER_UNLIKELY(c > 32u))
    {
        _mm512_storeu_si512((void*)(dst + n + 32u), _mm512_or_si512(vbase, _mm512_cvtepu8_epi16(_mm512_extracti64x4_epi64(v, 1))));
    }
    return n + c;
}

// Whether the tables of identifiers have room for COUNT names of at most 24 bytes more, and a table with USED places of MOST for them.
static inline bool wf_names_fit(const WfEngine* eng, uint32_t count, uint32_t used, uint32_t most)
{
    return eng->ident_count + count + 1u < eng->ident_cap && used + count <= most && (eng->names_in_src || eng->str_pool_used + count * 25u + 64u <= eng->str_pool_cap);
}

// The tokens of a block whose kind is 0 are its names that no home set had. Their numbers and lengths go to two lists, first the names of at
// most 8 bytes, then those of at most 24, each in the order of the tokens. Then they are resolved, in that order.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_missed(WfEngine* restrict eng, uint32_t seg_base, uint32_t start, uint32_t end, bool tag)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const restrict kinds = tile->kind;
    const uint8_t* const restrict lens = tile->tok_len;
    uint16_t* const restrict shorts = wf_queue(eng, tile->work, WF_QUEUE_SHORT);
    uint16_t* const restrict mediums = wf_queue(eng, tile->work, WF_QUEUE_MEDIUM);
    uint8_t* const restrict short_lens = wf_queue_lens(eng, tile->work, false);
    uint8_t* const restrict medium_lens = wf_queue_lens(eng, tile->work, true);
    const __m512i iota = _mm512_load_si512((const void*)wf_iota64);
    uint64_t live = UINT64_MAX << (start & 63u);
    uint32_t n8 = 0u;
    uint32_t n24 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t i = start & ~63u; i < end; i += 64u)
    {
        const uint32_t left = end - i;
        live = _bzhi_u64(live, left < 64u ? left : 64u);
        const __m512i group = _mm512_load_si512((const void*)(kinds + i));
        const __m512i lengths = _mm512_load_si512((const void*)(lens + i));
        const __mmask64 missed = _mm512_mask_testn_epi8_mask(live, group, group);
        const __mmask64 few = _mm512_mask_cmple_epu8_mask(missed, lengths, _mm512_set1_epi8(8));
        const __mmask64 more = _kandn_mask64(few, missed);
        const __m512i base = _mm512_set1_epi16((short)i);
        _mm512_storeu_si512((void*)(short_lens + n8), _mm512_maskz_compress_epi8(few, lengths));
        _mm512_storeu_si512((void*)(medium_lens + n24), _mm512_maskz_compress_epi8(more, lengths));
        n8 = wf_emit_idx_zmm(shorts, n8, few, iota, base);
        n24 = wf_emit_idx_zmm(mediums, n24, more, iota, base);
        live = UINT64_MAX;
    }
    eng->stats.l1_hits -= n8 + n24;
    const bool in_src = eng->names_in_src;
    if (n8 != 0u)
    {
        const bool waits = eng->id_lazy_mode != 0u || eng->late_cap != 0u;
        // The last group of names is read whole, and what stands behind the last one is it again.
        _mm_storeu_si128((__m128i*)(shorts + n8), _mm_set1_epi16((short)shorts[n8 - 1u]));
        if (BUSTER_UNLIKELY(eng->id_lazy_mode == 2u || (in_src ? tag : waits) || !wf_names_fit(eng, n8, eng->t1s_used, eng->t1s_grow_limit)))
        {
            wf_intern_misses_slow_cold(eng, seg_base, shorts, n8, tag);
        }
        else if (!in_src)
        {
            wf_intern_t1s_miss_mac(eng, seg_base, n8, tag);
        }
        else if (waits)
        {
            wf_intern_t1s_miss_small(eng, seg_base, n8);
        }
        else
        {
            wf_intern_t1s_miss_ctx(eng, seg_base, n8);
        }
    }
    if (n24 != 0u && !eng->failed)
    {
        const bool waits = eng->id_lazy_mode != 0u || eng->late_cap != 0u;
        _mm_storel_epi64((__m128i*)(mediums + n24), _mm_set1_epi16((short)mediums[n24 - 1u]));
        if (BUSTER_UNLIKELY(eng->id_lazy_mode == 2u || (in_src ? tag : waits) || !wf_names_fit(eng, n24, eng->t1_used, eng->t1_grow_limit)))
        {
            wf_intern_misses_slow_cold(eng, seg_base, mediums, n24, tag);
        }
        else if (!in_src)
        {
            wf_intern_t1m_miss_mac(eng, seg_base, n24, tag);
        }
        else if (waits)
        {
            wf_intern_t1m_miss_small(eng, seg_base, n24);
        }
        else
        {
            wf_intern_resolve_t1_mask_cold(eng, seg_base, n24);
        }
    }
}

// The names of 9 to 24 bytes at the COUNT tokens in IDXS, four at a time, as wf_intern_t1s_batch has the short ones. The two places of a
// name are one line, which is compared with the name twice at once.
static inline __attribute__((always_inline)) void wf_intern_t1m_batch(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count, bool tag)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint8_t* const restrict sets = (const uint8_t*)eng->t1_sets;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;
    __m256i* const restrict keys = (__m256i*)(void*)wf_queue(eng, tile->work, WF_QUEUE_KEYS);
    uint32_t* const restrict places = (uint32_t*)(void*)(keys + BUSTER_WF_GROUP_NAMES);
    const __m128i set_mask = _mm_set1_epi32((int)eng->t1_mask);
    const __m512i gen = _mm512_broadcast_i64x4(_mm256_setr_epi64x(0, 0, 0, (long long)((uint64_t)eng->t1_gen << 48)));
    const __m512i key_gen = _mm512_broadcast_i64x4(_mm256_setr_epi64x(-1, -1, -1, (long long)UINT64_C(0xffff000000000000)));
    _mm_storel_epi64((__m128i*)(idxs + count), _mm_set1_epi16((short)idxs[count - 1u]));
    _mm_storeu_si32(lens + count, _mm_set1_epi8((char)lens[count - 1u]));
    for (uint32_t base = 0u; base < count; base += BUSTER_WF_GROUP_NAMES)
    {
        const uint32_t n = count - base < BUSTER_WF_GROUP_NAMES ? count - base : BUSTER_WF_GROUP_NAMES;
        const uint16_t* const restrict at = idxs + base;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t j = 0u; j < n; j += 4u)
        {
            const __m128i hashes = wf_medium_keys(src, datas, at + j, lens + base + j, (__m512i*)(keys + j));
            _mm_store_si128((__m128i*)(places + j), _mm_slli_epi32(_mm_and_si128(hashes, set_mask), 6));
        }
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t j = 0u; j < n; j += 4u)
        {
#pragma clang loop unroll(full)
            for (uint32_t q = j; q < j + 4u; q += 1u)
            {
                const uint32_t idx = at[q];
                const __m512i set = _mm512_load_si512((const void*)(sets + places[q]));
                const __m512i key = _mm512_broadcast_i64x4(_mm256_load_si256(keys + q));
                // Of each entry four bits, all of them set if it is the name's. The addition carries the first three into the last, which is that of
                // the part that has the identifier.
                const __mmask8 same = _mm512_testn_epi64_mask(_mm512_ternarylogic_epi64(set, key, gen, 0x96), key_gen);
                const __mmask8 held = _kand_mask8(_kand_mask8(_kadd_mask8(_kand_mask8(same, 0x77), 0x11), same), 0x88);
                if (tag)
                {
                    const __m128i entry = _mm512_castsi512_si128(_mm512_maskz_compress_epi64(held, set));
                    const uint32_t id = (uint32_t)_mm_cvtsi128_si32(entry); // 0, which is no macro, if it isn't there
                    const uint32_t off = datas[idx];
                    datas[idx] = __builtin_unpredictable(id != 0u) ? id : off;
                    kinds[idx] = wf_batch_tag_macro_kind(mac_bits, id, (uint8_t)_mm_extract_epi8(entry, 4));
                }
                else
                {
                    const __m512i none = _mm512_zextsi128_si512(_mm_cvtsi32_si128((int)datas[idx]));
                    const __m128i entry = _mm512_castsi512_si128(_mm512_mask_compress_epi64(none, held, set));
                    datas[idx] = (uint32_t)_mm_cvtsi128_si32(entry);
                    kinds[idx] = (uint8_t)_mm_extract_epi8(entry, 4);
                }
            }
        }
    }
}

BUSTER_WF_HOT_FE
static void wf_intern_batch_t1_2w(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count)
{
    wf_intern_t1m_batch(eng, seg_base, idxs, lens, count, false);
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_batch_t1_2w_mac(WfEngine* restrict eng, uint32_t seg_base, uint16_t* restrict idxs, uint8_t* restrict lens, uint32_t count)
{
    wf_intern_t1m_batch(eng, seg_base, idxs, lens, count, true);
}

// The length of the name at SRC, whose tile length L is a byte: 255 there stands for any length from 255 on (#5971).
static inline uint32_t wf_tile_name_length(const uint8_t* src, uint32_t l)
{
    while (BUSTER_UNLIKELY(l >= 255u) && wf_is_word_byte(src[l]))
    {
        l += 1u;
    }
    return l;
}

// The names of more than 24 bytes at the NM tokens in IDXS. Up to 56 bytes have a place of their own each, by the hash, where the last
// name that went there is with its identifier and kind; the table behind that has all of them (wf_intern_l2). What isn't at its place, as
// every longer name, keeps its place in src and goes to a list.
BUSTER_WF_WARM_FE
static void wf_intern_batch_t1l(WfEngine* eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t nm)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    WfT1LongEntry* const restrict t1l = eng->t1_long;
    const uint32_t t1l_mask = eng->t1l_mask;
    const uint64_t gen = (uint64_t)eng->t1_gen << 48;
    const __m512i in_use = _mm512_maskz_mov_epi64(0x80, _mm512_set1_epi64((long long)gen));
    const __m512i key_gen = _mm512_setr_epi64(-1, -1, -1, -1, -1, -1, -1, (long long)UINT64_C(0xffff000000000000));
    uint32_t* const restrict hashes = tile->work->intern_l2_hash;
    uint8_t* const restrict missed = tile->work->intern_l2_j;
    __m512i* const restrict keys = (__m512i*)tile->work->intern_m_key;
    uint32_t misses = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const uint32_t len = lens[idx];
        const uint64_t bytes = _bzhi_u64(UINT64_MAX, len);
        const __m512i key = _mm512_maskz_loadu_epi8(_cvtu64_mask64(len <= 56u ? bytes : 0u), src + datas[idx]); // no name has none
        const uint32_t hash = wf_t1l_hash_zmm(key);
        __builtin_prefetch(t1l + (hash & t1l_mask), 0, 3);
        _mm512_store_si512((void*)(keys + j), key);
        hashes[j] = hash;
    }
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const uint32_t src_off = datas[idx];
        const WfT1LongEntry* const entry = t1l + (hashes[j] & t1l_mask);
        const __mmask8 differ = _mm512_test_epi64_mask(_mm512_ternarylogic_epi64(_mm512_load_si512((const void*)entry), _mm512_load_si512((const void*)(keys + j)), in_use, 0x96), key_gen);
        const bool miss = (uint32_t)differ != 0u;
        const uint32_t data = wf_loaded(entry->data);
        datas[idx] = __builtin_unpredictable(miss) ? src_off : data;
        kinds[idx] = entry->kind;
        missed[misses] = (uint8_t)j;
        misses += miss;
    }
    eng->stats.l1_hits += (nm - misses);
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t q = 0u; q < misses; q += 1u)
    {
        __builtin_prefetch(eng->l2_idents + (hashes[missed[q]] & eng->l2_mask), 1, 3);
    }
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t q = 0u; q < misses; q += 1u)
    {
        const uint32_t j = missed[q];
        const uint32_t idx = idxs[j];
        const uint32_t src_off = datas[idx];
        const uint32_t len = wf_tile_name_length(src + src_off, lens[idx]);
        const uint32_t hash = BUSTER_LIKELY(len <= 56u) ? hashes[j] : wf_hash_long(src + src_off, len);
        const uint64_t dk = wf_intern_l2(eng, src + src_off, len, hash, 1u);
        const uint32_t id = (uint32_t)dk;
        const uint8_t kind = (uint8_t)(dk >> 32);
        datas[idx] = id;
        kinds[idx] = kind;
        if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, id, kind)))
        {
            wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
        }
        else if (BUSTER_LIKELY(len <= 56u))
        {
            const __m512i key = _mm512_maskz_loadu_epi8(_cvtu64_mask64(_bzhi_u64(UINT64_MAX, len)), src + src_off);
            const uint64_t entry = (uint64_t)id | ((uint64_t)wf_t1_store_kind(eng, id, kind) << 32) | gen;
            _mm512_store_si512((void*)(t1l + (hash & t1l_mask)), _mm512_mask_mov_epi64(key, 0x80, _mm512_set1_epi64((long long)entry)));
        }
    }
}

// Validate the entire spelling first. No conversion, suffix scan or pool lookup is needed
// for a signed-int hex literal. Its offset is the only value that survives preprocessing.
// A sign can extend a pp-number ending in e. Exponent tokens consumed earlier stay holes.
static inline __attribute__((always_inline)) void wf_intern_number(WfEngine* eng, WfTile* tile, uint32_t idx, const uint8_t* p, uint32_t len)
{
    uint16_t prefix;
    memcpy(&prefix, p, sizeof(prefix));
    bool spell = false;
    if ((prefix & 0xdfffu) == 0x5830u && len - 3u <= 7u)
    {
        const __m128i raw = _mm_loadu_si128((const __m128i*)(p + 2u));
        const __m128i fold = _mm_or_si128(raw, _mm_set1_epi8(0x20));
        const __mmask16 decimal = _mm_cmplt_epu8_mask(_mm_sub_epi8(raw, _mm_set1_epi8('0')), _mm_set1_epi8(10));
        const __mmask16 letter = _mm_cmplt_epu8_mask(_mm_sub_epi8(fold, _mm_set1_epi8('a')), _mm_set1_epi8(6));
        const uint32_t used = _bzhi_u32(~0u, len - 2u);
        spell = ((decimal | letter) & used) == used &&
                (len < 10u || p[2] <= '7') && !wf_num_is_sign(p[len]) && tile->kind[idx] == WF_TOK_INT;
    }
    if (spell)
    {
        tile->kind[idx] = WF_TOK_SPELL;
    }
    else
    {
        wf_parse_int_slow_ext(eng, tile, idx, p, len);
    }
}

// Point each bit of a byte at a source character. In each lane end is one bit,
// so subtracting four produces exactly the digit positions after 0x. There is
// no borrow into an adjacent byte for lengths in [3, 7].
static inline __attribute__((always_inline)) bool wf_hex_word(const uint8_t* src, const uint16_t* ids, const uint8_t* lens,
                                                            const uint32_t* data, uint8_t* kinds, bool three)
{
    const __m256i ix = _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i*)ids));
    const __m256i offsets = _mm256_i32gather_epi32((const int*)data, ix, 4);
    const __m512i bytes = _mm512_i32gather_epi64(offsets, src, 1);
    const __m256i low = _mm256_set1_epi32(255);
    const __m256i lengths = three ? _mm256_set1_epi32(3) : _mm256_and_si256(_mm256_i32gather_epi32((const int*)lens, ix, 1), low);
    const __m256i tags = _mm256_and_si256(_mm256_i32gather_epi32((const int*)kinds, ix, 1), low);
    const __m256i bits = _mm256_sllv_epi32(_mm256_set1_epi32(1), lengths);
    const uint64_t end = (uint64_t)_mm_cvtsi128_si64(_mm512_cvtepi32_epi8(_mm512_castsi256_si512(bits)));
    const uint64_t digits = end - UINT64_C(0x0404040404040404);
    const __m512i fold = _mm512_or_si512(bytes, _mm512_set1_epi8(0x20));
    const __mmask64 decimal = _mm512_cmple_epu8_mask(_mm512_sub_epi8(bytes, _mm512_set1_epi8('0')), _mm512_set1_epi8(9));
    const __mmask64 letter = _mm512_cmple_epu8_mask(_mm512_sub_epi8(fold, _mm512_set1_epi8('a')), _mm512_set1_epi8(5));
    const __mmask64 sign = _mm512_cmpeq_epi8_mask(bytes, _mm512_set1_epi8('+')) | _mm512_cmpeq_epi8_mask(bytes, _mm512_set1_epi8('-'));
    const __mmask8 prefix = _mm512_cmpeq_epi64_mask(_mm512_and_si512(fold, _mm512_set1_epi64(65535)), _mm512_set1_epi64(0x7830));
    const __mmask8 ints = _mm256_cmpeq_epi32_mask(tags, _mm256_set1_epi32(WF_TOK_INT));
    const __m512i beyond = _mm512_castsi256_si512(_mm256_sub_epi32(lengths, _mm256_set1_epi32(3)));
    const __mmask8 fit = (__mmask8)_mm512_cmplt_epu32_mask(beyond, _mm512_set1_epi32(5));
    const bool match = (prefix & ints & fit) == 255u && ((digits & ~(decimal | letter)) | (sign & end)) == 0u;
    if (match)
    {
#pragma clang loop unroll(full)
        for (uint32_t lane = 0u; lane < 8u; lane += 1u)
        {
            kinds[ids[lane]] = WF_TOK_SPELL;
        }
    }
    return match;
}

BUSTER_WF_HOT_FE
static void wf_parse_ints_batch(WfEngine* eng, uint32_t seg_base, uint32_t nint1, uint32_t nint2, uint32_t nint3, uint32_t nint4p)
{
    WfTile* const restrict tile = eng->tile;
    const uint8_t* const restrict src = eng->src;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint16_t* const restrict int1_idxs = wf_queue(eng, tile->work, WF_QUEUE_DIGIT);
    const uint16_t* const restrict int2_idxs = wf_queue(eng, tile->work, WF_QUEUE_INT2);
    const uint16_t* const restrict int3_idxs = wf_queue(eng, tile->work, WF_QUEUE_INT3);
    const uint16_t* const restrict int4p_idxs = wf_queue(eng, tile->work, WF_QUEUE_INT4P);

    uint32_t k1 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; k1 + 3u < nint1; k1 += 4u)
    {
        const uint32_t i0 = int1_idxs[k1];
        const uint32_t i1 = int1_idxs[k1 + 1u];
        const uint32_t i2 = int1_idxs[k1 + 2u];
        const uint32_t i3 = int1_idxs[k1 + 3u];
        const uint32_t v0 = (uint32_t)(src[datas[i0]] - '0');
        const uint32_t v1 = (uint32_t)(src[datas[i1]] - '0');
        const uint32_t v2 = (uint32_t)(src[datas[i2]] - '0');
        const uint32_t v3 = (uint32_t)(src[datas[i3]] - '0');
        datas[i0] = v0;
        datas[i1] = v1;
        datas[i2] = v2;
        datas[i3] = v3;
    }
#pragma clang loop vectorize(disable)
    for (; k1 < nint1; k1 += 1u)
    {
        const uint32_t idx = int1_idxs[k1];
        datas[idx] = (uint32_t)(src[datas[idx]] - '0');
    }

    uint32_t k2 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; k2 + 3u < nint2; k2 += 4u)
    {
        const uint32_t idx0 = int2_idxs[k2];
        const uint32_t idx1 = int2_idxs[k2 + 1u];
        const uint32_t idx2 = int2_idxs[k2 + 2u];
        const uint32_t idx3 = int2_idxs[k2 + 3u];
        uint16_t r0, r1, r2, r3;
        memcpy(&r0, src + datas[idx0], 2u);
        memcpy(&r1, src + datas[idx1], 2u);
        memcpy(&r2, src + datas[idx2], 2u);
        memcpy(&r3, src + datas[idx3], 2u);
        const uint64_t w = (uint64_t)r0 | ((uint64_t)r1 << 16) | ((uint64_t)r2 << 32) | ((uint64_t)r3 << 48);
        const uint64_t d = w - UINT64_C(0x3030303030303030);
        if (BUSTER_LIKELY(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u))
        {
            const uint64_t first = w & UINT64_C(0x000f000f000f000f);
            if (BUSTER_LIKELY(((first + UINT64_C(0x000f000f000f000f)) & UINT64_C(0x0010001000100010)) ==
                              UINT64_C(0x0010001000100010)))
            {
                const uint64_t v = (d & UINT64_C(0x00ff00ff00ff00ff)) * 10u + ((d >> 8) & UINT64_C(0x00ff00ff00ff00ff));
                datas[idx0] = (uint32_t)(uint8_t)v;
                datas[idx1] = (uint32_t)(uint8_t)(v >> 16);
                datas[idx2] = (uint32_t)(uint8_t)(v >> 32);
                datas[idx3] = (uint32_t)(uint8_t)(v >> 48);
            }
            else
            {
                for (uint32_t j = 0u; j < 4u; j += 1u)
                {
                    const uint32_t idx = int2_idxs[k2 + j];
                    const uint8_t* const p = src + datas[idx];
                    uint16_t raw2;
                    memcpy(&raw2, p, 2u);
                    const uint32_t d0 = (uint32_t)(raw2 & 0xffu) - '0';
                    const uint32_t d1 = (uint32_t)(raw2 >> 8) - '0';
                    if (d0 != 0u && d1 <= 9u)
                    {
                        datas[idx] = d0 * 10u + d1;
                    }
                    else
                    {
                        wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 2u);
                    }
                }
            }
        }
        else
        {
            for (uint32_t j = 0u; j < 4u; j += 1u)
            {
                const uint32_t idx = int2_idxs[k2 + j];
                const uint8_t* const p = src + datas[idx];
                uint16_t raw2;
                memcpy(&raw2, p, 2u);
                const uint32_t d0 = (uint32_t)(raw2 & 0xffu) - '0';
                const uint32_t d1 = (uint32_t)(raw2 >> 8) - '0';
                if (d0 != 0u && d1 <= 9u)
                {
                    datas[idx] = d0 * 10u + d1;
                }
                else
                {
                    wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 2u);
                }
            }
        }
    }
#pragma clang loop vectorize(disable) unroll(disable)
    for (; k2 < nint2; k2 += 1u)
    {
        const uint32_t idx = int2_idxs[k2];
        const uint8_t* const p = src + datas[idx];
        uint16_t raw2;
        memcpy(&raw2, p, 2u);
        const uint32_t d0 = (uint32_t)(raw2 & 0xffu) - '0';
        const uint32_t d1 = (uint32_t)(raw2 >> 8) - '0';
        if (BUSTER_LIKELY(d0 != 0u && d1 <= 9u))
        {
            datas[idx] = d0 * 10u + d1;
        }
        else
        {
            wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 2u);
        }
    }

    uint32_t k3 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; k3 + 3u < nint3; k3 += 4u)
    {
        if (k3 + 7u < nint3 && src[datas[int3_idxs[k3]]] == '0' &&
            wf_hex_word(src, int3_idxs + k3, lens, datas, tile->kind + seg_base, true))
        {
            k3 += 4u;
            continue;
        }
        const uint32_t idx0 = int3_idxs[k3];
        const uint32_t idx1 = int3_idxs[k3 + 1u];
        const uint32_t idx2 = int3_idxs[k3 + 2u];
        const uint32_t idx3 = int3_idxs[k3 + 3u];
        uint32_t r0, r1, r2, r3;
        memcpy(&r0, src + datas[idx0], 4u);
        memcpy(&r1, src + datas[idx1], 4u);
        memcpy(&r2, src + datas[idx2], 4u);
        memcpy(&r3, src + datas[idx3], 4u);
        const uint32_t d0 = (r0 & 0x00ffffffu) - 0x00303031u;
        const uint32_t d1 = (r1 & 0x00ffffffu) - 0x00303031u;
        const uint32_t d2 = (r2 & 0x00ffffffu) - 0x00303031u;
        const uint32_t d3 = (r3 & 0x00ffffffu) - 0x00303031u;
        const uint32_t bad = (d0 | (d0 + 0x00767677u) | d1 | (d1 + 0x00767677u) |
                              d2 | (d2 + 0x00767677u) | d3 | (d3 + 0x00767677u)) & 0x00808080u;
        if (BUSTER_LIKELY(bad == 0u))
        {
            const uint32_t dd0 = d0 + 1u;
            const uint32_t dd1 = d1 + 1u;
            const uint32_t dd2 = d2 + 1u;
            const uint32_t dd3 = d3 + 1u;
            datas[idx0] = ((dd0 & 0xffu) * 10u + ((dd0 >> 8) & 0xffu)) * 10u + (dd0 >> 16);
            datas[idx1] = ((dd1 & 0xffu) * 10u + ((dd1 >> 8) & 0xffu)) * 10u + (dd1 >> 16);
            datas[idx2] = ((dd2 & 0xffu) * 10u + ((dd2 >> 8) & 0xffu)) * 10u + (dd2 >> 16);
            datas[idx3] = ((dd3 & 0xffu) * 10u + ((dd3 >> 8) & 0xffu)) * 10u + (dd3 >> 16);
        }
        else
        {
            for (uint32_t j = 0u; j < 4u; j += 1u)
            {
                const uint32_t idx = int3_idxs[k3 + j];
                const uint8_t* const p = src + datas[idx];
                uint32_t raw4;
                memcpy(&raw4, p, 4u);
                const uint32_t d = (raw4 & 0x00ffffffu) - 0x00303031u;
                if (((d | (d + 0x00767677u)) & 0x00808080u) == 0u)
                {
                    const uint32_t dd = d + 1u;
                    datas[idx] = ((dd & 0xffu) * 10u + ((dd >> 8) & 0xffu)) * 10u + (dd >> 16);
                }
                else
                {
                    wf_intern_number(eng, tile, seg_base + idx, p, 3u);
                }
            }
        }
    }
#pragma clang loop vectorize(disable) unroll(disable)
    for (; k3 < nint3; k3 += 1u)
    {
        const uint32_t idx = int3_idxs[k3];
        const uint8_t* const p = src + datas[idx];
        uint32_t raw4;
        memcpy(&raw4, p, 4u);
        const uint32_t d = (raw4 & 0x00ffffffu) - 0x00303031u;
        if (BUSTER_LIKELY(((d | (d + 0x00767677u)) & 0x00808080u) == 0u))
        {
            const uint32_t dd = d + 1u;
            datas[idx] = ((dd & 0xffu) * 10u + ((dd >> 8) & 0xffu)) * 10u + (dd >> 16);
        }
        else
        {
            wf_intern_number(eng, tile, seg_base + idx, p, 3u);
        }
    }

    uint32_t k4 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    while (k4 < nint4p)
    {
        if (k4 + 7u < nint4p && src[datas[int4p_idxs[k4]]] == '0' &&
            wf_hex_word(src, int4p_idxs + k4, lens, datas, tile->kind + seg_base, false))
        {
            k4 += 8u;
            continue;
        }
        const uint32_t idx = int4p_idxs[k4];
        const uint32_t tlen = lens[idx];
        const uint8_t* const p = src + datas[idx];
        uint32_t v = 0u;
        if (BUSTER_LIKELY(p[0] != '0' && wf_parse_int_3p_fast(p, tlen, &v)))
        {
            datas[idx] = v;
        }
        else
        {
            wf_intern_number(eng, tile, seg_base + idx, p, tlen);
        }
        k4 += 1u;
    }
}

// A float fixup that starts at an exponent's digits may be the tail of a pp-number whose head is a signed exponent
// (`1e+2.3`, `0x1p+2.3`). Walk back over adjacent pp-number pieces and a sign after e/E/p/P to the numeric head.
BUSTER_WF_COLD
static uint32_t wf_fixup_ppnum_start_cold(const WfEngine* eng, const WfTile* tile, uint32_t first)
{
    const uint8_t* const src = eng->src;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    bool moved = true;
    while (moved && first > 1u)
    {
        moved = false;
        const uint32_t sign = first - 1u;
        const uint8_t sk = kinds[sign];
        if ((sk == WF_TOK_PLUS || sk == WF_TOK_MINUS) && datas[sign] + 1u == datas[first] && datas[sign] > 0u)
        {
            const uint8_t before = src[datas[sign] - 1u];
            if (before == 'e' || before == 'E' || before == 'p' || before == 'P')
            {
                uint32_t start = sign;
                bool scanning = true;
                while (scanning && start > 0u)
                {
                    const uint32_t prev = start - 1u;
                    const uint8_t pk = kinds[prev];
                    if ((pk == WF_TOK_INT || pk == WF_TOK_IDENT || pk == WF_TOK_DOT) && wf_tile_word_end(eng, tile, prev) == datas[start])
                    {
                        start = prev;
                    }
                    else
                    {
                        scanning = false;
                    }
                }
                if (start < sign)
                {
                    const uint8_t hk = kinds[start];
                    const bool numeric = hk == WF_TOK_INT || (hk == WF_TOK_DOT && start + 1u < sign && kinds[start + 1u] == WF_TOK_INT);
                    if (numeric)
                    {
                        first = start;
                        moved = true;
                    }
                }
            }
        }
    }
    return first;
}

BUSTER_WF_PRESERVE_FE_COLD
static bool wf_fixup_float_at_cold(WfEngine* eng, WfTile* tile, uint32_t i)
{
    bool result;
    const uint8_t* const src = eng->src;
    uint8_t* const kinds = tile->kind;
    uint8_t* const lens = tile->tok_len;
    uint32_t* const datas = tile->data;
    const uint32_t count = tile->count;
    const uint8_t k = kinds[i];
    bool is_fl = false;
    if (k == WF_TOK_INT && i + 1u < count && kinds[i + 1u] == WF_TOK_DOT && wf_tile_word_end(eng, tile, i) == datas[i + 1u])
    {
        is_fl = true;
    }
    else if (k == WF_TOK_DOT && i + 1u < count && kinds[i + 1u] == WF_TOK_INT &&
             datas[i] + 1u == datas[i + 1u])
    {
        // Each three dots from the left are an ellipsis (#6198): `A...5` has none left for a `.5`.
        uint32_t dots = 1u;
        while (dots <= datas[i] && src[datas[i] - dots] == '.')
        {
            dots += 1u;
        }
        is_fl = dots % 3u != 0u;
    }
    if (!is_fl)
    {
        result = false;
    }
    else
    {
        uint32_t first = i;
        if (i > 0u && datas[i] > 1u &&
            (src[datas[i] - 1u] == '+' || src[datas[i] - 1u] == '-') &&
            (kinds[i - 1u] == WF_TOK_PLUS || kinds[i - 1u] == WF_TOK_MINUS) &&
            datas[i - 1u] + 1u == datas[i] &&
            ((src[datas[i] - 2u] | 32u) == 'e' || (src[datas[i] - 2u] | 32u) == 'p'))
        {
            first = wf_fixup_ppnum_start_cold(eng, tile, i);
        }
        const uint32_t off0 = datas[first];
        uint32_t last = i + 1u;
        uint32_t end_pos = wf_tile_word_end(eng, tile, last);
        if (k == WF_TOK_INT && last + 1u < count)
        {
            const uint8_t ck = kinds[last + 1u];
            bool joined = false;
            uint32_t joined_end = end_pos;
            if (ck == WF_TOK_INT || ck == WF_TOK_IDENT)
            {
                joined = end_pos == datas[last + 1u];
                joined_end = wf_tile_word_end(eng, tile, last + 1u);
            }
            else if (ck == WF_TOK_PP_NUMBER)
            {
                const uint32_t id = datas[last + 1u];
                if (id != 0u && id < BUSTER_WF_MAX_IDENTS && id <= eng->ident_count)
                {
                    const uint32_t sl = (uint32_t)eng->ident_str_len[id];
                    const uint64_t lim = eng->src_len < (uint64_t)eng->src_arena_cap ? eng->src_len : (uint64_t)eng->src_arena_cap;
                    joined = sl != 0u && (uint64_t)end_pos + sl <= lim &&
                             memcmp(src + end_pos, wf_ident_ptr(eng, id), sl) == 0;
                    joined_end = end_pos + sl;
                }
            }
            if (joined)
            {
                last += 1u;
                end_pos = joined_end;
            }
        }
        const uint32_t end_after_frac = end_pos;
        if (last + 2u < count &&
            (kinds[last + 1u] == WF_TOK_PLUS || kinds[last + 1u] == WF_TOK_MINUS) &&
            kinds[last + 2u] == WF_TOK_INT &&
            datas[last + 1u] == end_after_frac &&
            datas[last + 2u] == end_after_frac + 1u)
        {
            const uint8_t prev_c = src[end_after_frac - 1u];
            if (prev_c == 'e' || prev_c == 'E' || prev_c == 'p' || prev_c == 'P')
            {
                last += 2u;
                end_pos = wf_tile_word_end(eng, tile, last);
            }
        }
        // A pp-number continues through adjacent word characters, dots, and a sign after e/E/p/P, which the lexer
        // splits into separate tokens. Join those pieces too: `1.2.3` and `1..2` are malformed floating constants.
        bool joining = true;
        while (joining && last + 1u < count && datas[last + 1u] == end_pos)
        {
            const uint8_t nk = kinds[last + 1u];
            uint32_t elen = 0u;
            bool take = false;
            if (nk == WF_TOK_DOT || nk == WF_TOK_INT || nk == WF_TOK_IDENT)
            {
                elen = wf_tile_word_end(eng, tile, last + 1u) - datas[last + 1u];
                take = true;
            }
            else if ((nk == WF_TOK_PLUS || nk == WF_TOK_MINUS) &&
                     (src[end_pos - 1u] == 'e' || src[end_pos - 1u] == 'E' || src[end_pos - 1u] == 'p' || src[end_pos - 1u] == 'P'))
            {
                elen = (uint32_t)lens[last + 1u];
                take = true;
            }
            else if (nk == WF_TOK_PP_NUMBER)
            {
                const uint32_t id = datas[last + 1u];
                if (id != 0u && id < BUSTER_WF_MAX_IDENTS && id < eng->ident_count)
                {
                    const uint32_t sl = (uint32_t)eng->ident_str_len[id];
                    const uint64_t lim = eng->src_len < (uint64_t)eng->src_arena_cap ? eng->src_len : (uint64_t)eng->src_arena_cap;
                    take = sl != 0u && (uint64_t)end_pos + sl <= lim && memcmp(src + end_pos, wf_ident_ptr(eng, id), sl) == 0;
                    elen = sl;
                }
            }
            if (take && elen != 0u)
            {
                last += 1u;
                end_pos += elen;
            }
            else
            {
                joining = false;
            }
        }
        const uint32_t end_off = end_pos;
        const uint32_t flen = end_off - off0;
        const uint8_t* const spelling = src + off0;
        uint64_t bits = 0u;
        uint8_t kind = WF_FLOAT_LIT_DOUBLE;
        uint16_t hi = 0u;
        uint32_t parse_end = 0u;
        if (BUSTER_UNLIKELY(flen > 60u))
        {
            wf_parse_float_spelling_cold(eng, spelling, flen, &bits, &kind, &hi, &parse_end);
        }
        else
        {
            char buf[64];
            memcpy(buf, spelling, flen);
            buf[flen] = '\0';
            wf_parse_float_literal(eng, buf, flen, &bits, &kind, &hi, &parse_end);
        }
        bool valid = parse_end == flen;
        bool imaginary = false;
        if (flen >= 2u && spelling[0] == '0' && (spelling[1] | 32u) == 'x')
        {
            // Every dotted hexadecimal constant is a floating constant that needs its p exponent and significand.
            WfNumDiag error;
            valid = !wf_num_diagnose_ext_cold(spelling, flen, wf_pp_digit_seps_enabled(eng), &error, NULL);
            imaginary = valid && wf_pp_number_is_imaginary(spelling, flen);
        }
        else if (!valid && parse_end < flen)
        {
            const uint32_t rem = flen - parse_end;
            const uint8_t sc = spelling[parse_end];
            if (rem == 1u && (sc == 'f' || sc == 'F' || sc == 'l' || sc == 'L'))
            {
                valid = true;
            }
            else if (wf_imaginary_suffix((const char*)spelling + parse_end, rem))
            {
                imaginary = true;
            }
        }
        if (BUSTER_UNLIKELY(imaginary || !valid))
        {
            // Neither a name nor a WF_TOK_PP_NUMBER has a place, so `#` parts them with a blank. The one pair of them that can
            // touch is a name and a number that starts with a dot (`a.5fx`, #6198): that number keeps its place as a
            // WF_TOK_SPELL until wf_spell_number_cold.
            const uint64_t before = wf_spl_skip_back(src, off0, eng->cur_src_start);
            const bool touches = spelling[0] == '.' && before > eng->cur_src_start && wf_ident_char_lut[src[before - 1u]] != 0u;
            kinds[first] = touches ? WF_TOK_SPELL : WF_TOK_PP_NUMBER;
            datas[first] = touches ? off0 : wf_intern_one(eng, spelling, flen, NULL);
            lens[first] = (uint8_t)(flen < 255u ? flen : 255u);
            for (uint32_t j = first + 1u; j <= last; j += 1u)
            {
                kinds[j] = WF_TOK_OTHER;
            }
            result = true;
        }
        else if (BUSTER_LIKELY(eng->f64_count < eng->f64_cap) || wf_grow_f64_pool_cold(eng, eng->f64_count + 1u))
        {
            const uint32_t fid = wf_literal_slot(eng, &eng->f64_count);
            eng->f64_pool[fid] = bits;
            eng->f64_kind[fid] = kind;
            eng->f64_ld_hi[fid] = hi;
            wf_lit_src_put(eng, eng->f64_src, fid, off0);
            kinds[first] = WF_TOK_FLOAT;
            datas[first] = fid;
            for (uint32_t j = first + 1u; j <= last; j += 1u)
            {
                kinds[j] = WF_TOK_OTHER;
            }
            tile->saw_float = true;
            result = true;
        }
        else
        {
            wf_fail_cold(eng, "floating-point literal pool exhausted");
            result = false;
        }
    }
    return result;
}

// Drops what belongs to each WF_TOK_NUMBER_HEAD of the tile's tokens from start_count on (#5913), and gives it its whole spelling
// as a WF_TOK_PP_NUMBER. The lexer made one token of each word, dot and sign behind the head, whatever became of it since. A sign
// may be the first byte of an operator: `0x1e+=1` is `0x1e+`, `=` and `1`. An operator is not joined again with the token behind
// it, as in `0x1e+==1`: such a number is invalid wherever the difference could matter.
BUSTER_WF_PRESERVE_END_COLD
static void wf_number_tails_cold(WfEngine* eng, uint32_t start_count)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const src = eng->src;
    uint8_t* const kinds = tile->kind;
    const uint32_t count = tile->count;
    uint32_t i = start_count;
    while (i < count)
    {
        const __m512i group = _mm512_loadu_si512((const void*)(kinds + i));
        const uint64_t heads = (uint64_t)_mm512_cmpeq_epi8_mask(group, _mm512_set1_epi8((char)WF_TOK_NUMBER_HEAD));
        const uint32_t head = i + (uint32_t)_tzcnt_u64(heads);
        i = head;
        if (heads != 0u && head < count)
        {
            const uint64_t start = tile->data[head];
            uint64_t p = start;
            const uint64_t end = wf_num_end(src, start + 1u, wf_pp_digit_seps_enabled(eng));
            while (i < count && p < end)
            {
                const uint64_t from = p;
                p += 1u;
                while (wf_ident_char_lut[src[from]] != 0u && wf_ident_char_lut[src[p]] != 0u)
                {
                    p += 1u;
                }
                const uint8_t kind = kinds[i];
                uint8_t rest = WF_TOK_OTHER;
                if (kind == WF_TOK_INC || kind == WF_TOK_DEC)
                {
                    rest = kind == WF_TOK_INC ? WF_TOK_PLUS : WF_TOK_MINUS;
                }
                else if (kind == WF_TOK_ADD_ASSIGN || kind == WF_TOK_SUB_ASSIGN || kind == WF_TOK_ARROW)
                {
                    rest = kind == WF_TOK_ARROW ? WF_TOK_GT : WF_TOK_ASSIGN;
                }
                if (rest != WF_TOK_OTHER)
                {
                    tile->data[i] += 1u;
                    tile->tok_len[i] = 1u;
                }
                kinds[i] = rest;
                i += 1u;
            }
            const uint32_t len = (uint32_t)(end - start);
            kinds[head] = WF_TOK_PP_NUMBER;
            tile->data[head] = wf_intern_one(eng, src + start, len, NULL);
            tile->tok_len[head] = (uint8_t)(len < 255u ? len : 255u);
        }
    }
    // A __LINE__ among the dropped tokens has no line to give.
    uint32_t kept = 0u;
    for (uint32_t k = 0u; k < tile->dyn_line_count; k += 1u)
    {
        const uint32_t token = tile->dyn_line_idx[k];
        tile->dyn_line_idx[kept] = token;
        tile->dyn_line_off[kept] = tile->dyn_line_off[k];
        kept += token >= start_count && token < count && kinds[token] == WF_TOK_OTHER ? 0u : 1u;
    }
    tile->dyn_line_count = kept;
}

// Takes the tokens that the compaction is about to drop, the later parts of joined ones, out of the runs' numbers.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_move_lex_runs(WfEngine* eng, uint32_t start_count)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t at = start_count;
    uint32_t dropped = 0u;
    for (uint32_t i = 0u; i < eng->lex_run_count; i += 1u)
    {
        WfLexRun* const run = &eng->lex_runs[i];
        while (at < run->token)
        {
            const uint32_t left = run->token - at;
            const uint64_t live = left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
            dropped += (uint32_t)_mm_popcnt_u64((uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + at)), _mm512_set1_epi8((char)WF_TOK_OTHER)) & live);
            at += left < 64u ? left : 64u;
        }
        run->token -= dropped;
    }
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_compact_skipped_cold(WfTile* tile, uint32_t start_count)
{
    uint8_t* const kinds = tile->kind;
    uint8_t* const lens = tile->tok_len;
    uint32_t* const datas = tile->data;
    const uint32_t count = tile->count;
    uint32_t w = start_count;
    uint32_t dl_k = 0u;
    const uint32_t dl_n = tile->dyn_line_count;
    while (dl_k < dl_n && tile->dyn_line_idx[dl_k] < start_count)
    {
        dl_k += 1u;
    }
    const __m512i vother = _mm512_set1_epi8((char)WF_TOK_OTHER);
    uint32_t r = start_count;
    while (r + 64u <= count)
    {
        const __m512i vk = _mm512_loadu_si512((const void*)(kinds + r));
        const uint64_t keep_m = (uint64_t)_mm512_cmpneq_epi8_mask(vk, vother);
        if (keep_m == ~UINT64_C(0))
        {
            while (BUSTER_UNLIKELY(dl_k < dl_n && tile->dyn_line_idx[dl_k] < r + 64u))
            {
                tile->dyn_line_idx[dl_k] = w + (tile->dyn_line_idx[dl_k] - r);
                dl_k += 1u;
            }
            if (w != r)
            {
                _mm512_storeu_si512((void*)(kinds + w), vk);
                _mm512_storeu_si512((void*)(lens + w), _mm512_loadu_si512((const void*)(lens + r)));
                _mm512_storeu_si512((void*)(datas + w), _mm512_loadu_si512((const void*)(datas + r)));
                _mm512_storeu_si512((void*)(datas + w + 16u), _mm512_loadu_si512((const void*)(datas + r + 16u)));
                _mm512_storeu_si512((void*)(datas + w + 32u), _mm512_loadu_si512((const void*)(datas + r + 32u)));
                _mm512_storeu_si512((void*)(datas + w + 48u), _mm512_loadu_si512((const void*)(datas + r + 48u)));
            }
            w += 64u;
            r += 64u;
            continue;
        }
        if (BUSTER_LIKELY(dl_k >= dl_n || tile->dyn_line_idx[dl_k] >= r + 64u))
        {
            if (keep_m != 0u)
            {
                const __mmask64 km = (__mmask64)keep_m;
                _mm512_storeu_si512((void*)(kinds + w), _mm512_maskz_compress_epi8(km, vk));
                _mm512_storeu_si512((void*)(lens + w), _mm512_maskz_compress_epi8(km, _mm512_loadu_si512((const void*)(lens + r))));
                uint32_t dw = w;
                const uint32_t m0 = (uint32_t)(keep_m & 0xffffu);
                const uint32_t m1 = (uint32_t)((keep_m >> 16) & 0xffffu);
                const uint32_t m2 = (uint32_t)((keep_m >> 32) & 0xffffu);
                const uint32_t m3 = (uint32_t)((keep_m >> 48) & 0xffffu);
                if (m0 != 0u)
                {
                    _mm512_storeu_si512((void*)(datas + dw), _mm512_maskz_compress_epi32((__mmask16)m0, _mm512_loadu_si512((const void*)(datas + r))));
                    dw += (uint32_t)__builtin_popcount(m0);
                }
                if (m1 != 0u)
                {
                    _mm512_storeu_si512((void*)(datas + dw), _mm512_maskz_compress_epi32((__mmask16)m1, _mm512_loadu_si512((const void*)(datas + r + 16u))));
                    dw += (uint32_t)__builtin_popcount(m1);
                }
                if (m2 != 0u)
                {
                    _mm512_storeu_si512((void*)(datas + dw), _mm512_maskz_compress_epi32((__mmask16)m2, _mm512_loadu_si512((const void*)(datas + r + 32u))));
                    dw += (uint32_t)__builtin_popcount(m2);
                }
                if (m3 != 0u)
                {
                    _mm512_storeu_si512((void*)(datas + dw), _mm512_maskz_compress_epi32((__mmask16)m3, _mm512_loadu_si512((const void*)(datas + r + 48u))));
                    dw += (uint32_t)__builtin_popcount(m3);
                }
                w = dw;
            }
            r += 64u;
            continue;
        }
        const uint32_t r_end = r + 64u;
        for (; r < r_end; r += 1u)
        {
            if (kinds[r] != WF_TOK_OTHER)
            {
                if (dl_k < dl_n && tile->dyn_line_idx[dl_k] == r)
                {
                    tile->dyn_line_idx[dl_k++] = w;
                }
                if (w != r)
                {
                    kinds[w] = kinds[r];
                    lens[w] = lens[r];
                    datas[w] = datas[r];
                }
                w += 1u;
            }
        }
    }
    for (; r < count; r += 1u)
    {
        if (kinds[r] != WF_TOK_OTHER)
        {
            if (dl_k < dl_n && tile->dyn_line_idx[dl_k] == r)
            {
                tile->dyn_line_idx[dl_k++] = w;
            }
            if (w != r)
            {
                kinds[w] = kinds[r];
                lens[w] = lens[r];
                datas[w] = datas[r];
            }
            w += 1u;
        }
    }
    tile->count = w;
    memset(kinds + w, 0, BUSTER_WF_TILE_PAD);
}

// Decimal arrays and struct initializers often occupy whole groups of
// tokens. Decode consecutive lanes before partitioning by length. Each
// 16-token group fetches one source line, using the lexer offsets for
// punctuation as well as numbers. The source tail has BUSTER_WF_SRC_PAD.
// Only commit after checking all four groups, including the octal rule.
BUSTER_WF_WARM_FE
static bool wf_intern_decimal_block(const uint8_t* src, uint32_t* data, const uint8_t* lens, uint64_t integers)
{
    __m512i results[4];
    __m512i bad_digits = _mm512_setzero_si512();
    __mmask16 bad = 0u;
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i four = _mm512_set1_epi32(4);
    const __m512i ascii = _mm512_set1_epi8('0');
#pragma clang loop unroll(full)
    for (uint32_t j = 0u; j < 4u; j += 1u)
    {
        const uint32_t i = j * 16u;
        const __mmask16 numbers = (__mmask16)(integers >> i);
        const uint32_t base = data[i];
        const __m512i offsets = _mm512_sub_epi32(_mm512_load_si512(data + i), _mm512_set1_epi32((int)base));
        const __m512i lengths = _mm512_maskz_cvtepu8_epi32(numbers, _mm_load_si128((const __m128i*)(lens + i)));
        bad |= _mm512_mask_cmpgt_epu32_mask(numbers, offsets, _mm512_set1_epi32(59));
        bad |= _mm512_mask_cmpgt_epu32_mask(numbers, _mm512_sub_epi32(lengths, one), four);

        const __m512i bytes = _mm512_sub_epi8(_mm512_loadu_si512(src + base), ascii);
        const __m512i repeats = _mm512_mullo_epi32(offsets, _mm512_set1_epi32(0x01010101));
        const __m512i index = _mm512_add_epi32(repeats, _mm512_set1_epi32(0x03020100));
        const __m512i digits = _mm512_permutexvar_epi8(index, bytes);
        const __mmask16 leading_zero = _mm512_testn_epi32_mask(digits, _mm512_set1_epi32(255));
        bad |= _mm512_mask_cmpgt_epi32_mask(leading_zero, lengths, one);

        const __m512i pad = _mm512_max_epi32(_mm512_sub_epi32(four, lengths), _mm512_setzero_si512());
        const __m512i aligned = _mm512_sllv_epi32(digits, _mm512_slli_epi32(pad, 3));
        const __m512i pairs = _mm512_maddubs_epi16(aligned, _mm512_set1_epi16(0x010a));
        const __m512i value = _mm512_madd_epi16(pairs, _mm512_set1_epi32(0x00010064));
        const __mmask16 five = _mm512_cmpgt_epi32_mask(lengths, four);
        const __m512i fifth = _mm512_permutexvar_epi8(_mm512_add_epi32(offsets, four), bytes);
        const __m512i extra = _mm512_maskz_and_epi32(five, fifth, _mm512_set1_epi32(255));
        bad_digits = _mm512_max_epu8(bad_digits, _mm512_max_epu8(aligned, extra));
        const __m512i longer = _mm512_add_epi32(_mm512_mullo_epi32(value, _mm512_set1_epi32(10)), extra);
        results[j] = _mm512_mask_mov_epi32(value, five, longer);
    }
    const bool ok = (bad | _mm512_cmpgt_epu8_mask(bad_digits, _mm512_set1_epi8(9))) == 0u;
    if (ok)
    {
        for (uint32_t j = 0u; j < 4u; j += 1u)
        {
            _mm512_mask_store_epi32(data + 16u * j, (__mmask16)(integers >> (16u * j)), results[j]);
        }
    }
    return ok;
}

// Joins the numbers and dots that belong together (`1.5`, `.5`, `1.`): bit b of PARTS says that token at + b is one and the next one the other.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_intern_join_floats_cold(WfEngine* eng, uint32_t at, uint32_t count, uint64_t parts)
{
    bool hole = false;
    while (parts != 0u)
    {
        const uint32_t token = at + (uint32_t)_tzcnt_u64(parts);
        parts &= parts - 1u;
        if (token + 1u < count && wf_fixup_float_at_cold(eng, eng->tile, token))
        {
            hole = true;
        }
    }
    return hole;
}

// The classes of what is rarer than a short name and a digit: the lengths of numbers, and names of more than 24 bytes.
#define BUSTER_WF_REST_LONG_NUMBER 4u // 4 bytes and more
#define BUSTER_WF_REST_LONG_NAME 5u

// Those of the 32 numbers in IDXS that KEEP says, side by side.
static inline __attribute__((always_inline)) __m512i wf_intern_pick(__mmask32 keep, __m512i idxs)
{
    const __m512i at = _mm512_maskz_compress_epi8((__mmask64)(uint32_t)keep, _mm512_load_si512((const void*)wf_iota64));
    return _mm512_permutexvar_epi16(_mm512_cvtepu8_epi16(_mm512_castsi512_si256(at)), idxs);
}

// Sorts the COUNT tokens of a block that wf_intern_block_scan has left in one queue by their classes. Returns how many long names there are
// now, behind the NXLONG of the blocks before.
BUSTER_WF_WARM_FE
static uint32_t wf_intern_sort_rest(WfEngine* eng, uint32_t seg_base, uint32_t count, uint32_t nint1, uint32_t nxlong)
{
    WfTileWork* const work = eng->tile->work;
    const uint16_t* const restrict rest = wf_queue(eng, work, WF_QUEUE_REST);
    const uint8_t* const restrict rest_class = (const uint8_t*)wf_queue(eng, work, WF_QUEUE_CLASS);
    uint16_t* const restrict int2 = wf_queue(eng, work, WF_QUEUE_INT2);
    uint16_t* const restrict int3 = wf_queue(eng, work, WF_QUEUE_INT3);
    uint16_t* const restrict int4p = wf_queue(eng, work, WF_QUEUE_INT4P);
    uint16_t* const restrict long_names = wf_queue(eng, work, WF_QUEUE_LONG);
    uint32_t n2 = 0u;
    uint32_t n3 = 0u;
    uint32_t n4 = 0u;
    for (uint32_t i = 0u; i < count; i += 32u)
    {
        const uint32_t left = count - i;
        const __mmask32 live = _bzhi_u32(UINT32_MAX, left < 32u ? left : 32u);
        const __m512i idxs = _mm512_loadu_si512((const void*)(rest + i));
        const __m256i classes = _mm256_loadu_si256((const __m256i*)(rest_class + i));
        const __mmask32 two = _mm256_mask_cmpeq_epi8_mask(live, classes, _mm256_set1_epi8(2));
        const __mmask32 three = _mm256_mask_cmpeq_epi8_mask(live, classes, _mm256_set1_epi8(3));
        const __mmask32 more = _mm256_mask_cmpeq_epi8_mask(live, classes, _mm256_set1_epi8((char)BUSTER_WF_REST_LONG_NUMBER));
        const __mmask32 names = _mm256_mask_cmpeq_epi8_mask(live, classes, _mm256_set1_epi8((char)BUSTER_WF_REST_LONG_NAME));
        _mm512_storeu_si512((void*)(int2 + n2), wf_intern_pick(two, idxs));
        _mm512_storeu_si512((void*)(int3 + n3), wf_intern_pick(three, idxs));
        _mm512_storeu_si512((void*)(int4p + n4), wf_intern_pick(more, idxs));
        _mm512_storeu_si512((void*)(long_names + nxlong), wf_intern_pick(names, idxs));
        n2 += _mm_popcnt_u32(_cvtmask32_u32(two));
        n3 += _mm_popcnt_u32(_cvtmask32_u32(three));
        n4 += _mm_popcnt_u32(_cvtmask32_u32(more));
        nxlong += _mm_popcnt_u32(_cvtmask32_u32(names));
    }
    if ((nint1 | n2 | n3 | n4) != 0u)
    {
        wf_parse_ints_batch(eng, seg_base, nint1, n2, n3, n4);
    }
    return nxlong;
}

// Queues the names and numbers of the tokens from blk_start to blk_end by their lengths, 64 tokens at a time, joins the parts of floating
// constants and reads the numbers. Only what is rare in most programs has a branch: a group of 64 has a number of two digits or a name of
// more than 24 bytes too often to skip it and too seldom to expect it, so those go to one queue, which is sorted once for the block.
// Returns the number of names of at most 8 bytes, and that of those of at most 24 times 65,536.
BUSTER_WF_HOT_FE
static uint32_t wf_intern_block_scan(WfEngine* eng, uint32_t seg_base, uint32_t blk_start, uint32_t blk_end, uint32_t count, bool saw_char, bool* saw_float_hole, uint32_t* io_nxlong)
{
    WfTile* const restrict tile = eng->tile;
    uint16_t* const restrict queue_short = wf_queue(eng, tile->work, WF_QUEUE_SHORT);
    uint16_t* const restrict queue_medium = wf_queue(eng, tile->work, WF_QUEUE_MEDIUM);
    uint16_t* const restrict queue_digit = wf_queue(eng, tile->work, WF_QUEUE_DIGIT);
    uint16_t* const restrict queue_rest = wf_queue(eng, tile->work, WF_QUEUE_REST);
    uint8_t* const restrict queue_class = (uint8_t*)wf_queue(eng, tile->work, WF_QUEUE_CLASS);
    uint8_t* const restrict short_lens = wf_queue_lens(eng, tile->work, false);
    uint8_t* const restrict medium_lens = wf_queue_lens(eng, tile->work, true);
    uint8_t* const restrict kinds = tile->kind;
    const uint8_t* const restrict lens = tile->tok_len;
    const __m512i v1 = _mm512_set1_epi8(1);
    const __m512i vident = v1;
    const __m512i vint = _mm512_set1_epi8(WF_TOK_INT);
    const __m512i vdot = _mm512_set1_epi8(WF_TOK_DOT);
    const __m512i v8 = _mm512_set1_epi8(8);
    const __m512i v24 = _mm512_set1_epi8(24);
    const __m512i iota = _mm512_load_si512((const void*)wf_iota64);
    _Static_assert(WF_TOK_IDENT == 1 && WF_TOK_CHAR != 0, "the kinds that are compared here");
    uint32_t n8 = 0u;
    uint32_t n24 = 0u;
    uint32_t n1 = 0u;
    uint32_t nrest = 0u;
    uint64_t live = UINT64_MAX << (blk_start & 63u);
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t i = blk_start & ~63u; i < blk_end; i += 64u)
    {
        const uint32_t left = blk_end - i;
        live = _bzhi_u64(live, left < 64u ? left : 64u);
        __m512i group = _mm512_load_si512((const void*)(kinds + i));
        __mmask64 numbers = _mm512_mask_cmpeq_epi8_mask(live, group, vint);
        if (BUSTER_UNLIKELY(_mm_popcnt_u64(_cvtmask64_u64(numbers)) >= 20))
        {
            _Static_assert(WF_TOK_RBRACE == WF_TOK_LBRACE + 1, "consecutive brace tokens");
            const uint64_t braces = _mm512_cmple_epu8_mask(_mm512_sub_epi8(group, _mm512_set1_epi8(WF_TOK_LBRACE)), v1);
            const uint64_t commas = _mm512_cmpeq_epi8_mask(group, _mm512_set1_epi8(WF_TOK_COMMA));
            if ((_cvtmask64_u64(numbers) | ((braces | commas) & live)) == UINT64_MAX && (i + 64u >= count || kinds[i + 64u] != WF_TOK_DOT) &&
                wf_intern_decimal_block(eng->src, tile->data + i, lens + i, _cvtmask64_u64(numbers)))
            {
                continue;
            }
        }
        const __m512i after = _mm512_loadu_si512((const void*)(kinds + i + 1u));
        const __mmask64 before_dot = _mm512_mask_cmpeq_epi8_mask(numbers, after, vdot);
        const __mmask64 before_number = _mm512_mask_cmpeq_epi8_mask(_mm512_mask_cmpeq_epi8_mask(live, group, vdot), after, vint);
        if (BUSTER_UNLIKELY(_kortestz_mask64_u8(before_dot, before_number) == 0u))
        {
            *saw_float_hole |= wf_intern_join_floats_cold(eng, i, count, _cvtmask64_u64(_kor_mask64(before_dot, before_number)));
            group = _mm512_load_si512((const void*)(kinds + i));
            numbers = _mm512_mask_cmpeq_epi8_mask(live, group, vint);
        }
        if (BUSTER_UNLIKELY(saw_char))
        {
            _mm512_store_si512((void*)(kinds + i), _mm512_mask_mov_epi8(group, _mm512_mask_cmpeq_epi8_mask(live, group, _mm512_set1_epi8(WF_TOK_CHAR)), vint));
        }
        const __m512i lengths = _mm512_load_si512((const void*)(lens + i));
        const __mmask64 names = _mm512_mask_cmpeq_epi8_mask(live, group, vident);
        const __mmask64 shorts = _mm512_mask_cmple_epu8_mask(names, lengths, v8);
        const __mmask64 to_24 = _mm512_mask_cmple_epu8_mask(names, lengths, v24);
        const __mmask64 mediums = _kandn_mask64(shorts, to_24);
        const __mmask64 digits = _mm512_mask_cmpeq_epi8_mask(numbers, lengths, v1);
        const __mmask64 rest = _kandn_mask64(_kor_mask64(to_24, digits), _kor_mask64(names, numbers));
        const __m512i base = _mm512_set1_epi16((short)i);
        const __m512i classes = _mm512_mask_mov_epi8(_mm512_min_epu8(lengths, _mm512_set1_epi8((char)BUSTER_WF_REST_LONG_NUMBER)), names, _mm512_set1_epi8((char)BUSTER_WF_REST_LONG_NAME));
        _mm512_storeu_si512((void*)(short_lens + n8), _mm512_maskz_compress_epi8(shorts, lengths));
        _mm512_storeu_si512((void*)(medium_lens + n24), _mm512_maskz_compress_epi8(mediums, lengths));
        _mm512_storeu_si512((void*)(queue_class + nrest), _mm512_maskz_compress_epi8(rest, classes));
        n8 = wf_emit_idx_zmm(queue_short, n8, shorts, iota, base);
        n24 = wf_emit_idx_zmm(queue_medium, n24, mediums, iota, base);
        n1 = wf_emit_idx_zmm(queue_digit, n1, digits, iota, base);
        nrest = wf_emit_idx_zmm(queue_rest, nrest, rest, iota, base);
        live = UINT64_MAX;
    }
    if ((n1 | nrest) != 0u)
    {
        *io_nxlong = wf_intern_sort_rest(eng, seg_base, nrest, n1, *io_nxlong);
    }
    return n8 | (n24 << 16);
}

// The COUNT names of more than 24 bytes in their queue, 64 at a time.
static inline __attribute__((always_inline)) void wf_intern_long_names(WfEngine* eng, uint32_t seg_base, uint32_t count, bool tag)
{
    WfTile* const tile = eng->tile;
    eng->stats.total_idents += count;
    for (uint32_t b = 0u; b < count; b += 64u)
    {
        const uint32_t n = b + 64u < count ? 64u : count - b;
        const uint16_t* const restrict at = wf_queue(eng, tile->work, WF_QUEUE_LONG) + b;
        wf_intern_batch_t1l(eng, seg_base, at, n);
        for (uint32_t j = 0u; tag && j < n && !eng->failed; j += 1u)
        {
            const uint32_t idx = seg_base + at[j];
            tile->kind[idx] = wf_batch_tag_macro_kind(eng->is_macro_bits, tile->data[idx], tile->kind[idx]);
        }
    }
}

// The names and numbers of the tile's tokens from START_COUNT on, a block at a time. With TAG a name gets the kind of a macro if it is one now.
static inline __attribute__((always_inline)) void wf_intern_blocks(WfEngine* eng, uint32_t start_count, bool tag)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const bool saw_char = tile->saw_char;
    bool saw_float_hole = false;
    uint32_t nxlong = 0u;
    uint32_t seg_base = start_count & ~0xffffu;
    uint32_t blk_start = start_count;
    while (blk_start < count)
    {
        seg_base = blk_start & ~0xffffu;
        const uint32_t seg_end = seg_base + 65536u;
        const uint32_t aligned_end = (blk_start & ~63u) + eng->intern_block;
        uint32_t blk_end = aligned_end < count ? aligned_end : count;
        if (BUSTER_UNLIKELY(blk_end > seg_end))
        {
            blk_end = seg_end;
        }
        const uint32_t packed = wf_intern_block_scan(eng, seg_base, blk_start, blk_end, count, saw_char, &saw_float_hole, &nxlong);
        const uint32_t n_id8 = packed & 0xffffu;
        const uint32_t n_id24 = packed >> 16;
        eng->stats.total_idents += n_id8 + n_id24;
        if (BUSTER_LIKELY(n_id8 != 0u))
        {
            (tag ? wf_intern_batch_t1s_4w_mac : wf_intern_batch_t1s_4w)(eng, seg_base, wf_queue(eng, tile->work, WF_QUEUE_SHORT), wf_queue_lens(eng, tile->work, false), n_id8);
        }
        if (n_id24 != 0u)
        {
            (tag ? wf_intern_batch_t1_2w_mac : wf_intern_batch_t1_2w)(eng, seg_base, wf_queue(eng, tile->work, WF_QUEUE_MEDIUM), wf_queue_lens(eng, tile->work, true), n_id24);
        }
        if (BUSTER_LIKELY((n_id8 | n_id24) != 0u))
        {
            eng->stats.l1_hits += n_id8 + n_id24;
            wf_intern_missed(eng, seg_base, blk_start, blk_end, tag);
        }
        if (BUSTER_UNLIKELY(nxlong >= eng->intern_block || (blk_end == seg_end && nxlong != 0u)))
        {
            wf_intern_long_names(eng, seg_base, nxlong, tag);
            nxlong = 0u;
        }
        blk_start = blk_end;
    }
    if (BUSTER_UNLIKELY(nxlong != 0u))
    {
        wf_intern_long_names(eng, seg_base, nxlong, tag);
    }
    if (BUSTER_UNLIKELY(saw_float_hole || tile->exp_hole != 0u))
    {
        if ((tile->exp_hole & 2u) != 0u)
        {
            wf_number_tails_cold(eng, start_count);
        }
        tile->exp_hole = 0u;
        wf_move_lex_runs(eng, start_count);
        wf_compact_skipped_cold(tile, start_count);
    }
}

// For a batch of files, whose identifiers last longer than their macros.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_tile_batch_mac_cold(WfEngine* eng, uint32_t start_count)
{
    wf_intern_blocks(eng, start_count, true);
}

BUSTER_WF_HOT_FE
static void wf_intern_tile(WfEngine* eng, uint32_t start_count)
{
#if BUSTER_WF_CHECK_TABLES
    if (eng->tile->work == &eng->tile_queues && eng->mop_count != 0u)
    {
        abort(); // code still waits where the queues are
    }
#endif
    if (BUSTER_UNLIKELY(eng->batch_ident_persist && eng->has_macros))
    {
        wf_intern_tile_batch_mac_cold(eng, start_count);
    }
    else
    {
        wf_intern_blocks(eng, start_count, false);
    }
#if BUSTER_WF_CHECK_TABLES
    memset(eng->tile->work, 0xa5, sizeof(WfTileWork)); // the micro-ops or the masks of the structure have this memory next
#endif
}

// The library's functions that have a builtin's name, too: __builtin_NAME (#6555). A use of one declares it.
typedef struct WfLibraryBuiltin WfLibraryBuiltin;
struct WfLibraryBuiltin
{
    char name[16]; // zeros behind it
    char type[16]; // the result, the parameters, `.` for more arguments and `!` for a function that doesn't return
};
_Static_assert(sizeof(WfLibraryBuiltin) == 32u, "a name is a vector that wf_library_builtin_find_cold compares");

// No name has a `_`, and `trap` is none of them, which wf_library_function_find_cold relies on.
// v void, i int, l long, L long long, z size_t, f float, d double, D long double, p void*, P const void*, c char*, C const char*, I int*,
// E double*. A FILE* and a va_list are p: nothing declares the first, and the second is an array that becomes a pointer.
static const WfLibraryBuiltin wf_library_builtins[] __attribute__((aligned(64))) = {
    { "printf", "iC." },
    { "sprintf", "icC." },
    { "snprintf", "iczC." },
    { "vprintf", "iCp" },
    { "vsprintf", "icCp" },
    { "vsnprintf", "iczCp" },
    { "fprintf", "ipC." },
    { "vfprintf", "ipCp" },
    { "scanf", "iC." },
    { "sscanf", "iCC." },
    { "puts", "iC" },
    { "putchar", "ii" },
    { "abort", "v!" },
    { "exit", "vi!" },
    { "malloc", "pz" },
    { "calloc", "pzz" },
    { "realloc", "ppz" },
    { "free", "vp" },
    { "memcpy", "ppPz" },
    { "mempcpy", "ppPz" },
    { "memmove", "ppPz" },
    { "memset", "ppiz" },
    { "memcmp", "iPPz" },
    { "memchr", "pPiz" },
    { "bcmp", "iPPz" },
    { "bcopy", "vPpz" },
    { "bzero", "vpz" },
    { "strlen", "zC" },
    { "strcmp", "iCC" },
    { "strncmp", "iCCz" },
    { "strcasecmp", "iCC" },
    { "strncasecmp", "iCCz" },
    { "strcpy", "ccC" },
    { "strncpy", "ccCz" },
    { "stpcpy", "ccC" },
    { "stpncpy", "ccCz" },
    { "strcat", "ccC" },
    { "strncat", "ccCz" },
    { "strchr", "cCi" },
    { "strrchr", "cCi" },
    { "index", "cCi" },
    { "rindex", "cCi" },
    { "strstr", "cCC" },
    { "strpbrk", "cCC" },
    { "strspn", "zCC" },
    { "strcspn", "zCC" },
    { "strdup", "cC" },
    { "strndup", "cCz" },
    { "abs", "ii" },
    { "labs", "ll" },
    { "llabs", "LL" },
    { "fabsl", "DD" },
    { "sqrt", "dd" },
    { "sqrtf", "ff" },
    { "sqrtl", "DD" },
    { "cbrt", "dd" },
    { "cbrtf", "ff" },
    { "cbrtl", "DD" },
    { "sin", "dd" },
    { "sinf", "ff" },
    { "sinl", "DD" },
    { "cos", "dd" },
    { "cosf", "ff" },
    { "cosl", "DD" },
    { "tan", "dd" },
    { "tanf", "ff" },
    { "tanl", "DD" },
    { "asin", "dd" },
    { "asinf", "ff" },
    { "asinl", "DD" },
    { "acos", "dd" },
    { "acosf", "ff" },
    { "acosl", "DD" },
    { "atan", "dd" },
    { "atanf", "ff" },
    { "atanl", "DD" },
    { "sinh", "dd" },
    { "sinhf", "ff" },
    { "sinhl", "DD" },
    { "cosh", "dd" },
    { "coshf", "ff" },
    { "coshl", "DD" },
    { "tanh", "dd" },
    { "tanhf", "ff" },
    { "tanhl", "DD" },
    { "asinh", "dd" },
    { "asinhf", "ff" },
    { "asinhl", "DD" },
    { "acosh", "dd" },
    { "acoshf", "ff" },
    { "acoshl", "DD" },
    { "atanh", "dd" },
    { "atanhf", "ff" },
    { "atanhl", "DD" },
    { "exp", "dd" },
    { "expf", "ff" },
    { "expl", "DD" },
    { "exp2", "dd" },
    { "exp2f", "ff" },
    { "exp2l", "DD" },
    { "expm1", "dd" },
    { "expm1f", "ff" },
    { "expm1l", "DD" },
    { "log", "dd" },
    { "logf", "ff" },
    { "logl", "DD" },
    { "log2", "dd" },
    { "log2f", "ff" },
    { "log2l", "DD" },
    { "log10", "dd" },
    { "log10f", "ff" },
    { "log10l", "DD" },
    { "log1p", "dd" },
    { "log1pf", "ff" },
    { "log1pl", "DD" },
    { "logb", "dd" },
    { "logbf", "ff" },
    { "logbl", "DD" },
    { "erf", "dd" },
    { "erff", "ff" },
    { "erfl", "DD" },
    { "erfc", "dd" },
    { "erfcf", "ff" },
    { "erfcl", "DD" },
    { "tgamma", "dd" },
    { "tgammaf", "ff" },
    { "tgammal", "DD" },
    { "lgamma", "dd" },
    { "lgammaf", "ff" },
    { "lgammal", "DD" },
    { "floorf", "ff" },
    { "floorl", "DD" },
    { "ceilf", "ff" },
    { "ceill", "DD" },
    { "trunc", "dd" },
    { "truncf", "ff" },
    { "truncl", "DD" },
    { "round", "dd" },
    { "roundf", "ff" },
    { "roundl", "DD" },
    { "rint", "dd" },
    { "rintf", "ff" },
    { "rintl", "DD" },
    { "nearbyint", "dd" },
    { "nearbyintf", "ff" },
    { "nearbyintl", "DD" },
    { "pow", "ddd" },
    { "powf", "fff" },
    { "powl", "DDD" },
    { "atan2", "ddd" },
    { "atan2f", "fff" },
    { "atan2l", "DDD" },
    { "fmin", "ddd" },
    { "fminf", "fff" },
    { "fminl", "DDD" },
    { "fmax", "ddd" },
    { "fmaxf", "fff" },
    { "fmaxl", "DDD" },
    { "fmod", "ddd" },
    { "fmodf", "fff" },
    { "fmodl", "DDD" },
    { "remainder", "ddd" },
    { "remainderf", "fff" },
    { "remainderl", "DDD" },
    { "copysign", "ddd" },
    { "copysignf", "fff" },
    { "copysignl", "DDD" },
    { "hypot", "ddd" },
    { "hypotf", "fff" },
    { "hypotl", "DDD" },
    { "fdim", "ddd" },
    { "fdimf", "fff" },
    { "fdiml", "DDD" },
    { "nextafter", "ddd" },
    { "nextafterf", "fff" },
    { "nextafterl", "DDD" },
    { "fma", "dddd" },
    { "fmaf", "ffff" },
    { "fmal", "DDDD" },
    { "ldexp", "ddi" },
    { "ldexpf", "ffi" },
    { "ldexpl", "DDi" },
    { "scalbn", "ddi" },
    { "scalbnf", "ffi" },
    { "scalbnl", "DDi" },
    { "frexp", "ddI" },
    { "frexpf", "ffI" },
    { "frexpl", "DDI" },
    { "modf", "ddE" },
    { "ilogb", "id" },
    { "ilogbf", "if" },
    { "ilogbl", "iD" },
    { "lrint", "ld" },
    { "lrintf", "lf" },
    { "lrintl", "lD" },
    { "lround", "ld" },
    { "lroundf", "lf" },
    { "lroundl", "lD" },
    { "llrint", "Ld" },
    { "llrintf", "Lf" },
    { "llrintl", "LD" },
    { "llround", "Ld" },
    { "llroundf", "Lf" },
    { "llroundl", "LD" },
};

// The row of the library function that the LEN bytes at NAME name, or NULL.
BUSTER_WF_PRESERVE_COLD
static const WfLibraryBuiltin* wf_library_function_find_cold(const char* name, uint32_t len)
{
    const WfLibraryBuiltin* result = NULL;
    if (len != 0u && len < sizeof(result->name))
    {
        const __m128i want = _mm_maskz_loadu_epi8((__mmask16)_bzhi_u32(~0u, len), name);
        // What is looked up and isn't here is nearly always one of the processor's, `__builtin_ia32_pause`, of which headers full of intrinsics name
        // hundreds, or `__builtin_trap`, which each use of many an assertion macro ends in.
        const __m128i trap = _mm_setr_epi8('t', 'r', 'a', 'p', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        const bool other = _mm_movemask_epi8(_mm_cmpeq_epi8(want, _mm_set1_epi8('_'))) != 0 || _mm_movemask_epi8(_mm_cmpeq_epi8(want, trap)) == 0xffff;
        for (uint32_t i = 0u; !other && i < sizeof(wf_library_builtins) / sizeof(wf_library_builtins[0]) && result == NULL; i += 1u)
        {
            const __m128i row = _mm_load_si128((const __m128i*)(const void*)wf_library_builtins[i].name);
            result = _mm_movemask_epi8(_mm_cmpeq_epi8(row, want)) == 0xffff ? &wf_library_builtins[i] : NULL;
        }
    }
    return result;
}

// The row of the library function that the LEN bytes at NAME name as a builtin, or NULL.
BUSTER_WF_PRESERVE_COLD
static const WfLibraryBuiltin* wf_library_builtin_find_cold(const char* name, uint32_t len)
{
    return len > 10u && memcmp(name, "__builtin_", 10u) == 0 ? wf_library_function_find_cold(name + 10u, len - 10u) : NULL;
}

// The same for identifier ID.
static inline const WfLibraryBuiltin* wf_library_builtin_of(const WfEngine* eng, uint32_t id)
{
    const uint32_t len = id != 0u && id <= eng->ident_count ? (uint32_t)eng->ident_str_len[id] : 0u;
    return len != 0u ? wf_library_builtin_find_cold((const char*)wf_ident_ptr(eng, id), len) : NULL;
}

// GNU __atomic_* builtins without dedicated keyword tokens (#5565). One aligned table drives __has_builtin,
// type inference, constant folding, -O0 lowering, and B1.
typedef enum WfAtomicBuiltinKind : uint8_t
{
    WF_AB_AND_FETCH,
    WF_AB_OR_FETCH,
    WF_AB_XOR_FETCH,
    WF_AB_NAND_FETCH,
    WF_AB_FETCH_NAND,
    WF_AB_LOAD,
    WF_AB_STORE,
    WF_AB_EXCHANGE,
    WF_AB_COMPARE_EXCHANGE,
    WF_AB_THREAD_FENCE,
    WF_AB_SIGNAL_FENCE,
    WF_AB_TEST_AND_SET,
    WF_AB_CLEAR,
    WF_AB_ALWAYS_LOCK_FREE,
    WF_AB_IS_LOCK_FREE,
    WF_AB_COUNT,
} WfAtomicBuiltinKind;

typedef enum WfAtomicRet : uint8_t
{
    WF_AB_RET_VOID,
    WF_AB_RET_BOOL,
    WF_AB_RET_OBJECT,
} WfAtomicRet;

typedef struct WfAtomicBuiltin WfAtomicBuiltin;
struct WfAtomicBuiltin
{
    char name[24]; // suffix after "__atomic_", zero-padded
    uint8_t kind;  // WfAtomicBuiltinKind
    uint8_t ret;   // WfAtomicRet
    uint8_t least;
    uint8_t most;
    uint8_t pad[4];
};
_Static_assert(sizeof(WfAtomicBuiltin) == 32u, "a row is a vector that wf_atomic_builtin_find_cold compares");

static const WfAtomicBuiltin wf_atomic_builtins[WF_AB_COUNT] __attribute__((aligned(64))) = {
    [WF_AB_AND_FETCH] = { "and_fetch", WF_AB_AND_FETCH, WF_AB_RET_OBJECT, 3u, 3u, { 0u } },
    [WF_AB_OR_FETCH] = { "or_fetch", WF_AB_OR_FETCH, WF_AB_RET_OBJECT, 3u, 3u, { 0u } },
    [WF_AB_XOR_FETCH] = { "xor_fetch", WF_AB_XOR_FETCH, WF_AB_RET_OBJECT, 3u, 3u, { 0u } },
    [WF_AB_NAND_FETCH] = { "nand_fetch", WF_AB_NAND_FETCH, WF_AB_RET_OBJECT, 3u, 3u, { 0u } },
    [WF_AB_FETCH_NAND] = { "fetch_nand", WF_AB_FETCH_NAND, WF_AB_RET_OBJECT, 3u, 3u, { 0u } },
    [WF_AB_LOAD] = { "load", WF_AB_LOAD, WF_AB_RET_VOID, 3u, 3u, { 0u } },
    [WF_AB_STORE] = { "store", WF_AB_STORE, WF_AB_RET_VOID, 3u, 3u, { 0u } },
    [WF_AB_EXCHANGE] = { "exchange", WF_AB_EXCHANGE, WF_AB_RET_VOID, 4u, 4u, { 0u } },
    [WF_AB_COMPARE_EXCHANGE] = { "compare_exchange", WF_AB_COMPARE_EXCHANGE, WF_AB_RET_BOOL, 6u, 6u, { 0u } },
    [WF_AB_THREAD_FENCE] = { "thread_fence", WF_AB_THREAD_FENCE, WF_AB_RET_VOID, 1u, 1u, { 0u } },
    [WF_AB_SIGNAL_FENCE] = { "signal_fence", WF_AB_SIGNAL_FENCE, WF_AB_RET_VOID, 1u, 1u, { 0u } },
    [WF_AB_TEST_AND_SET] = { "test_and_set", WF_AB_TEST_AND_SET, WF_AB_RET_BOOL, 2u, 2u, { 0u } },
    [WF_AB_CLEAR] = { "clear", WF_AB_CLEAR, WF_AB_RET_VOID, 2u, 2u, { 0u } },
    [WF_AB_ALWAYS_LOCK_FREE] = { "always_lock_free", WF_AB_ALWAYS_LOCK_FREE, WF_AB_RET_BOOL, 2u, 2u, { 0u } },
    [WF_AB_IS_LOCK_FREE] = { "is_lock_free", WF_AB_IS_LOCK_FREE, WF_AB_RET_BOOL, 2u, 2u, { 0u } },
};

// The row of the named __atomic_* builtin that the LEN bytes at NAME spell, or NULL.
BUSTER_WF_PRESERVE_COLD
static const WfAtomicBuiltin* wf_atomic_builtin_find_cold(const char* name, uint32_t len)
{
    const WfAtomicBuiltin* result = NULL;
    if (len > 9u && len < 9u + sizeof(result->name) && memcmp(name, "__atomic_", 9u) == 0)
    {
        const __m256i want = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(~0u, len - 9u), name + 9u);
        for (uint32_t i = 0u; i < WF_AB_COUNT && result == NULL; i += 1u)
        {
            const __m256i row = _mm256_load_si256((const __m256i*)(const void*)&wf_atomic_builtins[i]);
            result = _mm256_mask_cmpneq_epi8_mask(0xffffffu, row, want) == 0u ? &wf_atomic_builtins[i] : NULL;
        }
    }
    return result;
}

static inline const WfAtomicBuiltin* wf_atomic_builtin_of(const WfEngine* eng, uint32_t id)
{
    const uint32_t len = id != 0u && id <= eng->ident_count ? (uint32_t)eng->ident_str_len[id] : 0u;
    return len != 0u ? wf_atomic_builtin_find_cold((const char*)wf_ident_ptr(eng, id), len) : NULL;
}

// Whether NAME[0..len) is any supported __atomic_* builtin (named or keyword), for __has_builtin.
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_has_builtin_cold(const char* name, uint32_t len)
{
    static const char kw_names[11][32] __attribute__((aligned(64))) = {
        "load_n", "store_n", "exchange_n", "compare_exchange_n",
        "add_fetch", "sub_fetch", "fetch_add", "fetch_sub", "fetch_or", "fetch_and", "fetch_xor",
    };
    bool found = wf_atomic_builtin_find_cold(name, len) != NULL;
    if (!found && len > 9u && len < 9u + 24u && memcmp(name, "__atomic_", 9u) == 0)
    {
        const __m256i want = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(~0u, len - 9u), name + 9u);
        for (uint32_t i = 0u; i < 11u && !found; i += 1u)
        {
            const __m256i row = _mm256_load_si256((const __m256i*)(const void*)kw_names[i]);
            found = _mm256_mask_cmpneq_epi8_mask(0xffffffu, row, want) == 0u;
        }
    }
    return found;
}

typedef enum WfSyncBuiltinKind
{
    WF_SYNC_FETCH_AND_ADD,
    WF_SYNC_FETCH_AND_SUB,
    WF_SYNC_FETCH_AND_OR,
    WF_SYNC_FETCH_AND_AND,
    WF_SYNC_FETCH_AND_XOR,
    WF_SYNC_FETCH_AND_NAND,
    WF_SYNC_ADD_AND_FETCH,
    WF_SYNC_SUB_AND_FETCH,
    WF_SYNC_OR_AND_FETCH,
    WF_SYNC_AND_AND_FETCH,
    WF_SYNC_XOR_AND_FETCH,
    WF_SYNC_NAND_AND_FETCH,
    WF_SYNC_BOOL_CAS,
    WF_SYNC_VAL_CAS,
    WF_SYNC_LOCK_TEST_AND_SET,
    WF_SYNC_LOCK_RELEASE,
} WfSyncBuiltinKind;

typedef struct WfSyncBuiltin WfSyncBuiltin;
struct __attribute__((aligned(32))) WfSyncBuiltin
{
    char name[24];
    uint8_t kind;
    uint8_t ret;   // WfAtomicRet
    uint8_t least;
    uint8_t pad[5];
};
_Static_assert(sizeof(WfSyncBuiltin) == 32u, "a row is one 256-bit vector for wf_sync_builtin_find_cold");

// The legacy __sync_* builtins other than the keyword __sync_synchronize (#5565), keyed by the suffix behind "__sync_".
static const WfSyncBuiltin wf_sync_builtins[] = {
    { "fetch_and_add", WF_SYNC_FETCH_AND_ADD, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "fetch_and_sub", WF_SYNC_FETCH_AND_SUB, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "fetch_and_or", WF_SYNC_FETCH_AND_OR, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "fetch_and_and", WF_SYNC_FETCH_AND_AND, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "fetch_and_xor", WF_SYNC_FETCH_AND_XOR, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "fetch_and_nand", WF_SYNC_FETCH_AND_NAND, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "add_and_fetch", WF_SYNC_ADD_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "sub_and_fetch", WF_SYNC_SUB_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "or_and_fetch", WF_SYNC_OR_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "and_and_fetch", WF_SYNC_AND_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "xor_and_fetch", WF_SYNC_XOR_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "nand_and_fetch", WF_SYNC_NAND_AND_FETCH, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "bool_compare_and_swap", WF_SYNC_BOOL_CAS, WF_AB_RET_BOOL, 3u, { 0u } },
    { "val_compare_and_swap", WF_SYNC_VAL_CAS, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "lock_test_and_set", WF_SYNC_LOCK_TEST_AND_SET, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "lock_release", WF_SYNC_LOCK_RELEASE, WF_AB_RET_VOID, 1u, { 0u } },
};

// The row of the __sync_* builtin that the LEN bytes at NAME name, or NULL.
BUSTER_WF_PRESERVE_COLD
static const WfSyncBuiltin* wf_sync_builtin_find_cold(const char* name, uint32_t len)
{
    const WfSyncBuiltin* result = NULL;
    if (len > 7u && len < 7u + sizeof(result->name) && memcmp(name, "__sync_", 7u) == 0)
    {
        const uint32_t slen = len - 7u;
        const __m256i want = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(~0u, slen), name + 7u);
        const __mmask32 key_mask = (__mmask32)0x00FFFFFFu;
        for (uint32_t i = 0u; i < sizeof(wf_sync_builtins) / sizeof(wf_sync_builtins[0]) && result == NULL; i += 1u)
        {
            const __m256i row = _mm256_load_si256((const __m256i*)(const void*)wf_sync_builtins[i].name);
            result = _mm256_mask_cmpneq_epi8_mask(key_mask, row, want) == 0u ? &wf_sync_builtins[i] : NULL;
        }
    }
    return result;
}

// The same for identifier ID.
static inline const WfSyncBuiltin* wf_sync_builtin_of(const WfEngine* eng, uint32_t id)
{
    const uint32_t len = id != 0u && id <= eng->ident_count ? (uint32_t)eng->ident_str_len[id] : 0u;
    return len != 0u ? wf_sync_builtin_find_cold((const char*)wf_ident_ptr(eng, id), len) : NULL;
}

// Whether NAME[0..len) is any supported __sync_* builtin (for __has_builtin).
BUSTER_WF_PRESERVE_COLD
static bool wf_sync_has_builtin_cold(const char* name, uint32_t len)
{
    return (len == 18u && memcmp(name, "__sync_synchronize", 18u) == 0) || wf_sync_builtin_find_cold(name, len) != NULL;
}

typedef enum WfC11AtomicKind
{
    WF_C11_INIT,
    WF_C11_LOAD,
    WF_C11_STORE,
    WF_C11_EXCHANGE,
    WF_C11_CMPXCHG_STRONG,
    WF_C11_CMPXCHG_WEAK,
    WF_C11_FETCH_ADD,
    WF_C11_FETCH_SUB,
    WF_C11_FETCH_OR,
    WF_C11_FETCH_XOR,
    WF_C11_FETCH_AND,
    WF_C11_FETCH_NAND,
    WF_C11_THREAD_FENCE,
    WF_C11_SIGNAL_FENCE,
    WF_C11_IS_LOCK_FREE,
} WfC11AtomicKind;

typedef struct WfC11AtomicBuiltin WfC11AtomicBuiltin;
struct __attribute__((aligned(32))) WfC11AtomicBuiltin
{
    char name[24];
    uint8_t kind;
    uint8_t ret;
    uint8_t nargs;
    uint8_t pad[5];
};
_Static_assert(sizeof(WfC11AtomicBuiltin) == 32u, "a row is one 256-bit vector for wf_c11_atomic_find_cold");

// The 15 C11 __c11_atomic_* builtins backing <stdatomic.h> (#5565), keyed by the suffix behind "__c11_atomic_".
static const WfC11AtomicBuiltin wf_c11_atomic_builtins[] = {
    { "init", WF_C11_INIT, WF_AB_RET_VOID, 2u, { 0u } },
    { "load", WF_C11_LOAD, WF_AB_RET_OBJECT, 2u, { 0u } },
    { "store", WF_C11_STORE, WF_AB_RET_VOID, 3u, { 0u } },
    { "exchange", WF_C11_EXCHANGE, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "compare_exchange_strong", WF_C11_CMPXCHG_STRONG, WF_AB_RET_BOOL, 5u, { 0u } },
    { "compare_exchange_weak", WF_C11_CMPXCHG_WEAK, WF_AB_RET_BOOL, 5u, { 0u } },
    { "fetch_add", WF_C11_FETCH_ADD, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "fetch_sub", WF_C11_FETCH_SUB, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "fetch_or", WF_C11_FETCH_OR, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "fetch_xor", WF_C11_FETCH_XOR, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "fetch_and", WF_C11_FETCH_AND, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "fetch_nand", WF_C11_FETCH_NAND, WF_AB_RET_OBJECT, 3u, { 0u } },
    { "thread_fence", WF_C11_THREAD_FENCE, WF_AB_RET_VOID, 1u, { 0u } },
    { "signal_fence", WF_C11_SIGNAL_FENCE, WF_AB_RET_VOID, 1u, { 0u } },
    { "is_lock_free", WF_C11_IS_LOCK_FREE, WF_AB_RET_BOOL, 1u, { 0u } },
};

// The row of the __c11_atomic_* builtin that the LEN bytes at NAME name, or NULL.
BUSTER_WF_PRESERVE_COLD
static const WfC11AtomicBuiltin* wf_c11_atomic_find_cold(const char* name, uint32_t len)
{
    const WfC11AtomicBuiltin* result = NULL;
    if (len > 13u && len < 13u + sizeof(result->name) && memcmp(name, "__c11_atomic_", 13u) == 0)
    {
        const uint32_t slen = len - 13u;
        const __m256i want = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(~0u, slen), name + 13u);
        const __mmask32 key_mask = (__mmask32)0x00FFFFFFu;
        for (uint32_t i = 0u; i < sizeof(wf_c11_atomic_builtins) / sizeof(wf_c11_atomic_builtins[0]) && result == NULL; i += 1u)
        {
            const __m256i row = _mm256_load_si256((const __m256i*)(const void*)wf_c11_atomic_builtins[i].name);
            result = _mm256_mask_cmpneq_epi8_mask(key_mask, row, want) == 0u ? &wf_c11_atomic_builtins[i] : NULL;
        }
    }
    return result;
}

// The same for identifier ID.
static inline const WfC11AtomicBuiltin* wf_c11_atomic_of(const WfEngine* eng, uint32_t id)
{
    const uint32_t len = id != 0u && id <= eng->ident_count ? (uint32_t)eng->ident_str_len[id] : 0u;
    return len != 0u ? wf_c11_atomic_find_cold((const char*)wf_ident_ptr(eng, id), len) : NULL;
}

// Sizes always lock-free on baseline x86-64 (constant-folded by __c11_atomic_is_lock_free as clang does).
static inline bool wf_c11_is_lock_free_size(uint64_t sz)
{
    return sz == 0u || sz == 1u || sz == 2u || sz == 4u || sz == 8u;
}
