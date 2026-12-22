// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Callee side of the variadic long-double argument conversion fixture (#5575). Named long-double parameters
// receive the caller's converted scalar arguments; trailing long-double arguments are read from the 16-byte
// stack slots by va_arg, after register and stack fixed parameters of both classes. variadic_long_double_caller.c
// calls these functions and prints the results; the values suite links every pairing of both files' builds.

#include <stdarg.h>
#include "variadic_long_double.h"

long double vld_ld_pair(long double a, long double b, ...)
{
    va_list ap;
    va_start(ap, b);
    const long double c = va_arg(ap, long double);
    va_end(ap);
    return a + b * 2.0L + c * 0.5L;
}

long double vld_ld_many(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7,
                        long double x, int a8, ...)
{
    va_list ap;
    va_start(ap, a8);
    const long double y = va_arg(ap, long double);
    va_end(ap);
    return (long double)a0 + (long double)a1 + (long double)a2 + (long double)a3 + (long double)a4 +
           (long double)a5 + (long double)a6 + (long double)a7 + x + (long double)a8 + y;
}

long double vld_var_ld(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long double sum = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        sum += va_arg(ap, long double);
    }
    va_end(ap);
    return sum;
}

long double vld_var_big(int which, int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long double picked = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        const long double v = va_arg(ap, long double);
        if (i == which)
        {
            picked = v;
        }
    }
    va_end(ap);
    return picked;
}

long double vld_var_mixed(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long double total = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        const double d = va_arg(ap, double);
        const long double l = va_arg(ap, long double);
        const long long s = va_arg(ap, long long);
        const unsigned long long u = va_arg(ap, unsigned long long);
        total += l + (long double)d * 0.25L + (long double)s + (long double)u;
    }
    va_end(ap);
    return total;
}

long double vld_var_copy(int n, ...)
{
    va_list ap;
    va_list other;
    va_start(ap, n);
    va_copy(other, ap);
    long double sum = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        const long double a = va_arg(ap, long double);
        const long double b = va_arg(other, long double);
        sum += a + b;
    }
    va_end(other);
    va_end(ap);
    return sum;
}

long double vld_fixed_int(long long a, unsigned long long b, int c, unsigned int d, ...)
{
    va_list ap;
    va_start(ap, d);
    const long double t = va_arg(ap, long double);
    va_end(ap);
    return (long double)a + (long double)b + (long double)c + (long double)d + t;
}

long double vld_fixed_fp(float a, double b, long double c, ...)
{
    va_list ap;
    va_start(ap, c);
    const long double t = va_arg(ap, long double);
    va_end(ap);
    return (long double)a + (long double)b + c + t;
}

long double vld_fixed_i128(VldS128 a, VldU128 b, long double c, ...)
{
    va_list ap;
    va_start(ap, c);
    const long double t = va_arg(ap, long double);
    va_end(ap);
    return (long double)a + (long double)b + c + t;
}
