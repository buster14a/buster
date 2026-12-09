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
    return errors;
}
