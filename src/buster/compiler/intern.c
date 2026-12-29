// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 2 Interner (#5103, Zen 5 AVX-512):
//   T1S: 1..8B 4-way SoA open-addressed sets (1-pass OOO, preserve_most miss handler).
//   T1M: 9..24B 2-way open-addressed sets (24-entry MAB-matched prefetch, 32-bit miss mask).
//   T1L: direct-mapped 25..56B ZMM cache (2,048 default / 8,192 unity) backed by 8-way AVX2 L2.
//   Single-TU compiles record zero-copy slices into eng->src (BUSTER_WF_IDENT_SRC_BIT) instead of copying to str_pool.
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

static const uint8_t wf_kw_tok_kind[BUSTER_WF_KW_COUNT + 1u] = {
    WF_TOK_IDENT,
    WF_TOK_KW_VOID,
    WF_TOK_KW_CHAR,
    WF_TOK_KW_SHORT,
    WF_TOK_KW_INT,
    WF_TOK_KW_LONG,
    WF_TOK_KW_UNSIGNED,
    WF_TOK_KW_SIGNED,
    WF_TOK_KW_STRUCT,
    WF_TOK_KW_UNION,
    WF_TOK_KW_ENUM,
    WF_TOK_KW_TYPEDEF,
    WF_TOK_KW_STATIC,
    WF_TOK_KW_EXTERN,
    WF_TOK_KW_CONST,
    WF_TOK_KW_VOLATILE,
    WF_TOK_KW_INLINE,
    WF_TOK_KW_RESTRICT,
    WF_TOK_KW_RETURN,
    WF_TOK_KW_IF,
    WF_TOK_KW_ELSE,
    WF_TOK_KW_WHILE,
    WF_TOK_KW_FOR,
    WF_TOK_KW_DO,
    WF_TOK_KW_BREAK,
    WF_TOK_KW_CONTINUE,
    WF_TOK_KW_SWITCH,
    WF_TOK_KW_CASE,
    WF_TOK_KW_DEFAULT,
    WF_TOK_KW_SIZEOF,
    WF_TOK_KW_GOTO,
    WF_TOK_KW_BOOL,
    WF_TOK_KW_FLOAT,
    WF_TOK_KW_DOUBLE,
    WF_TOK_KW_AUTO,
    WF_TOK_KW_REGISTER,
    WF_TOK_KW_ALIGNOF,
    WF_TOK_KW_GENERIC,
    WF_TOK_KW_STATIC_ASSERT,
    WF_TOK_KW_ATTRIBUTE,
    WF_TOK_KW_EXTENSION,
    WF_TOK_KW_ASM,
    WF_TOK_KW_INT128,
    WF_TOK_KW_COMPLEX,
    WF_TOK_KW_NORETURN,
    WF_TOK_KW_THREAD_LOCAL,
    WF_TOK_KW_ALIGNAS,
    WF_TOK_KW_TYPEOF,
    WF_TOK_KW_BUILTIN_VA_START,
    WF_TOK_KW_BUILTIN_VA_ARG,
    WF_TOK_KW_BUILTIN_VA_END,
    WF_TOK_KW_BUILTIN_VA_COPY,
    WF_TOK_KW_BUILTIN_OFFSETOF,
    WF_TOK_KW_BUILTIN_CLZLL,
    WF_TOK_KW_BUILTIN_CLZ,
    WF_TOK_KW_BUILTIN_CTZ,
    WF_TOK_KW_BUILTIN_CTZLL,
    WF_TOK_KW_BUILTIN_INFF,
    WF_TOK_KW_BUILTIN_INF,
    WF_TOK_KW_BUILTIN_NANF,
    WF_TOK_KW_BUILTIN_EXPECT,
    WF_TOK_KW_BUILTIN_BSWAP16,
    WF_TOK_KW_BUILTIN_BSWAP32,
    WF_TOK_KW_BUILTIN_BSWAP64,
    WF_TOK_KW_ATOMIC_LOAD_N,
    WF_TOK_KW_ATOMIC_STORE_N,
    WF_TOK_KW_SYNC_SYNCHRONIZE,
    WF_TOK_KW_BUILTIN_FLOOR,
    WF_TOK_KW_BUILTIN_CEIL,
    WF_TOK_KW_ATOMIC_EXCHANGE_N,
    WF_TOK_KW_ATOMIC_CMPXCHG_N,
    WF_TOK_KW_ATOMIC_ADD_FETCH,
    WF_TOK_KW_ATOMIC_SUB_FETCH,
    WF_TOK_KW_ATOMIC_FETCH_ADD,
    WF_TOK_KW_ATOMIC_FETCH_SUB,
    WF_TOK_KW_ATOMIC_FETCH_OR,
    WF_TOK_KW_ATOMIC_FETCH_AND,
    WF_TOK_KW_ATOMIC_FETCH_XOR,
    // Aliases:
    WF_TOK_KW_RESTRICT,
    WF_TOK_KW_RESTRICT,
    WF_TOK_KW_INLINE,
    WF_TOK_KW_INLINE,
    WF_TOK_KW_CONST,
    WF_TOK_KW_CONST,
    WF_TOK_KW_SIGNED,
    WF_TOK_KW_VOLATILE,
    WF_TOK_KW_ATTRIBUTE,
    WF_TOK_KW_ALIGNOF,
    WF_TOK_KW_ASM,
    WF_TOK_KW_SIGNED,
    WF_TOK_KW_VOLATILE,
    WF_TOK_KW_BUILTIN_INF,
    WF_TOK_KW_TYPEOF,
    WF_TOK_KW_THREAD_LOCAL,
};

#endif

#if BUSTER_WF_CXX
static inline uint8_t wf_kw_kind_for_eng(const WfEngine* eng, uint32_t id)
{
    return id <= BUSTER_CXX_WORD_COUNT ? eng->cxx.kind_of_word[id] : (uint8_t)WF_TOK_IDENT;
}
#else
static inline uint8_t wf_kw_kind_for_id(uint32_t id)
{
    uint8_t result;
    if (BUSTER_LIKELY(id <= BUSTER_WF_KW_COUNT))
    {
        result = wf_kw_tok_kind[id];
    }
    else if (id == BUSTER_WF_ASM_KW_ID)
    {
        result = WF_TOK_KW_ASM;
    }
    else if (id == BUSTER_WF_ATOMIC_KW_ID)
    {
        result = WF_TOK_KW_AUTO;
    }
    else
    {
        result = WF_TOK_IDENT;
    }
    return result;
}

