// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: 16-byte vectors and records a vector register holds whole (c_builtin_varargs_lower_test.c's
// CBuiltinVaTestVector) passed to a variadic function and fetched by va_arg, beside doubles and a record of two
// INTEGER eightbytes, while the vector registers last and past them, where they come from the overflow area at 16
// bytes' alignment. run's value is clang -O0's.

#include <stdarg.h>
typedef double V __attribute__((vector_size(16)));
typedef int I __attribute__((vector_size(16)));
struct S { V v; };
struct P { long a; long b; };
long take(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long r = 0;
    for (int i = 0; i < n; i += 1)
    {
        if (i % 4 == 0)
        {
            struct S s = va_arg(ap, struct S);
            r = r * 31 + (long)(s.v[0] * 8.0) + (long)(s.v[1] * 4.0);
        }
        else if (i % 4 == 1)
        {
            I v = va_arg(ap, I);
            r = r * 31 + v[0] + v[1] * 3 + v[2] * 5 + v[3] * 7;
        }
        else if (i % 4 == 2)
        {
            double d = va_arg(ap, double);
            r = r * 31 + (long)(d * 2.0);
        }
        else
        {
            struct P p = va_arg(ap, struct P);
            r = r * 31 + p.a + p.b * 3;
        }
    }
    va_end(ap);
    return r;
}
long run(long x)
{
    struct S s1 = { { 1.25 * (double)x, -3.5 } }, s2 = { { 7.0, (double)x } };
    I i1 = { (int)x, 2, 3, 4 }, i2 = { -1, (int)x * 9, 0, 8 };
    struct P p1 = { x, 5 }, p2 = { -6, x };
    long r = take(1, s1);
    r = r * 7 + take(4, s1, i1, 2.5, p1);
    r = r * 7 + take(8, s1, i1, 2.5, p1, s2, i2, -1.5, p2);
    r = r * 7 + take(16, s1, i1, 2.5, p1, s2, i2, -1.5, p2, s2, i1, 0.5, p1, s1, i2, (double)x, p2);
    return r;
}
