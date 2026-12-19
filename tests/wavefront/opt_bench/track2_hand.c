// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hand-written AVX-512 Track-2 ceiling reference forms (#5521 M0.1), restored from:
//   - buster-performance docs/measurements/optimizing-path-design-2026-12-12/ceilings/hand.c
//   - buster-performance docs/measurements/wavefront-opt-review-2026-12-12/ceilings/best.c
// Always compiled by CI clang -O3 -march=znver5 (and a second time with -ffp-contract=off -DBUSTER_T2_NOFMA=1).
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "track2.h"

#ifndef BUSTER_T2_NOFMA
#define BUSTER_T2_NOFMA 0
#endif

#if BUSTER_T2_NOFMA
#define BUSTER_T2_HFN(name) name##_nofma
#define BUSTER_T2_MADD_PS(a, b, acc) _mm512_add_ps((acc), _mm512_mul_ps((a), (b)))
#define BUSTER_T2_MADD_PD(a, b, acc) _mm512_add_pd((acc), _mm512_mul_pd((a), (b)))
#else
#define BUSTER_T2_HFN(name) name
#define BUSTER_T2_MADD_PS(a, b, acc) _mm512_fmadd_ps((a), (b), (acc))
#define BUSTER_T2_MADD_PD(a, b, acc) _mm512_fmadd_pd((a), (b), (acc))
#endif

#define BUSTER_T2_NOINLINE __attribute__((noinline))

static inline __attribute__((always_inline)) void BUSTER_T2_HFN(wf_tile_f32)(
    size_t n, const float* restrict a, const float* restrict b, float* restrict c,
    size_t i, size_t rows, size_t j, __mmask16 m0, __mmask16 m1, size_t k0, size_t k1)
{
    __m512 s[6][2];
    for (size_t r = 0; r < rows; r += 1)
    {
        s[r][0] = k0 == 0 ? _mm512_setzero_ps() : _mm512_maskz_loadu_ps(m0, c + (i + r) * n + j);
        s[r][1] = k0 == 0 || m1 == 0 ? _mm512_setzero_ps() : _mm512_maskz_loadu_ps(m1, c + (i + r) * n + j + 16);
    }
    for (size_t k = k0; k < k1; k += 1)
    {
        const __m512 b0 = _mm512_maskz_loadu_ps(m0, b + k * n + j);
        const __m512 b1 = m1 == 0 ? _mm512_setzero_ps() : _mm512_maskz_loadu_ps(m1, b + k * n + j + 16);
        for (size_t r = 0; r < rows; r += 1)
        {
            const __m512 x = _mm512_set1_ps(a[(i + r) * n + k]);
            s[r][0] = BUSTER_T2_MADD_PS(x, b0, s[r][0]);
            s[r][1] = BUSTER_T2_MADD_PS(x, b1, s[r][1]);
        }
    }
    for (size_t r = 0; r < rows; r += 1)
    {
        _mm512_mask_storeu_ps(c + (i + r) * n + j, m0, s[r][0]);
        if (m1 != 0)
        {
            _mm512_mask_storeu_ps(c + (i + r) * n + j + 16, m1, s[r][1]);
        }
    }
}

BUSTER_T2_NOINLINE void BUSTER_T2_HFN(hand_matmul_f32)(
    size_t n, const float* restrict a, const float* restrict b, float* restrict c, size_t block)
{
    for (size_t j = 0; j < n; j += 32)
    {
        const size_t columns = n - j < 32 ? n - j : 32;
        const __mmask16 m0 = columns >= 16 ? 0xFFFFu : (__mmask16)((1u << columns) - 1u);
        const __mmask16 m1 = columns >= 32 ? 0xFFFFu : columns > 16 ? (__mmask16)((1u << (columns - 16)) - 1u) : 0u;
        for (size_t k0 = 0; k0 < n; k0 += block)
        {
            const size_t k1 = k0 + block < n ? k0 + block : n;
            size_t i = 0;
            if (columns == 32)
            {
                for (; i + 6 <= n; i += 6)
                {
                    BUSTER_T2_HFN(wf_tile_f32)(n, a, b, c, i, 6, j, 0xFFFFu, 0xFFFFu, k0, k1);
                }
            }
            for (; i < n; i += 6)
            {
                BUSTER_T2_HFN(wf_tile_f32)(n, a, b, c, i, n - i < 6 ? n - i : 6, j, m0, m1, k0, k1);
            }
        }
    }
}

