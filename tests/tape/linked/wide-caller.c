// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this caller is cross-linked with the other compiler's callee.

#include "wide.h"

static int same(wide_unsigned a, unsigned long high, unsigned long low)
{
    return (unsigned long)(a >> 64) == high && (unsigned long)a == low;
}

int main(void)
{
    const wide_unsigned big = ((wide_unsigned)0x0123456789abcdefull << 64) | 0xfedcba9876543210ull;
    int errors = 0;
    errors += !same(wide_combine(big, 7, big >> 3), 0x092c5f92c5f92c5eull, 0xf6d3a06d3a06d3a8ull);
    errors += !same((wide_unsigned)wide_stacked(1, -((wide_signed)5 << 70), (wide_signed)big, 5, -3, 9), 0xfedcba9876542f90ull, 0x0123456789abce0cull);
    wide_signed remainder = 0;
    const wide_signed quotient = wide_divide(-(wide_signed)big, 1000000007, &remainder);
    errors += quotient * 1000000007 + remainder != -(wide_signed)big || remainder > 0 || remainder <= -1000000007;
    wide_unsigned unsigned_remainder = 0;
    const wide_unsigned unsigned_quotient = wide_divide_unsigned(big, (wide_unsigned)1 << 66 | 3, &unsigned_remainder);
    errors += unsigned_quotient * ((wide_unsigned)1 << 66 | 3) + unsigned_remainder != big || unsigned_remainder >= ((wide_unsigned)1 << 66 | 3);
    errors += quotient / 3 * 3 + quotient % 3 != quotient;
    // 128-bit integers for parameters of other types (#4252): converted as the casts convert them, the floating ones by
    // libgcc's helpers, called while the arguments before them wait in their registers.
    // (Values of a call, which no conversion's warning reads: big * 5 and -big / 3.)
    const wide_unsigned u = wide_combine(big, 0, 0) / 8u * 5u;
    const wide_signed s = -(wide_signed)(u / 5u) / 3;
    struct wide_narrow implicit;
    struct wide_narrow cast;
    wide_narrowed(&implicit, s, s, u, u, s, u, u, s, s, u, s, u, s, u);
    wide_narrowed(&cast, (long)s, (double)s, (float)u, (int)u, (long double)s, (unsigned char)u, (double)u, (long)s, (float)s, (double)u, (double)s, (double)u,
                  (double)s, (double)u);
    errors += implicit.a != cast.a || implicit.b != cast.b || implicit.c != cast.c || implicit.d != cast.d || implicit.e != cast.e;
    errors += implicit.f != cast.f || implicit.g != cast.g || implicit.h != cast.h || implicit.i != cast.i || implicit.j != cast.j;
    errors += implicit.k != cast.k || implicit.l != cast.l || implicit.m != cast.m || implicit.n != cast.n;
    errors += cast.b != -0x1.845c8a0ce5129p+118 || cast.f != (unsigned char)u || cast.n != (double)u;
    return errors;
}