// `asm` and `typeof` are GNU's alternate spellings only in GNU modes; strict ISO C17 keeps them ordinary identifiers.
// The two IEEE binary128 spellings are reserved GCC/Clang type names, GNU's __complex__/__complex are alternate
// spellings of `_Complex` in every mode, and GNU's __real__/__imag__ (or the short __real/__imag spellings) are
// operator keywords in every mode; giving them a keyword token kind lets every type parser diagnose the former
// (#5600, #5562) and expressions take the latter as unary operators (#5562). The ordinary sign-bit builtins (#5565)
// are recognized by name length the same way, so their fixed identifier ids and the baked predefines stay
// unchanged. Ordinary baked identifiers skip the length test; persistent batch mode's wf_t1_store_kind() can call
// this per stored token, where the lengths filter keeps the memcmp off the common path.
static inline uint8_t wf_kw_kind_for_eng(const WfEngine* eng, uint32_t id)
{
    uint8_t result = wf_kw_kind_for_id(id);
    if (BUSTER_UNLIKELY(id > BUSTER_WF_KW_COUNT))
    {
        const uint32_t len = eng->ident_str_len[id];
        if (len == 11u || len == 10u || len == 9u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            if ((len == 10u && memcmp(name, "__float128", 10u) == 0) ||
                (len == 9u && memcmp(name, "_Float128", 9u) == 0))
            {
                result = WF_TOK_KW_FLOAT128;
            }
            else if ((len == 11u && memcmp(name, "__complex__", 11u) == 0) ||
                     (len == 9u && memcmp(name, "__complex", 9u) == 0))
            {
                result = WF_TOK_KW_COMPLEX;
            }
        }
        else if (len == 8u || len == 6u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            const bool dunder = name[0] == '_' && name[1] == '_';
            if (dunder && ((len == 8u && memcmp(name, "__real__", 8u) == 0) || (len == 6u && memcmp(name, "__real", 6u) == 0)))
            {
                result = WF_TOK_KW_REAL;
            }
            else if (dunder && ((len == 8u && memcmp(name, "__imag__", 8u) == 0) || (len == 6u && memcmp(name, "__imag", 6u) == 0)))
            {
                result = WF_TOK_KW_IMAG;
            }
            else if (len == 6u && memcmp(name, "typeof", 6u) == 0 && !eng->pp_strict_ansi)
            {
                result = WF_TOK_KW_TYPEOF;
            }
        }
        else if (len == 17u || len == 18u)
        {
            const uint8_t* const name = wf_ident_ptr(eng, id);
            if (memcmp(name, "__builtin_signbit", 17u) == 0)
            {
                if (len == 17u)
                {
                    result = WF_TOK_KW_BUILTIN_SIGNBIT;
                }
                else if (name[17] == 'f')
                {
                    result = WF_TOK_KW_BUILTIN_SIGNBITF;
                }
                else if (name[17] == 'l')
                {
                    result = WF_TOK_KW_BUILTIN_SIGNBITL;
                }
            }
        }
    }
    if (BUSTER_UNLIKELY(id == BUSTER_WF_ASM_KW_ID && eng->pp_strict_ansi))
    {
        result = WF_TOK_IDENT;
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

// Read-only lazy lookup into baked predef table (mode 1) or batch predef snapshot (mode 2).
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_lazy_id_lookup_cold(const WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t hash_lo)
{
    uint32_t result;
    if (len == 7u && memcmp(p, "_Atomic", 7u) == 0)
    {
        result = BUSTER_WF_ATOMIC_KW_ID;
    }
    else if (len == 3u && p[0] == 'a' && p[1] == 's' && p[2] == 'm')
    {
        result = BUSTER_WF_ASM_KW_ID;
    }
    else
    {
        result = 0u;
        const uint16_t* ht = NULL;
        uint32_t mask = 0u;
        bool searching = true;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
        if (eng->id_lazy_mode == 1u)
        {
            ht = wf_baked_id_ht;
            mask = 1023u;
        }
        else
#endif
        if (eng->id_lazy_mode == 2u && eng->predef_snap != NULL)
        {
            ht = eng->predef_snap->id_ht;
            mask = 2047u;
        }
        else
        {
            searching = false;
        }
        const uint16_t* const str_len = eng->ident_str_len;
        uint32_t s = hash_lo & mask;
        while (searching)
        {
            const uint32_t bid = (uint32_t)ht[s];
            if (bid == 0u)
            {
                searching = false;
            }
            else if ((uint32_t)str_len[bid] == len && wf_eq_bytes(wf_ident_ptr(eng, bid), p, len))
            {
                result = bid;
                searching = false;
            }
            else
            {
                s = (s + 1u) & mask;
            }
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
        void* const raw = mmap(NULL, new_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (raw == MAP_FAILED)
        {
            wf_fail_cold(eng, "T1 ident table grow mmap failed");
        }
        else
        {
            if (new_bytes >= BUSTER_WF_HUGE_PAGE)
            {
                (void)madvise(raw, new_bytes, MADV_HUGEPAGE);
                volatile uint8_t* const p = (volatile uint8_t*)raw;
                for (uint64_t off = 0u; off < new_bytes; off += BUSTER_WF_HUGE_PAGE)
                {
                    p[off] = 0u;
                }
                p[new_bytes - 1u] = 0u;
            }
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
            eng->t1_heap = true;
            eng->t1_heap_bytes = new_bytes;
        }
    }
}

// Single authoritative open-addressed 2-way T1 probe/insert for 1..24B identifiers (zero tombstones!).
// Invariant: w[0] is always filled before w[1]; first empty slot terminates search immediately!
BUSTER_WF_PRESERVE_WARM_FE
static WfT1Entry* wf_t1_intern_24_entry_cold(WfEngine* restrict eng, uint32_t len, __m256i vk, uint64_t h64)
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
            else if (empty_slot != NULL)
            {
                uint32_t id = 0u;
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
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
                        (void)wf_grow_ident_tables_cold(eng);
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
                        if (BUSTER_UNLIKELY(len == 4u && (uint32_t)_mm_cvtsi128_si32(_mm256_castsi256_si128(vk)) == 0x6e69616du))
                        {
                            eng->main_ident_id = new_id;
                        }
                        id = new_id;
                        k = wf_kw_kind_for_eng(eng, id);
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

// Read-only 2-way T1 lookup for 1..24B identifiers (used by #ifdef, #if defined, #undef, header replay).
BUSTER_WF_WARM_FE
static uint32_t wf_t1_lookup_ro(const WfEngine* restrict eng, __m256i vk, const uint8_t* restrict p, uint32_t len, uint64_t h64)
{
    uint32_t result;
    bool done = false;
    const WfT1Set* const sets = eng->t1_sets;
    const uint32_t mask = eng->t1_mask;
    const uint16_t t1_gen = eng->t1_gen;
    const __m256i vmask24 = _mm256_setr_epi64x(-1LL, -1LL, -1LL, 0LL);
    uint32_t idx = (uint32_t)h64 & mask;

    for (uint32_t probe = 0u; !done && probe <= mask; probe += 1u)
    {
        const WfT1Set* const st = sets + idx;
        for (uint32_t w = 0u; w < 2u; w += 1u)
        {
            const WfT1Entry* const e = &st->w[w];
            if ((e->gen & 0x7fffu) != t1_gen)
            {
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
                {
                    result = wf_lazy_id_lookup_cold(eng, p, len, (uint32_t)h64);
                    done = true;
                    break;
                }
                result = 0u;
                done = true;
                break;
            }
            if (_mm256_testz_si256(_mm256_xor_si256(_mm256_load_si256((const __m256i*)e), vk), vmask24) != 0)
            {
                result = e->data;
                done = true;
                break;
            }
        }
        if (!done)
        {
            idx = (idx + 1u) & mask;
        }
    }
    if (!done)
    {
        result = 0u;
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
        void* const raw = mmap(NULL, new_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (raw == MAP_FAILED)
        {
            wf_fail_cold(eng, "T1S ident table grow mmap failed");
        }
        else
        {
            if (new_bytes >= BUSTER_WF_HUGE_PAGE)
            {
                (void)madvise(raw, new_bytes, MADV_HUGEPAGE);
                volatile uint8_t* const p = (volatile uint8_t*)raw;
                for (uint64_t off = 0u; off < new_bytes; off += BUSTER_WF_HUGE_PAGE)
                {
                    p[off] = 0u;
                }
                p[new_bytes - 1u] = 0u;
            }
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
            eng->t1s_heap = true;
            eng->t1s_heap_bytes = new_bytes;
            eng->t1s_dirty_count = 2049u;
        }
    }
}

BUSTER_WF_WARM_FE
static uint64_t wf_t1s_intern_8_cold(WfEngine* restrict eng, uint32_t len, uint64_t k, uint32_t h32)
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
            else if (!done)
            {
                uint32_t id = 0u;
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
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
                        (void)wf_grow_ident_tables_cold(eng);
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
                        eng->ident_str_off[new_id] = soff;
                        eng->ident_str_len[new_id] = (uint16_t)len;
                        if (BUSTER_UNLIKELY(len == 4u && (uint32_t)k == 0x6e69616du))
                        {
                            eng->main_ident_id = new_id;
                        }
                        id = new_id;
                        kd = wf_kw_kind_for_eng(eng, id);
                    }
                }
                if (!exhausted)
                {
                    if (ew == 0u)
                    {
                        if (eng->t1s_dirty_count < 2048u && sidx <= 65535u)
                        {
                            eng->t1s_dirty_sets[eng->t1s_dirty_count++] = (uint16_t)sidx;
                        }
                        else
                        {
                            eng->t1s_dirty_count = 2049u;
                        }
                    }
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

BUSTER_WF_WARM_FE
static uint32_t wf_t1s_lookup_ro(const WfEngine* restrict eng, uint64_t k, const uint8_t* restrict p, uint32_t len, uint32_t h32)
{
    uint32_t result;
    bool done = false;
    const WfT1Set8* const sets = eng->t1s_sets;
    const uint32_t mask = eng->t1s_mask;
    uint32_t sidx = (h32 >> (32u - eng->t1s_shift)) & mask;
    for (uint32_t probe = 0u; !done && probe <= mask; probe += 1u)
    {
        const WfT1Set8* const st = sets + sidx;
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            const uint64_t kw = st->k[w];
            if (kw == 0u)
            {
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
                {
                    result = wf_lazy_id_lookup_cold(eng, p, len, h32);
                    done = true;
                    break;
                }
                result = 0u;
                done = true;
                break;
            }
            if ((kw & ~UINT64_C(0x80)) == k)
            {
                result = (uint32_t)st->dk[w];
                done = true;
                break;
            }
        }
        if (!done)
        {
            sidx = (sidx + 1u) & mask;
        }
    }
    if (!done)
    {
        result = 0u;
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
                    if (w == 0u)
                    {
                        if (eng->t1s_dirty_count < 2048u && sidx <= 65535u)
                        {
                            eng->t1s_dirty_sets[eng->t1s_dirty_count++] = (uint16_t)sidx;
                        }
                        else
                        {
                            eng->t1s_dirty_count = 2049u;
                        }
                    }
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
            eng->l2_idents = to;
            eng->l2_mask = mask;
            eng->l2_dirty_count = 4097u;
            ok = true;
        }
    }
    return ok;
}

// Compact 8-way AVX2 L2 probe & insert exclusively for >24B identifiers; mode: 0=raw id, 1=baked.
BUSTER_WF_WARM_FE
static uint64_t wf_intern_l2(WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash, uint32_t mode)
{
    uint64_t result;
    bool done = false;
    const __m256i vhash = _mm256_set1_epi32((int)hash);
    const __m256i vzero = _mm256_setzero_si256();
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
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
                {
                    ins_id = wf_lazy_id_lookup_cold(eng, p, len, hash);
                }
                if (ins_id != 0u)
                {
                    set->hash[w] = hash;
                    eng->l2_used += 1u;
                    if (w == 0u)
                    {
                        if (eng->l2_dirty_count < 4096u)
                        {
                            eng->l2_dirty_sets[eng->l2_dirty_count++] = (uint16_t)set_idx;
                        }
                        else
                        {
                            eng->l2_dirty_count = 4097u;
                        }
                    }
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
                                         p_src_off < (uintptr_t)src_bound && (uint64_t)p_src_off + len <= src_bound &&
                                         p_src_off < (uintptr_t)BUSTER_WF_IDENT_SRC_BIT);
                    if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
                    {
                        if (wf_grow_ident_tables_cold(eng))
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
                        eng->ident_str_len[new_id] = (uint16_t)len;
                        set->hash[w] = hash;
                        eng->l2_used += 1u;
                        if (w == 0u)
                        {
                            if (eng->l2_dirty_count < 4096u)
                            {
                                eng->l2_dirty_sets[eng->l2_dirty_count++] = (uint16_t)set_idx;
                            }
                            else
                            {
                                eng->l2_dirty_count = 4097u;
                            }
                        }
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
                    if (w == 0u)
                    {
                        if (eng->l2_dirty_count < 4096u)
                        {
                            eng->l2_dirty_sets[eng->l2_dirty_count++] = (uint16_t)set_idx;
                        }
                        else
                        {
                            eng->l2_dirty_count = 4097u;
                        }
                    }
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
                if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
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

static inline uint32_t wf_pre_name_hash(const uint8_t* name, uint32_t len)
{
    return len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
}

static inline void wf_pre_bloom_add(uint64_t bloom[BUSTER_WF_PRE_BLOOM_WORDS], uint32_t h, uint32_t len)
{
    const uint32_t h2 = (h * UINT32_C(0x9e3779b1)) ^ (len * UINT32_C(0x85ebca77));
    const uint32_t b0 = h & 4095u;
    const uint32_t b1 = (h >> 12) & 4095u;
    const uint32_t b2 = h2 & 4095u;
    const uint32_t b3 = (h2 >> 12) & 4095u;
    bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
    bloom[b2 >> 6] |= UINT64_C(1) << (b2 & 63u);
    bloom[b3 >> 6] |= UINT64_C(1) << (b3 & 63u);
}

static inline bool wf_pre_bloom_has(const uint64_t bloom[BUSTER_WF_PRE_BLOOM_WORDS], uint32_t h, uint32_t len)
{
    const uint32_t h2 = (h * UINT32_C(0x9e3779b1)) ^ (len * UINT32_C(0x85ebca77));
    const uint32_t b0 = h & 4095u;
    const uint32_t b1 = (h >> 12) & 4095u;
    const uint32_t b2 = h2 & 4095u;
    const uint32_t b3 = (h2 >> 12) & 4095u;
    return (((bloom[b0 >> 6] >> (b0 & 63u)) &
             (bloom[b1 >> 6] >> (b1 & 63u)) &
             (bloom[b2 >> 6] >> (b2 & 63u)) &
             (bloom[b3 >> 6] >> (b3 & 63u))) & 1u) != 0u;
}

BUSTER_WF_COLD
static void wf_pre_note_tested_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    WfPrePool* const pool = eng->pre_pool;
    if (pool != NULL && len > 0u)
    {
        const uint32_t h = hash != 0u ? hash : wf_pre_name_hash(name, len);
        if (eng->inc_depth > 0u)
        {
            wf_pre_bloom_add(pool->hdr_tested_bloom, h, len);
        }
        if (eng->pre_capturing)
        {
            wf_pre_bloom_add(pool->cap_touched_bloom, h, len);
        }
    }
}

static inline void wf_pre_mark_cap_id(WfPrePool* pool, uint32_t id)
{
    if (id > 0u && id < BUSTER_WF_MAX_IDENTS)
    {
        pool->cap_id_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
    }
}

BUSTER_WF_COLD
static void wf_pre_note_id_cold(WfEngine* eng, uint32_t id, bool tested)
{
    WfPrePool* const pool = eng->pre_pool;
    if (pool != NULL && id > 0u && id <= eng->ident_count)
    {
        if (eng->pre_capturing)
        {
            wf_pre_mark_cap_id(pool, id);
        }
        if (tested && eng->inc_depth > 0u)
        {
            const uint32_t len = (uint32_t)eng->ident_str_len[id];
            if (len > 0u)
            {
                const uint8_t* const name = wf_ident_ptr(eng, id);
                wf_pre_bloom_add(pool->hdr_tested_bloom, wf_pre_name_hash(name, len), len);
            }
        }
    }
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
            res = id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        }
        if (BUSTER_UNLIKELY(eng->pre_pool != NULL && (eng->inc_depth > 0u || eng->pre_capturing)))
        {
            wf_pre_note_tested_cold(eng, name, name_len, hash);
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
            res = id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        }
        if (BUSTER_UNLIKELY(eng->pre_pool != NULL && (eng->inc_depth > 0u || eng->pre_capturing)))
        {
            wf_pre_note_tested_cold(eng, name, name_len, hash);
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
    if (name_len == 0u)
    {
        result = false;
    }
    else
    {
        if (BUSTER_UNLIKELY(eng->pre_pool != NULL && (eng->inc_depth > 0u || eng->pre_capturing)))
        {
            wf_pre_note_tested_cold(eng, name, name_len, 0u);
        }
        if (!eng->has_defines)
        {
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                const uint32_t hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
                wf_hdr_rec_dep_cold(eng, name, name_len, hash, 0u, 0u);
            }
            *out_val = 0;
            result = true;
        }
        else
        {
            uint32_t hash = 0u;
            const uint32_t id = wf_lookup_ident_bloom_hit_src(eng, name, name_len, &hash);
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
                    const uint32_t mid = eng->macro_of_ident[id];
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
            const bool can_zc = !eng->batch_mode && !eng->batch_ident_persist &&
                                src_off < (uintptr_t)eng->cur_src_end && src_off < (uintptr_t)BUSTER_WF_IDENT_SRC_BIT;
            if (BUSTER_LIKELY(((m0 & 8u) | (m1 & 8u)) != 0u) &&
                BUSTER_LIKELY(eng->id_lazy_mode == 0u &&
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
                eng->ident_str_len[new_id] = (uint16_t)nlen;
                WfT1Entry* const dst = &setp->w[ins_w];
                const uint64_t tk = tag_now ? (uint64_t)WF_TOK_MACRO_IDENT : (uint64_t)WF_TOK_IDENT;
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
        mid = eng->macro_of_ident[id];
    }
    if (BUSTER_LIKELY(!done && mid == 0u))
    {
        if (BUSTER_UNLIKELY(eng->macro_count + 1u >= eng->macro_cap))
        {
            (void)wf_grow_macro_tables_cold(eng, eng->macro_count + 2u);
        }
        if (BUSTER_UNLIKELY(eng->macro_count + 1u >= eng->macro_cap))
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
        if (eng->pp_plan_dep_used != 0u || eng->hdr_pool == NULL)
        {
            if (BUSTER_LIKELY(eng->pp_plan_dep_used == 0u))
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
        const uint32_t mid_hwm = eng->snap_mac_hwm > eng->pre_hwm_macro ? eng->snap_mac_hwm : eng->pre_hwm_macro;
        wf_def_commit_macro(eng, id, hash, name, name_len, dkind, va, vb, mid_hwm, eng->batch_mode);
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
            const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            if (BUSTER_UNLIKELY(!wf_newline_before_backslash(m_nl, m_bs)))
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
            if (BUSTER_UNLIKELY(eng->pre_capturing && eng->pre_pool != NULL))
            {
                wf_pre_note_tested_cold(eng, name, name_len, 0u);
            }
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
                        const uint32_t old_mid = eng->macro_of_ident[id];
                        if (old_mid != 0u && old_mid <= eng->pre_hwm_macro)
                        {
                            wf_pre_undo_undef_cold(eng, old_mid, id);
                        }
                        else
                        {
                            wf_note_mac_mut(eng, old_mid, id);
                        }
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
                        eng->pre_mac_dirty = true;
                    }
                }
            }
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_intern_str_cold(WfEngine* eng, const uint8_t* bytes, uint32_t len)
{
    return wf_intern_one(eng, bytes, len, NULL);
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

// 24-entry prefetch mini-batch for T1M macro-tagged mode and 64-entry rolling chunk for the hot T1M path.
#define BUSTER_WF_T1_MINI 24u
#define BUSTER_WF_T1M_CHUNK 64u

static inline __attribute__((always_inline)) void wf_intern_t1s_miss_body(
    WfEngine* restrict eng, uint32_t seg_base, uint32_t idx, uint32_t src_off, uint64_t k, uint32_t sidx)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint32_t l = lens[idx];
    WfT1Set8* sets = eng->t1s_sets;
    uint32_t mask = eng->t1s_mask;
    uint32_t rsh;
    const __m256i vclr80 = _mm256_set1_epi64x((long long)~UINT64_C(0x80));
    const __m256i vzero = _mm256_setzero_si256();
    const __m256i vkb = _mm256_set1_epi64x((long long)k);

    for (;;)
    {
        const uint32_t home_sidx = sidx;
        uint32_t hit_w = 4u;
        uint32_t ew = 4u;
        WfT1Set8* hit_st = NULL;
        WfT1Set8* empty_st = NULL;
        uint32_t empty_sidx = 0u;
        for (uint32_t probe = 0u; probe <= mask; probe += 1u)
        {
            WfT1Set8* const st = sets + sidx;
            const __m256i vk4 = _mm256_load_si256((const __m256i*)st->k);
            const uint32_t mh = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_and_si256(vk4, vclr80), vkb);
            if (mh != 0u)
            {
                hit_w = (uint32_t)_tzcnt_u32(mh);
                hit_st = st;
                break;
            }
            const uint32_t me = (uint32_t)_mm256_cmpeq_epi64_mask(vk4, vzero);
            if (BUSTER_LIKELY(me != 0u))
            {
                ew = (uint32_t)_tzcnt_u32(me);
                empty_st = st;
                empty_sidx = sidx;
                break;
            }
            sidx = (sidx + 1u) & mask;
        }
        if (hit_st != NULL)
        {
            const uint64_t hk = hit_st->k[hit_w];
            const uint64_t dk = hit_st->dk[hit_w];
            datas[idx] = (uint32_t)dk;
            kinds[idx] = (uint8_t)(dk >> 32);
            if (BUSTER_UNLIKELY((hk & UINT64_C(0x80)) != 0u))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
            }
            else if (BUSTER_LIKELY(sidx != home_sidx))
            {
                WfT1Set8* const hst = sets + home_sidx;
                const uint64_t ek = hst->k[3];
                const uint64_t edk = hst->dk[3];
                hst->k[3] = hst->k[2];
                hst->k[2] = hst->k[1];
                hst->k[1] = hst->k[0];
                hst->k[0] = hk;
                hst->dk[3] = hst->dk[2];
                hst->dk[2] = hst->dk[1];
                hst->dk[1] = hst->dk[0];
                hst->dk[0] = dk;
                hit_st->k[hit_w] = ek;
                hit_st->dk[hit_w] = edk;
            }
            break;
        }
        if (BUSTER_UNLIKELY(empty_st == NULL || eng->t1s_used >= eng->t1s_grow_limit))
        {
            wf_t1s_grow_cold(eng);
            if (eng->failed)
            {
                break;
            }
            sets = eng->t1s_sets;
            mask = eng->t1s_mask;
            rsh = 32u - eng->t1s_shift;
            sidx = (wf_t1s_hash8(k) >> rsh) & mask;
            continue;
        }
        uint32_t id = 0u;
        if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
        {
            uint8_t kbuf[8];
            memcpy(kbuf, &k, sizeof(kbuf));
            id = wf_lazy_id_lookup_cold(eng, kbuf, l, wf_t1s_hash8(k));
        }
        uint8_t kd = WF_TOK_IDENT;
        uint64_t kstore = k;
        if (BUSTER_UNLIKELY(id != 0u))
        {
            (void)wf_bake_ident(eng, id, &kd);
            if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, id, kd)))
            {
                kstore = k | UINT64_C(0x80);
            }
        }
        else
        {
            const uint32_t new_id = eng->ident_count + 1u;
            const bool zc_src = (!eng->batch_mode && !eng->batch_ident_persist && src_off < BUSTER_WF_IDENT_SRC_BIT);
            if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
            {
                (void)wf_grow_ident_tables_cold(eng);
            }
            if (BUSTER_UNLIKELY(!zc_src && eng->str_pool_used + l + 64u > eng->str_pool_cap))
            {
                (void)wf_grow_str_pool_cold(eng, eng->str_pool_used + l + 64u);
            }
            if (BUSTER_UNLIKELY(new_id >= eng->ident_cap || (!zc_src && eng->str_pool_used + l + 64u > eng->str_pool_cap)))
            {
                wf_fail_cold(eng, "ident table exhausted");
                break;
            }
            if (BUSTER_LIKELY(zc_src))
            {
                eng->ident_str_off[new_id] = BUSTER_WF_IDENT_SRC_BIT | src_off;
            }
            else
            {
                const uint32_t soff = eng->str_pool_used;
                uint8_t* const pool = eng->str_pool;
                memcpy(pool + soff, &k, 8u);
                pool[soff + l] = 0;
                eng->str_pool_used = soff + l + 1u;
                eng->ident_str_off[new_id] = soff;
            }
            eng->ident_count = new_id;
            eng->ident_str_len[new_id] = (uint16_t)l;
            if (BUSTER_UNLIKELY(l == 4u && (uint32_t)k == 0x6e69616du))
            {
                eng->main_ident_id = new_id;
            }
            id = new_id;
            kd = wf_kw_kind_for_eng(eng, id);
        }
        if (ew == 0u)
        {
            if (eng->t1s_dirty_count < 2048u && empty_sidx <= 65535u)
            {
                eng->t1s_dirty_sets[eng->t1s_dirty_count++] = (uint16_t)empty_sidx;
            }
            else
            {
                eng->t1s_dirty_count = 2049u;
            }
        }
        const uint8_t sk = wf_t1_store_kind(eng, id, kd);
        empty_st->k[ew] = kstore;
        empty_st->dk[ew] = (uint64_t)id | ((uint64_t)sk << 32) | ((uint64_t)l << 40);
        eng->t1s_used += 1u;
        datas[idx] = id;
        kinds[idx] = kd;
        if (BUSTER_UNLIKELY((kstore & UINT64_C(0x80)) != 0u))
        {
            wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
        }
        break;
    }
}

typedef struct WfT1sMissCtx WfT1sMissCtx;
struct WfT1sMissCtx
{
    WfEngine* eng;
    uint32_t seg_base;
    uint32_t total_misses;
    uint32_t count;
};

BUSTER_WF_PRESERVE_WARM_FE
static void wf_intern_t1s_miss_ctx(
    WfT1sMissCtx* restrict ctx, uint32_t idx, uint32_t src_off, uint64_t k, uint32_t sidx)
{
    ctx->total_misses += 1u;
    wf_intern_t1s_miss_body(ctx->eng, ctx->seg_base, idx, src_off, k, sidx);
}

// 4-way SoA T1S batch interner for 1..8B identifiers.
BUSTER_WF_HOT_FE
static void wf_intern_batch_t1s_4w(WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t count)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;

    WfT1sMissCtx ctx = { eng, seg_base, 0u, count };
    const WfT1Set8* t1s_sets = eng->t1s_sets;
    uint32_t rsh = 64u - eng->t1s_shift;
    const uint16_t* p = idxs;
    const uint16_t* const pe = idxs + count;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; p < pe; p += 1u)
    {
        const uint32_t idx = *p;
        const uint32_t o = datas[idx];
        const uint64_t k = wf_load_key8_src(src + o, lens[idx]);
        const uint32_t sidx = (uint32_t)((k * UINT64_C(0x9e3779b97f4a7c15)) >> rsh);
        const WfT1Set8* const st = t1s_sets + sidx;
        const __mmask8 m = _mm256_cmpeq_epi64_mask(_mm256_load_si256((const __m256i*)st->k),
                                                   _mm256_set1_epi64x((long long)k));
        if (BUSTER_LIKELY(m != 0u))
        {
            const __m256i vdk = _mm256_maskz_compress_epi64(m, _mm256_load_si256((const __m256i*)st->dk));
            const uint64_t dk = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vdk));
            datas[idx] = (uint32_t)dk;
            kinds[idx] = (uint8_t)(dk >> 32);
        }
        else
        {
            wf_intern_t1s_miss_ctx(&ctx, idx, o, k, sidx);
            t1s_sets = ctx.eng->t1s_sets;
            rsh = 64u - ctx.eng->t1s_shift;
        }
    }
    ctx.eng->stats.l1_hits += (ctx.count - ctx.total_misses);
}

