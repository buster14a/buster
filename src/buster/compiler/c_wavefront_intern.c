// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 2 V10: Dual-Direct Interner:
//   Tier-0: <=8B direct-mapped pre-baked L1D table (16 B/entry, ~6 cyc/ident)
//   Tier-1: <=24B direct-mapped pre-baked L2 table (32 B/entry, covers 98.9% of sqlite3.c, zero crc32q!)
//   Tier-2: 4-ahead prefetched 4-way 512 KB L2 table.
#ifndef BUSTER_C_WAVEFRONT_INTERN_C
#define BUSTER_C_WAVEFRONT_INTERN_C

#include "buster/compiler/c_wavefront_base.h"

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

static inline uint32_t wf_t0_slot(uint64_t key8)
{
    return (uint32_t)((key8 * UINT64_C(0x9e3779b97f4a7c15)) >> (64u - BUSTER_WF_T0_SHIFT));
}

static inline __attribute__((always_inline)) uint64_t wf_t1_hash24_ymm(__m256i vk)
{
    const __m128i lo = _mm256_castsi256_si128(vk);
    const __m128i hi = _mm256_extracti128_si256(vk, 1);
    const __m128i seed = _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15));
    const __m128i h1 = _mm_aesenc_si128(lo, hi);
    const __m128i h2 = _mm_aesenc_si128(h1, seed);
    const __m128i h3 = _mm_aesenc_si128(h2, seed);
    return (uint64_t)_mm_cvtsi128_si64(h3);
}

static inline __attribute__((always_inline)) uint64_t wf_t1_hash24_k0(uint64_t k0)
{
    const __m128i lo = _mm_cvtsi64_si128((long long)k0);
    const __m128i seed = _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15));
    const __m128i h1 = _mm_aesenc_si128(lo, _mm_setzero_si128());
    const __m128i h2 = _mm_aesenc_si128(h1, seed);
    const __m128i h3 = _mm_aesenc_si128(h2, seed);
    return (uint64_t)_mm_cvtsi128_si64(h3);
}

static inline __attribute__((always_inline)) __m512i wf_t1_hash4_zmm(__m512i zlo, __m512i zhi)
{
    const __m512i seed = _mm512_broadcast_i32x4(
        _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15)));
    const __m512i h1 = _mm512_aesenc_epi128(zlo, zhi);
    const __m512i h2 = _mm512_aesenc_epi128(h1, seed);
    return _mm512_aesenc_epi128(h2, seed);
}

static inline uint32_t wf_h64_to_l2(uint64_t h)
{
    return (uint32_t)h | 0x80000000u;
}

static inline uint32_t wf_hash_24_u32(const uint8_t* p, uint32_t len)
{
    const __m256i vk = _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << len) - 1u), p);
    return wf_h64_to_l2(wf_t1_hash24_ymm(vk));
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

static inline __attribute__((always_inline)) uint32_t wf_hash_long(const uint8_t* p, uint32_t len)
{
    if (__builtin_expect(len <= 64u, 1))
    {
        const __mmask64 km = len == 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << len) - 1u);
        const __m512i v = _mm512_maskz_loadu_epi8(km, p);
        const __m128i v0 = _mm512_castsi512_si128(v);
        const __m128i v1 = _mm512_extracti32x4_epi32(v, 1);
        const __m128i v2 = _mm512_extracti32x4_epi32(v, 2);
        const __m128i v3 = _mm512_extracti32x4_epi32(v, 3);
        const __m128i seed = _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15));
        const __m128i a = _mm_aesenc_si128(v0, v1);
        const __m128i b = _mm_aesenc_si128(v2, v3);
        const __m128i h1 = _mm_aesenc_si128(a, b);
        const __m128i h2 = _mm_aesenc_si128(h1, seed);
        return wf_h64_to_l2((uint64_t)_mm_cvtsi128_si64(h2));
    }
    return wf_hash_gt64_cold(p, len);
}

static inline uint32_t wf_bake_ident(const WfEngine* eng, uint32_t id, uint8_t* out_kind)
{
    uint8_t k = id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
    if (__builtin_expect(eng->has_macros && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u), 0))
    {
        k = WF_TOK_MACRO_IDENT;
    }
    *out_kind = k;
    return id;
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
    if (__builtin_expect(len <= 32u, 1))
    {
        const __mmask32 km = len == 32u ? ~(__mmask32)0 : (__mmask32)((UINT32_C(1) << len) - 1u);
        const __m256i va = _mm256_maskz_loadu_epi8(km, a);
        const __m256i vb = _mm256_maskz_loadu_epi8(km, b);
        return _mm256_cmpneq_epi8_mask(va, vb) == 0u;
    }
    if (__builtin_expect(len <= 64u, 1))
    {
        const __mmask64 km = len == 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << len) - 1u);
        const __m512i va = _mm512_maskz_loadu_epi8(km, a);
        const __m512i vb = _mm512_maskz_loadu_epi8(km, b);
        return _mm512_cmpneq_epi8_mask(va, vb) == 0u;
    }
    return wf_eq_bytes_long_cold(a, b, len);
}

static inline __attribute__((always_inline)) void wf_t0_install(uint64_t* t0, uint32_t s0, uint64_t k0, uint32_t data, uint8_t kind)
{
    uint32_t* const t0_val = (uint32_t*)(t0 + BUSTER_WF_T0_SIZE);
    if (__builtin_expect(data < (UINT32_C(1) << 24), 1))
    {
        t0[s0] = k0;
        t0_val[s0] = (data << 8) | (uint32_t)kind;
    }
    else if (t0[s0] == k0)
    {
        t0[s0] = 0u;
    }
}

static inline __attribute__((always_inline)) uint32_t wf_t1l_hash_zmm(__m512i v)
{
    const __m128i v0 = _mm512_castsi512_si128(v);
    const __m128i v1 = _mm512_extracti32x4_epi32(v, 1);
    const __m128i v2 = _mm512_extracti32x4_epi32(v, 2);
    const __m128i v3 = _mm512_extracti32x4_epi32(v, 3);
    const __m128i seed = _mm_set_epi64x((long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0x9e3779b97f4a7c15));
    const __m128i a = _mm_aesenc_si128(v0, v1);
    const __m128i b = _mm_aesenc_si128(v2, v3);
    const __m128i h1 = _mm_aesenc_si128(a, b);
    const __m128i h2 = _mm_aesenc_si128(h1, seed);
    return wf_h64_to_l2((uint64_t)_mm_cvtsi128_si64(h2));
}

static inline __attribute__((always_inline)) void wf_t1l_install_zmm(
    WfEngine* eng, uint32_t hash, __m512i vk, uint32_t data, uint8_t kind)
{
    const uint32_t sl = hash & BUSTER_WF_T1L_MASK;
    const uint64_t dk_g = (uint64_t)data | ((uint64_t)kind << 32) | ((uint64_t)eng->t1_gen << 48);
    const __m512i entry = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)dk_g));
    _mm512_store_si512((void*)(eng->t1_long + sl), entry);
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_caches_install_baked(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t data, uint8_t kind)
{
    if (len >= 1u && len <= 24u)
    {
        const __m256i vk = _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << len) - 1u), p);
        if (eng->line_ident_id != 0u && data == eng->line_ident_id && kind == WF_TOK_MACRO_IDENT)
        {
            if (len <= 8u)
            {
                const uint64_t k0 = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vk));
                const uint32_t s0 = wf_t0_slot(k0);
                if (eng->t0[s0] == k0) eng->t0[s0] = 0u;
            }
            const uint32_t s1 = (uint32_t)(wf_t1_hash24_ymm(vk) >> (64u - BUSTER_WF_T1_SHIFT));
            eng->t1[s1].gen = 0u;
            return;
        }
        const uint64_t dk = (uint64_t)data | ((uint64_t)kind << 32) | ((uint64_t)eng->t1_gen << 48);
        if (len <= 8u)
        {
            const uint64_t k0 = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vk));
            wf_t0_install(eng->t0, wf_t0_slot(k0), k0, data, kind);
        }
        const uint32_t s1 = (uint32_t)(wf_t1_hash24_ymm(vk) >> (64u - BUSTER_WF_T1_SHIFT));
        WfT1Entry* const e1 = eng->t1 + s1;
        _mm256_store_si256((__m256i*)e1, _mm256_insert_epi64(vk, (long long)dk, 3));
    }
    else if (len > 24u && len <= 56u)
    {
        const __mmask64 km = (__mmask64)((UINT64_C(1) << len) - 1u);
        const __m512i vk = _mm512_maskz_loadu_epi8(km, p);
        const uint32_t hash = wf_t1l_hash_zmm(vk);
        wf_t1l_install_zmm(eng, hash, vk, data, kind);
    }
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
BUSTER_WF_COLD
static const WfL2Set* wf_l2_lookup_baked_set_cold(uint32_t set_idx)
{
    uint32_t slot = (set_idx * UINT32_C(2654435761)) >> 22;
    for (;;)
    {
        const uint16_t k = wf_baked_l2_ht_key[slot];
        if (k == (uint16_t)set_idx)
        {
            return (const WfL2Set*)(const void*)(wf_baked_l2_raw + (size_t)wf_baked_l2_ht_val[slot] * 8u);
        }
        if (k == 0xffffu) return NULL;
        slot = (slot + 1u) & 1023u;
    }
}

BUSTER_WF_COLD
static void wf_l2_load_baked_set_cold(WfEngine* eng, uint32_t set_idx)
{
    const WfL2Set* const bset = wf_l2_lookup_baked_set_cold(set_idx);
    if (bset != NULL)
    {
        memcpy(eng->l2_idents + set_idx, bset, sizeof(WfL2Set));
        if (eng->l2_dirty_count < 4096u) eng->l2_dirty_sets[eng->l2_dirty_count++] = (uint16_t)set_idx;
        else eng->l2_dirty_count = 4097u;
    }
}
#endif

