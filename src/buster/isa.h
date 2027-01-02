// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Host execution only: the instruction set this executable itself needs, not what a generated program may use.
#pragma once

// The host compiler's ISA: the Zen 5 version uses AVX-512 with these extensions (#2924), and the x86-64-v3 version
// (#5672, #6270) implements the same names on x86-64-v3 with AES-NI. cpu.h asks the CPU for these features when
// a shipped executable starts. Each function in the engine has one implementation, written to these names.
#if defined(__AVX512F__) && defined(__AVX512BW__) && defined(__AVX512VL__) && defined(__AVX512DQ__) && defined(__AVX512CD__) && \
    defined(__AVX512VBMI__) && defined(__AVX512VBMI2__) && defined(__AVX512VPOPCNTDQ__) && defined(__AVX512BITALG__) && \
    defined(__AVX512VNNI__) && defined(__GFNI__) && defined(__VAES__) && defined(__AES__) && defined(__BMI__) && \
    defined(__BMI2__) && defined(__LZCNT__) && defined(__POPCNT__) && defined(__AVX2__) && defined(__SSSE3__) && \
    defined(__SSE4_1__) && defined(__XSAVE__)
#define BUSTER_HOST_ISA_ZEN5 1
#include <immintrin.h>
#define BUSTER_HOST_ISA_BARRIER_512(v) __asm__("" : "+v"(v))
#elif defined(__AVX2__) && defined(__AES__) && defined(__BMI__) && defined(__BMI2__) && defined(__LZCNT__) && \
    defined(__POPCNT__) && defined(__FMA__) && defined(__F16C__) && defined(__MOVBE__) && defined(__SSSE3__) && \
    defined(__SSE4_1__) && defined(__SSE4_2__) && defined(__XSAVE__)
#define BUSTER_HOST_ISA_V3 1
#include <immintrin.h>
#include <stdint.h>

#if defined(__clang__)
#pragma clang diagnostic ignored "-Wpsabi"
#endif

#define BUSTER_ISA_INLINE static inline __attribute__((__always_inline__))

typedef int64_t BusterIsaV8i64 __attribute__((__vector_size__(64)));
typedef int64_t BusterIsaV4i64 __attribute__((__vector_size__(32)));
typedef uint32_t BusterIsaV16u32 __attribute__((__vector_size__(64)));
typedef uint64_t BusterIsaV8u64 __attribute__((__vector_size__(64)));
typedef int32_t BusterIsaV16i32 __attribute__((__vector_size__(64)));
typedef uint16_t BusterIsaV32u16 __attribute__((__vector_size__(64)));
typedef uint8_t BusterIsaV64u8 __attribute__((__vector_size__(64)));
typedef int8_t BusterIsaV64i8 __attribute__((__vector_size__(64)));
typedef uint8_t BusterIsaV32u8 __attribute__((__vector_size__(32)));
typedef uint16_t BusterIsaV16u16 __attribute__((__vector_size__(32)));
typedef uint32_t BusterIsaV8u32 __attribute__((__vector_size__(32)));
typedef uint64_t BusterIsaV4u64 __attribute__((__vector_size__(32)));
typedef uint8_t BusterIsaV16u8 __attribute__((__vector_size__(16)));
typedef uint64_t BusterIsaV2u64 __attribute__((__vector_size__(16)));

// ---------------------------------------------------------------------------
// Internal 256/128-bit split, join and mask expansion helpers
// ---------------------------------------------------------------------------

#if defined(__FTLC__)
// ftlc takes a vector apart lane by lane through memory, but reads and writes the halves of one where they stand.
BUSTER_ISA_INLINE __m256i buster_isa_lo256(__m512i a)
{
    return ((const __m256i*)(const void*)&a)[0];
}

BUSTER_ISA_INLINE __m256i buster_isa_hi256(__m512i a)
{
    return ((const __m256i*)(const void*)&a)[1];
}

BUSTER_ISA_INLINE __m512i buster_isa_join256(__m256i lo, __m256i hi)
{
    __m512i result;
    ((__m256i*)(void*)&result)[0] = lo;
    ((__m256i*)(void*)&result)[1] = hi;
    return result;
}
#endif
#if !defined(__FTLC__)
BUSTER_ISA_INLINE __m256i buster_isa_lo256(__m512i a)
{
    const BusterIsaV8i64 v = (BusterIsaV8i64)a;
    const BusterIsaV4i64 r = { v[0], v[1], v[2], v[3] };
    return (__m256i)r;
}

BUSTER_ISA_INLINE __m256i buster_isa_hi256(__m512i a)
{
    const BusterIsaV8i64 v = (BusterIsaV8i64)a;
    const BusterIsaV4i64 r = { v[4], v[5], v[6], v[7] };
    return (__m256i)r;
}

BUSTER_ISA_INLINE __m512i buster_isa_join256(__m256i lo, __m256i hi)
{
    const BusterIsaV4i64 a = (BusterIsaV4i64)lo;
    const BusterIsaV4i64 b = (BusterIsaV4i64)hi;
    const BusterIsaV8i64 r = { a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3] };
    return (__m512i)r;
}
#endif

BUSTER_ISA_INLINE __m128i buster_isa_lane128(__m512i a, unsigned int idx)
{
    const __m256i half = (idx & 2u) != 0u ? buster_isa_hi256(a) : buster_isa_lo256(a);
    return (idx & 1u) != 0u ? _mm256_extracti128_si256(half, 1) : _mm256_castsi256_si128(half);
}

BUSTER_ISA_INLINE __m512i buster_isa_join128(__m128i q0, __m128i q1, __m128i q2, __m128i q3)
{
    return buster_isa_join256(_mm256_set_m128i(q1, q0), _mm256_set_m128i(q3, q2));
}

BUSTER_ISA_INLINE __m512i buster_isa_barrier_512(__m512i v)
{
    __m256i lo = buster_isa_lo256(v);
    __m256i hi = buster_isa_hi256(v);
    __asm__("" : "+x"(lo), "+x"(hi));
    return buster_isa_join256(lo, hi);
}

#define BUSTER_HOST_ISA_BARRIER_512(v) ((v) = buster_isa_barrier_512(v))

BUSTER_ISA_INLINE __m128i buster_isa_mask16_to_epi8(__mmask16 k)
{
    const __m128i v = _mm_set1_epi16((short)k);
    const __m128i shuf = _mm_setr_epi8(0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1);
    const __m128i bits = _mm_set1_epi64x((long long)UINT64_C(0x8040201008040201));
    const __m128i bytes = _mm_shuffle_epi8(v, shuf);
    return _mm_cmpeq_epi8(_mm_and_si128(bytes, bits), bits);
}

BUSTER_ISA_INLINE __m256i buster_isa_mask32_to_epi8(__mmask32 k)
{
    const __m256i v = _mm256_set1_epi32((int)k);
    const __m256i shuf = _mm256_setr_epi8(
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1,
        2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3);
    const __m256i bits = _mm256_set1_epi64x((long long)UINT64_C(0x8040201008040201));
    const __m256i bytes = _mm256_shuffle_epi8(v, shuf);
    return _mm256_cmpeq_epi8(_mm256_and_si256(bytes, bits), bits);
}

BUSTER_ISA_INLINE __m256i buster_isa_mask8_to_epi32(__mmask8 k)
{
    const __m256i v = _mm256_set1_epi32((int)(uint32_t)k);
    const __m256i bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    return _mm256_cmpeq_epi32(_mm256_and_si256(v, bits), bits);
}

BUSTER_ISA_INLINE __m256i buster_isa_mask4_to_epi64(__mmask8 k)
{
    const __m256i v = _mm256_set1_epi64x((long long)(uint64_t)(k & 0x0Fu));
    const __m256i bits = _mm256_setr_epi64x(1, 2, 4, 8);
    return _mm256_cmpeq_epi64(_mm256_and_si256(v, bits), bits);
}

BUSTER_ISA_INLINE __m256i buster_isa_blend256_epi8(__m256i a, __m256i b, __mmask32 k)
{
    return _mm256_blendv_epi8(a, b, buster_isa_mask32_to_epi8(k));
}

BUSTER_ISA_INLINE __m256i buster_isa_blend256_epi32(__m256i a, __m256i b, __mmask8 k)
{
    const __m256i m = buster_isa_mask8_to_epi32(k);
    return _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(a), _mm256_castsi256_ps(b), _mm256_castsi256_ps(m)));
}

BUSTER_ISA_INLINE __m256i buster_isa_blend256_epi64(__m256i a, __m256i b, __mmask8 k)
{
    const __m256i m = buster_isa_mask4_to_epi64(k);
    return _mm256_castpd_si256(_mm256_blendv_pd(_mm256_castsi256_pd(a), _mm256_castsi256_pd(b), _mm256_castsi256_pd(m)));
}

BUSTER_ISA_INLINE __m256i buster_isa_maskz256_epi8(__mmask32 k, __m256i a)
{
    return _mm256_and_si256(a, buster_isa_mask32_to_epi8(k));
}

BUSTER_ISA_INLINE __m256i buster_isa_maskz256_epi32(__mmask8 k, __m256i a)
{
    return _mm256_and_si256(a, buster_isa_mask8_to_epi32(k));
}

BUSTER_ISA_INLINE __m256i buster_isa_maskz256_epi64(__mmask8 k, __m256i a)
{
    return _mm256_and_si256(a, buster_isa_mask4_to_epi64(k));
}

BUSTER_ISA_INLINE uint32_t buster_isa_movemask256_epi32(__m256i v)
{
    return (uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(v));
}

BUSTER_ISA_INLINE uint32_t buster_isa_movemask256_epi64(__m256i v)
{
    return (uint32_t)_mm256_movemask_pd(_mm256_castsi256_pd(v));
}

BUSTER_ISA_INLINE uint32_t buster_isa_movemask256_epi16(__m256i v)
{
    return _pext_u32((uint32_t)_mm256_movemask_epi8(v), 0xAAAAAAAAu);
}

// ---------------------------------------------------------------------------
// Mask conversions and mask arithmetic
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __mmask8 buster_isa_cvtu32_mask8(unsigned int a)
{
    return (__mmask8)a;
}

BUSTER_ISA_INLINE __mmask32 buster_isa_cvtu32_mask32(unsigned int a)
{
    return (__mmask32)a;
}

BUSTER_ISA_INLINE unsigned int buster_isa_cvtmask32_u32(__mmask32 a)
{
    return (unsigned int)a;
}

BUSTER_ISA_INLINE __mmask64 buster_isa_cvtu64_mask64(unsigned long long a)
{
    return (__mmask64)a;
}