// Batch-persist 4-way SoA T1S interner with fused branchless is_macro_bits tagging (zero single-TU hot-FE cost).
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_batch_t1s_4w_mac(
    WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t count)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;

    WfT1sMissCtx ctx = { eng, seg_base, 0u, count };
    const WfT1Set8* t1s_sets = eng->t1s_sets;
    uint32_t rsh = 64u - eng->t1s_shift;
    const uint16_t* p = idxs;
    const uint16_t* const pe = idxs + count;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; p < pe; p += 1u)
    {
        const uint32_t idx = *p;
        const uint32_t o = datas[idx];
        const uint64_t k = wf_load_key8_src(src + o, lens[idx]);
        const uint32_t sidx = (uint32_t)((k * UINT64_C(0x9e3779b97f4a7c15)) >> rsh);
        const WfT1Set8* const st = t1s_sets + sidx;
        const __mmask8 m = _mm256_cmpeq_epi64_mask(_mm256_load_si256((const __m256i*)st->k),
                                                   _mm256_set1_epi64x((long long)k));
        if (BUSTER_LIKELY(m != 0u))
        {
            const __m256i vdk = _mm256_maskz_compress_epi64(m, _mm256_load_si256((const __m256i*)st->dk));
            const uint64_t dk = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vdk));
            const uint32_t id = (uint32_t)dk;
            const uint8_t base_k = (uint8_t)(dk >> 32);
            const uint64_t mw = mac_bits[id >> 6];
            datas[idx] = id;
            kinds[idx] = (((mw >> (id & 63u)) & 1u) != 0u) ? (uint8_t)WF_TOK_MACRO_IDENT : base_k;
        }
        else
        {
            wf_intern_t1s_miss_ctx(&ctx, idx, o, k, sidx);
            if (BUSTER_LIKELY(!ctx.eng->failed))
            {
                kinds[idx] = wf_batch_tag_macro_kind(mac_bits, datas[idx], kinds[idx]);
            }
            t1s_sets = ctx.eng->t1s_sets;
            rsh = 64u - ctx.eng->t1s_shift;
        }
    }
    ctx.eng->stats.l1_hits += (ctx.count - ctx.total_misses);
}

