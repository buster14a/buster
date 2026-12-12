// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the intrinsic headers' narrowing conversions, which clang's headers write as a __builtin_convertvector to a
// vector of fewer than 16 bytes widened by a __builtin_shufflevector with its zero (c_check_program_batch.c's
// _mm_cvtepi32_epi8): the truncations of 16-, 32- and 64-bit elements from 16, 32 and 64 bytes into fewer than 16 bytes,
// each result's 16 bytes (zeros past the converted ones) mixed into run's value, clang -O0's, for the test's x86-64-v4.
#include <immintrin.h>
#include <stdint.h>

static uint64_t narrowing_mix(uint64_t h, __m128i v)
{
    uint64_t lanes[2];
    _mm_storeu_si128((__m128i*)lanes, v);
    return (h ^ lanes[0]) * 0x100000001b3u + lanes[1] * 31u;
}

long run(long x)
{
    uint64_t seeds[8];
    for (uint32_t i = 0; i < 8; i += 1)
    {
        seeds[i] = (uint64_t)x * 0x9e3779b97f4a7c15u + i * 0x0123456789abcdefu;
        seeds[i] ^= seeds[i] >> 29;
    }
    const __m128i a = _mm_loadu_si128((const __m128i*)seeds);
    const __m256i b = _mm256_loadu_si256((const __m256i*)seeds);
    const __m512i c = _mm512_loadu_si512((const void*)seeds);
    uint64_t h = 0;
    h = narrowing_mix(h, _mm_cvtepi32_epi8(a));
    h = narrowing_mix(h, _mm_cvtepi32_epi16(a));
    h = narrowing_mix(h, _mm_cvtepi64_epi8(a));
    h = narrowing_mix(h, _mm_cvtepi64_epi16(a));
    h = narrowing_mix(h, _mm_cvtepi64_epi32(a));
    h = narrowing_mix(h, _mm_cvtepi16_epi8(a));
    h = narrowing_mix(h, _mm256_cvtepi32_epi8(b));
    h = narrowing_mix(h, _mm256_cvtepi64_epi8(b));
    h = narrowing_mix(h, _mm256_cvtepi64_epi16(b));
    h = narrowing_mix(h, _mm512_cvtepi64_epi8(c));
    return (long)h;
}