static inline __attribute__((always_inline)) void BUSTER_T2_HFN(wf_tile_f64)(
    size_t n, const double* restrict a, const double* restrict b, double* restrict c,
    size_t i, size_t rows, size_t j, __mmask8 m0, __mmask8 m1, size_t k0, size_t k1)
{
    __m512d s[6][2];
    for (size_t r = 0; r < rows; r += 1)
    {
        s[r][0] = k0 == 0 ? _mm512_setzero_pd() : _mm512_maskz_loadu_pd(m0, c + (i + r) * n + j);
        s[r][1] = k0 == 0 || m1 == 0 ? _mm512_setzero_pd() : _mm512_maskz_loadu_pd(m1, c + (i + r) * n + j + 8);
    }
    for (size_t k = k0; k < k1; k += 1)
    {
        const __m512d b0 = _mm512_maskz_loadu_pd(m0, b + k * n + j);
        const __m512d b1 = m1 == 0 ? _mm512_setzero_pd() : _mm512_maskz_loadu_pd(m1, b + k * n + j + 8);
        for (size_t r = 0; r < rows; r += 1)
        {
            const __m512d x = _mm512_set1_pd(a[(i + r) * n + k]);
            s[r][0] = BUSTER_T2_MADD_PD(x, b0, s[r][0]);
            s[r][1] = BUSTER_T2_MADD_PD(x, b1, s[r][1]);
        }
    }
    for (size_t r = 0; r < rows; r += 1)
    {
        _mm512_mask_storeu_pd(c + (i + r) * n + j, m0, s[r][0]);
        if (m1 != 0)
        {
            _mm512_mask_storeu_pd(c + (i + r) * n + j + 8, m1, s[r][1]);
        }
    }
}

BUSTER_T2_NOINLINE void BUSTER_T2_HFN(hand_matmul_f64)(
    size_t n, const double* restrict a, const double* restrict b, double* restrict c, size_t block)
{
    for (size_t j = 0; j < n; j += 16)
    {
        const size_t columns = n - j < 16 ? n - j : 16;
        const __mmask8 m0 = columns >= 8 ? 0xFFu : (__mmask8)((1u << columns) - 1u);
        const __mmask8 m1 = columns >= 16 ? 0xFFu : columns > 8 ? (__mmask8)((1u << (columns - 8)) - 1u) : 0u;
        for (size_t k0 = 0; k0 < n; k0 += block)
        {
            const size_t k1 = k0 + block < n ? k0 + block : n;
            size_t i = 0;
            if (columns == 16)
            {
                for (; i + 6 <= n; i += 6)
                {
                    BUSTER_T2_HFN(wf_tile_f64)(n, a, b, c, i, 6, j, 0xFFu, 0xFFu, k0, k1);
                }
            }
            for (; i < n; i += 6)
            {
                BUSTER_T2_HFN(wf_tile_f64)(n, a, b, c, i, n - i < 6 ? n - i : 6, j, m0, m1, k0, k1);
            }
        }
    }
}

BUSTER_T2_NOINLINE void BUSTER_T2_HFN(hand_fir_f32)(
    float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps)
{
    size_t i = 0;
    for (; i + 128 <= outputs; i += 128)
    {
        __m512 s[8];
        for (size_t m = 0; m < 8; m += 1)
        {
            s[m] = _mm512_setzero_ps();
        }
        for (size_t j = 0; j < taps; j += 1)
        {
            const __m512 tap = _mm512_set1_ps(h[j]);
            for (size_t m = 0; m < 8; m += 1)
            {
                s[m] = BUSTER_T2_MADD_PS(tap, _mm512_loadu_ps(x + i + 16 * m + j), s[m]);
            }
        }
        for (size_t m = 0; m < 8; m += 1)
        {
            _mm512_storeu_ps(y + i + 16 * m, s[m]);
        }
    }
    for (; i < outputs; i += 1)
    {
        float sum = 0.0f;
        for (size_t j = 0; j < taps; j += 1)
        {
            sum += h[j] * x[i + j];
        }
        y[i] = sum;
    }
}