// Cold key-rebuilding T1M miss resolver: rebuilds the 24B key and hash from saved source offsets only on
// miss, avoiding hot-path key/bucket scratch arrays and stack-canary overhead. Preserves caller GPRs
// (preserve_most) so the hot rolling pipeline does not spill across the cold call.
BUSTER_WF_PRESERVE_WARM_FE
static void wf_intern_resolve_t1_mask_cold(
    WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs_chunk,
    const uint32_t* restrict off_chunk, uint64_t miss_mask, bool tag_mac)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;
    const uint16_t t1_gen = eng->t1_gen;
    const __m256i vgen = _mm256_setr_epi64x(0LL, 0LL, 0LL, (long long)((uint64_t)t1_gen << 48));
    const __m512i vmask24_gen15 = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, (long long)UINT64_C(0x7fff000000000000),
        -1LL, -1LL, -1LL, (long long)UINT64_C(0x7fff000000000000));
    WfT1Set* sets = eng->t1_sets;
    uint32_t mask = eng->t1_mask;
    eng->stats.l1_hits -= (uint64_t)__builtin_popcountll(miss_mask);

    while (miss_mask != 0u && !eng->failed)
    {
        const uint32_t jq = (uint32_t)__builtin_ctzll(miss_mask);
        miss_mask &= miss_mask - 1u;
        const uint32_t idx = idxs_chunk[jq];
        const uint32_t src_off = off_chunk[jq];
        const uint32_t l = lens[idx];
        const __m256i vk = wf_load_key24_src(src + src_off, l);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        const __m256i vk_g = _mm256_or_si256(vk, vgen);
        const __m512i vk2 = _mm512_broadcast_i64x4(vk_g);
        uint32_t sidx = (uint32_t)h64 & mask;

        for (;;)
        {
            const uint32_t home_sidx = sidx;
            WfT1Entry* hit = NULL;
            WfT1Entry* empty_slot = NULL;
            for (uint32_t probe = 0u; probe <= mask; probe += 1u)
            {
                WfT1Set* const st = sets + sidx;
                const __m512i vset = _mm512_load_si512((const void*)st);
                const uint32_t m = (uint32_t)_mm512_test_epi64_mask(_mm512_xor_si512(vset, vk2), vmask24_gen15);
                const uint32_t m0 = m & 0x0fu;
                const uint32_t m1 = m >> 4;
                if (BUSTER_LIKELY(((m0 - 1u) >= 7u) || ((m1 - 1u) >= 7u)))
                {
                    const uint32_t use_w1 = (uint32_t)((m0 - 1u) < 7u);
                    WfT1Entry* const slot = &st->w[use_w1];
                    const uint32_t mw = use_w1 ? m1 : m0;
                    if (BUSTER_UNLIKELY(mw == 0u))
                    {
                        hit = slot;
                    }
                    else
                    {
                        empty_slot = slot;
                    }
                    break;
                }
                sidx = (sidx + 1u) & mask;
            }
            if (hit != NULL)
            {
                const uint32_t id = hit->data;
                uint8_t k = hit->kind;
                if (BUSTER_UNLIKELY(tag_mac))
                {
                    k = wf_batch_tag_macro_kind(mac_bits, id, k);
                }
                datas[idx] = id;
                kinds[idx] = k;
                if (BUSTER_UNLIKELY((hit->gen & 0x8000u) != 0u))
                {
                    wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
                }
                else if (BUSTER_LIKELY(sidx != home_sidx))
                {
                    WfT1Set* const home_st = sets + home_sidx;
                    const __m256i v_hit = _mm256_load_si256((const __m256i*)hit);
                    const __m256i v_w0 = _mm256_load_si256((const __m256i*)&home_st->w[0]);
                    const __m256i v_w1 = _mm256_load_si256((const __m256i*)&home_st->w[1]);
                    _mm256_store_si256((__m256i*)&home_st->w[0], v_hit);
                    _mm256_store_si256((__m256i*)&home_st->w[1], v_w0);
                    _mm256_store_si256((__m256i*)hit, v_w1);
                }
                break;
            }
            if (BUSTER_UNLIKELY(empty_slot == NULL || eng->t1_used >= eng->t1_grow_limit))
            {
                wf_t1_grow_cold(eng);
                if (eng->failed)
                {
                    break;
                }
                sets = eng->t1_sets;
                mask = eng->t1_mask;
                sidx = (uint32_t)h64 & mask;
                continue;
            }
            uint32_t id = 0u;
            if (BUSTER_UNLIKELY(eng->id_lazy_mode != 0u))
            {
                id = wf_lazy_id_lookup_cold(eng, src + src_off, l, (uint32_t)h64);
            }
            uint8_t k = WF_TOK_IDENT;
            uint16_t egen = t1_gen;
            if (BUSTER_UNLIKELY(id != 0u))
            {
                (void)wf_bake_ident(eng, id, &k);
                if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, id, k)))
                {
                    egen = (uint16_t)(t1_gen | 0x8000u);
                }
            }
            else
            {
                const uint32_t new_id = eng->ident_count + 1u;
                const bool zc_src = (!eng->batch_mode && !eng->batch_ident_persist && src_off < BUSTER_WF_IDENT_SRC_BIT);
                if (BUSTER_UNLIKELY(new_id >= eng->ident_cap))
                {
                    (void)wf_grow_ident_tables_cold(eng);
                }
                if (BUSTER_UNLIKELY(!zc_src && eng->str_pool_used + l + 64u > eng->str_pool_cap))
                {
                    (void)wf_grow_str_pool_cold(eng, eng->str_pool_used + l + 64u);
                }
                if (BUSTER_UNLIKELY(new_id >= eng->ident_cap || (!zc_src && eng->str_pool_used + l + 64u > eng->str_pool_cap)))
                {
                    wf_fail_cold(eng, "ident table exhausted");
                    break;
                }
                if (BUSTER_LIKELY(zc_src))
                {
                    eng->ident_str_off[new_id] = BUSTER_WF_IDENT_SRC_BIT | src_off;
                }
                else
                {
                    const uint32_t soff = eng->str_pool_used;
                    uint8_t* const pool = eng->str_pool;
                    _mm256_storeu_si256((__m256i*)(pool + soff), vk);
                    pool[soff + l] = 0;
                    eng->str_pool_used = soff + l + 1u;
                    eng->ident_str_off[new_id] = soff;
                }
                eng->ident_count = new_id;
                eng->ident_str_len[new_id] = (uint16_t)l;
                id = new_id;
                k = wf_kw_kind_for_eng(eng, id);
            }
            const uint8_t sk = wf_t1_store_kind(eng, id, k);
            const uint64_t dk = (uint64_t)id | ((uint64_t)sk << 32) | ((uint64_t)l << 40) | ((uint64_t)egen << 48);
            _mm256_store_si256((__m256i*)empty_slot, _mm256_insert_epi64(vk, (long long)dk, 3));
            eng->t1_used += 1u;
            datas[idx] = id;
            kinds[idx] = BUSTER_UNLIKELY(tag_mac) ? wf_batch_tag_macro_kind(mac_bits, id, k) : k;
            if (BUSTER_UNLIKELY((egen & 0x8000u) != 0u))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, src_off);
            }
            break;
        }
    }
}

// Loads 4 9..24B source keys into two ZMMs via bzhi + zero-masking (no mask-table loads), hashes all 4
// with 512-bit VAESENC, prefetches their 64B T1M sets, and returns the 4 packed byte offsets in an XMM.
static inline __attribute__((always_inline)) __m128i wf_t1m_hash4(
    const uint8_t* restrict src, const uint32_t* restrict datas, const uint8_t* restrict lens,
    const uint16_t* restrict ic, uint32_t* restrict save_off, const uint8_t* restrict t1_bytes,
    __m512i vseed512, __m512i vidx048c, __m128i vmask128,
    __m512i* restrict out_z01, __m512i* restrict out_z23)
{
    const uint32_t i0 = ic[0];
    const uint32_t i1 = ic[1];
    const uint32_t o0 = datas[i0];
    const uint32_t o1 = datas[i1];
    save_off[0] = o0;
    save_off[1] = o1;
    const __m512i raw01 = _mm512_inserti64x4(
        _mm512_castsi256_si512(_mm256_loadu_si256((const __m256i*)(src + o0))),
        _mm256_loadu_si256((const __m256i*)(src + o1)), 1);
    const uint64_t km01 = (uint64_t)_bzhi_u32(~0u, lens[i0]) | ((uint64_t)_bzhi_u32(~0u, lens[i1]) << 32);
    const __m512i z01 = _mm512_maskz_mov_epi8((__mmask64)km01, raw01);

    const uint32_t i2 = ic[2];
    const uint32_t i3 = ic[3];
    const uint32_t o2 = datas[i2];
    const uint32_t o3 = datas[i3];
    save_off[2] = o2;
    save_off[3] = o3;
    const __m512i raw23 = _mm512_inserti64x4(
        _mm512_castsi256_si512(_mm256_loadu_si256((const __m256i*)(src + o2))),
        _mm256_loadu_si256((const __m256i*)(src + o3)), 1);
    const uint64_t km23 = (uint64_t)_bzhi_u32(~0u, lens[i2]) | ((uint64_t)_bzhi_u32(~0u, lens[i3]) << 32);
    const __m512i z23 = _mm512_maskz_mov_epi8((__mmask64)km23, raw23);

    *out_z01 = z01;
    *out_z23 = z23;
    const __m512i v_lo = _mm512_shuffle_i64x2(z01, z23, 0x88);
    const __m512i v_hi = _mm512_shuffle_i64x2(z01, z23, 0xdd);
    const __m512i v_h1 = _mm512_aesenc_epi128(_mm512_add_epi64(v_lo, v_hi), v_hi);
    const __m512i v_h2 = _mm512_aesenc_epi128(v_h1, vseed512);
    const __m128i v_h4 = _mm512_castsi512_si128(_mm512_permutexvar_epi32(vidx048c, v_h2));
    __m128i v_b4 = _mm_slli_epi32(_mm_and_si128(v_h4, vmask128), 6);
    const uint64_t b01 = (uint64_t)_mm_cvtsi128_si64(v_b4);
    uint64_t b23 = (uint64_t)_mm_extract_epi64(v_b4, 1);
    __asm__("" : "+r"(b23));
    __builtin_prefetch(t1_bytes + (uint32_t)b01, 0, 3);
    __builtin_prefetch(t1_bytes + (uint32_t)(b01 >> 32), 0, 3);
    __builtin_prefetch(t1_bytes + (uint32_t)b23, 0, 3);
    __builtin_prefetch(t1_bytes + (uint32_t)(b23 >> 32), 0, 3);
    __asm__("" : "+x"(v_b4));
    return v_b4;
}