// Lean 8-way AVX2 L2 probe & insert (preserve_most cold long-ident helpers -> zero hot spills!); mode: 0=raw id, 1=baked.
BUSTER_WF_WARM_FE
static uint64_t wf_intern_l2(WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash, uint32_t mode)
{
    const __m256i vhash = _mm256_set1_epi32((int)hash);
    const __m256i vzero = _mm256_setzero_si256();
    WfL2Set* const restrict l2_base = eng->l2_idents;
    uint32_t* const restrict str_off = eng->ident_str_off;
    uint8_t* const restrict pool = eng->str_pool;
    uint32_t set_idx = hash & BUSTER_WF_L2_MASK;
    uint32_t found_id = 0u;

    for (uint32_t probe = 0u; probe < BUSTER_WF_L2_SETS && found_id == 0u; probe += 1u)
    {
        WfL2Set* const set = l2_base + set_idx;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
        if (__builtin_expect(eng->l2_lazy_baked && set->hash[0] == 0u &&
                             (((wf_baked_l2_bmp[set_idx >> 6] >> (set_idx & 63u)) & 1u) != 0u), 0))
        {
            wf_l2_load_baked_set_cold(eng, set_idx);
        }
#endif
        const __m256i h8 = _mm256_load_si256((const __m256i*)set->hash);
        uint32_t eq = (uint32_t)_mm256_cmpeq_epi32_mask(h8, vhash);
        while (eq != 0u)
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            eq &= eq - 1u;
            const uint32_t il = set->id_len[w];
            const uint32_t cid = il & 0xfffffu;
            const uint32_t clen = il >> 20;
            if (clen == len || (__builtin_expect(len >= 4095u, 0) && clen == 4095u && eng->ident_str_len[cid] == len))
            {
                if (wf_eq_bytes(pool + str_off[cid], p, len))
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
                const uint32_t new_id = eng->ident_count + 1u;
                if (new_id < BUSTER_WF_MAX_IDENTS && eng->str_pool_used + len + 64u <= eng->str_pool_cap)
                {
                    const uint32_t soff = eng->str_pool_used;
                    if (__builtin_expect(len <= 32u, 1))
                    {
                        const __mmask32 km = len == 32u ? ~(__mmask32)0 : (__mmask32)((UINT32_C(1) << len) - 1u);
                        _mm256_storeu_si256((__m256i*)(pool + soff), _mm256_maskz_loadu_epi8(km, p));
                    }
                    else if (__builtin_expect(len <= 64u, 1))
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
                    eng->ident_count = new_id;
                    str_off[new_id] = soff;
                    eng->ident_str_len[new_id] = (uint16_t)len;
                    set->hash[w] = hash;
                    if (w == 0u)
                    {
                        if (eng->l2_dirty_count < 4096u) eng->l2_dirty_sets[eng->l2_dirty_count++] = (uint16_t)set_idx;
                        else eng->l2_dirty_count = 4097u;
                    }
                    const uint32_t plen = len < 4095u ? len : 4095u;
                    set->id_len[w] = (plen << 20) | (new_id & 0xfffffu);
                    if (__builtin_expect(len == 4u && memcmp(p, "main", 4u) == 0, 0))
                    {
                        eng->main_ident_id = new_id;
                    }
                    if (__builtin_expect(mode != 0u && new_id > BUSTER_WF_KW_COUNT, 1))
                    {
                        return (uint64_t)new_id | ((uint64_t)WF_TOK_IDENT << 32);
                    }
                    found_id = new_id;
                }
                else
                {
                    eng->failed = true;
                    eng->fail_reason = "ident table exhausted";
                    break;
                }
            }
            else
            {
                set_idx = (set_idx + 1u) & BUSTER_WF_L2_MASK;
            }
        }
    }

    if (__builtin_expect(found_id == 0u, 0))
    {
        wf_fail_cold(eng, "ident table exhausted");
        return 0u;
    }
    if (mode != 0u)
    {
        uint8_t k = WF_TOK_IDENT;
        const uint32_t d = wf_bake_ident(eng, found_id, &k);
        return (uint64_t)d | ((uint64_t)k << 32);
    }
    return (uint64_t)found_id;
}

static inline uint32_t wf_intern_one(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t* out_hash)
{
    const uint32_t hash = len <= 24u ? wf_hash_24_u32(p, len) : wf_hash_long(p, len);
    if (out_hash != NULL) *out_hash = hash;
    return (uint32_t)wf_intern_l2(eng, p, len, hash, 0u);
}

// Lean read-only L2 8-way AVX2 lookup for preprocessor #ifdef/#if defined(X).
BUSTER_WF_WARM_FE
static uint32_t wf_lookup_ident_ro_hash(const WfEngine* restrict eng, const uint8_t* restrict p, uint32_t len, uint32_t hash)
{
    const __m256i vhash = _mm256_set1_epi32((int)hash);
    const __m256i vzero = _mm256_setzero_si256();
    const WfL2Set* const restrict l2_base = eng->l2_idents;
    const uint32_t* const restrict str_off = eng->ident_str_off;
    const uint8_t* const restrict pool = eng->str_pool;
    uint32_t set_idx = hash & BUSTER_WF_L2_MASK;
    uint32_t found_id = 0u;
    for (uint32_t probe = 0u; probe < BUSTER_WF_L2_SETS && found_id == 0u; probe += 1u)
    {
        const WfL2Set* set = l2_base + set_idx;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
        if (__builtin_expect(eng->l2_lazy_baked && set->hash[0] == 0u &&
                             (((wf_baked_l2_bmp[set_idx >> 6] >> (set_idx & 63u)) & 1u) != 0u), 0))
        {
            const WfL2Set* const bset = wf_l2_lookup_baked_set_cold(set_idx);
            if (bset != NULL) set = bset;
        }
#endif
        const __m256i h8 = _mm256_load_si256((const __m256i*)set->hash);
        uint32_t eq = (uint32_t)_mm256_cmpeq_epi32_mask(h8, vhash);
        while (eq != 0u)
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            eq &= eq - 1u;
            const uint32_t il = set->id_len[w];
            const uint32_t cid = il & 0xfffffu;
            const uint32_t clen = il >> 20;
            if (clen == len || (__builtin_expect(len >= 4095u, 0) && clen == 4095u && eng->ident_str_len[cid] == len))
            {
                if (wf_eq_bytes(pool + str_off[cid], p, len))
                {
                    found_id = cid;
                    break;
                }
            }
        }
        if (found_id == 0u)
        {
            if (_mm256_cmpeq_epi32_mask(h8, vzero) != 0) break;
            set_idx = (set_idx + 1u) & BUSTER_WF_L2_MASK;
        }
    }
    return found_id;
}

BUSTER_WF_WARM_FE static void wf_hdr_rec_dep_cold(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t hash, uint8_t kind, uint64_t def_hash);
BUSTER_WF_WARM_FE static void wf_hdr_rec_mac_eff_cold(WfEngine* eng, uint32_t id, const uint8_t* name, uint32_t name_len, uint8_t eff_kind, uint32_t val_a, uint32_t val_b, uint64_t def_hash);

static inline uint64_t wf_hash_bytes64(const uint8_t* p, uint32_t len)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ (uint64_t)len;
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        h = (h ^ (uint64_t)p[i]) * UINT64_C(0x100000001b3);
    }
    return h;
}

static inline __attribute__((always_inline)) uint32_t wf_lookup_ident_bloom_hit(
    WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t* out_hash)
{
    if (__builtin_expect(name_len <= 24u, 1))
    {
        const __m256i vk = _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << name_len) - 1u), name);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        const uint32_t hash = wf_h64_to_l2(h64);
        *out_hash = hash;
        const uint64_t bm = wf_bloom_mask(hash);
        if (__builtin_expect((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm, 1))
        {
            return 0u;
        }
        const uint32_t s1 = (uint32_t)(h64 >> (64u - BUSTER_WF_T1_SHIFT));
        const WfT1Entry* const e1 = eng->t1 + s1;
        const __m256i ev = _mm256_load_si256((const __m256i*)e1);
        const __m256i vk_g = _mm256_insert_epi64(vk, (long long)((uint64_t)eng->t1_gen << 48), 3);
        const __m256i mask = _mm256_setr_epi64x(-1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
        if (__builtin_expect(_mm256_testz_si256(_mm256_xor_si256(ev, vk_g), mask) != 0, 1))
        {
            return e1->data;
        }
        return wf_lookup_ident_ro_hash(eng, name, name_len, hash);
    }
    if (__builtin_expect(name_len <= 56u, 1))
    {
        const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << name_len) - 1u), name);
        const uint32_t hash = wf_t1l_hash_zmm(vk);
        *out_hash = hash;
        const uint64_t bm = wf_bloom_mask(hash);
        if (__builtin_expect((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm, 1))
        {
            return 0u;
        }
        const WfT1LongEntry* const el = eng->t1_long + (hash & BUSTER_WF_T1L_MASK);
        const __m512i ev = _mm512_load_si512((const void*)el);
        const __m512i vk_g = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)((uint64_t)eng->t1_gen << 48)));
        const __m512i diff = _mm512_xor_si512(ev, vk_g);
        const __m512i mask = _mm512_setr_epi64(-1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
        if (__builtin_expect(_mm512_test_epi64_mask(diff, mask) == 0u, 1))
        {
            return el->data;
        }
        return wf_lookup_ident_ro_hash(eng, name, name_len, hash);
    }
    const uint32_t hash = wf_hash_long(name, name_len);
    *out_hash = hash;
    const uint64_t bm = wf_bloom_mask(hash);
    if (__builtin_expect((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm, 1))
    {
        return 0u;
    }
    return wf_lookup_ident_ro_hash(eng, name, name_len, hash);
}

BUSTER_WF_WARM_FE
static bool wf_is_macro_defined(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    bool res = false;
    uint32_t hash = 0u;
    if (name_len > 0u)
    {
        if (eng->has_defines)
        {
            const uint32_t id = wf_lookup_ident_bloom_hit(eng, name, name_len, &hash);
            res = id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        }
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            if (hash == 0u) hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, res ? 2u : 0u, 0u);
        }
    }
    return res;
}

BUSTER_WF_WARM_FE
static bool wf_try_get_macro_int_exact(WfEngine* eng, const uint8_t* name, uint32_t name_len, int64_t* out_val)
{
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    if (name_len == 0u) return false;
    if (!eng->has_defines)
    {
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            const uint32_t hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, 0u, 0u);
        }
        *out_val = 0;
        return true;
    }
    uint32_t hash = 0u;
    const uint32_t id = wf_lookup_ident_bloom_hit(eng, name, name_len, &hash);
    if (id == 0u || (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) == 0u))
    {
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, 0u, 0u);
        }
        *out_val = 0;
        return true;
    }
    if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) == 0u)
    {
        return false;
    }
    const uint32_t mid = eng->macro_of_ident[id];
    if (mid == 0u) return false;
    const WfMacro* const m = &eng->macros[mid];
    if (m->mac_kind == WF_MAC_SINGLE && m->single_kind == WF_TOK_INT && (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u)
    {
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            wf_hdr_rec_dep_cold(eng, name, name_len, hash, 1u, eng->macro_def_hash[mid]);
        }
        *out_val = m->const_int_val;
        return true;
    }
    return false;
}