#if !BUSTER_T2_NOFMA
BUSTER_T2_NOINLINE void hand_matvec_f32(size_t n, const float* restrict a, const float* restrict x, float* restrict y)
{
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
    {
        const float* const r = a + i * n;
        float s0 = 0.0f;
        float s1 = 0.0f;
        float s2 = 0.0f;
        float s3 = 0.0f;
        float s4 = 0.0f;
        float s5 = 0.0f;
        float s6 = 0.0f;
        float s7 = 0.0f;
        for (size_t k = 0; k < n; k += 1)
        {
            const float v = x[k];
            s0 += r[k] * v;
            s1 += r[n + k] * v;
            s2 += r[2 * n + k] * v;
            s3 += r[3 * n + k] * v;
            s4 += r[4 * n + k] * v;
            s5 += r[5 * n + k] * v;
            s6 += r[6 * n + k] * v;
            s7 += r[7 * n + k] * v;
        }
        y[i] = s0;
        y[i + 1] = s1;
        y[i + 2] = s2;
        y[i + 3] = s3;
        y[i + 4] = s4;
        y[i + 5] = s5;
        y[i + 6] = s6;
        y[i + 7] = s7;
    }
    for (; i < n; i += 1)
    {
        float s = 0.0f;
        for (size_t k = 0; k < n; k += 1)
        {
            s += a[i * n + k] * x[k];
        }
        y[i] = s;
    }
}

static uint64_t wf_crc_constant(unsigned n)
{
    uint32_t r = 1u;
    for (unsigned i = 0; i < n; i += 1u)
    {
        r = (r << 1) ^ ((r & 0x80000000u) != 0u ? 0x04C11DB7u : 0u);
    }
    uint32_t reflected = 0u;
    for (unsigned bit = 0; bit < 32u; bit += 1u)
    {
        reflected |= ((r >> bit) & 1u) << (31u - bit);
    }
    return (uint64_t)reflected << 1;
}

static inline __m128i wf_crc_fold128(__m128i x, __m128i k)
{
    return _mm_xor_si128(_mm_clmulepi64_si128(x, k, 0x00), _mm_clmulepi64_si128(x, k, 0x11));
}

static inline __m512i wf_crc_fold512(__m512i x, __m512i k)
{
    return _mm512_xor_si512(_mm512_clmulepi64_epi128(x, k, 0x00), _mm512_clmulepi64_epi128(x, k, 0x11));
}

static uint64_t g_crc_k2048[2];
static uint64_t g_crc_k512[2];
static uint64_t g_crc_k128[2];

int hand_crc_constants_ok(void)
{
    g_crc_k2048[0] = wf_crc_constant(2048u + 32u);
    g_crc_k2048[1] = wf_crc_constant(2048u - 32u);
    g_crc_k512[0] = wf_crc_constant(512u + 32u);
    g_crc_k512[1] = wf_crc_constant(512u - 32u);
    g_crc_k128[0] = wf_crc_constant(128u + 32u);
    g_crc_k128[1] = wf_crc_constant(128u - 32u);
    return g_crc_k128[0] == UINT64_C(0x1751997d0) && g_crc_k128[1] == UINT64_C(0x0ccaa009e);
}