static inline __attribute__((always_inline)) uint32_t wf_t1m_probe1(
    const uint8_t* restrict t1_bytes, uint32_t boff, __m512i vk2,
    __m512i vgen512, __m512i vmask24_gen,
    uint32_t* restrict datas, uint8_t* restrict kinds, uint32_t idx)
{
    const WfT1Set* const st = (const WfT1Set*)(t1_bytes + boff);
    const __m512i vx = _mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st), vk2, vgen512, 0x96);
    const uint32_t d = (uint32_t)_mm512_test_epi64_mask(vx, vmask24_gen);
    const uint32_t w0_miss = (d & 0x0fu) != 0u;
    const uint32_t miss = (uint32_t)((d & (0u - w0_miss)) >= 16u);
    uint64_t dk = 0u;
    memcpy(&dk, &st->w[w0_miss].data, sizeof(dk));
    datas[idx] = (uint32_t)dk;
    kinds[idx] = (uint8_t)(dk >> 32);
    return miss;
}

static inline __attribute__((always_inline)) uint32_t wf_t1m_probe1_mac(
    const uint8_t* restrict t1_bytes, uint32_t boff, __m512i vk2,
    __m512i vgen512, __m512i vmask24_gen,
    uint32_t* restrict datas, uint8_t* restrict kinds, const uint64_t* restrict mac_bits, uint32_t idx)
{
    const WfT1Set* const st = (const WfT1Set*)(t1_bytes + boff);
    const __m512i vx = _mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st), vk2, vgen512, 0x96);
    const uint32_t d = (uint32_t)_mm512_test_epi64_mask(vx, vmask24_gen);
    const uint32_t w0_miss = (d & 0x0fu) != 0u;
    const uint32_t miss = (uint32_t)((d & (0u - w0_miss)) >= 16u);
    uint64_t dk = 0u;
    memcpy(&dk, &st->w[w0_miss].data, sizeof(dk));
    const uint32_t id = (uint32_t)dk;
    datas[idx] = id;
    kinds[idx] = wf_batch_tag_macro_kind(mac_bits, id, (uint8_t)(dk >> 32));
    return miss;
}

// Probes 4 T1M sets using folded vpternlogq(mem) + kunpckbw/kunpckwd into ONE kmovd (4x fewer FP2
// domain crossings on Zen 5) and SWAR nibble decoding for branchless way-0/way-1 selection. Direct-ID
// extraction from vset via vpermq/vpextrq loses on Zen 5 because it saturates the single FP2 port;
// loading dk from the already-L1D-resident set keeps FP2 free for kmovd and hash extraction.
static inline __attribute__((always_inline)) uint32_t wf_t1m_probe4_both(
    const uint8_t* restrict t1_bytes, __m128i v_b4, __m512i z01, __m512i z23,
    __m512i vgen512, __m512i vmask24_gen,
    uint32_t* restrict datas, uint8_t* restrict kinds, const uint16_t* restrict ic)
{
    _Static_assert(sizeof(WfT1Entry) == 32u && offsetof(WfT1Entry, data) == 24u && offsetof(WfT1Entry, kind) == 28u,
                   "WfT1Entry layout mismatch for SWAR way offset");
    const uint64_t b01 = (uint64_t)_mm_cvtsi128_si64(v_b4);
    uint64_t b23 = (uint64_t)_mm_extract_epi64(v_b4, 1);
    __asm__("" : "+r"(b23));

    const uint8_t* const st0 = t1_bytes + (uint32_t)b01;
    const uint8_t* const st1 = t1_bytes + (uint32_t)(b01 >> 32);
    const uint8_t* const st2 = t1_bytes + (uint32_t)b23;
    const uint8_t* const st3 = t1_bytes + (uint32_t)(b23 >> 32);

    const __m512i vk0 = _mm512_shuffle_i64x2(z01, z01, 0x44);
    const __m512i vk1 = _mm512_shuffle_i64x2(z01, z01, 0xee);
    const __m512i vk2 = _mm512_shuffle_i64x2(z23, z23, 0x44);
    const __m512i vk3 = _mm512_shuffle_i64x2(z23, z23, 0xee);

    const __mmask8 k0 = _mm512_test_epi64_mask(_mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st0), vk0, vgen512, 0x96), vmask24_gen);
    const __mmask8 k1 = _mm512_test_epi64_mask(_mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st1), vk1, vgen512, 0x96), vmask24_gen);
    const __mmask8 k2 = _mm512_test_epi64_mask(_mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st2), vk2, vgen512, 0x96), vmask24_gen);
    const __mmask8 k3 = _mm512_test_epi64_mask(_mm512_ternarylogic_epi64(_mm512_load_si512((const void*)st3), vk3, vgen512, 0x96), vmask24_gen);

    const __mmask16 k01 = _mm512_kunpackb((__mmask16)k1, (__mmask16)k0);
    const __mmask16 k23 = _mm512_kunpackb((__mmask16)k3, (__mmask16)k2);
    const uint32_t p = (uint32_t)_mm512_kunpackw((__mmask32)k23, (__mmask32)k01);

    const uint32_t lo_nz = (p & 0x0f0f0f0fu) + 0x0f0f0f0fu;
    const uint32_t hi_nz = ((p >> 4) & 0x0f0f0f0fu) + 0x0f0f0f0fu;
    uint32_t both = lo_nz & hi_nz & 0x10101010u;
    __asm__("" : "+r"(both));
    const uint32_t w0 = (lo_nz & 0x10101010u) << 1;

    uint64_t dk = 0u;
    memcpy(&dk, st0 + (uint32_t)(uint8_t)w0 + 24u, sizeof(dk));
    const uint32_t i0 = ic[0];
    datas[i0] = (uint32_t)dk;
    kinds[i0] = (uint8_t)(dk >> 32);

    memcpy(&dk, st1 + (uint32_t)(uint8_t)(w0 >> 8) + 24u, sizeof(dk));
    const uint32_t i1 = ic[1];
    datas[i1] = (uint32_t)dk;
    kinds[i1] = (uint8_t)(dk >> 32);

    memcpy(&dk, st2 + (uint32_t)(uint8_t)(w0 >> 16) + 24u, sizeof(dk));
    const uint32_t i2 = ic[2];
    datas[i2] = (uint32_t)dk;
    kinds[i2] = (uint8_t)(dk >> 32);

    memcpy(&dk, st3 + (w0 >> 24) + 24u, sizeof(dk));
    const uint32_t i3 = ic[3];
    datas[i3] = (uint32_t)dk;
    kinds[i3] = (uint8_t)(dk >> 32);
    return both;
}

// 2-way T1M interner for 9..24B identifiers: register-resident rolling depth-16 pipeline over
// 64-item chunks (single 64-bit GPR miss mask, zero key/bucket scratch arrays or stack canary,
// ~2.4 KiB body to stay well under Zen 5's 4 KiB L1I way budget while keeping missed sets warm in L1D).
BUSTER_WF_HOT_FE
static void wf_intern_batch_t1_2w(WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t count)
{
    WfTile* const restrict tile = eng->tile;
    _Static_assert(sizeof(tile->intern_m_key) >= BUSTER_WF_T1M_CHUNK * sizeof(uint32_t),
                   "intern_m_key too small for T1M save_off");
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint64_t gen_hi = (uint64_t)eng->t1_gen << 48;
    const __m512i vmask24_gen = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000),
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    const __m512i vgen512 = _mm512_setr_epi64(
        0LL, 0LL, 0LL, (long long)gen_hi,
        0LL, 0LL, 0LL, (long long)gen_hi);
    const __m512i vseed512 = _mm512_broadcast_i32x4(_mm_set_epi64x(
        (long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15)));
    const __m512i vidx048c = _mm512_setr_epi32(0, 4, 8, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    const uint8_t* t1_bytes = (const uint8_t*)eng->t1_sets;
    uint32_t t1_mask = eng->t1_mask;
    __m128i vmask128 = _mm_set1_epi32((int)t1_mask);
    uint32_t* const restrict save_off = (uint32_t*)tile->intern_m_key;
    eng->stats.l1_hits += count;

    for (uint32_t base = 0u; base < count; base += BUSTER_WF_T1M_CHUNK)
    {
        const uint32_t n = (count - base) < BUSTER_WF_T1M_CHUNK ? (count - base) : BUSTER_WF_T1M_CHUNK;
        const uint16_t* const restrict ic = idxs + base;
        uint32_t j = 0u;
        uint64_t m64 = 0u;

        if (BUSTER_LIKELY(n >= 16u))
        {
            const uint32_t n4 = n & ~3u;
            __m512i k0 = _mm512_setzero_si512();
            __m512i k1 = _mm512_setzero_si512();
            __m512i k2 = _mm512_setzero_si512();
            __m512i k3 = _mm512_setzero_si512();
            __m512i k4 = _mm512_setzero_si512();
            __m512i k5 = _mm512_setzero_si512();
            __m512i k6 = _mm512_setzero_si512();
            __m512i k7 = _mm512_setzero_si512();
            __m128i bo0 = _mm_setzero_si128();
            __m128i bo1 = _mm_setzero_si128();
            __m128i bo2 = _mm_setzero_si128();
            __m128i bo3 = _mm_setzero_si128();
#pragma clang loop vectorize(disable) unroll(disable)
            for (uint32_t p = 0u; p < 16u; p += 4u)
            {
                __m512i nk0;
                __m512i nk1;
                const __m128i nbo = wf_t1m_hash4(
                    src, datas, lens, ic + p, save_off + p, t1_bytes,
                    vseed512, vidx048c, vmask128, &nk0, &nk1);
                k0 = k2;
                k1 = k3;
                bo0 = bo1;
                k2 = k4;
                k3 = k5;
                bo1 = bo2;
                k4 = k6;
                k5 = k7;
                bo2 = bo3;
                k6 = nk0;
                k7 = nk1;
                bo3 = nbo;
            }
#pragma clang loop vectorize(disable) unroll(disable)
            for (; j + 16u < n4; j += 4u)
            {
                __m512i nk0;
                __m512i nk1;
                const __m128i nbo = wf_t1m_hash4(
                    src, datas, lens, ic + j + 16u, save_off + j + 16u, t1_bytes,
                    vseed512, vidx048c, vmask128, &nk0, &nk1);
                const uint32_t both = wf_t1m_probe4_both(
                    t1_bytes, bo0, k0, k1, vgen512, vmask24_gen, datas, kinds, ic + j);
                const uint32_t m4 = _pext_u32(both, 0x10101010u);
                k0 = k2;
                k1 = k3;
                bo0 = bo1;
                k2 = k4;
                k3 = k5;
                bo1 = bo2;
                k4 = k6;
                k5 = k7;
                bo2 = bo3;
                k6 = nk0;
                k7 = nk1;
                bo3 = nbo;
                m64 |= (uint64_t)m4 << j;
            }
#pragma clang loop vectorize(disable) unroll(disable)
            for (uint32_t d = 0u; d < 4u; d += 1u)
            {
                const uint32_t both = wf_t1m_probe4_both(
                    t1_bytes, bo0, k0, k1, vgen512, vmask24_gen, datas, kinds, ic + j);
                const uint32_t m4 = _pext_u32(both, 0x10101010u);
                k0 = k2;
                k1 = k3;
                bo0 = bo1;
                k2 = k4;
                k3 = k5;
                bo1 = bo2;
                k4 = k6;
                k5 = k7;
                bo2 = bo3;
                m64 |= (uint64_t)m4 << j;
                j += 4u;
            }
        }
#pragma clang loop vectorize(disable) unroll(disable)
        for (; j < n; j += 1u)
        {
            const uint32_t idx = ic[j];
            const uint32_t o = datas[idx];
            save_off[j] = o;
            const __m256i vk = wf_load_key24_src(src + o, lens[idx]);
            const uint32_t boff = ((uint32_t)wf_t1_hash24_ymm(vk) & t1_mask) << 6;
            const uint32_t miss = wf_t1m_probe1(
                t1_bytes, boff, _mm512_broadcast_i64x4(vk), vgen512, vmask24_gen, datas, kinds, idx);
            m64 |= (uint64_t)miss << j;
        }
        if (BUSTER_UNLIKELY(m64 != 0u))
        {
            wf_intern_resolve_t1_mask_cold(eng, seg_base, ic, save_off, m64, false);
            t1_bytes = (const uint8_t*)eng->t1_sets;
            t1_mask = eng->t1_mask;
            vmask128 = _mm_set1_epi32((int)t1_mask);
        }
    }
}

