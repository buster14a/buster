// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 6.7.6.3 [static N] minimum-extent parameter contract fixtures (#5521 M0.1, #4970, #4971).
// Compiled and verified under CI clang (-O0/-O2/-O3) and Wavefront -O0 (C17 [static N] fixed in #5533 for #5531).
#include "track2.h"

#define BUSTER_T2_NOINLINE __attribute__((noinline))

BUSTER_T2_NOINLINE void t4_lut16_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 16], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void t4_lut64_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 64], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void t4_lut256_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 256], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

BUSTER_T2_NOINLINE uint32_t t5_crc_c17_static256(const uint32_t table[static 256], uint32_t crc, const uint8_t* restrict p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}
