// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Callee side of the over-aligned result fixture (#6043). A function that returns such a type in memory may take the type's
// alignment for granted at the address its caller gives. Clang and gcc build the returned object there, at -O0 too, so its
// misalignment, which each function adds to ar_misaligned, is the caller's. aligned_results_caller.c calls them; the values
// suite links every pairing of both files' builds.

#include <stdarg.h>
#include "aligned_results.h"

unsigned long ar_misaligned;

void ar_note(const void* object, unsigned long align)
{
    ar_misaligned += (unsigned long)object % align;
}

Ar32 ar_32(int n)
{
    Ar32 r = { n, (unsigned)n & 31u, -n };
    ar_note(&r, 32);
    return r;
}

ArWide ar_wide(double x)
{
    ArWide r = { { x, x + 1, x + 2, x + 3 }, (int)x + 4 };
    ar_note(&r, 32);
    return r;
}

Ar64 ar_64(int n)
{
    Ar64 r = { .k = n, .c[69] = (signed char)(n + 1) };
    ar_note(&r, 64);
    return r;
}

ArPage ar_page(int n)
{
    ArPage r = { n };
    ar_note(&r, 4096);
    return r;
}

ArAttr ar_attr(int n)
{
    ArAttr r = { (short)n };
    ar_note(&r, 32);
    return r;
}

ArNest ar_nest(int n)
{
    ArNest r = { (char)n, { { n + 1, 1, 2 }, { n + 2, 3, 4 }, { n + 3, 5, 6 } } };
    ar_note(&r, 32);
    return r;
}

ArUnion ar_union(int n)
{
    ArUnion r = { n };
    ar_note(&r, 32);
    return r;
}

ArWide ar_sum(ArWide a, ArWide b)
{
    ArWide r = { { a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3] }, a.k + b.k };
    ar_note(&r, 32);
    return r;
}

ArWide ar_after_registers(int a, int b, int c, int d, int e, int f, int g, ArMem m, Ar64 t)
{
    ArWide r = { { a + 2 * b, c + 3 * d, e + 5 * f, g + (double)m.v[1] }, t.k + t.c[69] };
    ar_note(&r, 32);
    return r;
}

// Has no over-aligned local, which wavefront refuses in a variadic function.
Ar64 ar_unnamed(int n, ...)
{
    int sum = n;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        sum += va_arg(ap, Ar32).k;
        sum = sum * 3 + va_arg(ap, int);
    }
    va_end(ap);
    return ar_64(sum);
}

Ar32 ar_recurse(int n)
{
    Ar32 r = { n, 1, -1 };
    ar_note(&r, 32);
    if (n > 0)
    {
        r.k += 3 * ar_recurse(n - 1).k;
    }
    return r;
}

ArWide ar_old_style(n, x)
int n;
double x;
{
    ArWide r = { { x, n, x, n }, n };
    ar_note(&r, 32);
    return r;
}

ArMem ar_mem(int n)
{
    return (ArMem){ { n, n + 1, n + 2 } };
}

long ar_values(const double* v)
{
    ar_note(v, 32);
    return (long)(v[0] + 2 * v[1] + 3 * v[2] + 4 * v[3]);
}

long ar_elements(const Ar32* e, int n)
{
    long sum = 0;
    ar_note(e, 32);
    for (int i = 0; i < n; i += 1)
    {
        sum = sum * 3 + e[i].k + (long)e[i].low - e[i].high;
    }
    return sum;
}