// Batch-persist 2-way T1M interner with fused branchless is_macro_bits tagging (~1.1 KiB). Uses hot
// L1D stack scratch, skips 512-bit hash setup when n < 4 (62-75% of Lua/musl calls), and prefetches
// all items before probing via folded vpternlogq(mem) + shared preserve_most miss resolver.
BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_batch_t1_2w_mac(
    WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t count)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;
    const uint64_t gen_hi = (uint64_t)eng->t1_gen << 48;
    const __m512i vmask24_gen = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000),
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    const __m512i vgen512 = _mm512_setr_epi64(
        0LL, 0LL, 0LL, (long long)gen_hi,
        0LL, 0LL, 0LL, (long long)gen_hi);
    const uint8_t* t1_bytes = (const uint8_t*)eng->t1_sets;
    uint32_t t1_mask = eng->t1_mask;
    __m256i b_vk[BUSTER_WF_T1_MINI] __attribute__((aligned(64)));
    uint32_t b_boff[BUSTER_WF_T1_MINI] __attribute__((aligned(64)));
    uint32_t save_off[BUSTER_WF_T1_MINI] __attribute__((aligned(64)));
    eng->stats.l1_hits += count;

    for (uint32_t base = 0u; base < count; base += BUSTER_WF_T1_MINI)
    {
        const uint32_t n = (count - base) < BUSTER_WF_T1_MINI ? (count - base) : BUSTER_WF_T1_MINI;
        const uint16_t* const restrict ic = idxs + base;
        uint32_t j = 0u;
        if (n >= 4u)
        {
            const __m512i vseed512 = _mm512_broadcast_i32x4(_mm_set_epi64x(
                (long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15)));
            const __m512i vidx048c = _mm512_setr_epi32(0, 4, 8, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            const __m128i vmask128 = _mm_set1_epi32((int)t1_mask);
            __m512i* const restrict b_vk512 = (__m512i*)b_vk;
            __m128i* const restrict b_bo128 = (__m128i*)b_boff;
#pragma clang loop vectorize(disable) unroll(disable)
            for (; j + 4u <= n; j += 4u)
            {
                __m512i z01;
                __m512i z23;
                const __m128i v_b4 = wf_t1m_hash4(
                    src, datas, lens, ic + j, save_off + j, t1_bytes,
                    vseed512, vidx048c, vmask128, &z01, &z23);
                b_vk512[j >> 1] = z01;
                b_vk512[(j >> 1) + 1u] = z23;
                b_bo128[j >> 2] = v_b4;
            }
        }
#pragma clang loop vectorize(disable) unroll(disable)
        for (; j < n; j += 1u)
        {
            const uint32_t idx = ic[j];
            const uint32_t o = datas[idx];
            save_off[j] = o;
            const __m256i vk = wf_load_key24_src(src + o, lens[idx]);
            const uint32_t boff = ((uint32_t)wf_t1_hash24_ymm(vk) & t1_mask) << 6;
            __builtin_prefetch(t1_bytes + boff, 0, 3);
            b_vk[j] = vk;
            b_boff[j] = boff;
        }
        uint32_t miss_mask = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            const uint32_t idx = ic[k];
            const uint32_t miss = wf_t1m_probe1_mac(
                t1_bytes, b_boff[k], _mm512_broadcast_i64x4(b_vk[k]), vgen512, vmask24_gen, datas, kinds, mac_bits, idx);
            miss_mask |= miss << k;
        }
        if (BUSTER_UNLIKELY(miss_mask != 0u))
        {
            wf_intern_resolve_t1_mask_cold(eng, seg_base, ic, save_off, (uint64_t)miss_mask, true);
            t1_bytes = (const uint8_t*)eng->t1_sets;
            t1_mask = eng->t1_mask;
        }
    }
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

// Dedicated 512-bit ZMM Tier-1L batch interner for >24B identifiers (zero T1 pollution!).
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
    const uint64_t gen_hi = (uint64_t)eng->t1_gen << 48;
    const __m512i vmask56_gen = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    const __m512i vgen512 = _mm512_set1_epi64((long long)gen_hi);
    const __m512i vmiss_key = _mm512_set1_epi8(1);

    __m512i* const restrict m_key512 = (__m512i*)tile->intern_m_key;
    uint32_t* const restrict m_off = tile->intern_batch_off;
    uint32_t* const restrict m_hash = tile->intern_l2_hash;
    uint8_t* const restrict l2_j = tile->intern_l2_j;

    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const uint32_t l = lens[idx];
        const uint32_t o = datas[idx];
        m_off[j] = o;
        if (BUSTER_LIKELY(l <= 56u))
        {
            const __m512i vk = _mm512_maskz_mov_epi8((__mmask64)((UINT64_C(1) << l) - 1u), _mm512_loadu_si512((const void*)(src + o)));
            const uint32_t h = wf_t1l_hash_zmm(vk);
            __builtin_prefetch(t1l + (h & t1l_mask), 0, 3);
            _mm512_store_si512((void*)(m_key512 + j), _mm512_mask_blend_epi64((__mmask8)0x80, vk, vgen512));
            m_hash[j] = h;
        }
        else
        {
            const uint32_t h = wf_hash_long(src + o, wf_tile_name_length(src + o, l));
            __builtin_prefetch(eng->l2_idents + (h & BUSTER_WF_L2_MASK), 1, 3);
            _mm512_store_si512((void*)(m_key512 + j), vmiss_key);
            m_hash[j] = h;
        }
    }

    uint32_t nl2 = 0u;
    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const WfT1LongEntry* const el = t1l + (m_hash[j] & t1l_mask);
        const __m512i ve = _mm512_load_si512((const void*)el);
        const __m512i vk = _mm512_load_si512((const void*)(m_key512 + j));
        datas[idx] = el->data;
        kinds[idx] = el->kind;
        const uint32_t miss = (uint32_t)(_mm512_test_epi64_mask(_mm512_xor_si512(ve, vk), vmask56_gen) != 0);
        l2_j[nl2] = (uint8_t)j;
        nl2 += miss;
    }

    eng->stats.l1_hits += (nm - nl2);

    if (nl2 != 0u)
    {
        for (uint32_t q = 0u; q < nl2 && q < 16u; q += 1u)
        {
            __builtin_prefetch(eng->l2_idents + (m_hash[l2_j[q]] & BUSTER_WF_L2_MASK), 1, 3);
        }
        for (uint32_t q = 0u; q < nl2; q += 1u)
        {
            if (q + 16u < nl2)
            {
                __builtin_prefetch(eng->l2_idents + (m_hash[l2_j[q + 16u]] & BUSTER_WF_L2_MASK), 1, 3);
            }
            const uint32_t jq = l2_j[q];
            const uint32_t idx = idxs[jq];
            const uint32_t l = wf_tile_name_length(src + m_off[jq], lens[idx]);
            const uint32_t h = m_hash[jq];
            const uint64_t dk = wf_intern_l2(eng, src + m_off[jq], l, h, 1u);
            const uint32_t d = (uint32_t)dk;
            const uint8_t kd = (uint8_t)(dk >> 32);
            datas[idx] = d;
            kinds[idx] = kd;
            if (BUSTER_UNLIKELY(wf_id_needs_dyn_line(eng, d, kd)))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, m_off[jq]);
            }
            else if (BUSTER_LIKELY(l <= 56u))
            {
                const uint8_t sk = wf_t1_store_kind(eng, d, kd);
                const uint64_t sdk = (uint64_t)d | ((uint64_t)sk << 32) | gen_hi;
                const __m512i vk = _mm512_load_si512((const void*)(m_key512 + jq));
                const __m512i entry = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)sdk));
                _mm512_store_si512((void*)(t1l + (h & t1l_mask)), entry);
            }
        }
    }
}

// Whether src[at], behind a 0xHH literal, is a sign, which the literal may take (`0x1e+1`, #5913): 1 or 0.
static inline uint32_t wf_hex4_signed(const uint8_t* src, uint32_t at)
{
    return wf_num_is_sign(src[at + 4u]) ? 1u : 0u;
}

// Marks a run of 4-byte 0xHH hex literals as WF_TOK_SPELL, keeping their source offset in data so `#` spells them
// as written and `wf_restore_spelled_ints` decodes their value later (#5448); invalid hex falls back per token.
BUSTER_WF_WARM_FE
static uint32_t wf_parse_hex16_burst(const uint8_t* restrict src, const uint8_t* restrict lens,
                                     uint8_t* restrict kinds, const uint32_t* restrict datas,
                                     const uint16_t* restrict idxs, uint32_t k4, uint32_t nint4p)
{
    while (k4 + 15u < nint4p)
    {
        bool ok = true;
        for (uint32_t j = 0u; j < 16u && ok; j += 1u)
        {
            const uint32_t idx = idxs[k4 + j];
            const uint8_t* const p = src + datas[idx];
            ok = lens[idx] == 4u && p[0] == '0' && (p[1] | 0x20u) == 'x' &&
                 wf_hex_lut[p[2]] != 0u && wf_hex_lut[p[3]] != 0u && !wf_num_is_sign(p[4]);
        }
        if (!ok)
        {
            break;
        }
        for (uint32_t j = 0u; j < 16u; j += 1u)
        {
            kinds[idxs[k4 + j]] = WF_TOK_SPELL;
        }
        k4 += 16u;
    }
    return k4;
}

// 8-token form of wf_parse_hex16_burst for shorter hex runs.
BUSTER_WF_WARM_FE
static uint32_t wf_parse_hex8_burst(const uint8_t* restrict src, const uint8_t* restrict lens,
                                    uint8_t* restrict kinds, const uint32_t* restrict datas,
                                    const uint16_t* restrict idxs, uint32_t k4, uint32_t nint4p)
{
    while (k4 + 7u < nint4p)
    {
        bool ok = true;
        for (uint32_t j = 0u; j < 8u && ok; j += 1u)
        {
            const uint32_t idx = idxs[k4 + j];
            const uint8_t* const p = src + datas[idx];
            ok = lens[idx] == 4u && p[0] == '0' && (p[1] | 0x20u) == 'x' &&
                 wf_hex_lut[p[2]] != 0u && wf_hex_lut[p[3]] != 0u && !wf_num_is_sign(p[4]);
        }
        if (!ok)
        {
            break;
        }
        for (uint32_t j = 0u; j < 8u; j += 1u)
        {
            kinds[idxs[k4 + j]] = WF_TOK_SPELL;
        }
        k4 += 8u;
    }
    return k4;
}