BUSTER_T2_NOINLINE uint32_t hand_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n)
{
    if (n >= 16)
    {
        const __m128i k128 = _mm_loadu_si128((const __m128i*)g_crc_k128);
        __m128i x;
        if (n >= 256)
        {
            const __m512i k2048 = _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)g_crc_k2048));
            const __m512i k512 = _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)g_crc_k512));
            __m512i z0 = _mm512_xor_si512(_mm512_loadu_si512(p), _mm512_zextsi128_si512(_mm_cvtsi32_si128((int)crc)));
            __m512i z1 = _mm512_loadu_si512(p + 64);
            __m512i z2 = _mm512_loadu_si512(p + 128);
            __m512i z3 = _mm512_loadu_si512(p + 192);
            p += 256;
            n -= 256;
            while (n >= 256)
            {
                z0 = _mm512_xor_si512(wf_crc_fold512(z0, k2048), _mm512_loadu_si512(p));
                z1 = _mm512_xor_si512(wf_crc_fold512(z1, k2048), _mm512_loadu_si512(p + 64));
                z2 = _mm512_xor_si512(wf_crc_fold512(z2, k2048), _mm512_loadu_si512(p + 128));
                z3 = _mm512_xor_si512(wf_crc_fold512(z3, k2048), _mm512_loadu_si512(p + 192));
                p += 256;
                n -= 256;
            }
            z1 = _mm512_xor_si512(wf_crc_fold512(z0, k512), z1);
            z2 = _mm512_xor_si512(wf_crc_fold512(z1, k512), z2);
            z3 = _mm512_xor_si512(wf_crc_fold512(z2, k512), z3);
            x = _mm512_extracti32x4_epi32(z3, 0);
            x = _mm_xor_si128(wf_crc_fold128(x, k128), _mm512_extracti32x4_epi32(z3, 1));
            x = _mm_xor_si128(wf_crc_fold128(x, k128), _mm512_extracti32x4_epi32(z3, 2));
            x = _mm_xor_si128(wf_crc_fold128(x, k128), _mm512_extracti32x4_epi32(z3, 3));
        }
        else
        {
            x = _mm_xor_si128(_mm_loadu_si128((const __m128i*)p), _mm_cvtsi32_si128((int)crc));
            p += 16;
            n -= 16;
        }
        while (n >= 16)
        {
            x = _mm_xor_si128(wf_crc_fold128(x, k128), _mm_loadu_si128((const __m128i*)p));
            p += 16;
            n -= 16;
        }
        const __m128i low32 = _mm_setr_epi32(~0, 0, ~0, 0);
        __m128i t = _mm_clmulepi64_si128(x, k128, 0x10);
        x = _mm_xor_si128(_mm_srli_si128(x, 8), t);
        t = _mm_srli_si128(x, 4);
        x = _mm_and_si128(x, low32);
        x = _mm_clmulepi64_si128(x, _mm_set_epi64x(0, (long long)UINT64_C(0x163cd6124)), 0x00);
        x = _mm_xor_si128(x, t);
        const __m128i poly = _mm_set_epi64x((long long)UINT64_C(0x1f7011641), (long long)UINT64_C(0x1db710641));
        t = _mm_and_si128(x, low32);
        t = _mm_clmulepi64_si128(t, poly, 0x10);
        t = _mm_and_si128(t, low32);
        t = _mm_clmulepi64_si128(t, poly, 0x00);
        x = _mm_xor_si128(x, t);
        crc = (uint32_t)_mm_extract_epi32(x, 1);
    }
    for (size_t i = 0; i < n; i += 1)
    {
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

BUSTER_T2_NOINLINE size_t hand_compact_u8(uint8_t* restrict out, const uint8_t* restrict in, size_t n, uint8_t t)
{
    const __m512i vt = _mm512_set1_epi8((char)t);
    size_t k = 0;
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        const __m512i x = _mm512_loadu_si512(in + i);
        const __mmask64 m = _mm512_cmplt_epu8_mask(x, vt);
        const unsigned count = (unsigned)_mm_popcnt_u64(m);
        _mm512_mask_storeu_epi8(out + k, _bzhi_u64(~UINT64_C(0), count), _mm512_maskz_compress_epi8(m, x));
        k += count;
    }
    for (; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t hand_compact_u64(uint64_t* restrict out, const uint64_t* restrict in, size_t n, uint64_t t)
{
    const __m512i vt = _mm512_set1_epi64((long long)t);
    size_t k = 0;
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
    {
        const __m512i x = _mm512_loadu_si512(in + i);
        const __mmask8 m = _mm512_cmplt_epu64_mask(x, vt);
        const unsigned count = (unsigned)_mm_popcnt_u32(m);
        _mm512_mask_storeu_epi64(out + k, (__mmask8)_bzhi_u32(0xFFu, count), _mm512_maskz_compress_epi64(m, x));
        k += count;
    }
    for (; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE void hand_lut64(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n)
{
    const __m512i t = _mm512_loadu_si512(table);
    const __m512i low = _mm512_set1_epi8(63);
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        _mm512_storeu_si512(out + i, _mm512_permutexvar_epi8(_mm512_and_si512(_mm512_loadu_si512(in + i), low), t));
    }
    for (; i < n; i += 1)
    {
        out[i] = table[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void hand_lut256(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n)
{
    const __m512i t0 = _mm512_loadu_si512(table);
    const __m512i t1 = _mm512_loadu_si512(table + 64);
    const __m512i t2 = _mm512_loadu_si512(table + 128);
    const __m512i t3 = _mm512_loadu_si512(table + 192);
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        const __m512i index = _mm512_loadu_si512(in + i);
        const __m512i lower = _mm512_permutex2var_epi8(t0, index, t1);
        const __m512i upper = _mm512_permutex2var_epi8(t2, index, t3);
        _mm512_storeu_si512(out + i, _mm512_mask_blend_epi8(_mm512_movepi8_mask(index), lower, upper));
    }
    for (; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

BUSTER_T2_NOINLINE size_t best_compact_masked(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t)
{
    const __m512i vt = _mm512_set1_epi32((int)t);
    size_t k = 0;
    size_t i = 0;
    for (; i + 16 <= n; i += 16)
    {
        const __m512i x = _mm512_loadu_si512(in + i);
        const __mmask16 m = _mm512_cmplt_epu32_mask(x, vt);
        const __m512i packed = _mm512_maskz_compress_epi32(m, x);
        const unsigned count = (unsigned)_mm_popcnt_u32(m);
        _mm512_mask_storeu_epi32(out + k, (__mmask16)_bzhi_u32(0xFFFFu, count), packed);
        k += count;
    }
    for (; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t best_compact_fullstore(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t)
{
    const __m512i vt = _mm512_set1_epi32((int)t);
    size_t k = 0;
    size_t i = 0;
    for (; i + 16 <= n; i += 16)
    {
        const __m512i x = _mm512_loadu_si512(in + i);
        const __mmask16 m = _mm512_cmplt_epu32_mask(x, vt);
        _mm512_storeu_si512(out + k, _mm512_maskz_compress_epi32(m, x));
        k += (unsigned)_mm_popcnt_u32(m);
    }
    for (; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t best_find(const uint8_t* p, size_t n, uint8_t c)
{
    size_t result = n;
    if (n != 0)
    {
        const __m512i vc = _mm512_set1_epi8((char)c);
        const unsigned offset = (unsigned)((uintptr_t)p & 63u);
        const uint8_t* const block = p - offset;
        uint64_t m = _mm512_cmpeq_epi8_mask(_mm512_load_si512(block), vc) >> offset;
        size_t i = 0;
        if (m == 0)
        {
            i = 64u - offset;
            while (i < n)
            {
                m = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i), vc);
                if (m != 0)
                {
                    break;
                }
                i += 64;
            }
        }
        if (m != 0)
        {
            const size_t hit = i + (size_t)_tzcnt_u64(m);
            result = hit < n ? hit : n;
        }
    }
    return result;
}

BUSTER_T2_NOINLINE size_t best_find_x4(const uint8_t* p, size_t n, uint8_t c)
{
    size_t result = n;
    if (n != 0)
    {
        const __m512i vc = _mm512_set1_epi8((char)c);
        const unsigned offset = (unsigned)((uintptr_t)p & 63u);
        uint64_t m = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p - offset), vc) >> offset;
        size_t i = 0;
        if (m == 0)
        {
            i = 64u - offset;
            while (i < n && (((uintptr_t)(p + i)) & 255u) != 0)
            {
                m = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i), vc);
                if (m != 0)
                {
                    break;
                }
                i += 64;
            }
            while (m == 0 && i < n)
            {
                const __mmask64 m0 = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i), vc);
                const __mmask64 m1 = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i + 64), vc);
                const __mmask64 m2 = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i + 128), vc);
                const __mmask64 m3 = _mm512_cmpeq_epi8_mask(_mm512_load_si512(p + i + 192), vc);
                if (_kortestz_mask64_u8(_kor_mask64(m0, m1), _kor_mask64(m2, m3)) == 0)
                {
                    if (m0 != 0)
                    {
                        m = m0;
                    }
                    else if (m1 != 0)
                    {
                        m = m1;
                        i += 64;
                    }
                    else if (m2 != 0)
                    {
                        m = m2;
                        i += 128;
                    }
                    else
                    {
                        m = m3;
                        i += 192;
                    }
                    break;
                }
                i += 256;
            }
        }
        if (m != 0)
        {
            const size_t hit = i + (size_t)_tzcnt_u64(m);
            result = hit < n ? hit : n;
        }
    }
    return result;
}

