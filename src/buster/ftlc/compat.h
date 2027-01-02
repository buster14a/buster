// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What buster uses of clang's language and headers and ftlc (https://github.com/rysana-os/ftlc) doesn't have, for a build with that compiler:
// `-include src/buster/ftlc/compat.h -Isrc/buster/ftlc` (docs/commands/build.md, "With ftlc"). No other build reads this file.
#pragma once

#if !defined(__FTLC__)
#error "compat.h is for builds with ftlc"
#endif

#include <immintrin.h>
#include <stdint.h>

// Linux's numbers that ftlc's headers leave out.
#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif
#ifndef __WALL
#define __WALL 0x40000000
#endif

#define BUSTER_FTLC_INLINE static inline __attribute__((always_inline, unused))

// Returns what was there, as clang's does.
#define BUSTER_FTLC_FETCH_PICK(pointer, value, order, better) \
    ({ \
        __typeof__(pointer) buster_ftlc_at = (pointer); \
        const __typeof__(*buster_ftlc_at) buster_ftlc_value = (value); \
        __typeof__(*buster_ftlc_at) buster_ftlc_old = __atomic_load_n(buster_ftlc_at, __ATOMIC_RELAXED); \
        while (!__atomic_compare_exchange_n(buster_ftlc_at, &buster_ftlc_old, buster_ftlc_value better buster_ftlc_old ? buster_ftlc_value : buster_ftlc_old, true, \
                                            (order), __ATOMIC_RELAXED)) \
        { \
        } \
        buster_ftlc_old; \
    })
#define __atomic_fetch_max(pointer, value, order) BUSTER_FTLC_FETCH_PICK(pointer, value, order, >)
#define __atomic_fetch_min(pointer, value, order) BUSTER_FTLC_FETCH_PICK(pointer, value, order, <)

// The largest of 16 unsigned bytes.
BUSTER_FTLC_INLINE uint8_t _mm_reduce_max_epu8(__m128i bytes)
{
    const __m128i eight = _mm_max_epu8(bytes, _mm_srli_si128(bytes, 8));
    const __m128i four = _mm_max_epu8(eight, _mm_srli_si128(eight, 4));
    const __m128i two = _mm_max_epu8(four, _mm_srli_si128(four, 2));
    return (uint8_t)_mm_cvtsi128_si32(_mm_max_epu8(two, _mm_srli_si128(two, 1)));
}

// The engine asks for the set bits of eight 32-bit lanes alone.
#define __builtin_elementwise_popcount(lanes) ((__typeof__(lanes))buster_ftlc_popcount((__m256i)(lanes)))
#if defined(__AVX512F__)
BUSTER_FTLC_INLINE __m256i buster_ftlc_popcount(__m256i lanes)
{
    return _mm256_popcnt_epi32(lanes);
}

// By their definitions, from the instructions that ftlc's <immintrin.h> has. For x86-64-v3 isa.h defines them itself.
BUSTER_FTLC_INLINE __mmask8 _mm256_testn_epi32_mask(__m256i a, __m256i b)
{
    return _mm256_cmpeq_epi32_mask(_mm256_and_si256(a, b), _mm256_setzero_si256());
}

BUSTER_FTLC_INLINE __mmask8 _mm256_mask_testn_epi32_mask(__mmask8 keep, __m256i a, __m256i b)
{
    return _mm256_mask_cmpeq_epi32_mask(keep, _mm256_and_si256(a, b), _mm256_setzero_si256());
}

BUSTER_FTLC_INLINE __mmask8 _mm256_test_epi64_mask(__m256i a, __m256i b)
{
    return _mm256_cmpneq_epi64_mask(_mm256_and_si256(a, b), _mm256_setzero_si256());
}

BUSTER_FTLC_INLINE __mmask8 _mm256_mask_test_epi64_mask(__mmask8 keep, __m256i a, __m256i b)
{
    return _mm256_mask_cmpneq_epi64_mask(keep, _mm256_and_si256(a, b), _mm256_setzero_si256());
}

BUSTER_FTLC_INLINE __m256i _mm256_maskz_permutex2var_epi8(__mmask32 keep, __m256i a, __m256i at, __m256i b)
{
    return _mm256_maskz_mov_epi8(keep, _mm256_permutex2var_epi8(a, at, b));
}

BUSTER_FTLC_INLINE __m512i _mm512_maskz_cvtepu8_epi32(__mmask16 keep, __m128i bytes)
{
    return _mm512_maskz_mov_epi32(keep, _mm512_cvtepu8_epi32(bytes));
}

BUSTER_FTLC_INLINE __m512i _mm512_mask_broadcastq_epi64(__m512i otherwise, __mmask8 keep, __m128i lane)
{
    return _mm512_mask_mov_epi64(otherwise, keep, _mm512_broadcastq_epi64(lane));
}
#else
// By a table of the 16 values of half a byte, then the sum of each lane's bytes: _mm256_popcnt_epi32 would be an AVX-512 instruction here, too.
BUSTER_FTLC_INLINE __m256i buster_ftlc_popcount(__m256i lanes)
{
    const __m256i counts = _mm256_setr_epi8(0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4, 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4);
    const __m256i low = _mm256_set1_epi8(15);
    const __m256i bytes = _mm256_add_epi8(_mm256_shuffle_epi8(counts, _mm256_and_si256(lanes, low)),
                                          _mm256_shuffle_epi8(counts, _mm256_and_si256(_mm256_srli_epi16(lanes, 4), low)));
    return _mm256_madd_epi16(_mm256_maddubs_epi16(bytes, _mm256_set1_epi8(1)), _mm256_set1_epi16(1));
}

// ftlc keeps an __m512i in a zmm register whatever -march says, and its loads, stores and lanes are AVX-512 instructions then. Any other vector of 64 bytes
// is two ymm registers, so isa.h's operations for x86-64-v3 get one of those by that name.
typedef long long BusterFtlcM512i __attribute__((vector_size(64), may_alias));
#define __m512i BusterFtlcM512i
#endif