// Isolated scalar-only post-scan integer parser: ZERO live ZMM registers (zero vzeroupper/spills),
// 1-load 2-digit & 3-digit (VPDPWSSD) fast paths + SWAR64/PEXT 4+ digit decimal/hex!
BUSTER_WF_HOT_FE
static void wf_parse_ints_batch(WfEngine* eng, uint32_t seg_base, uint32_t nint1, uint32_t nint2, uint32_t nint3, uint32_t nint4p)
{
    WfTile* const restrict tile = eng->tile;
    const uint8_t* const restrict src = eng->src;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint16_t* const restrict int1_idxs = tile->intern_int1_idxs;
    const uint16_t* const restrict int2_idxs = tile->intern_int2_idxs;
    const uint16_t* const restrict int3_idxs = tile->intern_int3_idxs;
    const uint16_t* const restrict int4p_idxs = tile->intern_int4p_idxs;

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
                    wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 3u);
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
            wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 3u);
        }
    }

    uint32_t k4 = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    while (k4 < nint4p)
    {
        const uint32_t idx = int4p_idxs[k4];
        const uint32_t tlen = lens[idx];
        if (BUSTER_UNLIKELY(tlen == 4u && k4 + 3u < nint4p))
        {
            if (k4 + 15u < nint4p && lens[int4p_idxs[k4 + 15u]] == 4u &&
                (uint32_t)(datas[int4p_idxs[k4 + 15u]] - datas[idx]) <= 124u)
            {
                const uint32_t next_k4 = wf_parse_hex16_burst(src, lens, tile->kind + seg_base, datas, int4p_idxs, k4, nint4p);
                if (next_k4 > k4)
                {
                    k4 = next_k4;
                    continue;
                }
            }
            if (k4 + 7u < nint4p && lens[int4p_idxs[k4 + 7u]] == 4u &&
                (uint32_t)(datas[int4p_idxs[k4 + 7u]] - datas[idx]) <= 60u)
            {
                const uint32_t next_k4 = wf_parse_hex8_burst(src, lens, tile->kind + seg_base, datas, int4p_idxs, k4, nint4p);
                if (next_k4 > k4)
                {
                    k4 = next_k4;
                    continue;
                }
            }
            const uint32_t idx1 = int4p_idxs[k4 + 1u];
            const uint32_t idx2 = int4p_idxs[k4 + 2u];
            const uint32_t idx3 = int4p_idxs[k4 + 3u];
            if (((lens[idx1] ^ 4u) | (lens[idx2] ^ 4u) | (lens[idx3] ^ 4u)) == 0u)
            {
                uint32_t r0, r1, r2, r3;
                memcpy(&r0, src + datas[idx], 4u);
                memcpy(&r1, src + datas[idx1], 4u);
                memcpy(&r2, src + datas[idx2], 4u);
                memcpy(&r3, src + datas[idx3], 4u);
                if ((((r0 & 0xdfffu) ^ 0x5830u) | ((r1 & 0xdfffu) ^ 0x5830u) |
                     ((r2 & 0xdfffu) ^ 0x5830u) | ((r3 & 0xdfffu) ^ 0x5830u) |
                     wf_hex4_signed(src, datas[idx]) | wf_hex4_signed(src, datas[idx1]) |
                     wf_hex4_signed(src, datas[idx2]) | wf_hex4_signed(src, datas[idx3])) == 0u)
                {
                    const uint64_t h8 = (uint64_t)(r0 >> 16) | ((uint64_t)(r1 >> 16) << 16) |
                                        ((uint64_t)(r2 >> 16) << 32) | ((uint64_t)(r3 >> 16) << 48);
                    const uint64_t th = h8 | UINT64_C(0x8080808080808080);
                    const uint64_t is_d = (th - UINT64_C(0x3030303030303030)) & ~(th - UINT64_C(0x3a3a3a3a3a3a3a3a));
                    const uint64_t lh = h8 | UINT64_C(0xa0a0a0a0a0a0a0a0);
                    const uint64_t is_a = (lh - UINT64_C(0x6161616161616161)) & ~(lh - UINT64_C(0x6767676767676767));
                    if (BUSTER_LIKELY((h8 & UINT64_C(0x8080808080808080)) == 0u &&
                                         ((is_d | is_a) & UINT64_C(0x8080808080808080)) == UINT64_C(0x8080808080808080)))
                    {
                        tile->kind[seg_base + idx] = WF_TOK_SPELL;
                        tile->kind[seg_base + idx1] = WF_TOK_SPELL;
                        tile->kind[seg_base + idx2] = WF_TOK_SPELL;
                        tile->kind[seg_base + idx3] = WF_TOK_SPELL;
                        k4 += 4u;
                        continue;
                    }
                }
            }
        }
        const uint8_t* const p = src + datas[idx];
        uint32_t v = 0u;
        if (BUSTER_LIKELY(p[0] != '0' && wf_parse_int_3p_fast(p, tlen, &v)))
        {
            datas[idx] = v;
        }
        else
        {
            wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, tlen);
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
            valid = !wf_num_diagnose_cold(spelling, flen, &error);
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
        else if (BUSTER_LIKELY(eng->f64_count < BUSTER_WF_MAX_F64_POOL))
        {
            const uint32_t fid = eng->f64_count++;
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
            const uint64_t end = wf_num_end(src, start + 1u);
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

#if BUSTER_WF_CXX
// Takes the tokens that the compaction is about to drop, the later parts of joined ones, out of the runs' numbers.
BUSTER_WF_PRESERVE_FE_COLD
static void cxx_move_runs(WfEngine* eng, uint32_t start_count)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t at = start_count;
    uint32_t dropped = 0u;
    for (uint32_t i = 0u; i < eng->cxx.run_count; i += 1u)
    {
        CxxRun* const run = &eng->cxx.runs[i];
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
#endif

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

static inline __attribute__((always_inline)) void wf_intern_chunk64(
    WfEngine* eng, WfTile* tile,
    uint8_t* kinds, const uint8_t* lens,
    uint32_t i, uint32_t blk_end, uint32_t count,
    __mmask64 k_valid, bool is_full, __m512i vk, uint64_t ki,
    bool saw_char, bool* saw_float_hole,
    __m512i vident, __m512i vint, __m512i vchar, __m512i vdot, __m512i v3, __m512i v8,
    __m512i v24, __m512i vi64,
    uint32_t* n_id8,
    uint32_t* n_id24, uint32_t* nxlong,
    uint32_t* nint1, uint32_t* nint2, uint32_t* nint3, uint32_t* nint4p)
{
    const __m512i vl = _mm512_load_si512((const void*)(lens + i));
    const uint64_t kd = (uint64_t)_mm512_mask_cmpeq_epi8_mask(k_valid, vk, vdot);
    uint64_t fl_m = (ki & (kd >> 1)) | (kd & (ki >> 1));
    if (is_full)
    {
        if (BUSTER_UNLIKELY((int64_t)(kd | ki) < 0))
        {
            const uint8_t nk = (i + 64u < count) ? kinds[i + 64u] : 0u;
            if (((ki >> 63) != 0u && nk == WF_TOK_DOT) || ((kd >> 63) != 0u && nk == WF_TOK_INT))
            {
                fl_m |= UINT64_C(1) << 63;
            }
        }
    }
    else
    {
        const uint32_t last_idx = (i + 64u <= blk_end) ? (i + 63u) : (blk_end - 1u);
        const uint32_t lb = last_idx - i;
        if ((((kd | ki) >> lb) & 1u) != 0u && last_idx + 1u < count)
        {
            const uint8_t nk = kinds[last_idx + 1u];
            if ((((ki >> lb) & 1u) != 0u && nk == WF_TOK_DOT) || (((kd >> lb) & 1u) != 0u && nk == WF_TOK_INT))
            {
                fl_m |= UINT64_C(1) << lb;
            }
        }
    }
    if (BUSTER_UNLIKELY(fl_m != 0u))
    {
        while (fl_m != 0u)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(fl_m);
            fl_m &= fl_m - 1u;
            if (wf_fixup_float_at_cold(eng, tile, i + b))
            {
                *saw_float_hole = true;
            }
        }
        vk = _mm512_load_si512((const void*)(kinds + i));
        ki = (uint64_t)_mm512_mask_cmpeq_epi8_mask(k_valid, vk, vint);
    }

    const __mmask64 k_id = _mm512_mask_cmpeq_epi8_mask(k_valid, vk, vident);
    const __mmask64 k_int = (__mmask64)ki;
    if (BUSTER_UNLIKELY(saw_char))
    {
        const __mmask64 k_ch = _mm512_mask_cmpeq_epi8_mask(k_valid, vk, vchar);
        if (BUSTER_UNLIKELY(k_ch != 0u))
        {
            _mm512_store_si512((void*)(kinds + i), _mm512_mask_mov_epi8(vk, k_ch, vint));
        }
    }
    const __m512i vbase = _mm512_set1_epi16((short)i);

    const __mmask64 k_le8 = _mm512_mask_cmple_epu8_mask(k_id, vl, v8);
    const __mmask64 k_gt8 = _kandn_mask64(k_le8, k_id);
    const __mmask64 k_xl = _mm512_mask_cmpgt_epu8_mask(k_gt8, vl, v24);
    const __mmask64 k_id24 = _kandn_mask64(k_xl, k_gt8);
    const uint32_t b8 = *n_id8;
    const uint32_t b24 = *n_id24;
    const uint32_t e8 = wf_emit_idx_zmm(tile->intern_id8_idxs, b8, k_le8, vi64, vbase);
    const uint32_t e24 = wf_emit_idx_zmm(tile->intern_id24_idxs, b24, k_id24, vi64, vbase);
    *n_id8 = e8;
    *n_id24 = e24;
    if (BUSTER_UNLIKELY(k_xl != 0u))
    {
        *nxlong = wf_emit_idx_zmm(tile->intern_xlong_idxs, *nxlong, k_xl, vi64, vbase);
    }

    const __mmask64 k_i1 = _mm512_mask_cmpeq_epi8_mask(k_int, vl, vident);
    const __mmask64 k_r1 = _kandn_mask64(k_i1, k_int);
    *nint1 = wf_emit_idx_zmm(tile->intern_int1_idxs, *nint1, k_i1, vi64, vbase);
    if (BUSTER_UNLIKELY(k_r1 != 0u))
    {
        const __mmask64 k_i2 = _mm512_mask_cmpeq_epi8_mask(k_r1, vl, vint);
        const __mmask64 k_r2 = _kandn_mask64(k_i2, k_r1);
        *nint2 = wf_emit_idx_zmm(tile->intern_int2_idxs, *nint2, k_i2, vi64, vbase);
        const __mmask64 k_i3 = _mm512_mask_cmpeq_epi8_mask(k_r2, vl, v3);
        const __mmask64 k_i4 = _kandn_mask64(k_i3, k_r2);
        *nint3 = wf_emit_idx_zmm(tile->intern_int3_idxs, *nint3, k_i3, vi64, vbase);
        *nint4p = wf_emit_idx_zmm(tile->intern_int4p_idxs, *nint4p, k_i4, vi64, vbase);
    }
}

// L1D-resident single-pass sub-block scan (dot-float + char->int + int-parse); returns n_id8 | (n_id24 << 16).
BUSTER_WF_HOT_FE
static uint32_t wf_intern_block_scan(WfEngine* eng, uint32_t seg_base, uint32_t blk_start, uint32_t blk_end,
                                     uint32_t count, bool saw_char, bool* saw_float_hole, uint32_t* io_nxlong)
{
    WfTile* const tile = eng->tile;
    uint8_t* const kinds = tile->kind;
    const uint8_t* const lens = tile->tok_len;
    uint32_t* const datas = tile->data;
    uint32_t nxlong = *io_nxlong;
    uint32_t n_id8 = 0u;
    uint32_t n_id24 = 0u;
    uint32_t nint1 = 0u;
    uint32_t nint2 = 0u;
    uint32_t nint3 = 0u;
    uint32_t nint4p = 0u;
    const __m512i vident = _mm512_set1_epi8(WF_TOK_IDENT); // == 1
    const __m512i vint = _mm512_set1_epi8(WF_TOK_INT);     // == 2
    const __m512i vchar = _mm512_set1_epi8(WF_TOK_CHAR);
    const __m512i vdot = _mm512_set1_epi8(WF_TOK_DOT);
    const __m512i v3 = _mm512_set1_epi8(3);
    const __m512i v8 = _mm512_set1_epi8(8);
    const __m512i v24 = _mm512_set1_epi8(24);
    const __m512i vi64 = _mm512_load_si512((const void*)wf_iota64);
    uint32_t i = blk_start & ~63u;
    if (BUSTER_UNLIKELY(i < blk_start))
    {
        uint64_t vm = ~((UINT64_C(1) << (blk_start - i)) - 1u);
        if (i + 64u > blk_end)
        {
            vm &= (UINT64_C(1) << (blk_end - i)) - 1u;
        }
        const __m512i vk0 = _mm512_load_si512((const void*)(kinds + i));
        const uint64_t ki0 = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)vm, vk0, vint);
        wf_intern_chunk64(eng, tile, kinds, lens, i, blk_end, count, (__mmask64)vm, false, vk0, ki0,
                          saw_char, saw_float_hole,
                          vident, vint, vchar, vdot, v3, v8,
                          v24, vi64,
                          &n_id8,
                          &n_id24, &nxlong, &nint1, &nint2, &nint3, &nint4p);
        i += 64u;
    }
    const uint32_t full_end = blk_end & ~63u;
    for (; i < full_end; i += 64u)
    {
        const __m512i group = _mm512_load_si512((const void*)(kinds + i));
        const uint64_t nums = (uint64_t)_mm512_cmpeq_epi8_mask(group, vint);
        if (BUSTER_UNLIKELY(__builtin_popcountll(nums) >= 20))
        {
            _Static_assert(WF_TOK_RBRACE == WF_TOK_LBRACE + 1, "consecutive brace tokens");
            const __m512i delta = _mm512_sub_epi8(group, _mm512_set1_epi8(WF_TOK_LBRACE));
            const uint64_t braces = _mm512_cmple_epu8_mask(delta, _mm512_set1_epi8(1));
            const uint64_t commas = _mm512_cmpeq_epi8_mask(group, _mm512_set1_epi8(WF_TOK_COMMA));
            if ((nums | braces | commas) == UINT64_MAX && (i + 64u >= count || kinds[i + 64u] != WF_TOK_DOT) &&
                wf_intern_decimal_block(eng->src, datas + i, lens + i, nums))
            {
                continue;
            }
        }
        wf_intern_chunk64(eng, tile, kinds, lens, i, blk_end, count, (__mmask64)~UINT64_C(0), true, group, nums,
                          saw_char, saw_float_hole,
                          vident, vint, vchar, vdot, v3, v8,
                          v24, vi64,
                          &n_id8,
                          &n_id24, &nxlong, &nint1, &nint2, &nint3, &nint4p);
    }
    if (BUSTER_UNLIKELY(i < blk_end))
    {
        const uint64_t vm = (UINT64_C(1) << (blk_end - i)) - 1u;
        const __m512i vkt = _mm512_load_si512((const void*)(kinds + i));
        const uint64_t kit = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)vm, vkt, vint);
        wf_intern_chunk64(eng, tile, kinds, lens, i, blk_end, count, (__mmask64)vm, false, vkt, kit,
                          saw_char, saw_float_hole,
                          vident, vint, vchar, vdot, v3, v8,
                          v24, vi64,
                          &n_id8,
                          &n_id24, &nxlong, &nint1, &nint2, &nint3, &nint4p);
    }

    if ((nint1 | nint2 | nint3 | nint4p) != 0u)
    {
        wf_parse_ints_batch(eng, seg_base, nint1, nint2, nint3, nint4p);
    }

    *io_nxlong = nxlong;
    return n_id8 | (n_id24 << 16);
}