BUSTER_ISA_INLINE unsigned long long buster_isa_cvtmask64_u64(__mmask64 a)
{
    return (unsigned long long)a;
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kand(__mmask16 a, __mmask16 b)
{
    return (__mmask16)((unsigned int)a & (unsigned int)b);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kandn(__mmask16 a, __mmask16 b)
{
    return (__mmask16)((~(unsigned int)a) & (unsigned int)b);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kor(__mmask16 a, __mmask16 b)
{
    return (__mmask16)((unsigned int)a | (unsigned int)b);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_knot(__mmask16 a)
{
    return (__mmask16)(~(unsigned int)a);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_knot_mask8(__mmask8 a)
{
    return (__mmask8)(~(unsigned int)a);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_kand_mask8(__mmask8 a, __mmask8 b)
{
    return (__mmask8)((unsigned int)a & (unsigned int)b);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_kadd_mask8(__mmask8 a, __mmask8 b)
{
    return (__mmask8)((unsigned int)a + (unsigned int)b);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_kandn_mask64(__mmask64 a, __mmask64 b)
{
    return (__mmask64)((~(uint64_t)a) & (uint64_t)b);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_kor_mask64(__mmask64 a, __mmask64 b)
{
    return (__mmask64)((uint64_t)a | (uint64_t)b);
}

BUSTER_ISA_INLINE unsigned char buster_isa_kortestz_mask64_u8(__mmask64 a, __mmask64 b)
{
    return ((uint64_t)a | (uint64_t)b) == UINT64_C(0) ? (unsigned char)1u : (unsigned char)0u;
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kunpackb(__mmask16 a, __mmask16 b)
{
    return (__mmask16)((((uint16_t)a & 0x00FFu) << 8) | ((uint16_t)b & 0x00FFu));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm512_kunpackw(__mmask32 a, __mmask32 b)
{
    return (__mmask32)((((uint32_t)a & 0xFFFFu) << 16) | ((uint32_t)b & 0xFFFFu));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_kunpackd(__mmask64 a, __mmask64 b)
{
    return (__mmask64)((((uint64_t)a & UINT64_C(0xFFFFFFFF)) << 32) | ((uint64_t)b & UINT64_C(0xFFFFFFFF)));
}

// ---------------------------------------------------------------------------
// Set, zero, undefined, cast, broadcast, extract, insert
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_setzero_si512(void)
{
    return buster_isa_join256(_mm256_setzero_si256(), _mm256_setzero_si256());
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_undefined_epi32(void)
{
    return buster_isa_mm512_setzero_si512();
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set1_epi8(char a)
{
    const __m256i h = _mm256_set1_epi8(a);
    return buster_isa_join256(h, h);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set1_epi16(short a)
{
    const __m256i h = _mm256_set1_epi16(a);
    return buster_isa_join256(h, h);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set1_epi32(int a)
{
    const __m256i h = _mm256_set1_epi32(a);
    return buster_isa_join256(h, h);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set1_epi64(long long a)
{
    const __m256i h = _mm256_set1_epi64x(a);
    return buster_isa_join256(h, h);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_set1_epi8(__mmask64 k, char a)
{
    const __m256i h = _mm256_set1_epi8(a);
    return buster_isa_join256(buster_isa_maskz256_epi8((__mmask32)k, h), buster_isa_maskz256_epi8((__mmask32)(k >> 32), h));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_set1_epi32(__m512i src, __mmask16 k, int a)
{
    const __m256i h = _mm256_set1_epi32(a);
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(src), h, (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(src), h, (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set_epi8(
    char e63, char e62, char e61, char e60, char e59, char e58, char e57, char e56,
    char e55, char e54, char e53, char e52, char e51, char e50, char e49, char e48,
    char e47, char e46, char e45, char e44, char e43, char e42, char e41, char e40,
    char e39, char e38, char e37, char e36, char e35, char e34, char e33, char e32,
    char e31, char e30, char e29, char e28, char e27, char e26, char e25, char e24,
    char e23, char e22, char e21, char e20, char e19, char e18, char e17, char e16,
    char e15, char e14, char e13, char e12, char e11, char e10, char e9, char e8,
    char e7, char e6, char e5, char e4, char e3, char e2, char e1, char e0)
{
    const __m256i lo = _mm256_set_epi8(
        e31, e30, e29, e28, e27, e26, e25, e24, e23, e22, e21, e20, e19, e18, e17, e16,
        e15, e14, e13, e12, e11, e10, e9, e8, e7, e6, e5, e4, e3, e2, e1, e0);
    const __m256i hi = _mm256_set_epi8(
        e63, e62, e61, e60, e59, e58, e57, e56, e55, e54, e53, e52, e51, e50, e49, e48,
        e47, e46, e45, e44, e43, e42, e41, e40, e39, e38, e37, e36, e35, e34, e33, e32);
    return buster_isa_join256(lo, hi);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set_epi16(
    short e31, short e30, short e29, short e28, short e27, short e26, short e25, short e24,
    short e23, short e22, short e21, short e20, short e19, short e18, short e17, short e16,
    short e15, short e14, short e13, short e12, short e11, short e10, short e9, short e8,
    short e7, short e6, short e5, short e4, short e3, short e2, short e1, short e0)
{
    const __m256i lo = _mm256_set_epi16(e15, e14, e13, e12, e11, e10, e9, e8, e7, e6, e5, e4, e3, e2, e1, e0);
    const __m256i hi = _mm256_set_epi16(e31, e30, e29, e28, e27, e26, e25, e24, e23, e22, e21, e20, e19, e18, e17, e16);
    return buster_isa_join256(lo, hi);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_set_epi64(
    long long e7, long long e6, long long e5, long long e4, long long e3, long long e2, long long e1, long long e0)
{
    return buster_isa_join256(_mm256_set_epi64x(e3, e2, e1, e0), _mm256_set_epi64x(e7, e6, e5, e4));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_setr_epi32(
    int e0, int e1, int e2, int e3, int e4, int e5, int e6, int e7,
    int e8, int e9, int e10, int e11, int e12, int e13, int e14, int e15)
{
    return buster_isa_join256(_mm256_setr_epi32(e0, e1, e2, e3, e4, e5, e6, e7), _mm256_setr_epi32(e8, e9, e10, e11, e12, e13, e14, e15));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_setr_epi64(
    long long e0, long long e1, long long e2, long long e3, long long e4, long long e5, long long e6, long long e7)
{
    return buster_isa_join256(_mm256_setr_epi64x(e0, e1, e2, e3), _mm256_setr_epi64x(e4, e5, e6, e7));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_castsi128_si512(__m128i a)
{
    return buster_isa_join256(_mm256_zextsi128_si256(a), _mm256_setzero_si256());
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_zextsi128_si512(__m128i a)
{
    return buster_isa_join256(_mm256_zextsi128_si256(a), _mm256_setzero_si256());
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_castsi256_si512(__m256i a)
{
    return buster_isa_join256(a, _mm256_setzero_si256());
}

BUSTER_ISA_INLINE __m128i buster_isa_mm512_castsi512_si128(__m512i a)
{
    return _mm256_castsi256_si128(buster_isa_lo256(a));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm512_castsi512_si256(__m512i a)
{
    return buster_isa_lo256(a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_broadcast_i32x4(__m128i a)
{
    const __m256i h = _mm256_set_m128i(a, a);
    return buster_isa_join256(h, h);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_broadcast_i64x4(__m256i a)
{
    return buster_isa_join256(a, a);
}

BUSTER_ISA_INLINE __m128i buster_isa_mm512_extracti32x4_epi32(__m512i a, int imm)
{
    return buster_isa_lane128(a, (unsigned int)imm & 3u);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm512_extracti64x4_epi64(__m512i a, int imm)
{
    return ((unsigned int)imm & 1u) != 0u ? buster_isa_hi256(a) : buster_isa_lo256(a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_inserti64x4(__m512i a, __m256i b, int imm)
{
    return ((unsigned int)imm & 1u) != 0u ? buster_isa_join256(buster_isa_lo256(a), b) : buster_isa_join256(b, buster_isa_hi256(a));
}

// ---------------------------------------------------------------------------
// Loads, stores, masked loads, masked stores (fault-safe and untouched-byte exact)
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_load_si512(const void* mem)
{
    const uint8_t* const p = (const uint8_t*)mem;
    return buster_isa_join256(_mm256_load_si256((const __m256i*)p), _mm256_load_si256((const __m256i*)(p + 32)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_loadu_si512(const void* mem)
{
    const uint8_t* const p = (const uint8_t*)mem;
    return buster_isa_join256(_mm256_loadu_si256((const __m256i*)p), _mm256_loadu_si256((const __m256i*)(p + 32)));
}

BUSTER_ISA_INLINE void buster_isa_mm512_store_si512(void* mem, __m512i a)
{
    uint8_t* const p = (uint8_t*)mem;
    _mm256_store_si256((__m256i*)p, buster_isa_lo256(a));
    _mm256_store_si256((__m256i*)(p + 32), buster_isa_hi256(a));
}

BUSTER_ISA_INLINE void buster_isa_mm512_storeu_si512(void* mem, __m512i a)
{
    uint8_t* const p = (uint8_t*)mem;
    _mm256_storeu_si256((__m256i*)p, buster_isa_lo256(a));
    _mm256_storeu_si256((__m256i*)(p + 32), buster_isa_hi256(a));
}

// Reads only bytes selected by k, never touching unselected memory or adjacent guard pages.
BUSTER_ISA_INLINE __m128i buster_isa_mm_maskz_loadu_epi8(__mmask16 k, const void* mem)
{
    __m128i result = _mm_setzero_si128();
    if (k == (__mmask16)0xFFFFu)
    {
        result = _mm_loadu_si128((const __m128i*)mem);
    }
    else if (k != (__mmask16)0u)
    {
        const uint8_t* const p = (const uint8_t*)mem;
        uint8_t buf[16] = { 0 };
        uint32_t m = (uint32_t)k;
        if ((m & 0x00FFu) == 0x00FFu)
        {
            _mm_storel_epi64((__m128i*)buf, _mm_loadl_epi64((const __m128i*)p));
            m &= ~0x00FFu;
        }
        if ((m & 0xFF00u) == 0xFF00u)
        {
            _mm_storel_epi64((__m128i*)(buf + 8), _mm_loadl_epi64((const __m128i*)(p + 8)));
            m &= ~0xFF00u;
        }
        while (m != 0u)
        {
            const uint32_t i = _tzcnt_u32(m);
            buf[i] = p[i];
            m &= m - 1u;
        }
        result = _mm_loadu_si128((const __m128i*)buf);
    }
    return result;
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_maskz_loadu_epi8(__mmask32 k, const void* mem)
{
    __m256i result = _mm256_setzero_si256();
    if (k == (__mmask32)0xFFFFFFFFu)
    {
        result = _mm256_loadu_si256((const __m256i*)mem);
    }
    else if (k != (__mmask32)0u)
    {
        const uint8_t* const p = (const uint8_t*)mem;
        const __m128i lo = buster_isa_mm_maskz_loadu_epi8((__mmask16)k, p);
        const __m128i hi = buster_isa_mm_maskz_loadu_epi8((__mmask16)(k >> 16), p + 16);
        result = _mm256_set_m128i(hi, lo);
    }
    return result;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_loadu_epi8(__mmask64 k, const void* mem)
{
    __m512i result = buster_isa_mm512_setzero_si512();
    if (k == ~UINT64_C(0))
    {
        result = buster_isa_mm512_loadu_si512(mem);
    }
    else if (k != UINT64_C(0))
    {
        const uint8_t* const p = (const uint8_t*)mem;
        const __m256i lo = buster_isa_mm256_maskz_loadu_epi8((__mmask32)k, p);
        const __m256i hi = buster_isa_mm256_maskz_loadu_epi8((__mmask32)(k >> 32), p + 32);
        result = buster_isa_join256(lo, hi);
    }
    return result;
}

// Writes only bytes selected by k, each selected byte written once, never reading or writing unselected bytes.
BUSTER_ISA_INLINE void buster_isa_mm_mask_storeu_epi8(void* mem, __mmask16 k, __m128i a)
{
    if (k == (__mmask16)0xFFFFu)
    {
        _mm_storeu_si128((__m128i*)mem, a);
    }
    else if (k != (__mmask16)0u)
    {
        uint8_t* const d = (uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        if ((m & 0x00FFu) == 0x00FFu)
        {
            _mm_storel_epi64((__m128i*)d, a);
            m &= ~0x00FFu;
        }
        if ((m & 0xFF00u) == 0xFF00u)
        {
            _mm_storel_epi64((__m128i*)(d + 8), _mm_unpackhi_epi64(a, a));
            m &= ~0xFF00u;
        }
        if (m != 0u)
        {
            uint8_t buf[16];
            _mm_storeu_si128((__m128i*)buf, a);
            while (m != 0u)
            {
                const uint32_t i = _tzcnt_u32(m);
                d[i] = buf[i];
                m &= m - 1u;
            }
        }
    }
}

BUSTER_ISA_INLINE void buster_isa_mm512_mask_storeu_epi8(void* mem, __mmask64 k, __m512i a)
{
    if (k == ~UINT64_C(0))
    {
        buster_isa_mm512_storeu_si512(mem, a);
    }
    else if (k != UINT64_C(0))
    {
        uint8_t* const d = (uint8_t*)mem;
        const __m256i lo = buster_isa_lo256(a);
        const __m256i hi = buster_isa_hi256(a);
        const __mmask32 klo = (__mmask32)k;
        const __mmask32 khi = (__mmask32)(k >> 32);
        if (klo == 0xFFFFFFFFu)
        {
            _mm256_storeu_si256((__m256i*)d, lo);
        }
        else if (klo != 0u)
        {
            buster_isa_mm_mask_storeu_epi8(d, (__mmask16)klo, _mm256_castsi256_si128(lo));
            buster_isa_mm_mask_storeu_epi8(d + 16, (__mmask16)(klo >> 16), _mm256_extracti128_si256(lo, 1));
        }
        if (khi == 0xFFFFFFFFu)
        {
            _mm256_storeu_si256((__m256i*)(d + 32), hi);
        }
        else if (khi != 0u)
        {
            buster_isa_mm_mask_storeu_epi8(d + 32, (__mmask16)khi, _mm256_castsi256_si128(hi));
            buster_isa_mm_mask_storeu_epi8(d + 48, (__mmask16)(khi >> 16), _mm256_extracti128_si256(hi, 1));
        }
    }
}

BUSTER_ISA_INLINE void buster_isa_mm512_mask_storeu_epi16(void* mem, __mmask32 k, __m512i a)
{
    if (k == 0xFFFFFFFFu)
    {
        buster_isa_mm512_storeu_si512(mem, a);
    }
    else if (k != 0u)
    {
        uint8_t* const d = (uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        if ((m & 0x0000FFFFu) == 0x0000FFFFu)
        {
            _mm256_storeu_si256((__m256i*)d, buster_isa_lo256(a));
            m &= ~0x0000FFFFu;
        }
        if ((m & 0xFFFF0000u) == 0xFFFF0000u)
        {
            _mm256_storeu_si256((__m256i*)(d + 32), buster_isa_hi256(a));
            m &= ~0xFFFF0000u;
        }
        if (m != 0u)
        {
            uint8_t buf[64];
            buster_isa_mm512_storeu_si512(buf, a);
            while (m != 0u)
            {
                const uint32_t i = _tzcnt_u32(m);
                d[i * 2u] = buf[i * 2u];
                d[i * 2u + 1u] = buf[i * 2u + 1u];
                m &= m - 1u;
            }
        }
    }
}

typedef uint32_t BusterIsaU32 __attribute__((aligned(1), may_alias));
typedef uint64_t BusterIsaU64 __attribute__((aligned(1), may_alias));

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_loadu_epi32(__mmask16 k, const void* mem)
{
    __m512i result = buster_isa_mm512_setzero_si512();
    if (k == (__mmask16)0xFFFFu)
    {
        result = buster_isa_mm512_loadu_si512(mem);
    }
    else if (k != (__mmask16)0u)
    {
        const uint8_t* const base = (const uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        uint32_t buf[16] = { 0 };
        if ((m & 0x00FFu) == 0x00FFu)
        {
            _mm256_storeu_si256((__m256i*)(void*)buf, _mm256_loadu_si256((const __m256i*)(const void*)base));
            m &= ~0x00FFu;
        }
        else
        {
            if ((m & 0x000Fu) == 0x000Fu)
            {
                _mm_storeu_si128((__m128i*)(void*)buf, _mm_loadu_si128((const __m128i*)(const void*)base));
                m &= ~0x000Fu;
            }
            if ((m & 0x00F0u) == 0x00F0u)
            {
                _mm_storeu_si128((__m128i*)(void*)(buf + 4), _mm_loadu_si128((const __m128i*)(const void*)(base + 16)));
                m &= ~0x00F0u;
            }
        }
        if ((m & 0xFF00u) == 0xFF00u)
        {
            _mm256_storeu_si256((__m256i*)(void*)(buf + 8), _mm256_loadu_si256((const __m256i*)(const void*)(base + 32)));
            m &= ~0xFF00u;
        }
        else
        {
            if ((m & 0x0F00u) == 0x0F00u)
            {
                _mm_storeu_si128((__m128i*)(void*)(buf + 8), _mm_loadu_si128((const __m128i*)(const void*)(base + 32)));
                m &= ~0x0F00u;
            }
            if ((m & 0xF000u) == 0xF000u)
            {
                _mm_storeu_si128((__m128i*)(void*)(buf + 12), _mm_loadu_si128((const __m128i*)(const void*)(base + 48)));
                m &= ~0xF000u;
            }
        }
        while (m != 0u)
        {
            const uint32_t i = _tzcnt_u32(m);
            buf[i] = *(const BusterIsaU32*)(const void*)(base + (size_t)i * 4u);
            m &= m - 1u;
        }
        result = buster_isa_mm512_loadu_si512(buf);
    }
    return result;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_load_epi32(__mmask16 k, const void* mem)
{
    return buster_isa_mm512_maskz_loadu_epi32(k, mem);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_loadu_epi32(__m512i src, __mmask16 k, const void* mem)
{
    const __m512i loaded = buster_isa_mm512_maskz_loadu_epi32(k, mem);
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(src), buster_isa_lo256(loaded), (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(src), buster_isa_hi256(loaded), (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE void buster_isa_mm512_mask_storeu_epi32(void* mem, __mmask16 k, __m512i a)
{
    if (k == (__mmask16)0xFFFFu)
    {
        buster_isa_mm512_storeu_si512(mem, a);
    }
    else if (k != (__mmask16)0u)
    {
        uint8_t* const base = (uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        if ((m & 0x00FFu) == 0x00FFu)
        {
            _mm256_storeu_si256((__m256i*)(void*)base, buster_isa_lo256(a));
            m &= ~0x00FFu;
        }
        else
        {
            if ((m & 0x000Fu) == 0x000Fu)
            {
                _mm_storeu_si128((__m128i*)(void*)base, _mm256_castsi256_si128(buster_isa_lo256(a)));
                m &= ~0x000Fu;
            }
            if ((m & 0x00F0u) == 0x00F0u)
            {
                _mm_storeu_si128((__m128i*)(void*)(base + 16), _mm256_extracti128_si256(buster_isa_lo256(a), 1));
                m &= ~0x00F0u;
            }
        }
        if ((m & 0xFF00u) == 0xFF00u)
        {
            _mm256_storeu_si256((__m256i*)(void*)(base + 32), buster_isa_hi256(a));
            m &= ~0xFF00u;
        }
        else
        {
            if ((m & 0x0F00u) == 0x0F00u)
            {
                _mm_storeu_si128((__m128i*)(void*)(base + 32), _mm256_castsi256_si128(buster_isa_hi256(a)));
                m &= ~0x0F00u;
            }
            if ((m & 0xF000u) == 0xF000u)
            {
                _mm_storeu_si128((__m128i*)(void*)(base + 48), _mm256_extracti128_si256(buster_isa_hi256(a), 1));
                m &= ~0xF000u;
            }
        }
        if (m != 0u)
        {
            uint32_t buf[16];
            buster_isa_mm512_storeu_si512(buf, a);
            while (m != 0u)
            {
                const uint32_t i = _tzcnt_u32(m);
                *(BusterIsaU32*)(void*)(base + (size_t)i * 4u) = buf[i];
                m &= m - 1u;
            }
        }
    }
}

BUSTER_ISA_INLINE void buster_isa_mm512_mask_store_epi32(void* mem, __mmask16 k, __m512i a)
{
    buster_isa_mm512_mask_storeu_epi32(mem, k, a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_loadu_epi64(__mmask8 k, const void* mem)
{
    __m512i result = buster_isa_mm512_setzero_si512();
    if (k == (__mmask8)0xFFu)
    {
        result = buster_isa_mm512_loadu_si512(mem);
    }
    else if (k != (__mmask8)0u)
    {
        const uint8_t* const base = (const uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        uint64_t buf[8] = { 0 };
        if ((m & 0x0Fu) == 0x0Fu)
        {
            _mm256_storeu_si256((__m256i*)(void*)buf, _mm256_loadu_si256((const __m256i*)(const void*)base));
            m &= ~0x0Fu;
        }
        if ((m & 0xF0u) == 0xF0u)
        {
            _mm256_storeu_si256((__m256i*)(void*)(buf + 4), _mm256_loadu_si256((const __m256i*)(const void*)(base + 32)));
            m &= ~0xF0u;
        }
        while (m != 0u)
        {
            const uint32_t i = _tzcnt_u32(m);
            buf[i] = *(const BusterIsaU64*)(const void*)(base + (size_t)i * 8u);
            m &= m - 1u;
        }
        result = buster_isa_mm512_loadu_si512(buf);
    }
    return result;
}

BUSTER_ISA_INLINE void buster_isa_mm512_mask_storeu_epi64(void* mem, __mmask8 k, __m512i a)
{
    if (k == (__mmask8)0xFFu)
    {
        buster_isa_mm512_storeu_si512(mem, a);
    }
    else if (k != (__mmask8)0u)
    {
        uint8_t* const base = (uint8_t*)mem;
        uint32_t m = (uint32_t)k;
        if ((m & 0x0Fu) == 0x0Fu)
        {
            _mm256_storeu_si256((__m256i*)(void*)base, buster_isa_lo256(a));
            m &= ~0x0Fu;
        }
        if ((m & 0xF0u) == 0xF0u)
        {
            _mm256_storeu_si256((__m256i*)(void*)(base + 32), buster_isa_hi256(a));
            m &= ~0xF0u;
        }
        if (m != 0u)
        {
            uint64_t buf[8];
            buster_isa_mm512_storeu_si512(buf, a);
            while (m != 0u)
            {
                const uint32_t i = _tzcnt_u32(m);
                *(BusterIsaU64*)(void*)(base + (size_t)i * 8u) = buf[i];
                m &= m - 1u;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Bitwise, arithmetic, saturating, min/max, multiplies, popcnt, AES, ternlog
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_and_si512(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_and_si256(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_and_si256(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_and_epi32(__mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi32((__mmask8)k, _mm256_and_si256(buster_isa_lo256(a), buster_isa_lo256(b))),
        buster_isa_maskz256_epi32((__mmask8)(k >> 8), _mm256_and_si256(buster_isa_hi256(a), buster_isa_hi256(b))));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_andnot_si512(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_andnot_si256(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_andnot_si256(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_or_si512(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_or_si256(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_or_si256(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_or_epi32(__m512i src, __mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(src), _mm256_or_si256(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(src), _mm256_or_si256(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_or_epi64(__m512i src, __mmask8 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi64(buster_isa_lo256(src), _mm256_or_si256(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask8)(k & 0x0Fu)),
        buster_isa_blend256_epi64(buster_isa_hi256(src), _mm256_or_si256(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask8)((k >> 4) & 0x0Fu)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_or_epi64(__mmask8 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi64((__mmask8)(k & 0x0Fu), _mm256_or_si256(buster_isa_lo256(a), buster_isa_lo256(b))),
        buster_isa_maskz256_epi64((__mmask8)((k >> 4) & 0x0Fu), _mm256_or_si256(buster_isa_hi256(a), buster_isa_hi256(b))));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_xor_si512(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_xor_si256(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_xor_si256(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m256i buster_isa_ternlog256(__m256i a, __m256i b, __m256i c, int imm8)
{
    const __m256i ones = _mm256_set1_epi32(-1);
    const __m256i na = _mm256_xor_si256(a, ones);
    const __m256i nb = _mm256_xor_si256(b, ones);
    const __m256i nc = _mm256_xor_si256(c, ones);
    __m256i r = _mm256_setzero_si256();
    if ((imm8 & 0x01) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(na, nb), nc));
    }
    if ((imm8 & 0x02) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(na, nb), c));
    }
    if ((imm8 & 0x04) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(na, b), nc));
    }
    if ((imm8 & 0x08) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(na, b), c));
    }
    if ((imm8 & 0x10) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(a, nb), nc));
    }
    if ((imm8 & 0x20) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(a, nb), c));
    }
    if ((imm8 & 0x40) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(a, b), nc));
    }
    if ((imm8 & 0x80) != 0)
    {
        r = _mm256_or_si256(r, _mm256_and_si256(_mm256_and_si256(a, b), c));
    }
    return r;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_ternarylogic_epi32(__m512i a, __m512i b, __m512i c, int imm8)
{
    return buster_isa_join256(
        buster_isa_ternlog256(buster_isa_lo256(a), buster_isa_lo256(b), buster_isa_lo256(c), imm8),
        buster_isa_ternlog256(buster_isa_hi256(a), buster_isa_hi256(b), buster_isa_hi256(c), imm8));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_ternarylogic_epi64(__m512i a, __m512i b, __m512i c, int imm8)
{
    return buster_isa_mm512_ternarylogic_epi32(a, b, c, imm8);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_add_epi8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_add_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_add_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_add_epi8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(src), _mm256_add_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(src), _mm256_add_epi8(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_add_epi8(__mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi8((__mmask32)k, _mm256_add_epi8(buster_isa_lo256(a), buster_isa_lo256(b))),
        buster_isa_maskz256_epi8((__mmask32)(k >> 32), _mm256_add_epi8(buster_isa_hi256(a), buster_isa_hi256(b))));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_mask_add_epi8(__m256i src, __mmask32 k, __m256i a, __m256i b)
{
    return buster_isa_blend256_epi8(src, _mm256_add_epi8(a, b), k);
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_mask_add_epi8(__m128i src, __mmask16 k, __m128i a, __m128i b)
{
    return _mm_blendv_epi8(src, _mm_add_epi8(a, b), buster_isa_mask16_to_epi8(k));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_add_epi16(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_add_epi16(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_add_epi16(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_add_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_add_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_add_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_add_epi32(__m512i src, __mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(src), _mm256_add_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(src), _mm256_add_epi32(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_add_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_add_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_add_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_sub_epi8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_sub_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_sub_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_sub_epi8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(src), _mm256_sub_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(src), _mm256_sub_epi8(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_mask_sub_epi8(__m128i src, __mmask16 k, __m128i a, __m128i b)
{
    return _mm_blendv_epi8(src, _mm_sub_epi8(a, b), buster_isa_mask16_to_epi8(k));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_subs_epi8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_subs_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_subs_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_subs_epu8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_subs_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_subs_epu8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_subs_epu8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(src), _mm256_subs_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(src), _mm256_subs_epu8(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_mask_subs_epu8(__m128i src, __mmask16 k, __m128i a, __m128i b)
{
    return _mm_blendv_epi8(src, _mm_subs_epu8(a, b), buster_isa_mask16_to_epi8(k));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_sub_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_sub_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_sub_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_sub_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_sub_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_sub_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_max_epu8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_max_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_max_epu8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_max_epu8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(src), _mm256_max_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(src), _mm256_max_epu8(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_min_epu8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_min_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_min_epu8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_min_epu8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(src), _mm256_min_epu8(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(src), _mm256_min_epu8(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_max_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_max_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_max_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_max_epu32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_max_epu32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_max_epu32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_max_epu32(__m512i src, __mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(src), _mm256_max_epu32(buster_isa_lo256(a), buster_isa_lo256(b)), (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(src), _mm256_max_epu32(buster_isa_hi256(a), buster_isa_hi256(b)), (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_min_epu32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_min_epu32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_min_epu32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_madd_epi16(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_madd_epi16(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_madd_epi16(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maddubs_epi16(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_maddubs_epi16(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_maddubs_epi16(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mullo_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_mullo_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_mullo_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_mullo_epi64(__m128i a, __m128i b)
{
    const __m128i a_hi = _mm_srli_epi64(a, 32);
    const __m128i b_hi = _mm_srli_epi64(b, 32);
    const __m128i lo_lo = _mm_mul_epu32(a, b);
    const __m128i cross = _mm_slli_epi64(_mm_add_epi64(_mm_mul_epu32(a, b_hi), _mm_mul_epu32(a_hi, b)), 32);
    return _mm_add_epi64(lo_lo, cross);
}

BUSTER_ISA_INLINE __m256i buster_isa_mullo256_epi64(__m256i a, __m256i b)
{
    const __m256i a_hi = _mm256_srli_epi64(a, 32);
    const __m256i b_hi = _mm256_srli_epi64(b, 32);
    const __m256i lo_lo = _mm256_mul_epu32(a, b);
    const __m256i cross = _mm256_slli_epi64(_mm256_add_epi64(_mm256_mul_epu32(a, b_hi), _mm256_mul_epu32(a_hi, b)), 32);
    return _mm256_add_epi64(lo_lo, cross);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mullo_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(buster_isa_mullo256_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), buster_isa_mullo256_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m256i buster_isa_popcnt256_epi8(__m256i a)
{
    const __m256i lut = _mm256_setr_epi8(
        0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4,
        0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4);
    const __m256i low = _mm256_set1_epi8(0x0F);
    const __m256i lo = _mm256_shuffle_epi8(lut, _mm256_and_si256(a, low));
    const __m256i hi = _mm256_shuffle_epi8(lut, _mm256_and_si256(_mm256_srli_epi16(a, 4), low));
    return _mm256_add_epi8(lo, hi);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_popcnt_epi8(__m512i a)
{
    return buster_isa_join256(buster_isa_popcnt256_epi8(buster_isa_lo256(a)), buster_isa_popcnt256_epi8(buster_isa_hi256(a)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_popcnt_epi16(__m512i a)
{
    const BusterIsaV64u8 bytes = (BusterIsaV64u8)buster_isa_mm512_popcnt_epi8(a);
    const BusterIsaV64u8 low = (BusterIsaV64u8)((BusterIsaV32u16)bytes << 8);
    return (__m512i)((BusterIsaV32u16)(bytes + low) >> 8);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_popcnt_epi64(__m512i a)
{
    const BusterIsaV8u64 v = (BusterIsaV8u64)a;
    const BusterIsaV8u64 r = {
        (uint64_t)_mm_popcnt_u64(v[0]),
        (uint64_t)_mm_popcnt_u64(v[1]),
        (uint64_t)_mm_popcnt_u64(v[2]),
        (uint64_t)_mm_popcnt_u64(v[3]),
        (uint64_t)_mm_popcnt_u64(v[4]),
        (uint64_t)_mm_popcnt_u64(v[5]),
        (uint64_t)_mm_popcnt_u64(v[6]),
        (uint64_t)_mm_popcnt_u64(v[7]),
    };
    return (__m512i)r;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_aesenc_epi128(__m512i a, __m512i key)
{
    const __m256i alo = buster_isa_lo256(a);
    const __m256i ahi = buster_isa_hi256(a);
    const __m256i klo = buster_isa_lo256(key);
    const __m256i khi = buster_isa_hi256(key);
    const __m128i r0 = _mm_aesenc_si128(_mm256_castsi256_si128(alo), _mm256_castsi256_si128(klo));
    const __m128i r1 = _mm_aesenc_si128(_mm256_extracti128_si256(alo, 1), _mm256_extracti128_si256(klo, 1));
    const __m128i r2 = _mm_aesenc_si128(_mm256_castsi256_si128(ahi), _mm256_castsi256_si128(khi));
    const __m128i r3 = _mm_aesenc_si128(_mm256_extracti128_si256(ahi, 1), _mm256_extracti128_si256(khi, 1));
    return buster_isa_join128(r0, r1, r2, r3);
}

// ---------------------------------------------------------------------------
// Shifts and rotates (Intel exact past-width semantics)
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_slli_epi16(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_sll_epi16(buster_isa_lo256(a), cnt), _mm256_sll_epi16(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_slli_epi32(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_sll_epi32(buster_isa_lo256(a), cnt), _mm256_sll_epi32(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_slli_epi64(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_sll_epi64(buster_isa_lo256(a), cnt), _mm256_sll_epi64(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srli_epi16(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_srl_epi16(buster_isa_lo256(a), cnt), _mm256_srl_epi16(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srli_epi32(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_srl_epi32(buster_isa_lo256(a), cnt), _mm256_srl_epi32(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srli_epi64(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_srl_epi64(buster_isa_lo256(a), cnt), _mm256_srl_epi64(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srai_epi32(__m512i a, unsigned int imm)
{
    const __m128i cnt = _mm_cvtsi64_si128((long long)(uint64_t)imm);
    return buster_isa_join256(_mm256_sra_epi32(buster_isa_lo256(a), cnt), _mm256_sra_epi32(buster_isa_hi256(a), cnt));
}

BUSTER_ISA_INLINE uint64_t buster_isa_sra64_lane(uint64_t u, uint64_t count)
{
    const uint64_t sign = UINT64_C(0) - (u >> 63);
    const uint64_t c = count > UINT64_C(63) ? UINT64_C(63) : count;
    const uint64_t fill = sign & ~(UINT64_MAX >> c);
    return (u >> c) | fill;
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_sra_epi64(__m128i a, __m128i count)
{
    const uint64_t c = (uint64_t)_mm_cvtsi128_si64(count);
    const BusterIsaV2u64 v = (BusterIsaV2u64)a;
    const BusterIsaV2u64 r = { buster_isa_sra64_lane(v[0], c), buster_isa_sra64_lane(v[1], c) };
    return (__m128i)r;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srai_epi64(__m512i a, unsigned int imm)
{
    const uint64_t c = (uint64_t)imm;
    const BusterIsaV8u64 v = (BusterIsaV8u64)a;
    const BusterIsaV8u64 r = {
        buster_isa_sra64_lane(v[0], c),
        buster_isa_sra64_lane(v[1], c),
        buster_isa_sra64_lane(v[2], c),
        buster_isa_sra64_lane(v[3], c),
        buster_isa_sra64_lane(v[4], c),
        buster_isa_sra64_lane(v[5], c),
        buster_isa_sra64_lane(v[6], c),
        buster_isa_sra64_lane(v[7], c),
    };
    return (__m512i)r;
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_srai_epi64(__mmask8 k, __m512i a, unsigned int imm)
{
    const __m512i shifted = buster_isa_mm512_srai_epi64(a, imm);
    return buster_isa_join256(
        buster_isa_maskz256_epi64((__mmask8)(k & 0x0Fu), buster_isa_lo256(shifted)),
        buster_isa_maskz256_epi64((__mmask8)((k >> 4) & 0x0Fu), buster_isa_hi256(shifted)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_sllv_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_sllv_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_sllv_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_sllv_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_sllv_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_sllv_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_sllv_epi64(__mmask8 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi64((__mmask8)(k & 0x0Fu), _mm256_sllv_epi64(buster_isa_lo256(a), buster_isa_lo256(b))),
        buster_isa_maskz256_epi64((__mmask8)((k >> 4) & 0x0Fu), _mm256_sllv_epi64(buster_isa_hi256(a), buster_isa_hi256(b))));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srlv_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_srlv_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_srlv_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srlv_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_srlv_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_srlv_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_srav_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_srav_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_srav_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m256i buster_isa_rolv256_epi32(__m256i a, __m256i b)
{
    const __m256i s = _mm256_and_si256(b, _mm256_set1_epi32(31));
    const __m256i rs = _mm256_sub_epi32(_mm256_set1_epi32(32), s);
    return _mm256_or_si256(_mm256_sllv_epi32(a, s), _mm256_srlv_epi32(a, rs));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_rolv_epi32(__m512i a, __m512i b)
{
    return buster_isa_join256(buster_isa_rolv256_epi32(buster_isa_lo256(a), buster_isa_lo256(b)), buster_isa_rolv256_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_rol_epi32(__m512i a, int imm)
{
    const unsigned int s = (unsigned int)imm & 31u;
    __m512i result = a;
    if (s != 0u)
    {
        const __m128i ls = _mm_cvtsi32_si128((int)s);
        const __m128i rs = _mm_cvtsi32_si128((int)(32u - s));
        const __m256i lo = buster_isa_lo256(a);
        const __m256i hi = buster_isa_hi256(a);
        result = buster_isa_join256(
            _mm256_or_si256(_mm256_sll_epi32(lo, ls), _mm256_srl_epi32(lo, rs)),
            _mm256_or_si256(_mm256_sll_epi32(hi, ls), _mm256_srl_epi32(hi, rs)));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Blends, masked moves, movemask and movm
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_blend_epi8(__mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi8(buster_isa_lo256(a), buster_isa_lo256(b), (__mmask32)k),
        buster_isa_blend256_epi8(buster_isa_hi256(a), buster_isa_hi256(b), (__mmask32)(k >> 32)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_blend_epi32(__mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi32(buster_isa_lo256(a), buster_isa_lo256(b), (__mmask8)k),
        buster_isa_blend256_epi32(buster_isa_hi256(a), buster_isa_hi256(b), (__mmask8)(k >> 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_blend_epi64(__mmask8 k, __m512i a, __m512i b)
{
    return buster_isa_join256(
        buster_isa_blend256_epi64(buster_isa_lo256(a), buster_isa_lo256(b), (__mmask8)(k & 0x0Fu)),
        buster_isa_blend256_epi64(buster_isa_hi256(a), buster_isa_hi256(b), (__mmask8)((k >> 4) & 0x0Fu)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_mov_epi8(__m512i src, __mmask64 k, __m512i a)
{
    return buster_isa_mm512_mask_blend_epi8(k, src, a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_mov_epi8(__mmask64 k, __m512i a)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi8((__mmask32)k, buster_isa_lo256(a)),
        buster_isa_maskz256_epi8((__mmask32)(k >> 32), buster_isa_hi256(a)));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_mask_mov_epi8(__m128i src, __mmask16 k, __m128i a)
{
    return _mm_blendv_epi8(src, a, buster_isa_mask16_to_epi8(k));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_maskz_mov_epi8(__mmask16 k, __m128i a)
{
    return _mm_and_si128(a, buster_isa_mask16_to_epi8(k));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_mov_epi32(__m512i src, __mmask16 k, __m512i a)
{
    return buster_isa_mm512_mask_blend_epi32(k, src, a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_mov_epi32(__mmask16 k, __m512i a)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi32((__mmask8)k, buster_isa_lo256(a)),
        buster_isa_maskz256_epi32((__mmask8)(k >> 8), buster_isa_hi256(a)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_mov_epi64(__m512i src, __mmask8 k, __m512i a)
{
    return buster_isa_mm512_mask_blend_epi64(k, src, a);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_mov_epi64(__mmask8 k, __m512i a)
{
    return buster_isa_join256(
        buster_isa_maskz256_epi64((__mmask8)(k & 0x0Fu), buster_isa_lo256(a)),
        buster_isa_maskz256_epi64((__mmask8)((k >> 4) & 0x0Fu), buster_isa_hi256(a)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_movepi8_mask(__m128i a)
{
    return (__mmask16)(uint32_t)_mm_movemask_epi8(a);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_movepi8_mask(__m512i a)
{
    const uint64_t lo = (uint64_t)(uint32_t)_mm256_movemask_epi8(buster_isa_lo256(a));
    const uint64_t hi = (uint64_t)(uint32_t)_mm256_movemask_epi8(buster_isa_hi256(a));
    return (__mmask64)(lo | (hi << 32));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_movepi32_mask(__m512i a)
{
    const uint32_t lo = buster_isa_movemask256_epi32(buster_isa_lo256(a));
    const uint32_t hi = buster_isa_movemask256_epi32(buster_isa_hi256(a));
    return (__mmask16)(lo | (hi << 8));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_movm_epi8(__mmask64 k)
{
    return buster_isa_join256(buster_isa_mask32_to_epi8((__mmask32)k), buster_isa_mask32_to_epi8((__mmask32)(k >> 32)));
}

// ---------------------------------------------------------------------------
// Comparisons and bit tests returning masks
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_cmpeq_epi8_mask(__m128i a, __m128i b)
{
    return (__mmask16)(uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(a, b));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_mask_cmpeq_epi8_mask(__mmask16 k, __m128i a, __m128i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(a, b)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_cmplt_epu8_mask(__m128i a, __m128i b)
{
    const __m128i s = _mm_set1_epi8((char)0x80);
    return (__mmask16)(uint32_t)_mm_movemask_epi8(_mm_cmpgt_epi8(_mm_xor_si128(b, s), _mm_xor_si128(a, s)));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm_cmpeq_epi32_mask(__m128i a, __m128i b)
{
    return (__mmask8)(uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(a, b)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_test_epi8_mask(__m128i a, __m128i b)
{
    const __m128i z = _mm_cmpeq_epi8(_mm_and_si128(a, b), _mm_setzero_si128());
    return (__mmask16)((~(uint32_t)_mm_movemask_epi8(z)) & 0xFFFFu);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_mask_test_epi8_mask(__mmask16 k, __m128i a, __m128i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm_test_epi8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_cmpeq_epi8_mask(__m256i a, __m256i b)
{
    return (__mmask32)(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_mask_cmpeq_epi8_mask(__mmask32 k, __m256i a, __m256i b)
{
    return (__mmask32)((uint32_t)k & (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b)));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_cmpneq_epi8_mask(__m256i a, __m256i b)
{
    return (__mmask32)(~(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b)));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_mask_cmpneq_epi8_mask(__mmask32 k, __m256i a, __m256i b)
{
    return (__mmask32)((uint32_t)k & (~(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b))));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_cmplt_epu8_mask(__m256i a, __m256i b)
{
    const __m256i s = _mm256_set1_epi8((char)0x80);
    return (__mmask32)(uint32_t)_mm256_movemask_epi8(_mm256_cmpgt_epi8(_mm256_xor_si256(b, s), _mm256_xor_si256(a, s)));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm256_mask_cmple_epu8_mask(__mmask32 k, __m256i a, __m256i b)
{
    const __m256i s = _mm256_set1_epi8((char)0x80);
    const uint32_t gt = (uint32_t)_mm256_movemask_epi8(_mm256_cmpgt_epi8(_mm256_xor_si256(a, s), _mm256_xor_si256(b, s)));
    return (__mmask32)((uint32_t)k & (~gt));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_cmpeq_epi32_mask(__m256i a, __m256i b)
{
    return (__mmask8)buster_isa_movemask256_epi32(_mm256_cmpeq_epi32(a, b));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_cmpeq_epi64_mask(__m256i a, __m256i b)
{
    return (__mmask8)buster_isa_movemask256_epi64(_mm256_cmpeq_epi64(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpeq_epi8_mask(__m512i a, __m512i b)
{
    const uint64_t lo = (uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint64_t hi = (uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask64)(lo | (hi << 32));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmpeq_epi8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & buster_isa_mm512_cmpeq_epi8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpeq_epu8_mask(__m512i a, __m512i b)
{
    return buster_isa_mm512_cmpeq_epi8_mask(a, b);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpneq_epi8_mask(__m512i a, __m512i b)
{
    return (__mmask64)(~buster_isa_mm512_cmpeq_epi8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmpneq_epi8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & (~buster_isa_mm512_cmpeq_epi8_mask(a, b)));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpneq_epu8_mask(__m512i a, __m512i b)
{
    return buster_isa_mm512_cmpneq_epi8_mask(a, b);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmpneq_epu8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_mm512_mask_cmpneq_epi8_mask(k, a, b);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpgt_epi8_mask(__m512i a, __m512i b)
{
    const uint64_t lo = (uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_cmpgt_epi8(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint64_t hi = (uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_cmpgt_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask64)(lo | (hi << 32));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpgt_epu8_mask(__m512i a, __m512i b)
{
    const __m256i s = _mm256_set1_epi8((char)0x80);
    const uint64_t lo = (uint64_t)(uint32_t)_mm256_movemask_epi8(
        _mm256_cmpgt_epi8(_mm256_xor_si256(buster_isa_lo256(a), s), _mm256_xor_si256(buster_isa_lo256(b), s)));
    const uint64_t hi = (uint64_t)(uint32_t)_mm256_movemask_epi8(
        _mm256_cmpgt_epi8(_mm256_xor_si256(buster_isa_hi256(a), s), _mm256_xor_si256(buster_isa_hi256(b), s)));
    return (__mmask64)(lo | (hi << 32));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmpgt_epu8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & buster_isa_mm512_cmpgt_epu8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmplt_epu8_mask(__m512i a, __m512i b)
{
    return buster_isa_mm512_cmpgt_epu8_mask(b, a);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmplt_epu8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & buster_isa_mm512_cmpgt_epu8_mask(b, a));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmple_epu8_mask(__m512i a, __m512i b)
{
    return (__mmask64)(~buster_isa_mm512_cmpgt_epu8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmple_epu8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & (~buster_isa_mm512_cmpgt_epu8_mask(a, b)));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_cmpge_epu8_mask(__m512i a, __m512i b)
{
    return (__mmask64)(~buster_isa_mm512_cmpgt_epu8_mask(b, a));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_cmpge_epu8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & (~buster_isa_mm512_cmpgt_epu8_mask(b, a)));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm512_cmpneq_epi16_mask(__m512i a, __m512i b)
{
    const uint32_t lo = buster_isa_movemask256_epi16(_mm256_cmpeq_epi16(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint32_t hi = buster_isa_movemask256_epi16(_mm256_cmpeq_epi16(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask32)(~(lo | (hi << 16)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmpeq_epi32_mask(__m512i a, __m512i b)
{
    const uint32_t lo = buster_isa_movemask256_epi32(_mm256_cmpeq_epi32(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint32_t hi = buster_isa_movemask256_epi32(_mm256_cmpeq_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask16)(lo | (hi << 8));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpeq_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpeq_epi32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmpneq_epi32_mask(__m512i a, __m512i b)
{
    return (__mmask16)((~(uint32_t)buster_isa_mm512_cmpeq_epi32_mask(a, b)) & 0xFFFFu);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpneq_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpneq_epi32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpneq_epu32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return buster_isa_mm512_mask_cmpneq_epi32_mask(k, a, b);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmpgt_epi32_mask(__m512i a, __m512i b)
{
    const uint32_t lo = buster_isa_movemask256_epi32(_mm256_cmpgt_epi32(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint32_t hi = buster_isa_movemask256_epi32(_mm256_cmpgt_epi32(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask16)(lo | (hi << 8));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpgt_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpgt_epi32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpge_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (~(uint32_t)buster_isa_mm512_cmpgt_epi32_mask(b, a)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmpgt_epu32_mask(__m512i a, __m512i b)
{
    const __m256i s = _mm256_set1_epi32((int)0x80000000u);
    const uint32_t lo = buster_isa_movemask256_epi32(
        _mm256_cmpgt_epi32(_mm256_xor_si256(buster_isa_lo256(a), s), _mm256_xor_si256(buster_isa_lo256(b), s)));
    const uint32_t hi = buster_isa_movemask256_epi32(
        _mm256_cmpgt_epi32(_mm256_xor_si256(buster_isa_hi256(a), s), _mm256_xor_si256(buster_isa_hi256(b), s)));
    return (__mmask16)(lo | (hi << 8));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpgt_epu32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpgt_epu32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmplt_epu32_mask(__m512i a, __m512i b)
{
    return buster_isa_mm512_cmpgt_epu32_mask(b, a);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmplt_epu32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpgt_epu32_mask(b, a));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmple_epu32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (~(uint32_t)buster_isa_mm512_cmpgt_epu32_mask(a, b)));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_cmpge_epu32_mask(__m512i a, __m512i b)
{
    return (__mmask16)((~(uint32_t)buster_isa_mm512_cmpgt_epu32_mask(b, a)) & 0xFFFFu);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_cmpge_epu32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (~(uint32_t)buster_isa_mm512_cmpgt_epu32_mask(b, a)));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_cmpeq_epi64_mask(__m512i a, __m512i b)
{
    const uint32_t lo = buster_isa_movemask256_epi64(_mm256_cmpeq_epi64(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint32_t hi = buster_isa_movemask256_epi64(_mm256_cmpeq_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask8)(lo | (hi << 4));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_mask_cmpeq_epi64_mask(__mmask8 k, __m512i a, __m512i b)
{
    return (__mmask8)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpeq_epi64_mask(a, b));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_cmpneq_epi64_mask(__m512i a, __m512i b)
{
    return (__mmask8)((~(uint32_t)buster_isa_mm512_cmpeq_epi64_mask(a, b)) & 0xFFu);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_mask_cmpneq_epi64_mask(__mmask8 k, __m512i a, __m512i b)
{
    return (__mmask8)((uint32_t)k & (uint32_t)buster_isa_mm512_cmpneq_epi64_mask(a, b));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_cmpneq_epu64_mask(__m512i a, __m512i b)
{
    return buster_isa_mm512_cmpneq_epi64_mask(a, b);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_mask_cmple_epi64_mask(__mmask8 k, __m512i a, __m512i b)
{
    const uint32_t lo = buster_isa_movemask256_epi64(_mm256_cmpgt_epi64(buster_isa_lo256(a), buster_isa_lo256(b)));
    const uint32_t hi = buster_isa_movemask256_epi64(_mm256_cmpgt_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
    return (__mmask8)((uint32_t)k & (~(lo | (hi << 4))));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_cmpge_epu64_mask(__m512i a, __m512i b)
{
    const __m256i s = _mm256_set1_epi64x((long long)0x8000000000000000ULL);
    const uint32_t lo = buster_isa_movemask256_epi64(
        _mm256_cmpgt_epi64(_mm256_xor_si256(buster_isa_lo256(b), s), _mm256_xor_si256(buster_isa_lo256(a), s)));
    const uint32_t hi = buster_isa_movemask256_epi64(
        _mm256_cmpgt_epi64(_mm256_xor_si256(buster_isa_hi256(b), s), _mm256_xor_si256(buster_isa_hi256(a), s)));
    return (__mmask8)((~(lo | (hi << 4))) & 0xFFu);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_mask_cmplt_epu64_mask(__mmask8 k, __m512i a, __m512i b)
{
    return (__mmask8)((uint32_t)k & (~(uint32_t)buster_isa_mm512_cmpge_epu64_mask(a, b)));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_test_epi8_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpneq_epi8_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_test_epi8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & buster_isa_mm512_test_epi8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_testn_epi8_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpeq_epi8_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask64 buster_isa_mm512_mask_testn_epi8_mask(__mmask64 k, __m512i a, __m512i b)
{
    return (__mmask64)(k & buster_isa_mm512_testn_epi8_mask(a, b));
}

BUSTER_ISA_INLINE __mmask32 buster_isa_mm512_test_epi16_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpneq_epi16_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_test_epi32_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpneq_epi32_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_test_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_test_epi32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_testn_epi32_mask(__m256i a, __m256i b)
{
    return (__mmask8)buster_isa_movemask256_epi32(_mm256_cmpeq_epi32(_mm256_and_si256(a, b), _mm256_setzero_si256()));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_testn_epi32_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpeq_epi32_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_mask_testn_epi32_mask(__mmask16 k, __m512i a, __m512i b)
{
    return (__mmask16)((uint32_t)k & (uint32_t)buster_isa_mm512_testn_epi32_mask(a, b));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_test_epi64_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpneq_epi64_mask(buster_isa_mm512_and_si512(a, b), zero);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm512_testn_epi64_mask(__m512i a, __m512i b)
{
    const __m512i zero = buster_isa_mm512_setzero_si512();
    return buster_isa_mm512_cmpeq_epi64_mask(buster_isa_mm512_and_si512(a, b), zero);
}

// ---------------------------------------------------------------------------
// Conversions (truncating narrows and zero-extending widens)
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m128i buster_isa_mm256_cvtepi16_epi8(__m256i a)
{
    const __m256i shuf = _mm256_setr_epi8(
        0, 2, 4, 6, 8, 10, 12, 14, -1, -1, -1, -1, -1, -1, -1, -1,
        0, 2, 4, 6, 8, 10, 12, 14, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m256i packed = _mm256_shuffle_epi8(a, shuf);
    return _mm_unpacklo_epi64(_mm256_castsi256_si128(packed), _mm256_extracti128_si256(packed, 1));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm512_cvtepi16_epi8(__m512i a)
{
    return _mm256_set_m128i(buster_isa_mm256_cvtepi16_epi8(buster_isa_hi256(a)), buster_isa_mm256_cvtepi16_epi8(buster_isa_lo256(a)));
}

BUSTER_ISA_INLINE __m128i buster_isa_cvtepi32_epi16_256(__m256i a)
{
    const __m256i shuf = _mm256_setr_epi8(
        0, 1, 4, 5, 8, 9, 12, 13, -1, -1, -1, -1, -1, -1, -1, -1,
        0, 1, 4, 5, 8, 9, 12, 13, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m256i packed = _mm256_shuffle_epi8(a, shuf);
    return _mm_unpacklo_epi64(_mm256_castsi256_si128(packed), _mm256_extracti128_si256(packed, 1));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm512_cvtepi32_epi16(__m512i a)
{
    return _mm256_set_m128i(buster_isa_cvtepi32_epi16_256(buster_isa_hi256(a)), buster_isa_cvtepi32_epi16_256(buster_isa_lo256(a)));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm512_cvtepi32_epi8(__m512i a)
{
    const __m256i shuf = _mm256_setr_epi8(
        0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m256i p0 = _mm256_shuffle_epi8(buster_isa_lo256(a), shuf);
    const __m256i p1 = _mm256_shuffle_epi8(buster_isa_hi256(a), shuf);
    const __m128i q0 = _mm_unpacklo_epi32(_mm256_castsi256_si128(p0), _mm256_extracti128_si256(p0, 1));
    const __m128i q1 = _mm_unpacklo_epi32(_mm256_castsi256_si128(p1), _mm256_extracti128_si256(p1, 1));
    return _mm_unpacklo_epi64(q0, q1);
}

BUSTER_ISA_INLINE __m128i buster_isa_mm512_cvtepi64_epi8(__m512i a)
{
    const __m256i shuf = _mm256_setr_epi8(
        0, 8, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        0, 8, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m256i p0 = _mm256_shuffle_epi8(buster_isa_lo256(a), shuf);
    const __m256i p1 = _mm256_shuffle_epi8(buster_isa_hi256(a), shuf);
    const __m128i q0 = _mm_unpacklo_epi16(_mm256_castsi256_si128(p0), _mm256_extracti128_si256(p0, 1));
    const __m128i q1 = _mm_unpacklo_epi16(_mm256_castsi256_si128(p1), _mm256_extracti128_si256(p1, 1));
    return _mm_unpacklo_epi32(q0, q1);
}

BUSTER_ISA_INLINE __m128i buster_isa_cvtepi64_epi32_256(__m256i a)
{
    const __m256i p = _mm256_permutevar8x32_epi32(a, _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6));
    return _mm256_castsi256_si128(p);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm512_cvtepi64_epi32(__m512i a)
{
    return _mm256_set_m128i(buster_isa_cvtepi64_epi32_256(buster_isa_hi256(a)), buster_isa_cvtepi64_epi32_256(buster_isa_lo256(a)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu8_epi16(__m256i a)
{
    return buster_isa_join256(_mm256_cvtepu8_epi16(_mm256_castsi256_si128(a)), _mm256_cvtepu8_epi16(_mm256_extracti128_si256(a, 1)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu8_epi32(__m128i a)
{
    return buster_isa_join256(_mm256_cvtepu8_epi32(a), _mm256_cvtepu8_epi32(_mm_srli_si128(a, 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_cvtepu8_epi32(__mmask16 k, __m128i a)
{
    return buster_isa_mm512_maskz_mov_epi32(k, buster_isa_mm512_cvtepu8_epi32(a));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu8_epi64(__m128i a)
{
    return buster_isa_join256(_mm256_cvtepu8_epi64(a), _mm256_cvtepu8_epi64(_mm_srli_si128(a, 4)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu16_epi32(__m256i a)
{
    return buster_isa_join256(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(a)), _mm256_cvtepu16_epi32(_mm256_extracti128_si256(a, 1)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu16_epi64(__m128i a)
{
    return buster_isa_join256(_mm256_cvtepu16_epi64(a), _mm256_cvtepu16_epi64(_mm_srli_si128(a, 8)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_cvtepu32_epi64(__m256i a)
{
    return buster_isa_join256(_mm256_cvtepu32_epi64(_mm256_castsi256_si128(a)), _mm256_cvtepu32_epi64(_mm256_extracti128_si256(a, 1)));
}

// ---------------------------------------------------------------------------
// Shuffles, unpacks, alignr and cross-lane permutes (AVX2 branch-free)
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_shuffle_epi8(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_shuffle_epi8(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_shuffle_epi8(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_shuffle_epi8(__m512i src, __mmask64 k, __m512i a, __m512i b)
{
    return buster_isa_mm512_mask_blend_epi8(k, src, buster_isa_mm512_shuffle_epi8(a, b));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_unpacklo_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_unpacklo_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_unpacklo_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_unpackhi_epi64(__m512i a, __m512i b)
{
    return buster_isa_join256(_mm256_unpackhi_epi64(buster_isa_lo256(a), buster_isa_lo256(b)), _mm256_unpackhi_epi64(buster_isa_hi256(a), buster_isa_hi256(b)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_shuffle_i32x4(__m512i a, __m512i b, int imm)
{
    const unsigned int m = (unsigned int)imm;
    const __m128i q0 = buster_isa_lane128(a, m & 3u);
    const __m128i q1 = buster_isa_lane128(a, (m >> 2) & 3u);
    const __m128i q2 = buster_isa_lane128(b, (m >> 4) & 3u);
    const __m128i q3 = buster_isa_lane128(b, (m >> 6) & 3u);
    return buster_isa_join128(q0, q1, q2, q3);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_shuffle_i64x2(__m512i a, __m512i b, int imm)
{
    return buster_isa_mm512_shuffle_i32x4(a, b, imm);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_alignr_epi32(__m512i a, __m512i b, int imm)
{
    const unsigned int s = (unsigned int)imm & 15u;
    const BusterIsaV16u32 va = (BusterIsaV16u32)a;
    const BusterIsaV16u32 vb = (BusterIsaV16u32)b;
    uint32_t cat[32];
    for (unsigned int i = 0u; i < 16u; i += 1u)
    {
        cat[i] = vb[i];
        cat[i + 16u] = va[i];
    }
    return buster_isa_mm512_loadu_si512(cat + s);
}

// 32-byte lookup across four 128-bit lanes (q0..q3) indexed by low 6 bits of idx; high 2 bits ignored.
BUSTER_ISA_INLINE __m256i buster_isa_perm_bytes_from4(__m256i q0, __m256i q1, __m256i q2, __m256i q3, __m256i idx)
{
    const __m256i sub = _mm256_and_si256(idx, _mm256_set1_epi8(0x0F));
    const __m256i s4 = _mm256_slli_epi16(idx, 3);
    const __m256i s5 = _mm256_slli_epi16(idx, 2);
    const __m256i r01 = _mm256_blendv_epi8(_mm256_shuffle_epi8(q0, sub), _mm256_shuffle_epi8(q1, sub), s4);
    const __m256i r23 = _mm256_blendv_epi8(_mm256_shuffle_epi8(q2, sub), _mm256_shuffle_epi8(q3, sub), s4);
    return _mm256_blendv_epi8(r01, r23, s5);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutexvar_epi8(__m512i idx, __m512i a)
{
    const __m256i alo = buster_isa_lo256(a);
    const __m256i ahi = buster_isa_hi256(a);
    const __m128i l0 = _mm256_castsi256_si128(alo);
    const __m128i l1 = _mm256_extracti128_si256(alo, 1);
    const __m128i l2 = _mm256_castsi256_si128(ahi);
    const __m128i l3 = _mm256_extracti128_si256(ahi, 1);
    const __m256i q0 = _mm256_set_m128i(l0, l0);
    const __m256i q1 = _mm256_set_m128i(l1, l1);
    const __m256i q2 = _mm256_set_m128i(l2, l2);
    const __m256i q3 = _mm256_set_m128i(l3, l3);
    const __m256i rlo = buster_isa_perm_bytes_from4(q0, q1, q2, q3, buster_isa_lo256(idx));
    const __m256i rhi = buster_isa_perm_bytes_from4(q0, q1, q2, q3, buster_isa_hi256(idx));
    return buster_isa_join256(rlo, rhi);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_permutexvar_epi8(__m512i src, __mmask64 k, __m512i idx, __m512i a)
{
    return buster_isa_mm512_mask_blend_epi8(k, src, buster_isa_mm512_permutexvar_epi8(idx, a));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_permutexvar_epi8(__mmask64 k, __m512i idx, __m512i a)
{
    return buster_isa_mm512_maskz_mov_epi8(k, buster_isa_mm512_permutexvar_epi8(idx, a));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutex2var_epi8(__m512i a, __m512i idx, __m512i b)
{
    const __m512i va = buster_isa_mm512_permutexvar_epi8(idx, a);
    const __m512i vb = buster_isa_mm512_permutexvar_epi8(idx, b);
    const __m256i s6_lo = _mm256_slli_epi16(buster_isa_lo256(idx), 1);
    const __m256i s6_hi = _mm256_slli_epi16(buster_isa_hi256(idx), 1);
    return buster_isa_join256(
        _mm256_blendv_epi8(buster_isa_lo256(va), buster_isa_lo256(vb), s6_lo),
        _mm256_blendv_epi8(buster_isa_hi256(va), buster_isa_hi256(vb), s6_hi));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_permutex2var_epi8(__mmask64 k, __m512i a, __m512i idx, __m512i b)
{
    return buster_isa_mm512_maskz_mov_epi8(k, buster_isa_mm512_permutex2var_epi8(a, idx, b));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_maskz_permutex2var_epi8(__mmask32 k, __m256i a, __m256i idx, __m256i b)
{
    const __m128i l0 = _mm256_castsi256_si128(a);
    const __m128i l1 = _mm256_extracti128_si256(a, 1);
    const __m128i l2 = _mm256_castsi256_si128(b);
    const __m128i l3 = _mm256_extracti128_si256(b, 1);
    const __m256i res = buster_isa_perm_bytes_from4(_mm256_set_m128i(l0, l0), _mm256_set_m128i(l1, l1), _mm256_set_m128i(l2, l2), _mm256_set_m128i(l3, l3), idx);
    return buster_isa_maskz256_epi8(k, res);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_permutexvar_epi16(__m256i idx, __m256i a)
{
    const __m128i l0 = _mm256_castsi256_si128(a);
    const __m128i l1 = _mm256_extracti128_si256(a, 1);
    const __m256i q0 = _mm256_set_m128i(l0, l0);
    const __m256i q1 = _mm256_set_m128i(l1, l1);
    const __m256i sub = _mm256_slli_epi16(_mm256_and_si256(idx, _mm256_set1_epi16(7)), 1);
    const __m256i bshuf = _mm256_or_si256(_mm256_or_si256(sub, _mm256_slli_epi16(sub, 8)), _mm256_set1_epi16(0x0100));
    const __m256i sel = _mm256_srai_epi16(_mm256_slli_epi16(idx, 12), 15);
    return _mm256_blendv_epi8(_mm256_shuffle_epi8(q0, bshuf), _mm256_shuffle_epi8(q1, bshuf), sel);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutexvar_epi16(__m512i idx, __m512i a)
{
    const BusterIsaV32u16 first = ((BusterIsaV32u16)idx & 31u) << 1;
    return buster_isa_mm512_permutexvar_epi8((__m512i)(first | (first << 8) | 0x0100u), a);
}

BUSTER_ISA_INLINE __m256i buster_isa_perm32_half(__m256i a_lo, __m256i a_hi, __m256i idx)
{
    const __m256i r0 = _mm256_permutevar8x32_epi32(a_lo, idx);
    const __m256i r1 = _mm256_permutevar8x32_epi32(a_hi, idx);
    const __m256i sel = _mm256_slli_epi32(idx, 28);
    return _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(r0), _mm256_castsi256_ps(r1), _mm256_castsi256_ps(sel)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutexvar_epi32(__m512i idx, __m512i a)
{
    const __m256i alo = buster_isa_lo256(a);
    const __m256i ahi = buster_isa_hi256(a);
    return buster_isa_join256(
        buster_isa_perm32_half(alo, ahi, buster_isa_lo256(idx)),
        buster_isa_perm32_half(alo, ahi, buster_isa_hi256(idx)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_permutexvar_epi32(__m512i src, __mmask16 k, __m512i idx, __m512i a)
{
    return buster_isa_mm512_mask_blend_epi32(k, src, buster_isa_mm512_permutexvar_epi32(idx, a));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutex2var_epi32(__m512i a, __m512i idx, __m512i b)
{
    const __m512i va = buster_isa_mm512_permutexvar_epi32(idx, a);
    const __m512i vb = buster_isa_mm512_permutexvar_epi32(idx, b);
    const __m256i s4_lo = _mm256_slli_epi32(buster_isa_lo256(idx), 27);
    const __m256i s4_hi = _mm256_slli_epi32(buster_isa_hi256(idx), 27);
    return buster_isa_join256(
        _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(buster_isa_lo256(va)), _mm256_castsi256_ps(buster_isa_lo256(vb)), _mm256_castsi256_ps(s4_lo))),
        _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(buster_isa_hi256(va)), _mm256_castsi256_ps(buster_isa_hi256(vb)), _mm256_castsi256_ps(s4_hi))));
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_permutex2var_epi32(__m128i a, __m128i idx, __m128i b)
{
    const __m256i ab = _mm256_set_m128i(b, a);
    return _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(ab, _mm256_castsi128_si256(idx)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutex2var_epi64(__m512i a, __m512i idx, __m512i b)
{
    const BusterIsaV8u64 va = (BusterIsaV8u64)a;
    const BusterIsaV8u64 vb = (BusterIsaV8u64)b;
    const BusterIsaV8u64 vi = (BusterIsaV8u64)idx;
    uint64_t tbl[16];
    for (unsigned int i = 0u; i < 8u; i += 1u)
    {
        tbl[i] = va[i];
        tbl[i + 8u] = vb[i];
    }
    const BusterIsaV8u64 r = {
        tbl[vi[0] & 15u],
        tbl[vi[1] & 15u],
        tbl[vi[2] & 15u],
        tbl[vi[3] & 15u],
        tbl[vi[4] & 15u],
        tbl[vi[5] & 15u],
        tbl[vi[6] & 15u],
        tbl[vi[7] & 15u],
    };
    return (__m512i)r;
}

// ---------------------------------------------------------------------------
// Compress and expand (BMI2 pdep/pext + AVX2 permute)
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_compress_epi8(__mmask64 k, __m512i a)
{
    uint8_t out[72] = { 0 };
    const BusterIsaV8u64 q = (BusterIsaV8u64)a;
    uint32_t off = 0u;
    for (unsigned int c = 0u; c < 8u; c += 1u)
    {
        const uint32_t m8 = (uint32_t)((k >> (c * 8u)) & 0xFFu);
        const uint64_t bmask = _pdep_u64((uint64_t)m8, UINT64_C(0x0101010101010101)) * UINT64_C(0xFF);
        const uint32_t cnt = (uint32_t)_mm_popcnt_u32(m8);
        const uint64_t keep = _bzhi_u64(~UINT64_C(0), cnt * 8u);
        const uint64_t shuf = (_pext_u64(UINT64_C(0x0706050403020100), bmask) & keep) | (~keep);
        const __m128i packed = _mm_shuffle_epi8(_mm_cvtsi64_si128((long long)q[c]), _mm_cvtsi64_si128((long long)shuf));
        _mm_storel_epi64((__m128i*)(out + off), packed);
        off += cnt;
    }
    return buster_isa_mm512_loadu_si512(out);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_compress_epi32(__mmask16 k, __m512i a)
{
    uint32_t out[24] = { 0 };
    const uint32_t m0 = (uint32_t)(k & 0xFFu);
    const uint32_t m1 = (uint32_t)((k >> 8) & 0xFFu);
    const uint64_t bm0 = _pdep_u64((uint64_t)m0, UINT64_C(0x0101010101010101)) * UINT64_C(0xFF);
    const uint64_t bm1 = _pdep_u64((uint64_t)m1, UINT64_C(0x0101010101010101)) * UINT64_C(0xFF);
    const uint64_t sh0 = _pext_u64(UINT64_C(0x0706050403020100), bm0);
    const uint64_t sh1 = _pext_u64(UINT64_C(0x0706050403020100), bm1);
    const __m256i p0 = _mm256_permutevar8x32_epi32(buster_isa_lo256(a), _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)sh0)));
    const __m256i p1 = _mm256_permutevar8x32_epi32(buster_isa_hi256(a), _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)sh1)));
    const uint32_t c0 = (uint32_t)_mm_popcnt_u32(m0);
    const uint32_t c1 = (uint32_t)_mm_popcnt_u32(m1);
    _mm256_storeu_si256((__m256i*)out, p0);
    _mm256_storeu_si256((__m256i*)(out + c0), p1);
    const __mmask16 keep = (__mmask16)_bzhi_u32(0xFFFFu, c0 + c1);
    return buster_isa_mm512_maskz_mov_epi32(keep, buster_isa_mm512_loadu_si512(out));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_compress_epi32(__m512i src, __mmask16 k, __m512i a)
{
    const __m512i compressed = buster_isa_mm512_maskz_compress_epi32(k, a);
    const uint32_t total = (uint32_t)_mm_popcnt_u32((uint32_t)k);
    const __mmask16 keep = (__mmask16)_bzhi_u32(0xFFFFu, total);
    return buster_isa_mm512_mask_blend_epi32(keep, src, compressed);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_maskz_compress_epi64(__mmask8 k, __m256i a)
{
    const BusterIsaV4u64 v = (BusterIsaV4u64)a;
    uint64_t out[4] = { 0u, 0u, 0u, 0u };
    uint32_t pos = 0u;
    uint32_t m = (uint32_t)k & 0x0Fu;
    while (m != 0u)
    {
        const uint32_t idx = _tzcnt_u32(m);
        out[pos] = v[idx];
        pos += 1u;
        m &= m - 1u;
    }
    return _mm256_loadu_si256((const __m256i*)out);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_compress_epi64(__mmask8 k, __m512i a)
{
    const BusterIsaV8u64 v = (BusterIsaV8u64)a;
    uint64_t out[8] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t pos = 0u;
    uint32_t m = (uint32_t)k;
    while (m != 0u)
    {
        const uint32_t idx = _tzcnt_u32(m);
        out[pos] = v[idx];
        pos += 1u;
        m &= m - 1u;
    }
    return buster_isa_mm512_loadu_si512(out);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_mask_compress_epi64(__m256i src, __mmask8 k, __m256i a)
{
    const __m256i compressed = buster_isa_mm256_maskz_compress_epi64(k, a);
    const __m256i total = _mm256_set1_epi64x((long long)_mm_popcnt_u32((uint32_t)k & 0x0Fu));
    return _mm256_blendv_epi8(src, compressed, _mm256_cmpgt_epi64(total, _mm256_setr_epi64x(0, 1, 2, 3)));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_compress_epi64(__m512i src, __mmask8 k, __m512i a)
{
    const __m512i compressed = buster_isa_mm512_maskz_compress_epi64(k, a);
    const __mmask8 keep = (__mmask8)_bzhi_u32(0xFFu, (uint32_t)_mm_popcnt_u32((uint32_t)k));
    return buster_isa_mm512_mask_blend_epi64(keep, src, compressed);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_conflict_epi32(__mmask16 k, __m512i a)
{
    const BusterIsaV16u32 v = (BusterIsaV16u32)a;
    const BusterIsaV16u32 lane = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u };
    BusterIsaV16u32 out = { 0u };
    for (uint32_t i = 0u; i < 15u; i += 1u)
    {
        out |= (BusterIsaV16u32)(v == v[i]) & (BusterIsaV16u32)(lane > i) & (UINT32_C(1) << i);
    }
    return buster_isa_mm512_maskz_mov_epi32(k, (__m512i)out);
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_maskz_expand_epi32(__mmask16 k, __m512i a)
{
    const BusterIsaV16u32 v = (BusterIsaV16u32)a;
    uint32_t out[16] = { 0 };
    uint32_t pos = 0u;
    uint32_t m = (uint32_t)k;
    while (m != 0u)
    {
        const uint32_t idx = _tzcnt_u32(m);
        out[idx] = v[pos];
        pos += 1u;
        m &= m - 1u;
    }
    return buster_isa_mm512_loadu_si512(out);
}

// Bit b of each byte is the parity of that byte of x and byte 7 - b of its half's matrix, turned by bit b of imm.
BUSTER_ISA_INLINE __m128i buster_isa_mm_gf2p8affine_epi64_epi8(__m128i x, __m128i matrix, int imm)
{
    __m128i result = _mm_set1_epi8((char)imm);
    for (int b = 0; b < 8; b += 1)
    {
        const __m128i row = _mm_shuffle_epi8(matrix, _mm_set_epi64x((long long)(UINT64_C(0x0101010101010101) * (uint64_t)(15 - b)),
                                                                    (long long)(UINT64_C(0x0101010101010101) * (uint64_t)(7 - b))));
        // Bit 0 of a byte gathers all eight, and nothing of the byte above.
        __m128i t = _mm_and_si128(row, x);
        t = _mm_xor_si128(t, _mm_srli_epi16(t, 4));
        t = _mm_xor_si128(t, _mm_srli_epi16(t, 2));
        t = _mm_and_si128(_mm_xor_si128(t, _mm_srli_epi16(t, 1)), _mm_set1_epi8(1));
        result = _mm_xor_si128(result, _mm_sll_epi16(t, _mm_cvtsi32_si128(b)));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Reductions
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE int buster_isa_mm512_reduce_add_epi32(__m512i a)
{
    const __m256i s256 = _mm256_add_epi32(buster_isa_lo256(a), buster_isa_hi256(a));
    const __m128i s128 = _mm_add_epi32(_mm256_castsi256_si128(s256), _mm256_extracti128_si256(s256, 1));
    const __m128i s64 = _mm_add_epi32(s128, _mm_srli_si128(s128, 8));
    const __m128i s32 = _mm_add_epi32(s64, _mm_srli_si128(s64, 4));
    return _mm_cvtsi128_si32(s32);
}

BUSTER_ISA_INLINE long long buster_isa_mm512_reduce_add_epi64(__m512i a)
{
    const __m256i s256 = _mm256_add_epi64(buster_isa_lo256(a), buster_isa_hi256(a));
    const __m128i s128 = _mm_add_epi64(_mm256_castsi256_si128(s256), _mm256_extracti128_si256(s256, 1));
    const __m128i s64 = _mm_add_epi64(s128, _mm_srli_si128(s128, 8));
    return _mm_cvtsi128_si64(s64);
}

BUSTER_ISA_INLINE unsigned int buster_isa_mm512_reduce_max_epu32(__m512i a)
{
    const __m256i m256 = _mm256_max_epu32(buster_isa_lo256(a), buster_isa_hi256(a));
    const __m128i m128 = _mm_max_epu32(_mm256_castsi256_si128(m256), _mm256_extracti128_si256(m256, 1));
    const __m128i m64 = _mm_max_epu32(m128, _mm_srli_si128(m128, 8));
    const __m128i m32 = _mm_max_epu32(m64, _mm_srli_si128(m64, 4));
    return (unsigned int)_mm_cvtsi128_si32(m32);
}

BUSTER_ISA_INLINE unsigned int buster_isa_mm512_reduce_min_epu32(__m512i a)
{
    const __m256i m256 = _mm256_min_epu32(buster_isa_lo256(a), buster_isa_hi256(a));
    const __m128i m128 = _mm_min_epu32(_mm256_castsi256_si128(m256), _mm256_extracti128_si256(m256, 1));
    const __m128i m64 = _mm_min_epu32(m128, _mm_srli_si128(m128, 8));
    const __m128i m32 = _mm_min_epu32(m64, _mm_srli_si128(m64, 4));
    return (unsigned int)_mm_cvtsi128_si32(m32);
}

BUSTER_ISA_INLINE long long buster_isa_mm512_reduce_or_epi64(__m512i a)
{
    const __m256i o256 = _mm256_or_si256(buster_isa_lo256(a), buster_isa_hi256(a));
    const __m128i o128 = _mm_or_si128(_mm256_castsi256_si128(o256), _mm256_extracti128_si256(o256, 1));
    const __m128i o64 = _mm_or_si128(o128, _mm_srli_si128(o128, 8));
    return _mm_cvtsi128_si64(o64);
}

// ---------------------------------------------------------------------------
// Macro bindings shadowing <immintrin.h>'s AVX-512 / VAES / VL declarations
// ---------------------------------------------------------------------------

BUSTER_ISA_INLINE __m512i buster_isa_mm512_mask_set1_epi8(__m512i src, __mmask64 k, char a)
{
    return buster_isa_mm512_mask_blend_epi8(k, src, buster_isa_mm512_set1_epi8(a));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_min_epu64(__m512i a, __m512i b)
{
    const BusterIsaV8u64 x = (BusterIsaV8u64)a;
    const BusterIsaV8u64 y = (BusterIsaV8u64)b;
    const BusterIsaV8u64 less = (BusterIsaV8u64)(x < y);
    return (__m512i)((x & less) | (y & ~less));
}

BUSTER_ISA_INLINE __m512i buster_isa_mm512_rol_epi64(__m512i a, int imm)
{
    const uint32_t s = (uint32_t)imm & 63u;
    const BusterIsaV8u64 v = (BusterIsaV8u64)a;
    return s == 0u ? a : (__m512i)((v << s) | (v >> (64u - s)));
}

BUSTER_ISA_INLINE int buster_isa_mm512_reduce_or_epi32(__m512i a)
{
    const uint64_t both = (uint64_t)buster_isa_mm512_reduce_or_epi64(a);
    return (int)(uint32_t)(both | (both >> 32));
}

BUSTER_ISA_INLINE __mmask16 buster_isa_mm_cmple_epu8_mask(__m128i a, __m128i b)
{
    return (__mmask16)(uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_min_epu8(a, b), a));
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_mask_mov_epi32(__m256i src, __mmask8 k, __m256i a)
{
    return buster_isa_blend256_epi32(src, a, k);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_mask_mov_epi64(__m256i src, __mmask8 k, __m256i a)
{
    return buster_isa_blend256_epi64(src, a, k);
}

BUSTER_ISA_INLINE __m256i buster_isa_mm256_maskz_and_epi64(__mmask8 k, __m256i a, __m256i b)
{
    return _mm256_and_si256(_mm256_and_si256(a, b), buster_isa_mask4_to_epi64(k));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_testn_epi64_mask(__m256i a, __m256i b)
{
    return (__mmask8)buster_isa_movemask256_epi64(_mm256_cmpeq_epi64(_mm256_and_si256(a, b), _mm256_setzero_si256()));
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_test_epi64_mask(__m256i a, __m256i b)
{
    return (__mmask8)((uint32_t)buster_isa_mm256_testn_epi64_mask(a, b) ^ 0x0Fu);
}

BUSTER_ISA_INLINE __mmask8 buster_isa_mm256_mask_test_epi64_mask(__mmask8 k, __m256i a, __m256i b)
{
    return (__mmask8)((uint32_t)k & (uint32_t)buster_isa_mm256_test_epi64_mask(a, b));
}

BUSTER_ISA_INLINE void buster_isa_mm256_mask_storeu_epi32(void* mem, __mmask8 k, __m256i a)
{
    _mm256_maskstore_epi32((int*)mem, buster_isa_mask8_to_epi32(k), a);
}

BUSTER_ISA_INLINE __m128i buster_isa_mm_maskz_compress_epi32(__mmask8 k, __m128i a)
{
    // Of each chosen lane its number, one byte each, those moved together, and behind them bytes that choose a zero.
    const uint32_t lanes = _pdep_u32((uint32_t)k & 0x0Fu, 0x01010101u) * 0xFFu;
    const uint32_t numbers = _pext_u32(0x0C080400u, lanes) | ~(uint32_t)_bzhi_u64(UINT32_MAX, 8u * (uint32_t)_mm_popcnt_u32((uint32_t)k & 0x0Fu));
    const __m128i places = _mm_shuffle_epi8(_mm_cvtsi32_si128((int)numbers), _mm_setr_epi8(0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3));
    return _mm_shuffle_epi8(a, _mm_add_epi8(places, _mm_and_si128(_mm_setr_epi8(0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3), _mm_cmpgt_epi8(places, _mm_set1_epi8(-1)))));
}

#undef _cvtu32_mask8
#define _cvtu32_mask8 buster_isa_cvtu32_mask8
#undef _cvtu32_mask32
#define _cvtu32_mask32 buster_isa_cvtu32_mask32
#undef _cvtmask32_u32
#define _cvtmask32_u32 buster_isa_cvtmask32_u32
#undef _cvtu64_mask64
#define _cvtu64_mask64 buster_isa_cvtu64_mask64
#undef _cvtmask64_u64
#define _cvtmask64_u64 buster_isa_cvtmask64_u64

#undef _mm512_kand
#define _mm512_kand buster_isa_mm512_kand
#undef _kand_mask16
#define _kand_mask16 buster_isa_mm512_kand
#undef _mm512_kandn
#define _mm512_kandn buster_isa_mm512_kandn
#undef _kandn_mask16
#define _kandn_mask16 buster_isa_mm512_kandn
#undef _mm512_kor
#define _mm512_kor buster_isa_mm512_kor
#undef _kor_mask16
#define _kor_mask16 buster_isa_mm512_kor
#undef _mm512_knot
#define _mm512_knot buster_isa_mm512_knot
#undef _knot_mask16
#define _knot_mask16 buster_isa_mm512_knot
#undef _knot_mask8
#define _knot_mask8 buster_isa_knot_mask8
#undef _kand_mask8
#define _kand_mask8 buster_isa_kand_mask8
#undef _kadd_mask8
#define _kadd_mask8 buster_isa_kadd_mask8
#undef _kandn_mask64
#define _kandn_mask64 buster_isa_kandn_mask64
#undef _kor_mask64
#define _kor_mask64 buster_isa_kor_mask64
#undef _kortestz_mask64_u8
#define _kortestz_mask64_u8 buster_isa_kortestz_mask64_u8
#undef _mm512_kunpackb
#define _mm512_kunpackb buster_isa_mm512_kunpackb
#undef _mm512_kunpackw
#define _mm512_kunpackw buster_isa_mm512_kunpackw
#undef _mm512_kunpackd
#define _mm512_kunpackd buster_isa_mm512_kunpackd

#undef _mm512_setzero_si512
#define _mm512_setzero_si512 buster_isa_mm512_setzero_si512
#undef _mm512_undefined_epi32
#define _mm512_undefined_epi32 buster_isa_mm512_undefined_epi32
#undef _mm512_set1_epi8
#define _mm512_set1_epi8 buster_isa_mm512_set1_epi8
#undef _mm512_set1_epi16
#define _mm512_set1_epi16 buster_isa_mm512_set1_epi16
#undef _mm512_set1_epi32
#define _mm512_set1_epi32 buster_isa_mm512_set1_epi32
#undef _mm512_set1_epi64
#define _mm512_set1_epi64 buster_isa_mm512_set1_epi64
#undef _mm512_maskz_set1_epi8
#define _mm512_maskz_set1_epi8 buster_isa_mm512_maskz_set1_epi8
#undef _mm512_mask_set1_epi8
#define _mm512_mask_set1_epi8 buster_isa_mm512_mask_set1_epi8
#undef _mm512_mask_set1_epi32
#define _mm512_mask_set1_epi32 buster_isa_mm512_mask_set1_epi32
#undef _mm512_set_epi8
#define _mm512_set_epi8 buster_isa_mm512_set_epi8
#undef _mm512_set_epi16
#define _mm512_set_epi16 buster_isa_mm512_set_epi16
#undef _mm512_set_epi64
#define _mm512_set_epi64 buster_isa_mm512_set_epi64
#undef _mm512_setr_epi32
#define _mm512_setr_epi32 buster_isa_mm512_setr_epi32
#undef _mm512_setr_epi64
#define _mm512_setr_epi64 buster_isa_mm512_setr_epi64
#undef _mm512_castsi128_si512
#define _mm512_castsi128_si512 buster_isa_mm512_castsi128_si512
#undef _mm512_zextsi128_si512
#define _mm512_zextsi128_si512 buster_isa_mm512_zextsi128_si512
#undef _mm512_castsi256_si512
#define _mm512_castsi256_si512 buster_isa_mm512_castsi256_si512
#undef _mm512_castsi512_si128
#define _mm512_castsi512_si128 buster_isa_mm512_castsi512_si128
#undef _mm512_castsi512_si256
#define _mm512_castsi512_si256 buster_isa_mm512_castsi512_si256
#undef _mm512_broadcast_i32x4
#define _mm512_broadcast_i32x4 buster_isa_mm512_broadcast_i32x4
#undef _mm512_broadcast_i64x4
#define _mm512_broadcast_i64x4 buster_isa_mm512_broadcast_i64x4
#undef _mm512_extracti32x4_epi32
#define _mm512_extracti32x4_epi32 buster_isa_mm512_extracti32x4_epi32
#undef _mm512_extracti64x4_epi64
#define _mm512_extracti64x4_epi64 buster_isa_mm512_extracti64x4_epi64
#undef _mm512_inserti64x4
#define _mm512_inserti64x4 buster_isa_mm512_inserti64x4

#undef _mm512_load_si512
#define _mm512_load_si512 buster_isa_mm512_load_si512
#undef _mm512_loadu_si512
#define _mm512_loadu_si512 buster_isa_mm512_loadu_si512
#undef _mm512_store_si512
#define _mm512_store_si512 buster_isa_mm512_store_si512
#undef _mm512_storeu_si512
#define _mm512_storeu_si512 buster_isa_mm512_storeu_si512
#undef _mm_maskz_loadu_epi8
#define _mm_maskz_loadu_epi8 buster_isa_mm_maskz_loadu_epi8
#undef _mm256_maskz_loadu_epi8
#define _mm256_maskz_loadu_epi8 buster_isa_mm256_maskz_loadu_epi8
#undef _mm512_maskz_loadu_epi8
#define _mm512_maskz_loadu_epi8 buster_isa_mm512_maskz_loadu_epi8
#undef _mm_mask_storeu_epi8
#define _mm_mask_storeu_epi8 buster_isa_mm_mask_storeu_epi8
#undef _mm512_mask_storeu_epi8
#define _mm512_mask_storeu_epi8 buster_isa_mm512_mask_storeu_epi8
#undef _mm512_mask_storeu_epi16
#define _mm512_mask_storeu_epi16 buster_isa_mm512_mask_storeu_epi16
#undef _mm512_maskz_loadu_epi32
#define _mm512_maskz_loadu_epi32 buster_isa_mm512_maskz_loadu_epi32
#undef _mm512_maskz_load_epi32
#define _mm512_maskz_load_epi32 buster_isa_mm512_maskz_load_epi32
#undef _mm512_mask_loadu_epi32
#define _mm512_mask_loadu_epi32 buster_isa_mm512_mask_loadu_epi32
#undef _mm512_mask_storeu_epi32
#define _mm512_mask_storeu_epi32 buster_isa_mm512_mask_storeu_epi32
#undef _mm256_mask_storeu_epi32
#define _mm256_mask_storeu_epi32 buster_isa_mm256_mask_storeu_epi32
#undef _mm512_mask_store_epi32
#define _mm512_mask_store_epi32 buster_isa_mm512_mask_store_epi32
#undef _mm512_maskz_loadu_epi64
#define _mm512_maskz_loadu_epi64 buster_isa_mm512_maskz_loadu_epi64
#undef _mm512_mask_storeu_epi64
#define _mm512_mask_storeu_epi64 buster_isa_mm512_mask_storeu_epi64

#undef _mm512_and_si512
#define _mm512_and_si512 buster_isa_mm512_and_si512
#undef _mm512_maskz_and_epi32
#define _mm512_maskz_and_epi32 buster_isa_mm512_maskz_and_epi32
#undef _mm512_andnot_si512
#define _mm512_andnot_si512 buster_isa_mm512_andnot_si512
#undef _mm512_or_si512
#define _mm512_or_si512 buster_isa_mm512_or_si512
#undef _mm512_mask_or_epi32
#define _mm512_mask_or_epi32 buster_isa_mm512_mask_or_epi32
#undef _mm512_mask_or_epi64
#define _mm512_mask_or_epi64 buster_isa_mm512_mask_or_epi64
#undef _mm512_maskz_or_epi64
#define _mm512_maskz_or_epi64 buster_isa_mm512_maskz_or_epi64
#undef _mm512_xor_si512
#define _mm512_xor_si512 buster_isa_mm512_xor_si512
#undef _mm512_ternarylogic_epi32
#define _mm512_ternarylogic_epi32 buster_isa_mm512_ternarylogic_epi32
#undef _mm512_ternarylogic_epi64
#define _mm512_ternarylogic_epi64 buster_isa_mm512_ternarylogic_epi64
#undef _mm512_add_epi8
#define _mm512_add_epi8 buster_isa_mm512_add_epi8
#undef _mm512_mask_add_epi8
#define _mm512_mask_add_epi8 buster_isa_mm512_mask_add_epi8
#undef _mm512_maskz_add_epi8
#define _mm512_maskz_add_epi8 buster_isa_mm512_maskz_add_epi8
#undef _mm256_mask_add_epi8
#define _mm256_mask_add_epi8 buster_isa_mm256_mask_add_epi8
#undef _mm_mask_add_epi8
#define _mm_mask_add_epi8 buster_isa_mm_mask_add_epi8
#undef _mm512_add_epi16
#define _mm512_add_epi16 buster_isa_mm512_add_epi16
#undef _mm512_add_epi32
#define _mm512_add_epi32 buster_isa_mm512_add_epi32
#undef _mm512_mask_add_epi32
#define _mm512_mask_add_epi32 buster_isa_mm512_mask_add_epi32
#undef _mm512_add_epi64
#define _mm512_add_epi64 buster_isa_mm512_add_epi64
#undef _mm512_sub_epi8
#define _mm512_sub_epi8 buster_isa_mm512_sub_epi8
#undef _mm512_mask_sub_epi8
#define _mm512_mask_sub_epi8 buster_isa_mm512_mask_sub_epi8
#undef _mm_mask_sub_epi8
#define _mm_mask_sub_epi8 buster_isa_mm_mask_sub_epi8
#undef _mm512_subs_epi8
#define _mm512_subs_epi8 buster_isa_mm512_subs_epi8
#undef _mm512_subs_epu8
#define _mm512_subs_epu8 buster_isa_mm512_subs_epu8
#undef _mm512_mask_subs_epu8
#define _mm512_mask_subs_epu8 buster_isa_mm512_mask_subs_epu8
#undef _mm_mask_subs_epu8
#define _mm_mask_subs_epu8 buster_isa_mm_mask_subs_epu8
#undef _mm512_sub_epi32
#define _mm512_sub_epi32 buster_isa_mm512_sub_epi32
#undef _mm512_sub_epi64
#define _mm512_sub_epi64 buster_isa_mm512_sub_epi64
#undef _mm512_max_epu8
#define _mm512_max_epu8 buster_isa_mm512_max_epu8
#undef _mm512_mask_max_epu8
#define _mm512_mask_max_epu8 buster_isa_mm512_mask_max_epu8
#undef _mm512_min_epu8
#define _mm512_min_epu8 buster_isa_mm512_min_epu8
#undef _mm512_mask_min_epu8
#define _mm512_mask_min_epu8 buster_isa_mm512_mask_min_epu8
#undef _mm512_max_epi32
#define _mm512_max_epi32 buster_isa_mm512_max_epi32
#undef _mm512_max_epu32
#define _mm512_max_epu32 buster_isa_mm512_max_epu32
#undef _mm512_mask_max_epu32
#define _mm512_mask_max_epu32 buster_isa_mm512_mask_max_epu32
#undef _mm512_min_epu32
#define _mm512_min_epu32 buster_isa_mm512_min_epu32
#undef _mm512_min_epu64
#define _mm512_min_epu64 buster_isa_mm512_min_epu64
#undef _mm512_madd_epi16
#define _mm512_madd_epi16 buster_isa_mm512_madd_epi16
#undef _mm512_maddubs_epi16
#define _mm512_maddubs_epi16 buster_isa_mm512_maddubs_epi16
#undef _mm512_mullo_epi32
#define _mm512_mullo_epi32 buster_isa_mm512_mullo_epi32
#undef _mm_mullo_epi64
#define _mm_mullo_epi64 buster_isa_mm_mullo_epi64
#undef _mm512_mullo_epi64
#define _mm512_mullo_epi64 buster_isa_mm512_mullo_epi64
#undef _mm512_popcnt_epi8
#define _mm512_popcnt_epi8 buster_isa_mm512_popcnt_epi8
#undef _mm512_popcnt_epi16
#define _mm512_popcnt_epi16 buster_isa_mm512_popcnt_epi16
#undef _mm512_popcnt_epi64
#define _mm512_popcnt_epi64 buster_isa_mm512_popcnt_epi64
#undef _mm512_aesenc_epi128
#define _mm512_aesenc_epi128 buster_isa_mm512_aesenc_epi128

#undef _mm512_slli_epi16
#define _mm512_slli_epi16 buster_isa_mm512_slli_epi16
#undef _mm512_slli_epi32
#define _mm512_slli_epi32 buster_isa_mm512_slli_epi32
#undef _mm512_slli_epi64
#define _mm512_slli_epi64 buster_isa_mm512_slli_epi64
#undef _mm512_srli_epi16
#define _mm512_srli_epi16 buster_isa_mm512_srli_epi16
#undef _mm512_srli_epi32
#define _mm512_srli_epi32 buster_isa_mm512_srli_epi32
#undef _mm512_srli_epi64
#define _mm512_srli_epi64 buster_isa_mm512_srli_epi64
#undef _mm512_srai_epi32
#define _mm512_srai_epi32 buster_isa_mm512_srai_epi32
#undef _mm_sra_epi64
#define _mm_sra_epi64 buster_isa_mm_sra_epi64
#undef _mm512_srai_epi64
#define _mm512_srai_epi64 buster_isa_mm512_srai_epi64
#undef _mm512_maskz_srai_epi64
#define _mm512_maskz_srai_epi64 buster_isa_mm512_maskz_srai_epi64
#undef _mm512_sllv_epi32
#define _mm512_sllv_epi32 buster_isa_mm512_sllv_epi32
#undef _mm512_sllv_epi64
#define _mm512_sllv_epi64 buster_isa_mm512_sllv_epi64
#undef _mm512_maskz_sllv_epi64
#define _mm512_maskz_sllv_epi64 buster_isa_mm512_maskz_sllv_epi64
#undef _mm512_srlv_epi32
#define _mm512_srlv_epi32 buster_isa_mm512_srlv_epi32
#undef _mm512_srlv_epi64
#define _mm512_srlv_epi64 buster_isa_mm512_srlv_epi64
#undef _mm512_srav_epi32
#define _mm512_srav_epi32 buster_isa_mm512_srav_epi32
#undef _mm512_rolv_epi32
#define _mm512_rolv_epi32 buster_isa_mm512_rolv_epi32
#undef _mm512_rol_epi32
#define _mm512_rol_epi32 buster_isa_mm512_rol_epi32
#undef _mm512_rol_epi64
#define _mm512_rol_epi64 buster_isa_mm512_rol_epi64

#undef _mm512_bslli_epi128
#define _mm512_bslli_epi128(a, imm) \
    buster_isa_join256(_mm256_bslli_epi128(buster_isa_lo256(a), (imm)), _mm256_bslli_epi128(buster_isa_hi256(a), (imm)))

#undef _mm512_i32gather_epi32
#define _mm512_i32gather_epi32(vindex, base, scale) \
    buster_isa_join256( \
        _mm256_i32gather_epi32((const int*)(base), buster_isa_lo256(vindex), (scale)), \
        _mm256_i32gather_epi32((const int*)(base), buster_isa_hi256(vindex), (scale)))

#undef _mm512_mask_i32gather_epi32
#define _mm512_mask_i32gather_epi32(src, k, vindex, base, scale) \
    buster_isa_join256( \
        _mm256_mask_i32gather_epi32(buster_isa_lo256(src), (const int*)(base), buster_isa_lo256(vindex), buster_isa_mask8_to_epi32((__mmask8)(k)), (scale)), \
        _mm256_mask_i32gather_epi32(buster_isa_hi256(src), (const int*)(base), buster_isa_hi256(vindex), buster_isa_mask8_to_epi32((__mmask8)((k) >> 8)), (scale)))

#undef _mm512_i32gather_epi64
#define _mm512_i32gather_epi64(vindex, base, scale) \
    buster_isa_join256( \
        _mm256_i32gather_epi64((const long long*)(base), _mm256_castsi256_si128(vindex), (scale)), \
        _mm256_i32gather_epi64((const long long*)(base), _mm256_extracti128_si256((vindex), 1), (scale)))

#undef _mm512_mask_i32gather_epi64
#define _mm512_mask_i32gather_epi64(src, k, vindex, base, scale) \
    buster_isa_join256( \
        _mm256_mask_i32gather_epi64(buster_isa_lo256(src), (const long long*)(base), _mm256_castsi256_si128(vindex), buster_isa_mask4_to_epi64((__mmask8)((k) & 0x0Fu)), (scale)), \
        _mm256_mask_i32gather_epi64(buster_isa_hi256(src), (const long long*)(base), _mm256_extracti128_si256((vindex), 1), buster_isa_mask4_to_epi64((__mmask8)(((k) >> 4) & 0x0Fu)), (scale)))

#undef _mm_cmp_sd_mask
#define _mm_cmp_sd_mask(x, y, p) ((__mmask8)(_mm_movemask_pd(_mm_cmp_sd((x), (y), (p))) & 1))

#undef _mm512_mask_blend_epi8
#define _mm512_mask_blend_epi8 buster_isa_mm512_mask_blend_epi8
#undef _mm512_mask_blend_epi32
#define _mm512_mask_blend_epi32 buster_isa_mm512_mask_blend_epi32
#undef _mm512_mask_blend_epi64
#define _mm512_mask_blend_epi64 buster_isa_mm512_mask_blend_epi64
#undef _mm512_mask_mov_epi8
#define _mm512_mask_mov_epi8 buster_isa_mm512_mask_mov_epi8
#undef _mm256_mask_mov_epi32
#define _mm256_mask_mov_epi32 buster_isa_mm256_mask_mov_epi32
#undef _mm256_mask_mov_epi64
#define _mm256_mask_mov_epi64 buster_isa_mm256_mask_mov_epi64
#undef _mm512_maskz_mov_epi8
#define _mm512_maskz_mov_epi8 buster_isa_mm512_maskz_mov_epi8
#undef _mm_mask_mov_epi8
#define _mm_mask_mov_epi8 buster_isa_mm_mask_mov_epi8
#undef _mm_maskz_mov_epi8
#define _mm_maskz_mov_epi8 buster_isa_mm_maskz_mov_epi8
#undef _mm512_mask_mov_epi32
#define _mm512_mask_mov_epi32 buster_isa_mm512_mask_mov_epi32
#undef _mm512_maskz_mov_epi32
#define _mm512_maskz_mov_epi32 buster_isa_mm512_maskz_mov_epi32
#undef _mm512_mask_mov_epi64
#define _mm512_mask_mov_epi64 buster_isa_mm512_mask_mov_epi64
#undef _mm512_maskz_mov_epi64
#define _mm512_maskz_mov_epi64 buster_isa_mm512_maskz_mov_epi64
#undef _mm_movepi8_mask
#define _mm_movepi8_mask buster_isa_mm_movepi8_mask
#undef _mm512_movepi8_mask
#define _mm512_movepi8_mask buster_isa_mm512_movepi8_mask
#undef _mm512_movepi32_mask
#define _mm512_movepi32_mask buster_isa_mm512_movepi32_mask
#undef _mm512_movm_epi8
#define _mm512_movm_epi8 buster_isa_mm512_movm_epi8

#undef _mm_cmpeq_epi8_mask
#define _mm_cmpeq_epi8_mask buster_isa_mm_cmpeq_epi8_mask
#undef _mm_mask_cmpeq_epi8_mask
#define _mm_mask_cmpeq_epi8_mask buster_isa_mm_mask_cmpeq_epi8_mask
#undef _mm_cmplt_epu8_mask
#define _mm_cmplt_epu8_mask buster_isa_mm_cmplt_epu8_mask
#undef _mm_cmple_epu8_mask
#define _mm_cmple_epu8_mask buster_isa_mm_cmple_epu8_mask
#undef _mm_cmpeq_epi32_mask
#define _mm_cmpeq_epi32_mask buster_isa_mm_cmpeq_epi32_mask
#undef _mm_test_epi8_mask
#define _mm_test_epi8_mask buster_isa_mm_test_epi8_mask
#undef _mm_mask_test_epi8_mask
#define _mm_mask_test_epi8_mask buster_isa_mm_mask_test_epi8_mask

#undef _mm256_cmpeq_epi8_mask
#define _mm256_cmpeq_epi8_mask buster_isa_mm256_cmpeq_epi8_mask
#undef _mm256_mask_cmpeq_epi8_mask
#define _mm256_mask_cmpeq_epi8_mask buster_isa_mm256_mask_cmpeq_epi8_mask
#undef _mm256_cmpneq_epi8_mask
#define _mm256_cmpneq_epi8_mask buster_isa_mm256_cmpneq_epi8_mask
#undef _mm256_mask_cmpneq_epi8_mask
#define _mm256_mask_cmpneq_epi8_mask buster_isa_mm256_mask_cmpneq_epi8_mask
#undef _mm256_cmplt_epu8_mask
#define _mm256_cmplt_epu8_mask buster_isa_mm256_cmplt_epu8_mask
#undef _mm256_mask_cmple_epu8_mask
#define _mm256_mask_cmple_epu8_mask buster_isa_mm256_mask_cmple_epu8_mask
#undef _mm256_cmpeq_epi32_mask
#define _mm256_cmpeq_epi32_mask buster_isa_mm256_cmpeq_epi32_mask
#undef _mm256_cmpeq_epi64_mask
#define _mm256_cmpeq_epi64_mask buster_isa_mm256_cmpeq_epi64_mask

#undef _mm512_cmpeq_epi8_mask
#define _mm512_cmpeq_epi8_mask buster_isa_mm512_cmpeq_epi8_mask
#undef _mm512_mask_cmpeq_epi8_mask
#define _mm512_mask_cmpeq_epi8_mask buster_isa_mm512_mask_cmpeq_epi8_mask
#undef _mm512_cmpeq_epu8_mask
#define _mm512_cmpeq_epu8_mask buster_isa_mm512_cmpeq_epu8_mask
#undef _mm512_cmpneq_epi8_mask
#define _mm512_cmpneq_epi8_mask buster_isa_mm512_cmpneq_epi8_mask
#undef _mm512_mask_cmpneq_epi8_mask
#define _mm512_mask_cmpneq_epi8_mask buster_isa_mm512_mask_cmpneq_epi8_mask
#undef _mm512_cmpneq_epu8_mask
#define _mm512_cmpneq_epu8_mask buster_isa_mm512_cmpneq_epu8_mask
#undef _mm512_mask_cmpneq_epu8_mask
#define _mm512_mask_cmpneq_epu8_mask buster_isa_mm512_mask_cmpneq_epu8_mask
#undef _mm512_cmpgt_epi8_mask
#define _mm512_cmpgt_epi8_mask buster_isa_mm512_cmpgt_epi8_mask
#undef _mm512_cmpgt_epu8_mask
#define _mm512_cmpgt_epu8_mask buster_isa_mm512_cmpgt_epu8_mask
#undef _mm512_mask_cmpgt_epu8_mask
#define _mm512_mask_cmpgt_epu8_mask buster_isa_mm512_mask_cmpgt_epu8_mask
#undef _mm512_cmplt_epu8_mask
#define _mm512_cmplt_epu8_mask buster_isa_mm512_cmplt_epu8_mask
#undef _mm512_mask_cmplt_epu8_mask
#define _mm512_mask_cmplt_epu8_mask buster_isa_mm512_mask_cmplt_epu8_mask
#undef _mm512_cmple_epu8_mask
#define _mm512_cmple_epu8_mask buster_isa_mm512_cmple_epu8_mask
#undef _mm512_mask_cmple_epu8_mask
#define _mm512_mask_cmple_epu8_mask buster_isa_mm512_mask_cmple_epu8_mask
#undef _mm512_cmpge_epu8_mask
#define _mm512_cmpge_epu8_mask buster_isa_mm512_cmpge_epu8_mask
#undef _mm512_mask_cmpge_epu8_mask
#define _mm512_mask_cmpge_epu8_mask buster_isa_mm512_mask_cmpge_epu8_mask
#undef _mm512_cmpneq_epi16_mask
#define _mm512_cmpneq_epi16_mask buster_isa_mm512_cmpneq_epi16_mask
#undef _mm512_cmpeq_epi32_mask
#define _mm512_cmpeq_epi32_mask buster_isa_mm512_cmpeq_epi32_mask
#undef _mm512_mask_cmpeq_epi32_mask
#define _mm512_mask_cmpeq_epi32_mask buster_isa_mm512_mask_cmpeq_epi32_mask
#undef _mm512_cmpneq_epi32_mask
#define _mm512_cmpneq_epi32_mask buster_isa_mm512_cmpneq_epi32_mask
#undef _mm512_mask_cmpneq_epi32_mask
#define _mm512_mask_cmpneq_epi32_mask buster_isa_mm512_mask_cmpneq_epi32_mask
#undef _mm512_mask_cmpneq_epu32_mask
#define _mm512_mask_cmpneq_epu32_mask buster_isa_mm512_mask_cmpneq_epu32_mask
#undef _mm512_cmpgt_epi32_mask
#define _mm512_cmpgt_epi32_mask buster_isa_mm512_cmpgt_epi32_mask
#undef _mm512_mask_cmpgt_epi32_mask
#define _mm512_mask_cmpgt_epi32_mask buster_isa_mm512_mask_cmpgt_epi32_mask
#undef _mm512_mask_cmpge_epi32_mask
#define _mm512_mask_cmpge_epi32_mask buster_isa_mm512_mask_cmpge_epi32_mask
#undef _mm512_cmpgt_epu32_mask
#define _mm512_cmpgt_epu32_mask buster_isa_mm512_cmpgt_epu32_mask
#undef _mm512_mask_cmpgt_epu32_mask
#define _mm512_mask_cmpgt_epu32_mask buster_isa_mm512_mask_cmpgt_epu32_mask
#undef _mm512_cmplt_epu32_mask
#define _mm512_cmplt_epu32_mask buster_isa_mm512_cmplt_epu32_mask
#undef _mm512_mask_cmplt_epu32_mask
#define _mm512_mask_cmplt_epu32_mask buster_isa_mm512_mask_cmplt_epu32_mask
#undef _mm512_mask_cmple_epu32_mask
#define _mm512_mask_cmple_epu32_mask buster_isa_mm512_mask_cmple_epu32_mask
#undef _mm512_cmpge_epu32_mask
#define _mm512_cmpge_epu32_mask buster_isa_mm512_cmpge_epu32_mask
#undef _mm512_mask_cmpge_epu32_mask
#define _mm512_mask_cmpge_epu32_mask buster_isa_mm512_mask_cmpge_epu32_mask
#undef _mm512_cmpeq_epi64_mask
#define _mm512_cmpeq_epi64_mask buster_isa_mm512_cmpeq_epi64_mask
#undef _mm512_mask_cmpeq_epi64_mask
#define _mm512_mask_cmpeq_epi64_mask buster_isa_mm512_mask_cmpeq_epi64_mask
#undef _mm512_cmpneq_epi64_mask
#define _mm512_cmpneq_epi64_mask buster_isa_mm512_cmpneq_epi64_mask
#undef _mm512_mask_cmpneq_epi64_mask
#define _mm512_mask_cmpneq_epi64_mask buster_isa_mm512_mask_cmpneq_epi64_mask
#undef _mm512_cmpneq_epu64_mask
#define _mm512_cmpneq_epu64_mask buster_isa_mm512_cmpneq_epu64_mask
#undef _mm512_mask_cmple_epi64_mask
#define _mm512_mask_cmple_epi64_mask buster_isa_mm512_mask_cmple_epi64_mask
#undef _mm512_cmpge_epu64_mask
#define _mm512_cmpge_epu64_mask buster_isa_mm512_cmpge_epu64_mask
#undef _mm512_mask_cmplt_epu64_mask
#define _mm512_mask_cmplt_epu64_mask buster_isa_mm512_mask_cmplt_epu64_mask

#undef _mm512_test_epi8_mask
#define _mm512_test_epi8_mask buster_isa_mm512_test_epi8_mask
#undef _mm512_mask_test_epi8_mask
#define _mm512_mask_test_epi8_mask buster_isa_mm512_mask_test_epi8_mask
#undef _mm512_testn_epi8_mask
#define _mm512_testn_epi8_mask buster_isa_mm512_testn_epi8_mask
#undef _mm512_mask_testn_epi8_mask
#define _mm512_mask_testn_epi8_mask buster_isa_mm512_mask_testn_epi8_mask
#undef _mm512_test_epi16_mask
#define _mm512_test_epi16_mask buster_isa_mm512_test_epi16_mask
#undef _mm512_test_epi32_mask
#define _mm512_test_epi32_mask buster_isa_mm512_test_epi32_mask
#undef _mm512_mask_test_epi32_mask
#define _mm512_mask_test_epi32_mask buster_isa_mm512_mask_test_epi32_mask
#undef _mm256_testn_epi32_mask
#define _mm256_testn_epi32_mask buster_isa_mm256_testn_epi32_mask
#undef _mm256_testn_epi64_mask
#define _mm256_testn_epi64_mask buster_isa_mm256_testn_epi64_mask
#undef _mm256_test_epi64_mask
#define _mm256_test_epi64_mask buster_isa_mm256_test_epi64_mask
#undef _mm256_mask_test_epi64_mask
#define _mm256_mask_test_epi64_mask buster_isa_mm256_mask_test_epi64_mask
#undef _mm512_testn_epi32_mask
#define _mm512_testn_epi32_mask buster_isa_mm512_testn_epi32_mask
#undef _mm512_mask_testn_epi32_mask
#define _mm512_mask_testn_epi32_mask buster_isa_mm512_mask_testn_epi32_mask
#undef _mm512_test_epi64_mask
#define _mm512_test_epi64_mask buster_isa_mm512_test_epi64_mask
#undef _mm512_testn_epi64_mask
#define _mm512_testn_epi64_mask buster_isa_mm512_testn_epi64_mask

#undef _mm256_cvtepi16_epi8
#define _mm256_cvtepi16_epi8 buster_isa_mm256_cvtepi16_epi8
#undef _mm512_cvtepi16_epi8
#define _mm512_cvtepi16_epi8 buster_isa_mm512_cvtepi16_epi8
#undef _mm512_cvtepi32_epi16
#define _mm512_cvtepi32_epi16 buster_isa_mm512_cvtepi32_epi16
#undef _mm512_cvtepi32_epi8
#define _mm512_cvtepi32_epi8 buster_isa_mm512_cvtepi32_epi8
#undef _mm512_cvtepi64_epi8
#define _mm512_cvtepi64_epi8 buster_isa_mm512_cvtepi64_epi8
#undef _mm512_cvtepi64_epi32
#define _mm512_cvtepi64_epi32 buster_isa_mm512_cvtepi64_epi32
#undef _mm512_cvtepu8_epi16
#define _mm512_cvtepu8_epi16 buster_isa_mm512_cvtepu8_epi16
#undef _mm512_cvtepu8_epi32
#define _mm512_cvtepu8_epi32 buster_isa_mm512_cvtepu8_epi32
#undef _mm512_maskz_cvtepu8_epi32
#define _mm512_maskz_cvtepu8_epi32 buster_isa_mm512_maskz_cvtepu8_epi32
#undef _mm512_cvtepu8_epi64
#define _mm512_cvtepu8_epi64 buster_isa_mm512_cvtepu8_epi64
#undef _mm512_cvtepu16_epi32
#define _mm512_cvtepu16_epi32 buster_isa_mm512_cvtepu16_epi32
#undef _mm512_cvtepu16_epi64
#define _mm512_cvtepu16_epi64 buster_isa_mm512_cvtepu16_epi64
#undef _mm512_cvtepu32_epi64
#define _mm512_cvtepu32_epi64 buster_isa_mm512_cvtepu32_epi64

#undef _mm512_shuffle_epi8
#define _mm512_shuffle_epi8 buster_isa_mm512_shuffle_epi8
#undef _mm512_mask_shuffle_epi8
#define _mm512_mask_shuffle_epi8 buster_isa_mm512_mask_shuffle_epi8
#undef _mm512_unpacklo_epi64
#define _mm512_unpacklo_epi64 buster_isa_mm512_unpacklo_epi64
#undef _mm512_unpackhi_epi64
#define _mm512_unpackhi_epi64 buster_isa_mm512_unpackhi_epi64
#undef _mm512_shuffle_i32x4
#define _mm512_shuffle_i32x4 buster_isa_mm512_shuffle_i32x4
#undef _mm512_shuffle_i64x2
#define _mm512_shuffle_i64x2 buster_isa_mm512_shuffle_i64x2
#undef _mm512_alignr_epi32
#define _mm512_alignr_epi32 buster_isa_mm512_alignr_epi32
#undef _mm512_permutexvar_epi8
#define _mm512_permutexvar_epi8 buster_isa_mm512_permutexvar_epi8
#undef _mm512_mask_permutexvar_epi8
#define _mm512_mask_permutexvar_epi8 buster_isa_mm512_mask_permutexvar_epi8
#undef _mm512_maskz_permutexvar_epi8
#define _mm512_maskz_permutexvar_epi8 buster_isa_mm512_maskz_permutexvar_epi8
#undef _mm512_permutex2var_epi8
#define _mm512_permutex2var_epi8 buster_isa_mm512_permutex2var_epi8
#undef _mm512_maskz_permutex2var_epi8
#define _mm512_maskz_permutex2var_epi8 buster_isa_mm512_maskz_permutex2var_epi8
#undef _mm256_maskz_permutex2var_epi8
#define _mm256_maskz_permutex2var_epi8 buster_isa_mm256_maskz_permutex2var_epi8
#undef _mm256_permutexvar_epi16
#define _mm256_permutexvar_epi16 buster_isa_mm256_permutexvar_epi16
#undef _mm512_permutexvar_epi16
#define _mm512_permutexvar_epi16 buster_isa_mm512_permutexvar_epi16
#undef _mm512_permutexvar_epi32
#define _mm512_permutexvar_epi32 buster_isa_mm512_permutexvar_epi32
#undef _mm512_mask_permutexvar_epi32
#define _mm512_mask_permutexvar_epi32 buster_isa_mm512_mask_permutexvar_epi32
#undef _mm512_permutex2var_epi32
#define _mm512_permutex2var_epi32 buster_isa_mm512_permutex2var_epi32
#undef _mm_permutex2var_epi32
#define _mm_permutex2var_epi32 buster_isa_mm_permutex2var_epi32
#undef _mm512_permutex2var_epi64
#define _mm512_permutex2var_epi64 buster_isa_mm512_permutex2var_epi64

#undef _mm512_maskz_compress_epi8
#define _mm512_maskz_compress_epi8 buster_isa_mm512_maskz_compress_epi8
#undef _mm512_maskz_compress_epi32
#define _mm512_maskz_compress_epi32 buster_isa_mm512_maskz_compress_epi32
#undef _mm512_mask_compress_epi32
#define _mm512_mask_compress_epi32 buster_isa_mm512_mask_compress_epi32
#undef _mm256_maskz_compress_epi64
#define _mm256_maskz_compress_epi64 buster_isa_mm256_maskz_compress_epi64
#undef _mm256_maskz_and_epi64
#define _mm256_maskz_and_epi64 buster_isa_mm256_maskz_and_epi64
#undef _mm_maskz_compress_epi32
#define _mm_maskz_compress_epi32 buster_isa_mm_maskz_compress_epi32
#undef _mm512_maskz_compress_epi64
#define _mm512_maskz_compress_epi64 buster_isa_mm512_maskz_compress_epi64
#undef _mm256_mask_compress_epi64
#define _mm256_mask_compress_epi64 buster_isa_mm256_mask_compress_epi64
#undef _mm512_mask_compress_epi64
#define _mm512_mask_compress_epi64 buster_isa_mm512_mask_compress_epi64
#undef _mm512_maskz_conflict_epi32
#define _mm512_maskz_conflict_epi32 buster_isa_mm512_maskz_conflict_epi32
#undef _mm512_maskz_expand_epi32
#define _mm512_maskz_expand_epi32 buster_isa_mm512_maskz_expand_epi32
#undef _mm_gf2p8affine_epi64_epi8
#define _mm_gf2p8affine_epi64_epi8 buster_isa_mm_gf2p8affine_epi64_epi8

#undef _mm512_reduce_add_epi32
#define _mm512_reduce_add_epi32 buster_isa_mm512_reduce_add_epi32
#undef _mm512_reduce_add_epi64
#define _mm512_reduce_add_epi64 buster_isa_mm512_reduce_add_epi64
#undef _mm512_reduce_max_epu32
#define _mm512_reduce_max_epu32 buster_isa_mm512_reduce_max_epu32
#undef _mm512_reduce_min_epu32
#define _mm512_reduce_min_epu32 buster_isa_mm512_reduce_min_epu32
#undef _mm512_reduce_or_epi64
#define _mm512_reduce_or_epi64 buster_isa_mm512_reduce_or_epi64
#undef _mm512_reduce_or_epi32
#define _mm512_reduce_or_epi32 buster_isa_mm512_reduce_or_epi32
#else
#error "buster's host needs either AVX-512 F, BW, VL, DQ, CD, VBMI, VBMI2, VPOPCNTDQ, BITALG and VNNI, GFNI, VAES, AES, BMI, BMI2, LZCNT, POPCNT and XSAVE (BUSTER_HOST_ARCH=znver5, vector, or native on such a CPU) or x86-64-v3 with AES-NI (BUSTER_HOST_ARCH=v3, or native on such a CPU)"
#endif