BUSTER_WF_WARM_FE
static void wf_register_define(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint8_t val_kind, uint32_t val_data)
{
    uint32_t hash = 0u;
    uint64_t h64 = 0u;
    __m256i vk = _mm256_setzero_si256();
    const bool short24 = (name_len >= 1u && name_len <= 24u);
    if (__builtin_expect(short24, 1))
    {
        vk = _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << name_len) - 1u), name);
        h64 = wf_t1_hash24_ymm(vk);
        hash = wf_h64_to_l2(h64);
    }
    else
    {
        hash = wf_hash_long(name, name_len);
    }
    const uint32_t prev_id_cnt = eng->ident_count;
    const uint32_t id = (uint32_t)wf_intern_l2(eng, name, name_len, hash, 0u);
    if (id >= 1u && id < BUSTER_WF_MAX_IDENTS)
    {
        uint32_t mid = eng->macro_of_ident[id];
        if (mid == 0u)
        {
            if (__builtin_expect(eng->macro_count + 1u >= BUSTER_WF_MAX_MACROS, 0))
            {
                wf_fail_cold(eng, "macro table capacity exceeded");
                return;
            }
            mid = eng->macro_count + 1u;
            eng->macro_count = mid;
            eng->macro_of_ident[id] = mid;
        }
        const bool always_plain = (val_kind != WF_TOK_IDENT && !(val_kind >= WF_TOK_KW_FIRST && val_kind <= WF_TOK_KW_LAST) &&
                                   val_kind != WF_TOK_MACRO_IDENT && val_kind != WF_TOK_OTHER &&
                                   val_kind != WF_TOK_PP_EMPTY && val_kind != WF_TOK_PP_PLACEMARKER);
        eng->macros[mid] = (WfMacro){
            .ident_id = id,
            .mac_kind = WF_MAC_SINGLE,
            .single_kind = val_kind,
            .flags = (uint8_t)((val_kind == WF_TOK_INT ? BUSTER_WF_MAC_HAS_INT : 0u) |
                               (always_plain ? BUSTER_WF_MAC_ALWAYS_PLAIN : 0u)),
            .single_data = val_data,
            .single_len = 4u,
            .const_int_val = val_kind == WF_TOK_INT ? (int64_t)(int32_t)val_data : 0,
        };
        if (__builtin_expect(eng->batch_mode || eng->hdr_cache_enabled, 0))
        {
            const uint64_t dh = (UINT64_C(0x2222000000000000) | ((uint64_t)val_kind << 32) | (uint64_t)val_data) * UINT64_C(0x9e3779b97f4a7c15);
            eng->macro_def_hash[mid] = dh;
            if (__builtin_expect(eng->hdr_rec_active, 0))
            {
                wf_hdr_rec_mac_eff_cold(eng, id, name, name_len, 2u, (uint32_t)val_kind, val_data, dh);
            }
        }
        if (id <= prev_id_cnt) eng->pp_macro_gen += 1u;
        eng->is_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
        eng->has_macros = true;
        eng->has_defines = true;
        if (__builtin_expect(short24, 1))
        {
            const uint64_t dk = (uint64_t)id | ((uint64_t)WF_TOK_MACRO_IDENT << 32) | ((uint64_t)eng->t1_gen << 48);
            if (name_len <= 8u)
            {
                const uint64_t k0 = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vk));
                wf_t0_install(eng->t0, wf_t0_slot(k0), k0, id, WF_TOK_MACRO_IDENT);
            }
            const uint32_t s1 = (uint32_t)(h64 >> (64u - BUSTER_WF_T1_SHIFT));
            _mm256_store_si256((__m256i*)(eng->t1 + s1), _mm256_insert_epi64(vk, (long long)dk, 3));
        }
        else if (name_len > 24u && name_len <= 56u)
        {
            const __m512i vkl = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << name_len) - 1u), name);
            wf_t1l_install_zmm(eng, hash, vkl, id, WF_TOK_MACRO_IDENT);
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_register_define_empty(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    uint32_t hash = 0u;
    uint64_t h64 = 0u;
    __m256i vk = _mm256_setzero_si256();
    const bool short24 = (name_len >= 1u && name_len <= 24u);
    if (__builtin_expect(short24, 1))
    {
        vk = _mm256_maskz_loadu_epi8((__mmask32)((UINT32_C(1) << name_len) - 1u), name);
        h64 = wf_t1_hash24_ymm(vk);
        hash = wf_h64_to_l2(h64);
    }
    else
    {
        hash = wf_hash_long(name, name_len);
    }
    const uint32_t prev_id_cnt = eng->ident_count;
    const uint32_t id = (uint32_t)wf_intern_l2(eng, name, name_len, hash, 0u);
    if (id >= 1u && id < BUSTER_WF_MAX_IDENTS)
    {
        uint32_t mid = eng->macro_of_ident[id];
        if (mid == 0u)
        {
            if (__builtin_expect(eng->macro_count + 1u >= BUSTER_WF_MAX_MACROS, 0))
            {
                wf_fail_cold(eng, "macro table capacity exceeded");
                return;
            }
            mid = eng->macro_count + 1u;
            eng->macro_count = mid;
            eng->macro_of_ident[id] = mid;
        }
        eng->macros[mid] = (WfMacro){
            .ident_id = id,
            .mac_kind = WF_MAC_EMPTY,
            .flags = BUSTER_WF_MAC_ALWAYS_PLAIN,
        };
        if (__builtin_expect(eng->batch_mode || eng->hdr_cache_enabled, 0))
        {
            const uint64_t dh = UINT64_C(0x1111111111111111);
            eng->macro_def_hash[mid] = dh;
            if (__builtin_expect(eng->hdr_rec_active, 0))
            {
                wf_hdr_rec_mac_eff_cold(eng, id, name, name_len, 1u, 0u, 0u, dh);
            }
        }
        if (id <= prev_id_cnt) eng->pp_macro_gen += 1u;
        eng->is_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
        eng->has_macros = true;
        eng->has_defines = true;
        if (__builtin_expect(short24, 1))
        {
            const uint64_t dk = (uint64_t)id | ((uint64_t)WF_TOK_MACRO_IDENT << 32) | ((uint64_t)eng->t1_gen << 48);
            if (name_len <= 8u)
            {
                const uint64_t k0 = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(vk));
                wf_t0_install(eng->t0, wf_t0_slot(k0), k0, id, WF_TOK_MACRO_IDENT);
            }
            const uint32_t s1 = (uint32_t)(h64 >> (64u - BUSTER_WF_T1_SHIFT));
            _mm256_store_si256((__m256i*)(eng->t1 + s1), _mm256_insert_epi64(vk, (long long)dk, 3));
        }
        else if (name_len > 24u && name_len <= 56u)
        {
            const __m512i vkl = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << name_len) - 1u), name);
            wf_t1l_install_zmm(eng, hash, vkl, id, WF_TOK_MACRO_IDENT);
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_unregister_define(WfEngine* eng, const uint8_t* name, uint32_t name_len)
{
    if (name_len == 0u) return;
    if (__builtin_expect(eng->hdr_rec_active, 0))
    {
        const uint32_t rh = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
        const uint32_t rid = wf_lookup_ident_ro_hash(eng, name, name_len, rh);
        wf_hdr_rec_mac_eff_cold(eng, rid, name, name_len, 0u, 0u, 0u, 0u);
    }
    if (!eng->has_defines) return;
    const uint32_t hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
    const uint64_t bm = wf_bloom_mask(hash);
    if ((eng->defined_bloom[wf_bloom_word(hash)] & bm) != bm) return;
    const uint32_t id = wf_lookup_ident_ro_hash(eng, name, name_len, hash);
    if (id >= 1u && id < BUSTER_WF_MAX_IDENTS)
    {
        eng->is_defined_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
        if (eng->has_macros && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
        {
            eng->is_macro_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
            eng->macro_of_ident[id] = 0u;
            eng->pp_macro_gen += 1u;
            const uint8_t base_k = id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
            wf_caches_install_baked(eng, name, name_len, id, base_k);
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_intern_str_cold(WfEngine* eng, const uint8_t* bytes, uint32_t len)
{
    uint8_t padded[64];
    const uint8_t* src = bytes;
    if (len < 32u)
    {
        memset(padded, 0, 32u);
        memcpy(padded, bytes, len);
        src = padded;
    }
    const uint32_t hash = len <= 24u ? wf_hash_24_u32(src, len) : wf_hash_long(src, len);
    return (uint32_t)wf_intern_l2(eng, src, len, hash, 0u);
}

BUSTER_WF_COLD __attribute__((unused))
static void wf_seed_keywords(WfEngine* eng)
{
    uint8_t padded[64];
    for (uint32_t i = 0u; i < BUSTER_WF_KW_COUNT; i += 1u)
    {
        const uint32_t len = (uint32_t)strlen(wf_keywords[i]);
        memset(padded, 0, sizeof(padded));
        memcpy(padded, wf_keywords[i], len < sizeof(padded) ? len : sizeof(padded));
        const uint32_t hash = len <= 24u ? wf_hash_24_u32(padded, len) : wf_hash_long(padded, len);
        const uint32_t id = (uint32_t)wf_intern_l2(eng, padded, len, hash, 0u);
        uint8_t k = WF_TOK_IDENT;
        const uint32_t d = wf_bake_ident(eng, id, &k);
        if (len <= 24u) wf_caches_install_baked(eng, padded, len, d, k);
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
        memset(padded, 0, sizeof(padded));
        memcpy(padded, va_name, vlen);
        const uint32_t vhash = wf_hash_24_u32(padded, vlen);
        const uint32_t vid = (uint32_t)wf_intern_l2(eng, padded, vlen, vhash, 0u);
        wf_caches_install_baked(eng, padded, vlen, vid, WF_TOK_IDENT);
        eng->binds[vid] = wf_bind_sym(WF_SYM_TYPEDEF, eng->va_list_type);
    }
    // Pre-register GNU/Clang x86-64 built-in 128-bit integer typedefs.
    {
        static const struct { const char* name; bool is_uns; } i128_defs[2] = {
            { "__int128_t", false },
            { "__uint128_t", true },
        };
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            const uint32_t ilen = (uint32_t)strlen(i128_defs[i].name);
            memset(padded, 0, sizeof(padded));
            memcpy(padded, i128_defs[i].name, ilen);
            const uint32_t ihash = wf_hash_24_u32(padded, ilen);
            const uint32_t iid = (uint32_t)wf_intern_l2(eng, padded, ilen, ihash, 0u);
            wf_caches_install_baked(eng, padded, ilen, iid, WF_TOK_IDENT);
            eng->binds[iid] = wf_bind_sym(WF_SYM_TYPEDEF, wf_ty_i128(i128_defs[i].is_uns));
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_tile_record_dyn_line_cold(WfEngine* eng, uint32_t full_idx, uint32_t src_off)
{
    WfTile* const tile = eng->tile;
    if (tile->dyn_line_count >= BUSTER_WF_MAX_DYN_LINE)
    {
        wf_fail_cold(eng, "tile dyn_line capacity exceeded");
        return;
    }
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

static inline bool wf_id_needs_dyn_line(const WfEngine* eng, uint32_t d, uint8_t kd)
{
    if (__builtin_expect(kd != WF_TOK_MACRO_IDENT, 1)) return false;
    if (__builtin_expect(eng->line_ident_id != 0u && d == eng->line_ident_id, 0)) return true;
    if (__builtin_expect(eng->pp_has_line_macros, 0))
    {
        const uint32_t mid = d < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[d] : 0u;
        if (mid != 0u && (eng->macros[mid].flags & BUSTER_WF_MAC_HAS_LINE) != 0u) return true;
    }
    return false;
}

// Pure branchless 4-wide BZHI Tier-0 SoA direct-mapped <=8B batch probe (ZERO coin-flip branch mispredictions, 4x MLP!).
BUSTER_WF_HOT_FE
static uint32_t wf_intern_batch_t0(const WfEngine* restrict eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t count)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    const uint64_t* const restrict t0 = eng->t0;
    const uint32_t* const restrict t0_val = (const uint32_t*)(t0 + BUSTER_WF_T0_SIZE);

    uint16_t* const restrict m_idx = tile->intern_t0_idx;
    uint64_t* const restrict m_k0 = tile->intern_m_h64;
    uint32_t* const restrict m_off = tile->intern_l2_off;
    uint32_t nm = 0u;

    const uint32_t tail = count & 3u;
    const uint32_t main_n = count - tail;
    const uint16_t* p_idx = idxs;
    const uint16_t* const p_end = idxs + main_n;
#pragma clang loop vectorize(disable) unroll(disable)
    while (p_idx < p_end)
    {
        const uint32_t idx0 = p_idx[0];
        const uint32_t idx1 = p_idx[1];
        const uint32_t idx2 = p_idx[2];
        const uint32_t idx3 = p_idx[3];
        p_idx += 4;

        const uint32_t off0 = datas[idx0];
        const uint32_t off1 = datas[idx1];
        const uint32_t off2 = datas[idx2];
        const uint32_t off3 = datas[idx3];

        uint64_t raw0, raw1, raw2, raw3;
        memcpy(&raw0, src + off0, 8u);
        memcpy(&raw1, src + off1, 8u);
        memcpy(&raw2, src + off2, 8u);
        memcpy(&raw3, src + off3, 8u);

        const uint64_t key0 = _bzhi_u64(raw0, (uint32_t)lens[idx0] << 3);
        const uint64_t key1 = _bzhi_u64(raw1, (uint32_t)lens[idx1] << 3);
        const uint64_t key2 = _bzhi_u64(raw2, (uint32_t)lens[idx2] << 3);
        const uint64_t key3 = _bzhi_u64(raw3, (uint32_t)lens[idx3] << 3);

        const uint32_t s0 = wf_t0_slot(key0);
        const uint32_t s1 = wf_t0_slot(key1);
        const uint32_t s2 = wf_t0_slot(key2);
        const uint32_t s3 = wf_t0_slot(key3);

        const uint64_t tk0 = t0[s0];
        const uint64_t tk1 = t0[s1];
        const uint64_t tk2 = t0[s2];
        const uint64_t tk3 = t0[s3];

        const uint32_t dk0 = t0_val[s0];
        const uint32_t dk1 = t0_val[s1];
        const uint32_t dk2 = t0_val[s2];
        const uint32_t dk3 = t0_val[s3];

        kinds[idx0] = (uint8_t)dk0;
        datas[idx0] = dk0 >> 8;
        kinds[idx1] = (uint8_t)dk1;
        datas[idx1] = dk1 >> 8;
        kinds[idx2] = (uint8_t)dk2;
        datas[idx2] = dk2 >> 8;
        kinds[idx3] = (uint8_t)dk3;
        datas[idx3] = dk3 >> 8;

        m_idx[nm] = (uint16_t)idx0;
        m_k0[nm] = key0;
        m_off[nm] = off0;
        nm += (uint32_t)(tk0 != key0);

        m_idx[nm] = (uint16_t)idx1;
        m_k0[nm] = key1;
        m_off[nm] = off1;
        nm += (uint32_t)(tk1 != key1);

        m_idx[nm] = (uint16_t)idx2;
        m_k0[nm] = key2;
        m_off[nm] = off2;
        nm += (uint32_t)(tk2 != key2);

        m_idx[nm] = (uint16_t)idx3;
        m_k0[nm] = key3;
        m_off[nm] = off3;
        nm += (uint32_t)(tk3 != key3);
    }

    for (uint32_t t = 0u; t < tail; t += 1u)
    {
        const uint32_t idx = p_idx[t];
        const uint32_t off = datas[idx];
        uint64_t raw;
        memcpy(&raw, src + off, 8u);
        const uint64_t key8 = _bzhi_u64(raw, (uint32_t)lens[idx] << 3);
        const uint32_t s = wf_t0_slot(key8);
        const uint64_t tk = t0[s];
        const uint32_t dk = t0_val[s];
        kinds[idx] = (uint8_t)dk;
        datas[idx] = dk >> 8;
        m_idx[nm] = (uint16_t)idx;
        m_k0[nm] = key8;
        m_off[nm] = off;
        nm += (uint32_t)(tk != key8);
    }
    return nm;
}

// 2-pass prefetched 4-wide 512-bit VAESENC_Z Tier-0 miss resolver (generation-stamped T1!).
BUSTER_WF_WARM_FE
static void wf_intern_resolve_t0_misses(WfEngine* eng, uint32_t seg_base, uint32_t nm)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    WfT1Entry* const restrict t1 = eng->t1;
    const uint16_t t1_gen = eng->t1_gen;
    uint64_t* const restrict t0 = eng->t0;
    const uint32_t* const restrict t0_val = (const uint32_t*)(t0 + BUSTER_WF_T0_SIZE);

    uint16_t* const restrict m_idx = tile->intern_t0_idx;
    uint64_t* const restrict m_k0 = tile->intern_m_h64;
    uint32_t* const restrict m_s1 = tile->intern_m_s1;
    uint32_t* const restrict m_off = tile->intern_l2_off;
    uint32_t* const restrict l2_h = tile->intern_l2_hash;
    uint16_t* const restrict l2_i = tile->intern_l2_idx;

    // Pass 1: 4-wide 512-bit VAESENC_Z hash all miss keys and launch ALL Tier-1 prefetches in parallel!
    const __m512i vzero512 = _mm512_setzero_si512();
    const __m512i vperm_unpack = _mm512_setr_epi64(0, 0, 1, 0, 2, 0, 3, 0);
    const __m512i vperm_even = _mm512_setr_epi64(0, 2, 4, 6, 0, 2, 4, 6);
    const __m128i v_hib = _mm_set1_epi32((int)0x80000000u);
    uint32_t j = 0u;
    for (; j + 4u <= nm; j += 4u)
    {
        const __m256i k4 = _mm256_load_si256((const __m256i*)(m_k0 + j));
        const __m512i zlo = _mm512_maskz_permutexvar_epi64((__mmask8)0x55, vperm_unpack, _mm512_castsi256_si512(k4));
        const __m512i h3 = wf_t1_hash4_zmm(zlo, vzero512);
        const __m256i h4 = _mm512_castsi512_si256(_mm512_permutexvar_epi64(vperm_even, h3));
        const __m128i s1_4 = _mm256_cvtepi64_epi32(_mm256_srli_epi64(h4, 64u - BUSTER_WF_T1_SHIFT));
        const __m128i lh_4 = _mm_or_si128(_mm256_cvtepi64_epi32(h4), v_hib);
        _mm_storeu_si128((__m128i*)(m_s1 + j), s1_4);
        _mm_storeu_si128((__m128i*)(l2_h + j), lh_4);
        __builtin_prefetch(t1 + (uint32_t)_mm_cvtsi128_si32(s1_4), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 1), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 2), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 3), 0, 3);
    }
    for (; j < nm; j += 1u)
    {
        const uint64_t h64 = wf_t1_hash24_k0(m_k0[j]);
        const uint32_t s1 = (uint32_t)(h64 >> (64u - BUSTER_WF_T1_SHIFT));
        __builtin_prefetch(t1 + s1, 0, 3);
        m_s1[j] = s1;
        l2_h[j] = wf_h64_to_l2(h64);
    }

    // Pass 2: check T0 repeat or prefetched T1; prefetchw L2 for remaining cold misses!
    uint32_t l1h = 0u;
    uint32_t t0_rep = 0u;
    uint32_t nl2 = 0u;
    for (j = 0u; j < nm; j += 1u)
    {
        const uint16_t idx = m_idx[j];
        const uint64_t k0 = m_k0[j];
        const uint32_t s0 = wf_t0_slot(k0);
        if (__builtin_expect(t0[s0] == k0, 0))
        {
            const uint32_t dk = t0_val[s0];
            kinds[idx] = (uint8_t)dk;
            datas[idx] = dk >> 8;
            t0_rep += 1u;
            continue;
        }
        const uint32_t s1 = m_s1[j];
        const WfT1Entry* const e1 = t1 + s1;
        if (((e1->k0 ^ k0) | e1->k1 | e1->k2 | (uint64_t)(e1->gen ^ t1_gen)) == 0u)
        {
            const uint32_t d = e1->data;
            const uint8_t kd = e1->kind;
            datas[idx] = d;
            kinds[idx] = kd;
            l1h += 1u;
            wf_t0_install(t0, s0, k0, d, kd);
        }
        else
        {
            const uint32_t h = l2_h[j];
            if (nl2 < 16u) __builtin_prefetch(eng->l2_idents + (h & BUSTER_WF_L2_MASK), 1, 3);
            l2_i[nl2] = idx;
            l2_h[nl2] = h;
            m_k0[nl2] = k0;
            m_s1[nl2] = s1;
            m_off[nl2] = m_off[j];
            nl2 += 1u;
        }
    }

    for (uint32_t q = 0u; q < nl2; q += 1u)
    {
        if (q + 16u < nl2)
        {
            __builtin_prefetch(eng->l2_idents + (l2_h[q + 16u] & BUSTER_WF_L2_MASK), 1, 3);
        }
        const uint32_t idx = l2_i[q];
        const uint64_t k0 = m_k0[q];
        const uint32_t s0 = wf_t0_slot(k0);
        if (__builtin_expect(t0[s0] == k0, 0))
        {
            const uint32_t dk = t0_val[s0];
            kinds[idx] = (uint8_t)dk;
            datas[idx] = dk >> 8;
            t0_rep += 1u;
            continue;
        }
        const uint64_t dk = wf_intern_l2(eng, src + m_off[q], lens[idx], l2_h[q], 1u);
        const uint32_t d = (uint32_t)dk;
        const uint8_t kd = (uint8_t)(dk >> 32);
        datas[idx] = d;
        kinds[idx] = kd;
        if (__builtin_expect(wf_id_needs_dyn_line(eng, d, kd), 0))
        {
            wf_tile_record_dyn_line_cold(eng, seg_base + idx, m_off[q]);
        }
        else
        {
            wf_t0_install(t0, s0, k0, d, kd);
            WfT1Entry* const e1 = t1 + m_s1[q];
            e1->k0 = k0;
            e1->k1 = 0u;
            e1->k2 = 0u;
            e1->data = d;
            e1->kind = kd;
            e1->gen = t1_gen;
        }
    }
    eng->stats.t0_hits += t0_rep;
    eng->stats.l1_hits += l1h;
}

// 4-wide 512-bit VAESENC_Z + 2-wide 512-bit ZMM compare Tier-1 (>8B idents) batch probe (up to 128 idents, 16-ahead prefetchw L2!).
BUSTER_WF_HOT_FE
static void wf_intern_batch_t1(WfEngine* eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t nm)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    WfT1Entry* const restrict t1 = eng->t1;
    const uint16_t t1_gen = eng->t1_gen;
    const uint64_t gen_hi = (uint64_t)t1_gen << 48;

    __m256i* const restrict m_key = tile->intern_m_key;
    uint64_t* const restrict m_h64 = tile->intern_m_h64;
    uint32_t* const restrict m_s1 = tile->intern_m_s1;
    uint32_t* const restrict m_off = tile->intern_batch_off;

    // Pass 1: 4-wide AVX-512VL masked loads + 4-wide 512-bit VAESENC_Z hash + parallel Tier-1 prefetches!
    const __m512i vperm_even = _mm512_setr_epi64(0, 2, 4, 6, 0, 2, 4, 6);
    const __m256i vgen_lane = _mm256_setr_epi64x(0LL, 0LL, 0LL, (long long)gen_hi);
    uint32_t j = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; j + 4u <= nm; j += 4u)
    {
        const uint32_t i0 = idxs[j];
        const uint32_t i1 = idxs[j + 1u];
        const uint32_t i2 = idxs[j + 2u];
        const uint32_t i3 = idxs[j + 3u];
        const uint32_t l0 = lens[i0];
        const uint32_t l1 = lens[i1];
        const uint32_t l2 = lens[i2];
        const uint32_t l3 = lens[i3];
        const uint32_t o0 = datas[i0];
        const uint32_t o1 = datas[i1];
        const uint32_t o2 = datas[i2];
        const uint32_t o3 = datas[i3];
        m_off[j] = o0;
        m_off[j + 1u] = o1;
        m_off[j + 2u] = o2;
        m_off[j + 3u] = o3;

        const __mmask32 km0 = (__mmask32)((UINT32_C(1) << l0) - 1u);
        const __mmask32 km1 = (__mmask32)((UINT32_C(1) << l1) - 1u);
        const __mmask32 km2 = (__mmask32)((UINT32_C(1) << l2) - 1u);
        const __mmask32 km3 = (__mmask32)((UINT32_C(1) << l3) - 1u);
        const __m256i vk0 = _mm256_maskz_loadu_epi8(km0, src + o0);
        const __m256i vk1 = _mm256_maskz_loadu_epi8(km1, src + o1);
        const __m256i vk2 = _mm256_maskz_loadu_epi8(km2, src + o2);
        const __m256i vk3 = _mm256_maskz_loadu_epi8(km3, src + o3);

        __m512i zlo = _mm512_castsi128_si512(_mm256_castsi256_si128(vk0));
        zlo = _mm512_inserti32x4(zlo, _mm256_castsi256_si128(vk1), 1);
        zlo = _mm512_inserti32x4(zlo, _mm256_castsi256_si128(vk2), 2);
        zlo = _mm512_inserti32x4(zlo, _mm256_castsi256_si128(vk3), 3);

        __m512i zhi = _mm512_castsi128_si512(_mm256_extracti128_si256(vk0, 1));
        zhi = _mm512_inserti32x4(zhi, _mm256_extracti128_si256(vk1, 1), 1);
        zhi = _mm512_inserti32x4(zhi, _mm256_extracti128_si256(vk2, 1), 2);
        zhi = _mm512_inserti32x4(zhi, _mm256_extracti128_si256(vk3, 1), 3);

        const __m512i h3 = wf_t1_hash4_zmm(zlo, zhi);
        const __m256i h4 = _mm512_castsi512_si256(_mm512_permutexvar_epi64(vperm_even, h3));
        const __m128i s1_4 = _mm256_cvtepi64_epi32(_mm256_srli_epi64(h4, 64u - BUSTER_WF_T1_SHIFT));
        _mm256_storeu_si256((__m256i*)(m_h64 + j), h4);
        _mm_storeu_si128((__m128i*)(m_s1 + j), s1_4);

        __builtin_prefetch(t1 + (uint32_t)_mm_cvtsi128_si32(s1_4), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 1), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 2), 0, 3);
        __builtin_prefetch(t1 + (uint32_t)_mm_extract_epi32(s1_4, 3), 0, 3);

        // Paired 512-bit ZMM stores to m_key[j..j+3] with t1_gen stamped in lane 3 top 16 bits!
        const __m512i mk01 = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_or_si256(vk0, vgen_lane)),
                                                _mm256_or_si256(vk1, vgen_lane), 1);
        const __m512i mk23 = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_or_si256(vk2, vgen_lane)),
                                                _mm256_or_si256(vk3, vgen_lane), 1);
        _mm512_store_si512((void*)(m_key + j), mk01);
        _mm512_store_si512((void*)(m_key + j + 2u), mk23);
    }
