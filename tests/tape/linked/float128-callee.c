// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: __float128 parameters in vector registers and on the stack once the eight are taken, results in xmm0, va_arg
// from the register save area and the overflow area, calls through a pointer, and the operations libgcc's helpers make
// (the four operators, the six comparisons and the conversions with every arithmetic type) around values held in
// registers; ++ and -- through pointers, conditionals with __float128 arms, and static initializers.

#include "float128.h"

union Bits
{
    Q q;
    unsigned long w[2];
};

static unsigned long fold(unsigned long h, Q q)
{
    union Bits u;
    u.q = q;
    return ((h ^ u.w[0]) * 1099511628211ul) ^ (u.w[1] * 31u);
}

Q add(Q a, Q b)
{
    return a + b;
}

Q mix(int n, double d, Q a, long double e, Q b)
{
    return a * b - d + (Q)n / (Q)e;
}

Q late(double a, double b, double c, double d, double e, double f, double g, double h, Q x, int k)
{
    return x * a + b + c + d + e + f + g + h + k;
}

Q odd(double a, double b, double c, double d, double e, double f, double g, double h, double i, Q x, long k)
{
    return x * i - (a + b + c + d + e + f + g + h) + k;
}

Q many(Q a, Q b, Q c, Q d, Q e, Q f, Q g, Q h, Q i, Q j)
{
    return a - b * 2 + c * 3 - d * 4 + e * 5 - f * 6 + g * 7 - h * 8 + i * 9 - j * 10;
}

Q sum(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    Q r = 0;
    for (int i = 0; i < n; i++)
    {
        r = r * 3 + __builtin_va_arg(ap, Q);
    }
    __builtin_va_end(ap);
    return r;
}

// n doubles, then a __float128: past the eighth vector register, an odd number of the overflow area's slots before it.
Q after_doubles(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    double r = 0;
    for (int i = 0; i < n; i++)
    {
        r = r * 2 + __builtin_va_arg(ap, double);
    }
    Q x = __builtin_va_arg(ap, Q);
    __builtin_va_end(ap);
    return x * 3 - r;
}

Q apply(Late f, Q x)
{
    return f(1, 2, 3, 4, 5, 6, 7, 8, x, 9);
}

static Q gq;
static Q table[3] = { 1.5, -2, 1e40 };
static const Q third = (Q)1 / 3;
static const double narrowed = (double)((Q)1 / 3);

int operate(int n)
{
    unsigned long h = 2166136261u;
    Q a = n;
    Q b = 3;
    Q c = a / b;
    Q m = c < 0 ? -c : c;
    int cmp = (a < b) + (a <= b) * 2 + (a > b) * 4 + (a >= b) * 8 + (a == b) * 16 + (a != b) * 32 + !a * 64;
    Q z = 0;
    Q nan = z / z;
    cmp = cmp * 131 + (nan == nan) + (nan != nan) * 2 + (nan < b) * 4 + (_Bool)nan * 8 + (nan >= b) * 16;
    double d = c;
    float f = c;
    long double ld = c;
    long l = c * 1000;
    unsigned long ul = m * 1e18;
    __int128 wide = c * (Q)1e30;
    unsigned u = m * 100;
    signed char sc = c * 10;
    _Bool bo = c;
    h = fold(h, (unsigned)n * 4000000000u);
    h = fold(h, -(long)n * (1L << 40));
    h = fold(h, (__int128)n * ((__int128)1 << 100));
    h = fold(h, (unsigned __int128)n << 127);
    h = fold(h, 1.5f * n);
    h = fold(h, 2.25L * n);
    h = fold(h, (_Bool)n);
    h = fold(h, (char)n);
    gq += c;
    gq *= 2;
    h = fold(h, gq);
    double dd = 1.0;
    dd += c;
    int ii = 7;
    ii *= c + 1;
    if (c)
    {
        h += 3;
    }
    Q* p = &table[(unsigned)n % 3u];
    Q old = (*p)++;
    ++*p;
    Q e = c--;
    Q g = --c;
    h = fold(h, old);
    h = fold(h, *p);
    h = fold(h, e);
    h = fold(h, g);
    h = fold(h, n > 3 ? c : a);
    h = fold(h, n & 1 ? m : 2.5);
    h = fold(h, third * n);
    long held = n * 7L;
    double other = n * 0.25;
    long live = held + (long)(c * 3) + held * (long)(m + 1);
    double kept = other * 2 + (double)c + other * (double)(m * 2);
    return (int)(h % 1000003) ^ cmp ^ (int)(d * 100) ^ (int)(f * 10) ^ (int)(ld * 7) ^ (int)l ^ (int)(ul % 1000081) ^ (int)(wide % 1000099) ^ (int)u ^ sc ^ bo ^ ii ^
           (int)(dd * 3) ^ (int)live ^ (int)kept ^ (int)(narrowed * 3e9);
}