BUSTER_T2_NOINLINE void best_prefix_u32(uint32_t* a, size_t n)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i last = _mm512_set1_epi32(15);
    __m512i carry = zero;
    size_t i = 0;
    for (; i + 16 <= n; i += 16)
    {
        __m512i x = _mm512_loadu_si512(a + i);
        x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 15));
        x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 14));
        x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 12));
        x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 8));
        _mm512_storeu_si512(a + i, _mm512_add_epi32(x, carry));
        carry = _mm512_add_epi32(carry, _mm512_permutexvar_epi32(last, x));
    }
    uint32_t sum = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(carry));
    for (; i < n; i += 1)
    {
        sum += a[i];
        a[i] = sum;
    }
}

BUSTER_T2_NOINLINE void best_prefix_u8(uint8_t* a, size_t n)
{
    uint8_t index[6][64];
    __mmask64 keep[6];
    for (unsigned step = 0; step < 6u; step += 1u)
    {
        const unsigned shift = 1u << step;
        for (unsigned lane = 0; lane < 64u; lane += 1u)
        {
            index[step][lane] = (uint8_t)(lane >= shift ? lane - shift : 0u);
        }
        keep[step] = ~UINT64_C(0) << shift;
    }
    const __m512i i1 = _mm512_loadu_si512(index[0]);
    const __m512i i2 = _mm512_loadu_si512(index[1]);
    const __m512i i4 = _mm512_loadu_si512(index[2]);
    const __m512i i8 = _mm512_loadu_si512(index[3]);
    const __m512i i16 = _mm512_loadu_si512(index[4]);
    const __m512i i32 = _mm512_loadu_si512(index[5]);
    const __m512i last = _mm512_set1_epi8(63);
    __m512i carry = _mm512_setzero_si512();
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        __m512i x = _mm512_loadu_si512(a + i);
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[0], i1, x));
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[1], i2, x));
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[2], i4, x));
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[3], i8, x));
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[4], i16, x));
        x = _mm512_add_epi8(x, _mm512_maskz_permutexvar_epi8(keep[5], i32, x));
        _mm512_storeu_si512(a + i, _mm512_add_epi8(x, carry));
        carry = _mm512_add_epi8(carry, _mm512_permutexvar_epi8(last, x));
    }
    uint8_t sum = (uint8_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(carry));
    for (; i < n; i += 1)
    {
        sum = (uint8_t)(sum + a[i]);
        a[i] = sum;
    }
}

