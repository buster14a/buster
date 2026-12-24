// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Integer constant expressions keep C's types (#5495): an unsigned int result wraps to 32 bits and zero-extends,
// unsigned / % >> and comparisons are unsigned, the usual arithmetic conversions choose the operation's type (long
// holds every unsigned int), a shift takes its left operand's type, and a cast converts to its type, 64-bit ones
// included, and the least long is its own negation (#6216). Each sits in static initializers, case labels, enumerators and array sizes, where clang's values are the
// oracle; uint_fold_main.c prints them. A case value outside int32_t matches a long switch.
#include <stddef.h>

struct UfPair
{
    int a;
    long b;
};

const long uf_long[] = {
    97u - 98,
    -97u,
    1u - 2,
    0u - 1u,
    ~0u,
    0xffffffffu + 1u,
    2147483648u,
    1 - 2u,
    (unsigned)-1,
    3000000000u * 2u,
    1u << 31,
    0x80000000u >> 1,
    (1u - 2) / 2,
    (1u - 2) % 7,
    -1 + 0u,
    (1u - 2) > 0,
    (int)(1u - 2),
    1L - 2u,
    1UL - 2,
    sizeof(int) - 5,
    'a' - 98u,
    -(1u << 31),
    (1u - 2) >> 1,
    -1 >> 1,
    -1 >> 1u,
    1u ? -1 : 0u,
    1 ? -1 : 0,
    (unsigned long)-1 / 2,
    (long)(unsigned)-1,
    (unsigned short)-1 + 0u,
    (signed char)200u,
    (_Bool)0x100000000UL,
    (unsigned)0x123456789UL,
    -1 < 0u,
    -1L < 0u,
    -1 < 0UL,
    sizeof(int) - 5 > 0,
    offsetof(struct UfPair, b) - 9,
    0x7fffffff + 1u,
    65535u * 65537u,
    5u / 0x80000000u,
    0xffffffffu % 10,
    ~0UL >> 63,
    ~0L >> 63,
    -9223372036854775808LL,
    -0x8000000000000000L,
    -(-9223372036854775807L - 1),
    0,
};
const unsigned long uf_ulong = 97u - 98;
const long long uf_llong = 5u - 6;
const unsigned uf_uint = -1;
const int uf_int = 97u - 98;
const short uf_short = 0xffffu + 2u;
const char uf_size1[(unsigned)-1 > 0 ? 3 : 5] = { 0 };
const char uf_size2[(0u - 1) / 0x10000000u] = { 0 };

enum
{
    UF_E1 = (int)(97u - 98),
    UF_E2 = 1u << 4,
    UF_E3 = (1u - 2) > 0,
};
const long uf_enums[] = { UF_E1, UF_E2, UF_E3 };

int uf_case(long v)
{
    int r = 0;
    switch (v)
    {
    case 97u - 98: r = 1; break;
    case -97u: r = 2; break;
    case 0u - 3: r = 3; break;
    case 1L - 2u: r = 4; break;
    case 4294967200: r = 5; break;
    case 0x123456789L: r = 6; break;
    case 7: r = 7; break;
    default: r = -1; break;
    }
    return r;
}

int uf_case_uint(unsigned v)
{
    int r = 0;
    switch (v)
    {
    case -1: r = 1; break;
    case 0u - 2: r = 2; break;
    case (1u - 2) / 2: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

int uf_case_int(int v)
{
    int r = 0;
    switch (v)
    {
    case 1u - 2 > 0: r = 1; break;
    case -1: r = 2; break;
    default: r = -1; break;
    }
    return r;
}