#pragma clang loop vectorize(disable)
    for (; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const uint32_t l = lens[idx];
        const uint32_t src_o = datas[idx];
        m_off[j] = src_o;
        const __mmask32 km = (__mmask32)((UINT32_C(1) << l) - 1u);
        const __m256i vk = _mm256_maskz_loadu_epi8(km, src + src_o);
        const uint64_t h64 = wf_t1_hash24_ymm(vk);
        const uint32_t s1 = (uint32_t)(h64 >> (64u - BUSTER_WF_T1_SHIFT));
        __builtin_prefetch(t1 + s1, 0, 3);
        _mm256_store_si256(m_key + j, _mm256_or_si256(vk, vgen_lane));
        m_h64[j] = h64;
        m_s1[j] = s1;
    }

    // Pass 2: ZERO-BRANCH 2-wide 512-bit ZMM 24B+gen Tier-1 compare + branch-free miss index compaction!
    const __m512i vmask24_gen = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000),
        -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    const __m256i mask24_gen = _mm512_castsi512_si256(vmask24_gen);
    uint8_t* const restrict l2_j = tile->intern_l2_j;
    uint32_t nl2 = 0u;
    j = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (; j + 2u <= nm; j += 2u)
    {
        const uint32_t idx0 = idxs[j];
        const uint32_t idx1 = idxs[j + 1u];
        const WfT1Entry* const e0 = t1 + m_s1[j];
        const WfT1Entry* const e1 = t1 + m_s1[j + 1u];
        const __m512i ve2 = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_load_si256((const __m256i*)e0)),
                                               _mm256_load_si256((const __m256i*)e1), 1);
        const __m512i vk2 = _mm512_load_si512((const void*)(m_key + j));
        datas[idx0] = e0->data;
        kinds[idx0] = e0->kind;
        datas[idx1] = e1->data;
        kinds[idx1] = e1->kind;
        const uint32_t diff = (uint32_t)_mm512_test_epi64_mask(_mm512_xor_si512(ve2, vk2), vmask24_gen);
        l2_j[nl2] = (uint8_t)j;
        nl2 += (uint32_t)((diff & 0x0fu) != 0u);
        l2_j[nl2] = (uint8_t)(j + 1u);
        nl2 += (uint32_t)((diff & 0xf0u) != 0u);
    }
    if (j < nm)
    {
        const uint32_t idx = idxs[j];
        const WfT1Entry* const e1 = t1 + m_s1[j];
        const __m256i ve = _mm256_load_si256((const __m256i*)e1);
        const __m256i vk = _mm256_load_si256(m_key + j);
        datas[idx] = e1->data;
        kinds[idx] = e1->kind;
        const uint32_t miss = (uint32_t)(_mm256_testz_si256(_mm256_xor_si256(ve, vk), mask24_gen) == 0);
        l2_j[nl2] = (uint8_t)j;
        nl2 += miss;
    }

    eng->stats.l1_hits += (nm - nl2);

    if (nl2 != 0u)
    {
        uint32_t* const restrict l2_hash = tile->intern_l2_hash;
        for (uint32_t q = 0u; q < nl2; q += 1u)
        {
            const uint32_t jq = l2_j[q];
            const uint32_t h = wf_h64_to_l2(m_h64[jq]);
            if (q < 16u)
            {
                __builtin_prefetch(eng->l2_idents + (h & BUSTER_WF_L2_MASK), 1, 3);
            }
            l2_hash[q] = h;
        }
        for (uint32_t q = 0u; q < nl2; q += 1u)
        {
            if (q + 16u < nl2)
            {
                __builtin_prefetch(eng->l2_idents + (l2_hash[q + 16u] & BUSTER_WF_L2_MASK), 1, 3);
            }
            const uint32_t jq = l2_j[q];
            const uint32_t idx = idxs[jq];
            const uint32_t l = lens[idx];
            const uint8_t* const p = src + m_off[jq];
            const uint64_t dk = wf_intern_l2(eng, p, l, l2_hash[q], 1u);
            const uint32_t d = (uint32_t)dk;
            const uint8_t kd = (uint8_t)(dk >> 32);
            datas[idx] = d;
            kinds[idx] = kd;
            if (__builtin_expect(wf_id_needs_dyn_line(eng, d, kd), 0))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, m_off[jq]);
            }
            else
            {
                const uint64_t dk_g = dk | gen_hi;
                _mm256_store_si256((__m256i*)(t1 + m_s1[jq]),
                                   _mm256_insert_epi64(_mm256_load_si256(m_key + jq), (long long)dk_g, 3));
            }
        }
    }
}