BUSTER_T2_NOINLINE void best_hist(uint32_t* restrict h, const uint8_t* restrict p, size_t n)
{
    uint32_t t[4][256] __attribute__((aligned(64)));
    memset(t, 0, sizeof(t));
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
    {
        uint64_t w = 0u;
        memcpy(&w, p + i, 8);
        t[0][w & 0xFFu] += 1u;
        t[1][(w >> 8) & 0xFFu] += 1u;
        t[2][(w >> 16) & 0xFFu] += 1u;
        t[3][(w >> 24) & 0xFFu] += 1u;
        t[0][(w >> 32) & 0xFFu] += 1u;
        t[1][(w >> 40) & 0xFFu] += 1u;
        t[2][(w >> 48) & 0xFFu] += 1u;
        t[3][w >> 56] += 1u;
    }
    for (; i < n; i += 1)
    {
        t[0][p[i]] += 1u;
    }
    for (unsigned b = 0; b < 256u; b += 16u)
    {
        __m512i sum = _mm512_loadu_si512(h + b);
        sum = _mm512_add_epi32(sum, _mm512_load_si512(t[0] + b));
        sum = _mm512_add_epi32(sum, _mm512_load_si512(t[1] + b));
        sum = _mm512_add_epi32(sum, _mm512_load_si512(t[2] + b));
        sum = _mm512_add_epi32(sum, _mm512_load_si512(t[3] + b));
        _mm512_storeu_si512(h + b, sum);
    }
}

