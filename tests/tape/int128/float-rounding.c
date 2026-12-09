// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: 128-bit constants converted to the floating types fold with one rounding, as __floattisf and the full pipeline
// make it (#4208): through a double, 2^62 + 2^38 + 1 would round to 2^62 + 2^38 and then, a tie, to 2^62 as a float.
union Bits
{
    float f;
    unsigned u;
};

static const double big = (double)((unsigned __int128)1 << 100);
static const __int128 back = (__int128)-1.5e30;

long run(long x)
{
    union Bits bits = { (float)(__int128)0x4000004000000001LL };
    const long double wide = (long double)(((unsigned __int128)0xfedcba9876543210ULL << 64) | 0x0123456789abcdefULL);
    return (long)bits.u + x + (long)(big * 0x1p-90) + (long)(back >> 64) + (long)(wide * 0x1p-100L);
}