// Dedicated 2-pass prefetched 512-bit ZMM Tier-1L batch interner for >24B identifiers (zero T1 pollution!).
BUSTER_WF_WARM_FE
static void wf_intern_batch_t1l(WfEngine* eng, uint32_t seg_base, const uint16_t* restrict idxs, uint32_t nm)
{
    WfTile* const restrict tile = eng->tile;
    uint8_t* const restrict kinds = tile->kind + seg_base;
    const uint8_t* const restrict lens = tile->tok_len + seg_base;
    uint32_t* const restrict datas = tile->data + seg_base;
    const uint8_t* const restrict src = eng->src;
    WfT1LongEntry* const restrict t1l = eng->t1_long;
    const uint64_t gen_hi = (uint64_t)eng->t1_gen << 48;
    const __m512i vgen512 = _mm512_set1_epi64((long long)gen_hi);
    const __m512i vmask56_gen = _mm512_setr_epi64(
        -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
    const __m512i vmiss_key = _mm512_set1_epi8(1);

    __m512i* const restrict m_key512 = (__m512i*)tile->intern_m_key;
    uint32_t* const restrict m_off = tile->intern_batch_off;
    uint32_t* const restrict m_hash = tile->intern_l2_hash;
    uint8_t* const restrict l2_j = tile->intern_l2_j;

    // Pass 1: single ZMM load + AES hash + prefetch t1_long for all <=56B identifiers (nm <= 64).
    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const uint32_t l = lens[idx];
        const uint32_t o = datas[idx];
        m_off[j] = o;
        if (__builtin_expect(l <= 56u, 1))
        {
            const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << l) - 1u), src + o);
            const uint32_t h = wf_t1l_hash_zmm(vk);
            __builtin_prefetch(t1l + (h & BUSTER_WF_T1L_MASK), 0, 3);
            _mm512_store_si512((void*)(m_key512 + j), _mm512_mask_blend_epi64((__mmask8)0x80, vk, vgen512));
            m_hash[j] = h;
        }
        else
        {
            const uint32_t h = wf_hash_long(src + o, l);
            __builtin_prefetch(eng->l2_idents + (h & BUSTER_WF_L2_MASK), 1, 3);
            _mm512_store_si512((void*)(m_key512 + j), vmiss_key);
            m_hash[j] = h;
        }
    }

    // Pass 2: ZERO-BRANCH 512-bit ZMM 56B+gen compare + branch-free miss index compaction.
    uint32_t nl2 = 0u;
    for (uint32_t j = 0u; j < nm; j += 1u)
    {
        const uint32_t idx = idxs[j];
        const WfT1LongEntry* const el = t1l + (m_hash[j] & BUSTER_WF_T1L_MASK);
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
            const uint32_t l = lens[idx];
            const uint32_t h = m_hash[jq];
            const uint64_t dk = wf_intern_l2(eng, src + m_off[jq], l, h, 1u);
            const uint32_t d = (uint32_t)dk;
            const uint8_t kd = (uint8_t)(dk >> 32);
            datas[idx] = d;
            kinds[idx] = kd;
            if (__builtin_expect(wf_id_needs_dyn_line(eng, d, kd), 0))
            {
                wf_tile_record_dyn_line_cold(eng, seg_base + idx, m_off[jq]);
            }
            else if (__builtin_expect(l <= 56u, 1))
            {
                const __m512i vk = _mm512_load_si512((const void*)(m_key512 + jq));
                const __m512i entry = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)(dk | gen_hi)));
                _mm512_store_si512((void*)(t1l + (h & BUSTER_WF_T1L_MASK)), entry);
            }
        }
    }
}