static const uint8_t g_best_hex_digits[16] = {
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f',
};

BUSTER_T2_NOINLINE void best_lut16(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    const __m512i table = _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)g_best_hex_digits));
    const __m512i low = _mm512_set1_epi8(15);
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        _mm512_storeu_si512(out + i, _mm512_shuffle_epi8(table, _mm512_and_si512(_mm512_loadu_si512(in + i), low)));
    }
    for (; i < n; i += 1)
    {
        out[i] = g_best_hex_digits[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void best_bitrev8(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    const __m512i matrix = _mm512_set1_epi64((long long)UINT64_C(0x8040201008040201));
    size_t i = 0;
    for (; i + 64 <= n; i += 64)
    {
        _mm512_storeu_si512(out + i, _mm512_gf2p8affine_epi64_epi8(_mm512_loadu_si512(in + i), matrix, 0));
    }
    for (; i < n; i += 1)
    {
        uint8_t x = in[i];
        x = (uint8_t)(((x & 0xF0u) >> 4) | ((x & 0x0Fu) << 4));
        x = (uint8_t)(((x & 0xCCu) >> 2) | ((x & 0x33u) << 2));
        x = (uint8_t)(((x & 0xAAu) >> 1) | ((x & 0x55u) << 1));
        out[i] = x;
    }
}

BUSTER_T2_NOINLINE void best_matmul(
    size_t n, const float* restrict a, const float* restrict b, float* restrict c,
    float* restrict pack_a, float* restrict pack_b)
{
    for (size_t i = 0; i < n; i += 6)
    {
        float* const panel = pack_a + i * n;
        for (size_t k = 0; k < n; k += 1)
        {
            for (size_t r = 0; r < 6; r += 1)
            {
                panel[k * 6 + r] = a[(i + r) * n + k];
            }
        }
    }
    for (size_t j = 0; j < n; j += 32)
    {
        for (size_t k = 0; k < n; k += 1)
        {
            _mm512_store_ps(pack_b + k * 32, _mm512_loadu_ps(b + k * n + j));
            _mm512_store_ps(pack_b + k * 32 + 16, _mm512_loadu_ps(b + k * n + j + 16));
        }
        for (size_t i = 0; i < n; i += 6)
        {
            const float* const pa = pack_a + i * n;
            __m512 s00 = _mm512_setzero_ps();
            __m512 s01 = _mm512_setzero_ps();
            __m512 s10 = _mm512_setzero_ps();
            __m512 s11 = _mm512_setzero_ps();
            __m512 s20 = _mm512_setzero_ps();
            __m512 s21 = _mm512_setzero_ps();
            __m512 s30 = _mm512_setzero_ps();
            __m512 s31 = _mm512_setzero_ps();
            __m512 s40 = _mm512_setzero_ps();
            __m512 s41 = _mm512_setzero_ps();
            __m512 s50 = _mm512_setzero_ps();
            __m512 s51 = _mm512_setzero_ps();
            for (size_t k = 0; k < n; k += 1)
            {
                const __m512 b0 = _mm512_load_ps(pack_b + k * 32);
                const __m512 b1 = _mm512_load_ps(pack_b + k * 32 + 16);
                const __m512 a0 = _mm512_set1_ps(pa[k * 6 + 0]);
                const __m512 a1 = _mm512_set1_ps(pa[k * 6 + 1]);
                const __m512 a2 = _mm512_set1_ps(pa[k * 6 + 2]);
                const __m512 a3 = _mm512_set1_ps(pa[k * 6 + 3]);
                const __m512 a4 = _mm512_set1_ps(pa[k * 6 + 4]);
                const __m512 a5 = _mm512_set1_ps(pa[k * 6 + 5]);
                s00 = _mm512_fmadd_ps(a0, b0, s00);
                s01 = _mm512_fmadd_ps(a0, b1, s01);
                s10 = _mm512_fmadd_ps(a1, b0, s10);
                s11 = _mm512_fmadd_ps(a1, b1, s11);
                s20 = _mm512_fmadd_ps(a2, b0, s20);
                s21 = _mm512_fmadd_ps(a2, b1, s21);
                s30 = _mm512_fmadd_ps(a3, b0, s30);
                s31 = _mm512_fmadd_ps(a3, b1, s31);
                s40 = _mm512_fmadd_ps(a4, b0, s40);
                s41 = _mm512_fmadd_ps(a4, b1, s41);
                s50 = _mm512_fmadd_ps(a5, b0, s50);
                s51 = _mm512_fmadd_ps(a5, b1, s51);
            }
            _mm512_storeu_ps(c + (i + 0) * n + j, s00);
            _mm512_storeu_ps(c + (i + 0) * n + j + 16, s01);
            _mm512_storeu_ps(c + (i + 1) * n + j, s10);
            _mm512_storeu_ps(c + (i + 1) * n + j + 16, s11);
            _mm512_storeu_ps(c + (i + 2) * n + j, s20);
            _mm512_storeu_ps(c + (i + 2) * n + j + 16, s21);
            _mm512_storeu_ps(c + (i + 3) * n + j, s30);
            _mm512_storeu_ps(c + (i + 3) * n + j + 16, s31);
            _mm512_storeu_ps(c + (i + 4) * n + j, s40);
            _mm512_storeu_ps(c + (i + 4) * n + j + 16, s41);
            _mm512_storeu_ps(c + (i + 5) * n + j, s50);
            _mm512_storeu_ps(c + (i + 5) * n + j + 16, s51);
        }
    }
}

BUSTER_T2_NOINLINE void best_sort16(uint32_t* a)
{
    const __m512i swap1 = _mm512_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    const __m512i swap2 = _mm512_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
    const __m512i swap4 = _mm512_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3, 12, 13, 14, 15, 8, 9, 10, 11);
    const __m512i flip4 = _mm512_setr_epi32(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m512i flip8 = _mm512_setr_epi32(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8);
    const __m512i flip16 = _mm512_setr_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    __m512i v = _mm512_loadu_si512(a);
    __m512i w;
#define BUSTER_T2_SORT_LAYER(perm, upper) \
    do \
    { \
        w = _mm512_permutexvar_epi32((perm), v); \
        v = _mm512_mask_blend_epi32((__mmask16)(upper), _mm512_min_epu32(v, w), _mm512_max_epu32(v, w)); \
    } while (0)
    BUSTER_T2_SORT_LAYER(swap1, 0xAAAAu);
    BUSTER_T2_SORT_LAYER(flip4, 0xCCCCu);
    BUSTER_T2_SORT_LAYER(swap1, 0xAAAAu);
    BUSTER_T2_SORT_LAYER(flip8, 0xF0F0u);
    BUSTER_T2_SORT_LAYER(swap2, 0xCCCCu);
    BUSTER_T2_SORT_LAYER(swap1, 0xAAAAu);
    BUSTER_T2_SORT_LAYER(flip16, 0xFF00u);
    BUSTER_T2_SORT_LAYER(swap4, 0xF0F0u);
    BUSTER_T2_SORT_LAYER(swap2, 0xCCCCu);
    BUSTER_T2_SORT_LAYER(swap1, 0xAAAAu);
#undef BUSTER_T2_SORT_LAYER
    _mm512_storeu_si512(a, v);
}
#endif
