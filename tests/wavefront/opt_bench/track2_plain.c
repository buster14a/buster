// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Restored Track-2 plain loops (#5521 M0.1), verbatim from:
//   - buster-performance docs/measurements/optimizing-path-design-2026-12-12/ceilings/plain.c
//   - buster-performance docs/measurements/wavefront-opt-review-2026-12-12/ceilings/naive.c
// Compiled once normally and (for clang) a second time with -ffp-contract=off -DBUSTER_T2_NOFMA=1.
#include "track2.h"

#ifndef BUSTER_T2_NOFMA
#define BUSTER_T2_NOFMA 0
#endif

#if BUSTER_T2_NOFMA
#define BUSTER_T2_FN(name) name##_nofma
#else
#define BUSTER_T2_FN(name) name
#endif

#define BUSTER_T2_NOINLINE __attribute__((noinline))

BUSTER_T2_NOINLINE void BUSTER_T2_FN(plain_matmul_f32)(size_t n, const float* restrict a, const float* restrict b, float* restrict c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            float s = 0.0f;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

BUSTER_T2_NOINLINE void BUSTER_T2_FN(plain_matmul_f64)(size_t n, const double* restrict a, const double* restrict b, double* restrict c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            double s = 0.0;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

BUSTER_T2_NOINLINE void BUSTER_T2_FN(plain_fir_f32)(float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps)
{
    for (size_t i = 0; i < outputs; i += 1)
    {
        float s = 0.0f;
        for (size_t j = 0; j < taps; j += 1)
        {
            s += h[j] * x[i + j];
        }
        y[i] = s;
    }
}

#if !BUSTER_T2_NOFMA
BUSTER_T2_NOINLINE void plain_matvec_f32(size_t n, const float* restrict a, const float* restrict x, float* restrict y)
{
    for (size_t i = 0; i < n; i += 1)
    {
        float s = 0.0f;
        for (size_t k = 0; k < n; k += 1)
        {
            s += a[i * n + k] * x[k];
        }
        y[i] = s;
    }
}

BUSTER_T2_NOINLINE uint32_t plain_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

BUSTER_T2_NOINLINE size_t plain_compact_u8(uint8_t* restrict out, const uint8_t* restrict in, size_t n, uint8_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t plain_compact_u64(uint64_t* restrict out, const uint64_t* restrict in, size_t n, uint64_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE void plain_lut64(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void plain_lut256(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

BUSTER_T2_NOINLINE size_t naive_compact(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t naive_compact_branchless(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        out[k] = in[i];
        k += in[i] < t;
    }
    return k;
}

BUSTER_T2_NOINLINE size_t naive_find(const uint8_t* p, size_t n, uint8_t c)
{
    size_t i;
    for (i = 0; i < n; i += 1)
    {
        if (p[i] == c)
        {
            break;
        }
    }
    return i;
}

BUSTER_T2_NOINLINE void naive_prefix_u32(uint32_t* a, size_t n)
{
    for (size_t i = 1; i < n; i += 1)
    {
        a[i] += a[i - 1];
    }
}

BUSTER_T2_NOINLINE void naive_prefix_u8(uint8_t* a, size_t n)
{
    for (size_t i = 1; i < n; i += 1)
    {
        a[i] = (uint8_t)(a[i] + a[i - 1]);
    }
}

BUSTER_T2_NOINLINE void naive_hist(uint32_t* restrict h, const uint8_t* restrict p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        h[p[i]] += 1u;
    }
}

static const uint8_t g_naive_hex_digits[16] = {
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f',
};

BUSTER_T2_NOINLINE void naive_lut16(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = g_naive_hex_digits[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void naive_bitrev8(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        uint8_t x = in[i];
        x = (uint8_t)(((x & 0xF0u) >> 4) | ((x & 0x0Fu) << 4));
        x = (uint8_t)(((x & 0xCCu) >> 2) | ((x & 0x33u) << 2));
        x = (uint8_t)(((x & 0xAAu) >> 1) | ((x & 0x55u) << 1));
        out[i] = x;
    }
}

BUSTER_T2_NOINLINE uint32_t naive_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

BUSTER_T2_NOINLINE void naive_matmul_ijk(size_t n, const float* restrict a, const float* restrict b, float* restrict c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            float s = 0.0f;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

BUSTER_T2_NOINLINE void naive_matmul_ikj(size_t n, const float* restrict a, const float* restrict b, float* restrict c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t k = 0; k < n; k += 1)
        {
            const float x = a[i * n + k];
            for (size_t j = 0; j < n; j += 1)
            {
                c[i * n + j] += x * b[k * n + j];
            }
        }
    }
}

BUSTER_T2_NOINLINE void naive_sort16(uint32_t* a)
{
    for (int i = 1; i < 16; i += 1)
    {
        const uint32_t x = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > x)
        {
            a[j + 1] = a[j];
            j -= 1;
        }
        a[j + 1] = x;
    }
}
#endif