static const uint8_t wf_hex_nib_lo[64] __attribute__((aligned(64))) = {
    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
};
static const uint8_t wf_hex_nib_hi[64] __attribute__((aligned(64))) = {
    0x80, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x80, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
};

// Isolated 2-ZMM-load 16-wide AVX-512 0xHH hex burst decoder across 128B using vpermi2b.
BUSTER_WF_WARM_FE
static uint32_t wf_parse_hex16_burst(const uint8_t* restrict src, const uint8_t* restrict lens,
                                     uint32_t* restrict datas, const uint16_t* restrict idxs,
                                     uint32_t k4, uint32_t nint4p)
{
    const __m512i hlo = _mm512_load_si512((const void*)wf_hex_nib_lo);
    const __m512i hhi = _mm512_load_si512((const void*)wf_hex_nib_hi);
    const __m512i v_80 = _mm512_set1_epi8((char)0x80);
    const __m512i v_0x_mask = _mm512_set1_epi32(0x0000dfff);
    const __m512i v_0x_val = _mm512_set1_epi32(0x00005830);
    const __m512i v_f0 = _mm512_set1_epi32(0x000000f0);
    const __m512i v_dup4 = _mm512_setr_epi32(
        0x00000000, 0x01010101, 0x02020202, 0x03030303,
        0x04040404, 0x05050505, 0x06060606, 0x07070707,
        0x08080808, 0x09090909, 0x0a0a0a0a, 0x0b0b0b0b,
        0x0c0c0c0c, 0x0d0d0d0d, 0x0e0e0e0e, 0x0f0f0f0f);
    const __m512i v_add0123 = _mm512_set1_epi32(0x03020100);
    while (k4 + 15u < nint4p)
    {
        const uint32_t i0 = idxs[k4], i1 = idxs[k4 + 1u], i2 = idxs[k4 + 2u], i3 = idxs[k4 + 3u];
        const uint32_t i4 = idxs[k4 + 4u], i5 = idxs[k4 + 5u], i6 = idxs[k4 + 6u], i7 = idxs[k4 + 7u];
        const uint32_t i8 = idxs[k4 + 8u], i9 = idxs[k4 + 9u], i10 = idxs[k4 + 10u], i11 = idxs[k4 + 11u];
        const uint32_t i12 = idxs[k4 + 12u], i13 = idxs[k4 + 13u], i14 = idxs[k4 + 14u], i15 = idxs[k4 + 15u];
        if (((lens[i0] ^ 4u) | (lens[i1] ^ 4u) | (lens[i2] ^ 4u) | (lens[i3] ^ 4u) |
             (lens[i4] ^ 4u) | (lens[i5] ^ 4u) | (lens[i6] ^ 4u) | (lens[i7] ^ 4u) |
             (lens[i8] ^ 4u) | (lens[i9] ^ 4u) | (lens[i10] ^ 4u) | (lens[i11] ^ 4u) |
             (lens[i12] ^ 4u) | (lens[i13] ^ 4u) | (lens[i14] ^ 4u) | (lens[i15] ^ 4u)) != 0u) break;
        const uint32_t o0 = datas[i0];
        const uint32_t d1 = datas[i1] - o0, d2 = datas[i2] - o0, d3 = datas[i3] - o0;
        const uint32_t d4 = datas[i4] - o0, d5 = datas[i5] - o0, d6 = datas[i6] - o0, d7 = datas[i7] - o0;
        const uint32_t d8 = datas[i8] - o0, d9 = datas[i9] - o0, d10 = datas[i10] - o0, d11 = datas[i11] - o0;
        const uint32_t d12 = datas[i12] - o0, d13 = datas[i13] - o0, d14 = datas[i14] - o0, d15 = datas[i15] - o0;
        uint32_t mx = d15;
        if (d1 > mx) mx = d1;
        if (d2 > mx) mx = d2;
        if (d3 > mx) mx = d3;
        if (d4 > mx) mx = d4;
        if (d5 > mx) mx = d5;
        if (d6 > mx) mx = d6;
        if (d7 > mx) mx = d7;
        if (d8 > mx) mx = d8;
        if (d9 > mx) mx = d9;
        if (d10 > mx) mx = d10;
        if (d11 > mx) mx = d11;
        if (d12 > mx) mx = d12;
        if (d13 > mx) mx = d13;
        if (d14 > mx) mx = d14;
        if (__builtin_expect(mx > 124u, 0)) break;

        const uint32_t p0 = (d1 << 8) | (d2 << 16) | (d3 << 24);
        const uint32_t p1 = d4 | (d5 << 8) | (d6 << 16) | (d7 << 24);
        const uint32_t p2 = d8 | (d9 << 8) | (d10 << 16) | (d11 << 24);
        const uint32_t p3 = d12 | (d13 << 8) | (d14 << 16) | (d15 << 24);
        const __m512i base512 = _mm512_castsi128_si512(_mm_setr_epi32((int)p0, (int)p1, (int)p2, (int)p3));
        const __m512i perm512 = _mm512_add_epi8(_mm512_permutexvar_epi8(v_dup4, base512), v_add0123);
        const __m512i src0 = _mm512_loadu_si512((const void*)(src + o0));
        const __m512i src1 = _mm512_loadu_si512((const void*)(src + o0 + 64u));
        const __m512i raw16 = _mm512_permutex2var_epi8(src0, perm512, src1);
        if (__builtin_expect(_mm512_cmpeq_epi32_mask(_mm512_and_si512(raw16, v_0x_mask), v_0x_val) != 0xffffu, 0)) break;
        const __m512i nibs = _mm512_or_si512(_mm512_permutex2var_epi8(hlo, raw16, hhi), _mm512_and_si512(raw16, v_80));
        if (__builtin_expect((_mm512_movepi8_mask(nibs) & UINT64_C(0xcccccccccccccccc)) != 0u, 0)) break;
        const __m512i vals = _mm512_or_si512(_mm512_and_si512(_mm512_srli_epi32(nibs, 12), v_f0), _mm512_srli_epi32(nibs, 24));
        uint32_t out[16] __attribute__((aligned(64)));
        _mm512_store_si512((void*)out, vals);
        datas[i0] = out[0]; datas[i1] = out[1]; datas[i2] = out[2]; datas[i3] = out[3];
        datas[i4] = out[4]; datas[i5] = out[5]; datas[i6] = out[6]; datas[i7] = out[7];
        datas[i8] = out[8]; datas[i9] = out[9]; datas[i10] = out[10]; datas[i11] = out[11];
        datas[i12] = out[12]; datas[i13] = out[13]; datas[i14] = out[14]; datas[i15] = out[15];
        k4 += 16u;
    }
    return k4;
}

