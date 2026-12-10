// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this callee is cross-linked with the other compiler's caller.

#include "wide.h"

wide_unsigned wide_combine(wide_unsigned a, long b, wide_unsigned c)
{
    return (a << 3) + (wide_unsigned)b + (c >> 1);
}

// The fourth 128-bit value has one register left, so it and every later one are on the stack.
wide_signed wide_stacked(long a, wide_signed b, wide_signed c, wide_signed d, wide_signed e, long f)
{
    return b * 2 - c + d * 3 - e + a + f;
}

// Division and remainder by __divti3, __modti3, __udivti3 and __umodti3.
wide_signed wide_divide(wide_signed a, wide_signed b, wide_signed* remainder)
{
    *remainder = a % b;
    return a / b;
}

wide_unsigned wide_divide_unsigned(wide_unsigned a, wide_unsigned b, wide_unsigned* remainder)
{
    *remainder = a % b;
    return a / b;
}

// Each parameter stored as received: nine floating ones, the last on the stack, and integers between them.
void wide_narrowed(struct wide_narrow* out, long a, double b, float c, int d, long double e, unsigned char f, double g, long h, float i, double j, double k, double l, double m,
                   double n)
{
    out->a = a;
    out->b = b;
    out->c = c;
    out->d = d;
    out->e = e;
    out->f = f;
    out->g = g;
    out->h = h;
    out->i = i;
    out->j = j;
    out->k = k;
    out->l = l;
    out->m = m;
    out->n = n;
}
