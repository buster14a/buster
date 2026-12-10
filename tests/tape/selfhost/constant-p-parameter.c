// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_constant_p of a parameter, const or not, as linux/swab.h's __swab asks of its const one in an
// always-inline function: clang -O0 and the full pipeline answer 0, a parameter having no initializer to read (clang
// -O2's answer after inlining may be 1). run's values are clang -O0's.
static inline __attribute__((always_inline)) unsigned long swab(const unsigned long y)
{
    return __builtin_constant_p(y) ? 1u : (unsigned long)__builtin_bswap64(y) >> 56;
}
static long ask(const long y, const double z, int* const p, register const int r, long plain)
{
    const long answers = (__builtin_constant_p(y) ? 1 : 2) + (__builtin_constant_p(z) ? 10 : 20) + (__builtin_constant_p(p) ? 100 : 200);
    return answers + (__builtin_constant_p(r) ? 1000 : 2000) + (__builtin_constant_p(plain) ? 10000 : 20000) + y + (long)z + *p + r;
}
long run(long x)
{
    int k = (int)x;
    return (long)swab((unsigned long)x) + ask(3, 2.5, &k, 4, x) * 10;
}