// Isolated 1-ZMM-load 8-wide AVX-512 0xHH hex burst decoder (0 ZMM regs live in scalar wf_parse_ints_batch!).
BUSTER_WF_WARM_FE
static uint32_t wf_parse_hex8_burst(const uint8_t* restrict src, const uint8_t* restrict lens,
                                    uint32_t* restrict datas, const uint16_t* restrict idxs,
                                    uint32_t k4, uint32_t nint4p)
{
    const __m512i hlo = _mm512_load_si512((const void*)wf_hex_nib_lo);
    const __m512i hhi = _mm512_load_si512((const void*)wf_hex_nib_hi);
    const __m512i v_80 = _mm512_set1_epi8((char)0x80);
    const __m256i v_0x_mask = _mm256_set1_epi32(0x0000dfff);
    const __m256i v_0x_val = _mm256_set1_epi32(0x00005830);
    const __m256i v_f0 = _mm256_set1_epi32(0x000000f0);
    const __m256i v_add0123 = _mm256_setr_epi8(
        0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3,
        0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3);
    const __m256i v_dup4 = _mm256_setr_epi8(
        0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
        0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
    while (k4 + 7u < nint4p)
    {
        const uint32_t i0 = idxs[k4];
        const uint32_t i1 = idxs[k4 + 1u];
        const uint32_t i2 = idxs[k4 + 2u];
        const uint32_t i3 = idxs[k4 + 3u];
        const uint32_t i4 = idxs[k4 + 4u];
        const uint32_t i5 = idxs[k4 + 5u];
        const uint32_t i6 = idxs[k4 + 6u];
        const uint32_t i7 = idxs[k4 + 7u];
        if (((lens[i0] ^ 4u) | (lens[i1] ^ 4u) | (lens[i2] ^ 4u) | (lens[i3] ^ 4u) |
             (lens[i4] ^ 4u) | (lens[i5] ^ 4u) | (lens[i6] ^ 4u) | (lens[i7] ^ 4u)) != 0u) break;
        const uint32_t o0 = datas[i0];
        const uint32_t d1 = datas[i1] - o0;
        const uint32_t d2 = datas[i2] - o0;
        const uint32_t d3 = datas[i3] - o0;
        const uint32_t d4 = datas[i4] - o0;
        const uint32_t d5 = datas[i5] - o0;
        const uint32_t d6 = datas[i6] - o0;
        const uint32_t d7 = datas[i7] - o0;
        uint32_t mx = d1;
        if (d2 > mx) mx = d2;
        if (d3 > mx) mx = d3;
        if (d4 > mx) mx = d4;
        if (d5 > mx) mx = d5;
        if (d6 > mx) mx = d6;
        if (d7 > mx) mx = d7;
        if (__builtin_expect(mx > 60u, 0)) break;

        const uint32_t p_lo = (d1 << 8) | (d2 << 16) | (d3 << 24);
        const uint32_t p_hi = d4 | (d5 << 8) | (d6 << 16) | (d7 << 24);
        const __m256i base256 = _mm256_setr_epi32((int)p_lo, 0, 0, 0, (int)p_hi, 0, 0, 0);
        const __m256i perm256 = _mm256_add_epi8(_mm256_shuffle_epi8(base256, v_dup4), v_add0123);
        const __m512i src64 = _mm512_loadu_si512((const void*)(src + o0));
        const __m512i gathered = _mm512_permutexvar_epi8(_mm512_castsi256_si512(perm256), src64);
        const __m256i raw8 = _mm512_castsi512_si256(gathered);
        if (__builtin_expect(_mm256_cmpeq_epi32_mask(_mm256_and_si256(raw8, v_0x_mask), v_0x_val) != 0xffu, 0)) break;
        const __m512i nibs = _mm512_or_si512(_mm512_permutex2var_epi8(hlo, gathered, hhi), _mm512_and_si512(gathered, v_80));
        if (__builtin_expect((_mm512_movepi8_mask(nibs) & UINT64_C(0x00000000cccccccc)) != 0u, 0)) break;
        const __m256i n256 = _mm512_castsi512_si256(nibs);
        const __m256i vals = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi32(n256, 12), v_f0), _mm256_srli_epi32(n256, 24));
        uint32_t out[8] __attribute__((aligned(32)));
        _mm256_store_si256((__m256i*)out, vals);
        datas[i0] = out[0];
        datas[i1] = out[1];
        datas[i2] = out[2];
        datas[i3] = out[3];
        datas[i4] = out[4];
        datas[i5] = out[5];
        datas[i6] = out[6];
        datas[i7] = out[7];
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
        if (__builtin_expect(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u, 1))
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
                const uint32_t d1 = (uint32_t)(raw2 >> 8) - '0';
                if (d1 <= 9u) datas[idx] = ((uint32_t)(raw2 & 0xffu) - '0') * 10u + d1;
                else wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 2u);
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
        if (__builtin_expect(d1 <= 9u, 1)) datas[idx] = d0 * 10u + d1;
        else wf_parse_int_slow_ext(eng, tile, seg_base + idx, p, 2u);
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
        if (__builtin_expect(bad == 0u, 1))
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
        if (__builtin_expect(((d | (d + 0x00767677u)) & 0x00808080u) == 0u, 1))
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
        if (k4 + 15u < nint4p && lens[int4p_idxs[k4]] == 4u && lens[int4p_idxs[k4 + 15u]] == 4u &&
            (uint32_t)(datas[int4p_idxs[k4 + 15u]] - datas[int4p_idxs[k4]]) <= 124u)
        {
            const uint32_t next_k4 = wf_parse_hex16_burst(src, lens, datas, int4p_idxs, k4, nint4p);
            if (next_k4 > k4)
            {
                k4 = next_k4;
                continue;
            }
        }
        if (k4 + 7u < nint4p && lens[int4p_idxs[k4]] == 4u && lens[int4p_idxs[k4 + 7u]] == 4u &&
            (uint32_t)(datas[int4p_idxs[k4 + 7u]] - datas[int4p_idxs[k4]]) <= 60u)
        {
            const uint32_t next_k4 = wf_parse_hex8_burst(src, lens, datas, int4p_idxs, k4, nint4p);
            if (next_k4 > k4)
            {
                k4 = next_k4;
                continue;
            }
        }
        if (k4 + 3u < nint4p)
        {
            const uint32_t idx0 = int4p_idxs[k4];
            const uint32_t idx1 = int4p_idxs[k4 + 1u];
            const uint32_t idx2 = int4p_idxs[k4 + 2u];
            const uint32_t idx3 = int4p_idxs[k4 + 3u];
            if (((lens[idx0] ^ 4u) | (lens[idx1] ^ 4u) | (lens[idx2] ^ 4u) | (lens[idx3] ^ 4u)) == 0u)
            {
                uint32_t r0, r1, r2, r3;
                memcpy(&r0, src + datas[idx0], 4u);
                memcpy(&r1, src + datas[idx1], 4u);
                memcpy(&r2, src + datas[idx2], 4u);
                memcpy(&r3, src + datas[idx3], 4u);
                if ((((r0 & 0xdfffu) ^ 0x5830u) | ((r1 & 0xdfffu) ^ 0x5830u) |
                     ((r2 & 0xdfffu) ^ 0x5830u) | ((r3 & 0xdfffu) ^ 0x5830u)) == 0u)
                {
                    const uint64_t h8 = (uint64_t)(r0 >> 16) | ((uint64_t)(r1 >> 16) << 16) |
                                        ((uint64_t)(r2 >> 16) << 32) | ((uint64_t)(r3 >> 16) << 48);
                    const uint64_t th = h8 | UINT64_C(0x8080808080808080);
                    const uint64_t is_d = (th - UINT64_C(0x3030303030303030)) & ~(th - UINT64_C(0x3a3a3a3a3a3a3a3a));
                    const uint64_t lh = h8 | UINT64_C(0xa0a0a0a0a0a0a0a0);
                    const uint64_t is_a = (lh - UINT64_C(0x6161616161616161)) & ~(lh - UINT64_C(0x6767676767676767));
                    if (__builtin_expect((h8 & UINT64_C(0x8080808080808080)) == 0u &&
                                         ((is_d | is_a) & UINT64_C(0x8080808080808080)) == UINT64_C(0x8080808080808080), 1))
                    {
                        const uint64_t nib = (h8 & UINT64_C(0x0f0f0f0f0f0f0f0f)) +
                                             (((h8 & UINT64_C(0x4040404040404040)) >> 6) * 9u);
                        const uint64_t v = ((nib & UINT64_C(0x00ff00ff00ff00ff)) << 4) |
                                           ((nib >> 8) & UINT64_C(0x00ff00ff00ff00ff));
                        datas[idx0] = (uint32_t)(uint8_t)v;
                        datas[idx1] = (uint32_t)(uint8_t)(v >> 16);
                        datas[idx2] = (uint32_t)(uint8_t)(v >> 32);
                        datas[idx3] = (uint32_t)(uint8_t)(v >> 48);
                        k4 += 4u;
                        continue;
                    }
                }
            }
        }
        const uint32_t idx = int4p_idxs[k4];
        const uint8_t* const p = src + datas[idx];
        const uint32_t tlen = lens[idx];
        uint32_t v = 0u;
        if (__builtin_expect(wf_parse_int_3p_fast(p, tlen, &v), 1))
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

