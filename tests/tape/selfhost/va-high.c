// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: va_arg of records whose first eightbyte is unnamed bit-fields alone (c_builtin_varargs_lower_test.c's
// CBuiltinVaTestHigh, `long : 64; long b;`), of an INTEGER and of an SSE second eightbyte, beside a record of two
// INTEGER ones, while the registers last and past them. clang passes the second eightbyte alone in its class's next
// register and va_arg fetches it to its offset in the record. run's value is clang -O0's.

#include <stdarg.h>
struct High { long : 64; long b; };
struct HighD { int : 32; int : 32; double b; };
struct Low { long a; long b; };
static long take(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long r = 0;
    for (int i = 0; i < n; i += 1)
    {
        if (i % 3 == 0)
        {
            struct High h = va_arg(ap, struct High);
            r = r * 31 + h.b;
        }
        else if (i % 3 == 1)
        {
            struct HighD h = va_arg(ap, struct HighD);
            r = r * 31 + (long)(h.b * 4.0);
        }
        else
        {
            struct Low l = va_arg(ap, struct Low);
            r = r * 31 + l.a * 3 + l.b;
        }
    }
    va_end(ap);
    return r;
}
long run(long x)
{
    struct High h1 = { .b = x * 3 }, h2 = { .b = x - 9 }, h3 = { .b = 77 };
    struct HighD d1 = { .b = 1.25 * (double)x }, d2 = { .b = -2.5 }, d3 = { .b = 3.75 };
    struct Low l1 = { x, 2 }, l2 = { -5, x }, l3 = { 8, 9 };
    long r = take(1, h1);
    r = r * 7 + take(3, h1, d1, l1);
    r = r * 7 + take(9, h1, d1, l1, h2, d2, l2, h3, d3, l3);
    r = r * 7 + take(12, h3, d3, l3, h2, d2, l2, h1, d1, l1, h2, d2, l2);
    return r;
}
