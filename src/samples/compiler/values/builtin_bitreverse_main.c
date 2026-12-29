// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Exercises builtin_bitreverse.c and prints values for differential comparison against clang (#6753).
#include "builtin_bitreverse.h"
#include <stdio.h>

int main(void)
{
    for (const BrTyped* t = br_typed; t->text != 0; t += 1)
    {
        printf("type %s %d %lu %lu\n", t->text, t->kind, t->size, t->alignment);
    }
    printf("init %02x %04x %08x %016lx\n", br_init8, br_init16, br_init32, br_init64);
    printf("init_conv %02x %04x %08x %016lx\n", br_init8_conv, br_init16_conv, br_init32_conv, br_init64_conv);
    printf("desig %u %u %u %u\n", br_desig[0], br_desig[2], br_desig[4], br_desig[7]);
    printf("ice %d %d %d\n", br_arr_len(), br_bf_width_sum(13u, 6u), br_enum_check());
    printf("const %02x %04x %08x %016lx\n", br_const8(), br_const16(), br_const32(), br_const64());

    unsigned long h8 = 0UL;
    for (unsigned i = 0u; i < 256u; i += 1u)
    {
        const unsigned char r = br_rev8((unsigned char)i);
        const unsigned char rr = br_rev8(r);
        h8 = h8 * 131UL + (unsigned long)r + ((unsigned long)(rr ^ (unsigned char)i) << 16);
    }
    unsigned long h16 = 0UL;
    for (unsigned bit = 0u; bit < 16u; bit += 1u)
    {
        const unsigned short x = (unsigned short)(1u << bit);
        const unsigned short r = br_rev16(x);
        const unsigned short rr = br_rev16(r);
        h16 = h16 * 131UL + (unsigned long)r + ((unsigned long)(rr ^ x) << 20);
    }
    const unsigned short s16[] = { 0x0000u, 0xffffu, 0x00ffu, 0xff00u, 0x1234u, 0x5aa5u, 0x8001u, 0x0040u };
    for (unsigned i = 0u; i < sizeof(s16) / sizeof(s16[0]); i += 1u)
    {
        h16 = h16 * 131UL + (unsigned long)br_rev16(s16[i]);
    }

    unsigned long h32 = 0UL;
    for (unsigned bit = 0u; bit < 32u; bit += 1u)
    {
        const unsigned int x = 1u << bit;
        const unsigned int r = br_rev32(x);
        const unsigned int rr = br_rev32(r);
        h32 = h32 * 131UL + (unsigned long)r + ((unsigned long)(rr ^ x) << 32);
    }
    const unsigned int s32[] = { 0x00000000u, 0xffffffffu, 0x12345678u, 0xdeadbeefu, 0x0000f000u, 0x80000001u };
    for (unsigned i = 0u; i < sizeof(s32) / sizeof(s32[0]); i += 1u)
    {
        h32 = h32 * 131UL + (unsigned long)br_rev32(s32[i]);
    }

    unsigned long h64 = 0UL;
    for (unsigned bit = 0u; bit < 64u; bit += 1u)
    {
        const unsigned long x = 1UL << bit;
        const unsigned long r = br_rev64(x);
        const unsigned long rr = br_rev64(r);
        h64 = h64 * 131UL + r + (rr ^ x);
    }
    const unsigned long s64[] = {
        0x0000000000000000UL,
        0xffffffffffffffffUL,
        0x0123456789abcdefUL,
        0xfedcba9876543210UL,
        0x8000000000000001UL,
        0x0000000100000000UL,
    };
    for (unsigned i = 0u; i < sizeof(s64) / sizeof(s64[0]); i += 1u)
    {
        h64 = h64 * 131UL + br_rev64(s64[i]);
    }
    printf("rt %016lx %016lx %016lx %016lx\n", h8, h16, h32, h64);

    printf("sw %d %d %d %d %d\n",
           br_switch(0x80UL), br_switch(0x8000UL), br_switch(0x1e6a2c48UL), br_switch(0xf7b3d591e6a2c480UL), br_switch(7UL));

    const BrFields f = { .u3 = 5u, .s5 = -9, .u11 = 0x5a3u, .u20 = 0xabcdeu };
    printf("conv %016lx %016lx\n",
           br_conversions(-3, -1025, -0x12345, -0x123456789L, -0x102030405060708LL, 0xfedcba9876543210ULL, 1, 0x9e37u, &f),
           br_conversions(127, 32767, 0x7fffffff, 0x100000001L, 0LL, 0ULL, 0, 0x0000u, &f));

    unsigned long p = 0x123456789abcdef0UL;
    volatile unsigned long vp = 0x0f1e2d3c4b5a6978UL;
    unsigned calls = 0u;
    const unsigned long once_r = br_once(&p, &vp, &calls);
    printf("once %016lx %016lx %u\n", once_r, p, calls);

    unsigned counter = 0u;
    const unsigned long uneval_r = br_uneval_once(&counter);
    printf("uneval %lu %u\n", uneval_r, counter);

    printf("deep %016lx %016lx\n",
           br_deep(0x0123456789abcdefUL, 0xfedcba9876543210UL, 0x1122334455667788UL, 0x8000000000000001UL),
           br_inline_mix(0x0123456789abcdefUL, 13u));
    return 0;
}
