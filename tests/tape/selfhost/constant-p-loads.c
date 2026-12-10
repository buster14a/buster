// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_constant_p of an argument that reads a parameter (const or not) or a local variable that
// isn't const, every operand evaluated, as linux/swab.h's __swab16p and __swahw32p ask of `*p` and `(__u32)(*p)`:
// clang -O0 and the full pipeline answer 0, the full pipeline evaluating the argument's loads (a volatile one's isn't:
// an effect). run's values are clang -O0's.
typedef unsigned short u16;
typedef unsigned int u32;
static inline u16 swab16p(const u16* p)
{
    return (u16)(__builtin_constant_p(*p) ? 1u : (u32)__builtin_bswap16(*p));
}
static inline u32 swahw32p(const u32* p)
{
    return __builtin_constant_p((u32)(*p)) ? 1u : ((u32)(*p) << 16 | (u32)(*p) >> 16);
}
static long ask(int* p, const u16* h, volatile int* v, long plain, const long fixed)
{
    long local = plain + 1;
    volatile long seen = plain;
    const long answers = (__builtin_constant_p(p[1]) ? 1 : 2) + (__builtin_constant_p(*(p + 1) * 3 - 1) ? 10 : 20) + (__builtin_constant_p((long)*h << 2) ? 100 : 200);
    const long more = (__builtin_constant_p(*v) ? 1000 : 2000) + (__builtin_constant_p(~local ^ plain) ? 10000 : 20000) + (__builtin_constant_p(!*p) ? 100000 : 200000);
    return answers + more + (__builtin_constant_p(fixed * 2) ? 1000000 : 2000000) + (__builtin_constant_p(seen + 1) ? 10000000 : 20000000) + p[1] + *h + *v + fixed;
}
long run(long x)
{
    u16 h = (u16)x;
    u32 w = (u32)x * 65537u;
    int pair[2] = { (int)x, (int)x * 3 };
    volatile int v = (int)x + 7;
    return (long)swab16p(&h) + (long)swahw32p(&w) * 3 + ask(pair, &h, &v, x, x - 2) * 7;
}
