// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The SHA-256 implementation shared by fetch-suite and the corpus checks. Only call it on hosts
// with SHA, SSSE3 and SSE4.1. The target attribute confines those instructions to suite_hash_blocks.
#pragma once

#include <immintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct SuiteHash SuiteHash;
struct SuiteHash
{
    uint32_t state[8];
    uint64_t bytes;
    uint8_t tail[64];
};

static const uint32_t suite_hash_constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74,
    0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
    0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e,
    0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

// SHA-256's compression (FIPS 180-4) of whole blocks with the SHA extensions, whose rounds take the state as ABEF and CDGH.
__attribute__((target("sha,sse4.1,ssse3"))) static void suite_hash_blocks(uint32_t state[8], const uint8_t* bytes, size_t blocks)
{
    const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bll, 0x0405060700010203ll);
    const __m128i low = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)(const void*)state), 0xb1);
    const __m128i high = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)(const void*)(state + 4)), 0x1b);
    __m128i abef = _mm_alignr_epi8(low, high, 8);
    __m128i cdgh = _mm_blend_epi16(high, low, 0xf0);
    for (size_t b = 0; b < blocks; b += 1)
    {
        const __m128i abef_before = abef;
        const __m128i cdgh_before = cdgh;
        __m128i words[4];
        for (uint32_t i = 0; i < 16; i += 1)
        {
            if (i < 4)
            {
                words[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(const void*)(bytes + b * 64 + i * 16)), swap);
            }
            else
            {
                const __m128i before = _mm_alignr_epi8(words[(i + 3) & 3], words[(i + 2) & 3], 4);
                const __m128i sum = _mm_add_epi32(_mm_sha256msg1_epu32(words[i & 3], words[(i + 1) & 3]), before);
                words[i & 3] = _mm_sha256msg2_epu32(sum, words[(i + 3) & 3]);
            }
            const __m128i keyed = _mm_add_epi32(words[i & 3], _mm_loadu_si128((const __m128i*)(const void*)(suite_hash_constants + i * 4)));
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, keyed);
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(keyed, 0x0e));
        }
        abef = _mm_add_epi32(abef, abef_before);
        cdgh = _mm_add_epi32(cdgh, cdgh_before);
    }
    const __m128i first = _mm_shuffle_epi32(abef, 0x1b);
    const __m128i second = _mm_shuffle_epi32(cdgh, 0xb1);
    _mm_storeu_si128((__m128i*)(void*)state, _mm_blend_epi16(first, second, 0xf0));
    _mm_storeu_si128((__m128i*)(void*)(state + 4), _mm_alignr_epi8(second, first, 8));
}

static void suite_hash_begin(SuiteHash* hash)
{
    *hash = (SuiteHash){ .state = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 } };
}

static void suite_hash_add(SuiteHash* hash, const void* data, size_t size)
{
    const uint8_t* bytes = data;
    const size_t used = hash->bytes % 64;
    hash->bytes += size;
    if (used != 0)
    {
        const size_t taken = size < 64 - used ? size : 64 - used;
        memcpy(hash->tail + used, bytes, taken);
        bytes += taken;
        size -= taken;
        if (used + taken == 64)
        {
            suite_hash_blocks(hash->state, hash->tail, 1);
        }
    }
    suite_hash_blocks(hash->state, bytes, size / 64);
    if (size % 64 != 0)
    {
        memcpy(hash->tail, bytes + size / 64 * 64, size % 64);
    }
}

static void suite_hash_end(SuiteHash* hash, char hex[65])
{
    const uint64_t bits = hash->bytes * 8;
    const size_t used = hash->bytes % 64;
    uint8_t end[128] = { 0x80 };
    const size_t padding = (used < 56 ? 56 : 120) - used;
    for (uint32_t i = 0; i < 8; i += 1)
    {
        end[padding + i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    suite_hash_add(hash, end, padding + 8);
    for (uint32_t i = 0; i < 8; i += 1)
    {
        snprintf(hex + 8 * i, 9, "%08x", hash->state[i]);
    }
}
