// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Callee side of the over-aligned argument fixture (#6029). A parameter in memory whose type is aligned to more than 16
// bytes is at a multiple of that in the callee, whatever goes before it, also beside a local that needs more, less or as
// much, and va_arg finds such an argument where the caller put it. Each function prints its parameters' misalignment and a
// sum of their values. aligned_args_caller.c calls them; the values suite links every pairing of both files' builds.

#include <stdarg.h>
#include <stdio.h>
#include "aligned_args.h"

#define AA_MOD(object, align) ((int)((unsigned long)&(object) % (align)))

static long aa_show(const char* name, int misaligned, long value)
{
    printf("%s: %d %ld\n", name, misaligned, value);
    return value % 1000;
}

static long aa_mem(AaMem m)
{
    return m.v[0] + 3 * m.v[1] + 5 * m.v[2];
}

static long aa_wide(const AaWide* s)
{
    return (long)(s->v[0] + 2 * s->v[1] + 3 * s->v[2] + 4 * s->v[3]) + s->k;
}

static long aa_by_value(AaWide s, Aa64 t)
{
    return aa_wide(&s) + 3 * t.k + 5 * t.c[69] + AA_MOD(s, 32) + AA_MOD(t, 64);
}

long aa_first(AaWide s, int n)
{
    return aa_show("first", AA_MOD(s, 32), aa_wide(&s) + n);
}

long aa_after_registers(int a, int b, int c, int d, int e, int f, int g, AaWide s, int h)
{
    return aa_show("after registers", AA_MOD(s, 32), aa_wide(&s) + a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h);
}

long aa_mixed(Aa16 a, AaWide s, AaMem m, Aa64 t, long l, Aa32 u)
{
    return aa_show("mixed", AA_MOD(a, 16) + AA_MOD(s, 32) + AA_MOD(t, 64) + AA_MOD(u, 32), a.v[3] + aa_wide(&s) + aa_mem(m) + t.k + 3 * t.c[69] + 5 * l + 7 * u.k);
}

long aa_after_memory(AaMem m, AaWide s)
{
    return aa_show("after memory", AA_MOD(s, 32), aa_mem(m) + aa_wide(&s));
}

long aa_after_doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i, Aa32 t, double j)
{
    return aa_show("after doubles", AA_MOD(t, 32), (long)(a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j) + t.k);
}

long aa_page(AaMem m, AaPage s, long l)
{
    return aa_show("page", AA_MOD(s, 4096), aa_mem(m) + 3 * s.k + 5 * l);
}

// The arguments after the first are more than 255 eightbytes into the area.
long aa_far(AaBig b, AaMem m, Aa32 t)
{
    return aa_show("far", AA_MOD(t, 32), b.v[0] + 3 * b.v[299] + 5 * aa_mem(m) + 7 * t.k);
}

long aa_kinds(AaAttr a, AaNest n, AaUnion u)
{
    return aa_show("kinds", AA_MOD(a, 32) + AA_MOD(n, 32) + AA_MOD(u, 32), a.k + 3 * n.c + 5 * n.in.k + 7 * u.k);
}

long aa_long_doubles(long double x, Aa32 t, int a, int b, int c, int d, int e, int f, long double y, int g, Aa64 s)
{
    return aa_show("long doubles", AA_MOD(t, 32) + AA_MOD(s, 64), (long)(x + 2 * y) + t.k + a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + s.k + 3 * s.c[69]);
}

long aa_vector(int a, AaVec v, AaMem m)
{
    return aa_show("vector", AA_MOD(v, 32), a + (long)(v[0] + 3 * v[3]) + aa_mem(m));
}

// The frame is realigned for the local, and the copied parameter keeps its own alignment.
long aa_local_above(Aa32 t, int n)
{
    _Alignas(64) char local[5];
    local[0] = (char)n;
    return aa_show("local above", AA_MOD(t, 32) + AA_MOD(local, 64), t.k + 3 * local[0]);
}

// The frame has what the local needs, from the parameter, and takes over 96 bytes of stack arguments.
long aa_local_below(Aa64 t, int n)
{
    char pad = 1;
    _Alignas(32) char local[5];
    _Alignas(64) char same[3];
    local[4] = (char)n;
    same[2] = 2;
    return aa_show("local below", AA_MOD(t, 64) + AA_MOD(local, 32) + AA_MOD(same, 64), t.k + 3 * t.c[69] + 5 * local[4] + same[2] + pad);
}

long aa_locals(Aa32 t, int n)
{
    Aa32 copy = t;
    long result = 0;
    copy.k += n;
    {
        _Alignas(128) char local[3];
        AaWide wide = { { 1, 2, 3, 4 }, n };
        local[1] = 2;
        result = aa_show("locals", AA_MOD(t, 32) + AA_MOD(copy, 32) + AA_MOD(local, 128) + AA_MOD(wide, 32), t.k + 3 * copy.k + 5 * local[1] + aa_wide(&wide));
    }
    return result;
}

long aa_recurse(Aa32 t, int n)
{
    const Aa32 next = { t.k * 3 + n };
    const long below = n > 0 ? aa_recurse(next, n - 1) : 1;
    return aa_show("recurse", AA_MOD(t, 32), t.k + 2 * below);
}

long aa_old_style(a, t, b)
    int a;
    long b;
    Aa32 t;
{
    return aa_show("old style", AA_MOD(t, 32), a + 3 * t.k + 5 * b);
}

AaMem aa_result(int a, AaWide s)
{
    const AaMem result = { { a, aa_show("result", AA_MOD(s, 32), aa_wide(&s)), 7 } };
    return result;
}

long aa_variadic(int n, ...)
{
    long sum = 0;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        sum = sum * 7 + va_arg(ap, Aa32).k;
        sum += 3 * va_arg(ap, int);
        sum += 5 * aa_mem(va_arg(ap, AaMem));
        sum += 7 * va_arg(ap, AaPage).k;
        sum += 9 * va_arg(ap, long);
        sum += (long)va_arg(ap, double);
        sum += 11 * va_arg(ap, Aa64).c[69];
    }
    va_end(ap);
    return aa_show("variadic", 0, sum);
}

long aa_variadic_named(Aa32 t, int n, ...)
{
    long sum = t.k;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        sum = sum * 3 + va_arg(ap, long);
        sum = sum * 5 + va_arg(ap, Aa32).k;
    }
    va_end(ap);
    return aa_show("variadic named", AA_MOD(t, 32), sum);
}

// The parameter's alignment serves the locals of a variadic function, whose frame can't be realigned.
long aa_variadic_local(Aa64 t, int n, ...)
{
    va_list ap;
    va_start(ap, n);
    const AaWide s = va_arg(ap, AaWide);
    const Aa64 u = va_arg(ap, Aa64);
    va_end(ap);
    return aa_show("variadic local", AA_MOD(t, 64) + AA_MOD(s, 32) + AA_MOD(u, 64), t.k + n + aa_wide(&s) + aa_by_value(s, u));
}

long aa_variadic_far(AaBig b, int n, ...)
{
    long sum = b.v[0] + 3 * b.v[299];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        sum = sum * 3 + va_arg(ap, long);
        sum = sum * 5 + aa_mem(va_arg(ap, AaMem));
    }
    va_end(ap);
    return aa_show("variadic far", 0, sum);
}