BUSTER_WF_WARM_FE
static void wf_intern_drain_t1l_mac_cold(WfEngine* eng, uint32_t long_seg, uint32_t nxlong)
{
    WfTile* const tile = eng->tile;
    const uint64_t* const restrict mac_bits = eng->is_macro_bits;
    eng->stats.total_idents += nxlong;
    for (uint32_t b = 0u; b < nxlong; b += 64u)
    {
        const uint32_t bcnt = (b + 64u < nxlong) ? 64u : (nxlong - b);
        const uint16_t* const restrict xidxs = tile->intern_xlong_idxs + b;
        wf_intern_batch_t1l(eng, long_seg, xidxs, bcnt);
        if (BUSTER_LIKELY(!eng->failed))
        {
            const uint32_t* const restrict xdatas = tile->data + long_seg;
            uint8_t* const restrict xkinds = tile->kind + long_seg;
            for (uint32_t j = 0u; j < bcnt; j += 1u)
            {
                const uint32_t xidx = xidxs[j];
                xkinds[xidx] = wf_batch_tag_macro_kind(mac_bits, xdatas[xidx], xkinds[xidx]);
            }
        }
    }
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) void wf_intern_tile_batch_mac_cold(WfEngine* eng, uint32_t start_count)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const bool saw_char = tile->saw_char;
    bool saw_float_hole = false;

    uint32_t nxlong = 0u;
    uint32_t long_seg = start_count & ~0xffffu;
    uint32_t blk_start = start_count;
    while (blk_start < count)
    {
        const uint32_t seg_base = blk_start & ~0xffffu;
        const uint32_t seg_end = seg_base + 65536u;
        const uint32_t aligned_end = (blk_start & ~63u) + BUSTER_WF_INTERN_BLK;
        uint32_t blk_end = aligned_end < count ? aligned_end : count;
        if (BUSTER_UNLIKELY(blk_end > seg_end))
        {
            blk_end = seg_end;
        }
        long_seg = seg_base;
        const uint32_t packed = wf_intern_block_scan(eng, seg_base, blk_start, blk_end, count, saw_char, &saw_float_hole, &nxlong);
        const uint32_t n_id8 = packed & 0xffffu;
        const uint32_t n_id24 = packed >> 16;
        if (BUSTER_LIKELY(n_id8 != 0u))
        {
            eng->stats.total_idents += n_id8;
            wf_intern_batch_t1s_4w_mac(eng, seg_base, tile->intern_id8_idxs, n_id8);
        }
        if (n_id24 != 0u)
        {
            eng->stats.total_idents += n_id24;
            wf_intern_batch_t1_2w_mac(eng, seg_base, tile->intern_id24_idxs, n_id24);
        }
        if (BUSTER_UNLIKELY(nxlong >= BUSTER_WF_INTERN_BLK || (blk_end == seg_end && nxlong != 0u)))
        {
            wf_intern_drain_t1l_mac_cold(eng, long_seg, nxlong);
            nxlong = 0u;
        }
        blk_start = blk_end;
    }
    if (BUSTER_UNLIKELY(nxlong != 0u))
    {
        wf_intern_drain_t1l_mac_cold(eng, long_seg, nxlong);
    }
    if (BUSTER_UNLIKELY(saw_float_hole || tile->exp_hole != 0u))
    {
        if ((tile->exp_hole & 2u) != 0u)
        {
            wf_number_tails_cold(eng, start_count);
        }
        tile->exp_hole = 0u;
#if BUSTER_WF_CXX
        cxx_move_runs(eng, start_count);
#endif
        wf_compact_skipped_cold(tile, start_count);
    }
}

BUSTER_WF_HOT_FE
static void wf_intern_tile(WfEngine* eng, uint32_t start_count)
{
    if (BUSTER_UNLIKELY(eng->batch_ident_persist && eng->has_macros))
    {
        wf_intern_tile_batch_mac_cold(eng, start_count);
    }
    else
    {
        WfTile* const tile = eng->tile;
        const uint32_t count = tile->count;
        const bool saw_char = tile->saw_char;
        bool saw_float_hole = false;

        uint32_t nxlong = 0u;
        uint32_t long_seg = start_count & ~0xffffu;
        uint32_t blk_start = start_count;
        while (blk_start < count)
        {
            const uint32_t seg_base = blk_start & ~0xffffu;
            const uint32_t seg_end = seg_base + 65536u;
            const uint32_t aligned_end = (blk_start & ~63u) + BUSTER_WF_INTERN_BLK;
            uint32_t blk_end = aligned_end < count ? aligned_end : count;
            if (BUSTER_UNLIKELY(blk_end > seg_end))
            {
                blk_end = seg_end;
            }
            long_seg = seg_base;
            const uint32_t packed = wf_intern_block_scan(eng, seg_base, blk_start, blk_end, count, saw_char, &saw_float_hole, &nxlong);
            const uint32_t n_id8 = packed & 0xffffu;
            const uint32_t n_id24 = packed >> 16;
            if (BUSTER_LIKELY(n_id8 != 0u))
            {
                eng->stats.total_idents += n_id8;
                wf_intern_batch_t1s_4w(eng, seg_base, tile->intern_id8_idxs, n_id8);
            }
            if (n_id24 != 0u)
            {
                eng->stats.total_idents += n_id24;
                wf_intern_batch_t1_2w(eng, seg_base, tile->intern_id24_idxs, n_id24);
            }
            if (BUSTER_UNLIKELY(nxlong >= BUSTER_WF_INTERN_BLK || (blk_end == seg_end && nxlong != 0u)))
            {
                eng->stats.total_idents += nxlong;
                for (uint32_t b = 0u; b < nxlong; b += 64u)
                {
                    const uint32_t bcnt = (b + 64u < nxlong) ? 64u : (nxlong - b);
                    wf_intern_batch_t1l(eng, long_seg, tile->intern_xlong_idxs + b, bcnt);
                }
                nxlong = 0u;
            }
            blk_start = blk_end;
        }
        if (BUSTER_UNLIKELY(nxlong != 0u))
        {
            eng->stats.total_idents += nxlong;
            for (uint32_t b = 0u; b < nxlong; b += 64u)
            {
                const uint32_t bcnt = (b + 64u < nxlong) ? 64u : (nxlong - b);
                wf_intern_batch_t1l(eng, long_seg, tile->intern_xlong_idxs + b, bcnt);
            }
        }
        if (BUSTER_UNLIKELY(saw_float_hole || tile->exp_hole != 0u))
        {
            if ((tile->exp_hole & 2u) != 0u)
            {
                wf_number_tails_cold(eng, start_count);
            }
            tile->exp_hole = 0u;
#if BUSTER_WF_CXX
            cxx_move_runs(eng, start_count);
#endif
            wf_compact_skipped_cold(tile, start_count);
        }
    }
}

// The library's functions that have a builtin's name, too: __builtin_NAME (#6555). A use of one declares it.
typedef struct WfLibraryBuiltin WfLibraryBuiltin;
struct WfLibraryBuiltin
{
    char name[16]; // zeros behind it
    char type[16]; // the result, the parameters, `.` for more arguments and `!` for a function that doesn't return
};
_Static_assert(sizeof(WfLibraryBuiltin) == 32u, "a name is a vector that wf_library_builtin_find_cold compares");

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
        for (uint32_t i = 0u; i < sizeof(wf_library_builtins) / sizeof(wf_library_builtins[0]) && result == NULL; i += 1u)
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

typedef enum WfC11Ret
{
    WF_AB_RET_VOID,
    WF_AB_RET_BOOL,
    WF_AB_RET_OBJECT,
} WfC11Ret;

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