BUSTER_WF_PRESERVE_FE_COLD
static bool wf_fixup_float_at_cold(WfEngine* eng, WfTile* tile, uint32_t i)
{
    const uint8_t* const src = eng->src;
    uint8_t* const kinds = tile->kind;
    const uint8_t* const lens = tile->tok_len;
    uint32_t* const datas = tile->data;
    const uint32_t count = tile->count;
    const uint8_t k = kinds[i];
    bool is_fl = false;
    if (k == WF_TOK_INT && i + 1u < count && kinds[i + 1u] == WF_TOK_DOT &&
        datas[i] + (uint32_t)lens[i] == datas[i + 1u])
    {
        is_fl = true;
    }
    else if (k == WF_TOK_DOT && i + 1u < count && kinds[i + 1u] == WF_TOK_INT &&
             datas[i] + 1u == datas[i + 1u])
    {
        is_fl = true;
    }
    if (!is_fl) return false;

    const uint32_t off0 = datas[i];
    uint32_t last = i + 1u;
    if (k == WF_TOK_INT && last + 1u < count &&
        (kinds[last + 1u] == WF_TOK_INT || kinds[last + 1u] == WF_TOK_IDENT) &&
        datas[last] + (uint32_t)lens[last] == datas[last + 1u])
    {
        last += 1u;
    }
    const uint32_t end_after_frac = datas[last] + (uint32_t)lens[last];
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
        }
    }
    const uint32_t end_off = datas[last] + (uint32_t)lens[last];
    const uint32_t flen = end_off - off0;
    char buf[64];
    const uint32_t bl = flen < 60u ? flen : 60u;
    memcpy(buf, src + off0, bl);
    buf[bl] = '\0';
    const bool is_f32 = (bl > 0u && (buf[bl - 1u] == 'f' || buf[bl - 1u] == 'F'));
    char* endp = NULL;
    const double dv = strtod(buf, &endp);
    uint64_t bits = 0u;
    if (is_f32)
    {
        const float fv = (float)dv;
        uint32_t fb = 0u;
        memcpy(&fb, &fv, 4u);
        bits = (uint64_t)fb;
    }
    else
    {
        memcpy(&bits, &dv, 8u);
    }
    if (__builtin_expect(eng->f64_count < BUSTER_WF_MAX_F64_POOL, 1))
    {
        const uint32_t fid = eng->f64_count++;
        eng->f64_pool[fid] = bits;
        eng->f64_is_f32[fid] = is_f32 ? 1u : 0u;
        kinds[i] = WF_TOK_FLOAT;
        datas[i] = fid;
        for (uint32_t j = i + 1u; j <= last; j += 1u)
        {
            kinds[j] = WF_TOK_OTHER;
        }
        tile->saw_float = true;
        return true;
    }
    wf_fail_cold(eng, "floating-point literal pool exhausted");
    return false;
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
    while (dl_k < tile->dyn_line_count && tile->dyn_line_idx[dl_k] < start_count) dl_k += 1u;
    for (uint32_t r = start_count; r < count; r += 1u)
    {
        if (kinds[r] != WF_TOK_OTHER)
        {
            if (dl_k < tile->dyn_line_count && tile->dyn_line_idx[dl_k] == r)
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

BUSTER_WF_WARM_FE
static void wf_fixup_char_kinds(WfTile* tile, uint32_t blk_start, uint32_t blk_end)
{
    uint8_t* const restrict kinds = tile->kind;
    const __m512i vchar = _mm512_set1_epi8(WF_TOK_CHAR);
    const __m512i vint = _mm512_set1_epi8(WF_TOK_INT);
    const uint32_t i_start = blk_start & ~63u;
    for (uint32_t i = i_start; i < blk_end; i += 64u)
    {
        const __m512i vk = _mm512_load_si512((const void*)(kinds + i));
        uint64_t cm = (uint64_t)_mm512_cmpeq_epi8_mask(vk, vchar);
        if (__builtin_expect(i < blk_start, 0))
        {
            cm &= ~((UINT64_C(1) << (blk_start - i)) - 1u);
        }
        if (__builtin_expect(i + 64u > blk_end, 0))
        {
            cm &= (UINT64_C(1) << (blk_end - i)) - 1u;
        }
        if (cm != 0u)
        {
            _mm512_store_si512((void*)(kinds + i), _mm512_mask_mov_epi8(vk, (__mmask64)cm, vint));
        }
    }
}

static inline __attribute__((always_inline)) uint32_t wf_emit_idx_zmm(uint16_t* restrict dst, uint32_t n, __mmask64 km, __m512i vi64, __m512i vbase)
{
    const uint32_t c = (uint32_t)__builtin_popcountll((uint64_t)km);
    const __m512i v = _mm512_maskz_compress_epi8(km, vi64);
    _mm512_storeu_si512((void*)(dst + n), _mm512_or_si512(vbase, _mm512_cvtepu8_epi16(_mm512_castsi512_si256(v))));
    if (__builtin_expect(c > 32u, 0))
    {
        _mm512_storeu_si512((void*)(dst + n + 32u), _mm512_or_si512(vbase, _mm512_cvtepu8_epi16(_mm512_extracti64x4_epi64(v, 1))));
    }
    return n + c;
}

static inline __attribute__((always_inline)) uint32_t wf_emit_idx_zmm32(uint16_t* restrict dst, uint32_t n, __mmask64 km, __m512i vi64, __m512i vbase)
{
    const uint32_t c = (uint32_t)__builtin_popcountll((uint64_t)km);
    const __m512i v = _mm512_maskz_compress_epi8(km, vi64);
    _mm512_storeu_si512((void*)(dst + n), _mm512_or_si512(vbase, _mm512_cvtepu8_epi16(_mm512_castsi512_si256(v))));
    return n + c;
}

static inline __attribute__((always_inline)) void wf_intern_chunk64(
    WfTile* restrict tile, uint32_t i, __mmask64 k_valid,
    __m512i vident, __m512i vint, __m512i v3, __m512i v8, __m512i v24, __m512i vi64,
    uint32_t* nshort, uint32_t* nlong, uint32_t* nxlong,
    uint32_t* nint1, uint32_t* nint2, uint32_t* nint3, uint32_t* nint4p)
{
    const __m512i vk = _mm512_load_si512((const void*)(tile->kind + i));
    const __m512i vl = _mm512_load_si512((const void*)(tile->tok_len + i));
    const __mmask64 k_id = _mm512_mask_cmpeq_epi8_mask(k_valid, vk, vident);
    const __mmask64 k_int = _mm512_mask_cmpeq_epi8_mask(k_valid, vk, vint);
    const __m512i vbase = _mm512_set1_epi16((short)i);

    const __mmask64 k_s = _mm512_mask_cmple_epu8_mask(k_id, vl, v8);
    const __mmask64 k_l = _kandn_mask64(k_s, k_id);
    const __mmask64 k_xl = _mm512_mask_cmpgt_epu8_mask(k_l, vl, v24);
    const __mmask64 k_m = _kandn_mask64(k_xl, k_l);
    *nshort = wf_emit_idx_zmm(tile->intern_short_idxs, *nshort, k_s, vi64, vbase);
    *nlong = wf_emit_idx_zmm(tile->intern_long_idxs, *nlong, k_m, vi64, vbase);
    if (__builtin_expect(k_xl != 0u, 0))
    {
        *nxlong = wf_emit_idx_zmm(tile->intern_xlong_idxs, *nxlong, k_xl, vi64, vbase);
    }

    const __mmask64 k_i1 = _mm512_mask_cmpeq_epi8_mask(k_int, vl, vident);
    const __mmask64 k_r1 = _kandn_mask64(k_i1, k_int);
    *nint1 = wf_emit_idx_zmm32(tile->intern_int1_idxs, *nint1, k_i1, vi64, vbase);
    const __mmask64 k_i2 = _mm512_mask_cmpeq_epi8_mask(k_r1, vl, vint);
    const __mmask64 k_r2 = _kandn_mask64(k_i2, k_r1);
    *nint2 = wf_emit_idx_zmm32(tile->intern_int2_idxs, *nint2, k_i2, vi64, vbase);
    const __mmask64 k_i3 = _mm512_mask_cmpeq_epi8_mask(k_r2, vl, v3);
    const __mmask64 k_i4 = _kandn_mask64(k_i3, k_r2);
    *nint3 = wf_emit_idx_zmm32(tile->intern_int3_idxs, *nint3, k_i3, vi64, vbase);
    *nint4p = wf_emit_idx_zmm32(tile->intern_int4p_idxs, *nint4p, k_i4, vi64, vbase);
}

// L1D-resident sub-block scan + int-parse + T0 drain; accumulates 9..24B and >24B idents across tile for full MLP!
BUSTER_WF_HOT_FE
static uint32_t wf_intern_block(WfEngine* eng, uint32_t seg_base, uint32_t blk_start, uint32_t blk_end,
                                uint32_t nlong, uint32_t* io_nxlong)
{
    WfTile* const restrict tile = eng->tile;
    uint16_t* const restrict short_idxs = tile->intern_short_idxs;
    uint32_t nxlong = *io_nxlong;
    uint32_t nshort = 0u;
    uint32_t nint1 = 0u;
    uint32_t nint2 = 0u;
    uint32_t nint3 = 0u;
    uint32_t nint4p = 0u;
    const __m512i vident = _mm512_set1_epi8(WF_TOK_IDENT); // == 1
    const __m512i vint = _mm512_set1_epi8(WF_TOK_INT);     // == 2
    const __m512i v3 = _mm512_set1_epi8(3);
    const __m512i v8 = _mm512_set1_epi8(8);
    const __m512i v24 = _mm512_set1_epi8(24);
    const __m512i vi64 = _mm512_load_si512((const void*)wf_iota64);
    uint32_t i = blk_start & ~63u;
    if (__builtin_expect(i < blk_start, 0))
    {
        uint64_t vm = ~((UINT64_C(1) << (blk_start - i)) - 1u);
        if (i + 64u > blk_end)
        {
            vm &= (UINT64_C(1) << (blk_end - i)) - 1u;
        }
        wf_intern_chunk64(tile, i, (__mmask64)vm, vident, vint, v3, v8, v24, vi64,
                          &nshort, &nlong, &nxlong, &nint1, &nint2, &nint3, &nint4p);
        i += 64u;
    }
    const uint32_t full_end = blk_end & ~63u;
    for (; i < full_end; i += 64u)
    {
        wf_intern_chunk64(tile, i, (__mmask64)~UINT64_C(0), vident, vint, v3, v8, v24, vi64,
                          &nshort, &nlong, &nxlong, &nint1, &nint2, &nint3, &nint4p);
    }
    if (__builtin_expect(i < blk_end, 0))
    {
        const uint64_t vm = (UINT64_C(1) << (blk_end - i)) - 1u;
        wf_intern_chunk64(tile, i, (__mmask64)vm, vident, vint, v3, v8, v24, vi64,
                          &nshort, &nlong, &nxlong, &nint1, &nint2, &nint3, &nint4p);
    }

    if ((nint1 | nint2 | nint3 | nint4p) != 0u)
    {
        wf_parse_ints_batch(eng, seg_base, nint1, nint2, nint3, nint4p);
    }

    eng->stats.total_idents += nshort;
    uint32_t total_t0_misses = 0u;
    for (uint32_t batch = 0u; batch < nshort; batch += 252u)
    {
        const uint32_t bcnt = (batch + 252u < nshort) ? 252u : (nshort - batch);
        const uint32_t nm = wf_intern_batch_t0(eng, seg_base, short_idxs + batch, bcnt);
        if (nm != 0u)
        {
            total_t0_misses += nm;
            wf_intern_resolve_t0_misses(eng, seg_base, nm);
        }
    }
    eng->stats.t0_hits += (nshort - total_t0_misses);
    *io_nxlong = nxlong;
    return nlong;
}

BUSTER_WF_HOT_FE
static void wf_intern_tile(WfEngine* eng, uint32_t start_count)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const bool saw_char = tile->saw_char;
    bool saw_float_hole = false;

    // 1-uop/64-tok AVX-512 dot-float detector with direct bitmask dispatch (zero full-tile scalar scan!).
    {
        const __m512i vdot = _mm512_set1_epi8(WF_TOK_DOT);
        const __m512i vint = _mm512_set1_epi8(WF_TOK_INT);
        uint64_t prev_dot = 0u;
        uint64_t prev_int = 0u;
        for (uint32_t fi = start_count & ~63u; fi < count; fi += 64u)
        {
            const __m512i vk = _mm512_load_si512((const void*)(tile->kind + fi));
            uint64_t kd = (uint64_t)_mm512_cmpeq_epi8_mask(vk, vdot);
            uint64_t ki = (uint64_t)_mm512_cmpeq_epi8_mask(vk, vint);
            if (__builtin_expect(fi < start_count, 0))
            {
                const uint64_t m = ~((UINT64_C(1) << (start_count - fi)) - 1u);
                kd &= m;
                ki &= m;
            }
            if (__builtin_expect(fi + 64u > count, 0))
            {
                const uint64_t m = (UINT64_C(1) << (count - fi)) - 1u;
                kd &= m;
                ki &= m;
            }
            const uint64_t cross_fl = (prev_dot & (ki & 1u)) | (prev_int & (kd & 1u));
            uint64_t fl_m = (ki & (kd >> 1)) | (kd & (ki >> 1));
            if (__builtin_expect((cross_fl | fl_m) != 0u, 0))
            {
                if (cross_fl != 0u && wf_fixup_float_at_cold(eng, tile, fi - 1u))
                {
                    saw_float_hole = true;
                }
                while (fl_m != 0u)
                {
                    const uint32_t b = (uint32_t)__builtin_ctzll(fl_m);
                    fl_m &= fl_m - 1u;
                    if (wf_fixup_float_at_cold(eng, tile, fi + b))
                    {
                        saw_float_hole = true;
                    }
                }
                const uint8_t last_k = (fi + 63u < count) ? tile->kind[fi + 63u] : 0u;
                prev_dot = (last_k == WF_TOK_DOT) ? 1u : 0u;
                prev_int = (last_k == WF_TOK_INT) ? 1u : 0u;
            }
            else
            {
                prev_dot = kd >> 63;
                prev_int = ki >> 63;
            }
        }
    }

    uint32_t nlong = 0u;
    uint32_t nxlong = 0u;
    uint32_t long_seg = start_count & ~0xffffu;
    uint32_t blk_start = start_count;
    while (blk_start < count)
    {
        const uint32_t seg_base = blk_start & ~0xffffu;
        const uint32_t seg_end = seg_base + 65536u;
        const uint32_t aligned_end = (blk_start & ~63u) + BUSTER_WF_INTERN_BLK;
        uint32_t blk_end = aligned_end < count ? aligned_end : count;
        if (__builtin_expect(blk_end > seg_end, 0)) blk_end = seg_end;
        long_seg = seg_base;
        nlong = wf_intern_block(eng, seg_base, blk_start, blk_end, nlong, &nxlong);
        if (__builtin_expect(nlong >= BUSTER_WF_INTERN_BLK || (blk_end == seg_end && nlong != 0u), 0))
        {
            eng->stats.total_idents += nlong;
            for (uint32_t b = 0u; b < nlong; b += BUSTER_WF_T1_BATCH)
            {
                const uint32_t bcnt = (b + BUSTER_WF_T1_BATCH < nlong) ? BUSTER_WF_T1_BATCH : (nlong - b);
                wf_intern_batch_t1(eng, long_seg, tile->intern_long_idxs + b, bcnt);
            }
            nlong = 0u;
        }
        if (__builtin_expect(nxlong >= BUSTER_WF_INTERN_BLK || (blk_end == seg_end && nxlong != 0u), 0))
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
    if (__builtin_expect(saw_char, 0))
    {
        wf_fixup_char_kinds(tile, start_count, count);
    }
    if (nlong != 0u)
    {
        eng->stats.total_idents += nlong;
        for (uint32_t b = 0u; b < nlong; b += BUSTER_WF_T1_BATCH)
        {
            const uint32_t bcnt = (b + BUSTER_WF_T1_BATCH < nlong) ? BUSTER_WF_T1_BATCH : (nlong - b);
            wf_intern_batch_t1(eng, long_seg, tile->intern_long_idxs + b, bcnt);
        }
    }
    if (__builtin_expect(nxlong != 0u, 0))
    {
        eng->stats.total_idents += nxlong;
        for (uint32_t b = 0u; b < nxlong; b += 64u)
        {
            const uint32_t bcnt = (b + 64u < nxlong) ? 64u : (nxlong - b);
            wf_intern_batch_t1l(eng, long_seg, tile->intern_xlong_idxs + b, bcnt);
        }
    }
    if (__builtin_expect(saw_float_hole, 0))
    {
        wf_compact_skipped_cold(tile, start_count);
    }
}

#endif
