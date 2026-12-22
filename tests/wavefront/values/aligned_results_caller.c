// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Caller side of the over-aligned result fixture (#6043). The temporary for a result in memory is aligned as its type asks,
// whatever the stack's depth, in ordinary functions, in ones whose frame can't be realigned (variadic ones, and ones with
// over 96 bytes of stack arguments) and in realigned ones, and its value and its members' addresses are right wherever the
// call stands in an expression. aligned_results_main.c calls ar_report at every multiple of 16 that the stack pointer can
// have to 128.

#include <stdarg.h>
#include <stdio.h>
#include "aligned_results.h"

// gcc -O2 itself puts some of these temporaries at a multiple of 16 only, so its callers' misalignment isn't reported.
// Wavefront's __GNUC__ is 4.
#if defined(__clang__) || __GNUC__ == 4
#define AR_REPORTS_MISALIGNMENT 1
#else
#define AR_REPORTS_MISALIGNMENT 0
#endif

typedef struct ArTable ArTable;
struct ArTable
{
    int k;
    ArWide (*wide)(double x);
    Ar32 (*few[2])(int n);
};

typedef long ArLongs __attribute__((vector_size(32)));

static ArWide ar_global;
static Ar32 ar_array[4];

static int ar_next(int n)
{
    return (int)(ar_values(ar_wide(n).v) & 1);
}

static long ar_sum_of(ArWide s)
{
    return (long)(s.v[0] + 2 * s.v[1] + 3 * s.v[2] + 4 * s.v[3]) + s.k;
}

static ArWide ar_forward(double x)
{
    return ar_wide(x + 1);
}

static Ar64 ar_choose(int n)
{
    if (n > 2)
    {
        return n > 4 ? ar_64(n) : ar_unnamed(1, ar_32(n), 7);
    }
    return ar_64(-n);
}

static long ar_stores(int n)
{
    ArWide s = ar_wide(n);
    ArWide* const p = &s;
    long sum = ar_sum_of(s);
    s = ar_wide(n + 1);
    sum = sum * 3 + ar_sum_of(s);
    *p = ar_wide(n + 2);
    sum = sum * 3 + ar_sum_of(s);
    ar_global = ar_wide(n + 3);
    sum = sum * 3 + ar_sum_of(ar_global);
    ar_array[ar_next(n) + 1] = ar_32(n + 4);
    ar_array[n & 3] = ar_array[(n + 1) & 3] = ar_32(n + 5);
    sum = sum * 3 + ar_elements(ar_array, 4);
    ArNest nest = { 1, { ar_32(n), ar_array[1], ar_32(n + 1) } };
    nest.in[ar_next(n + 1)] = ar_nest(n).in[2];
    sum = sum * 3 + ar_elements(nest.in, 3);
    const Ar32 list[2] = { ar_32(9), ar_recurse(2) };
    sum = sum * 3 + ar_elements(list, 2);
    sum = sum * 3 + (Ar32[2]){ ar_32(n + 6), ar_32(n + 7) }[1].k + ((ArNest){ 1, { ar_32(n), ar_32(8) } }).in[1].k;
    ar_wide(11);
    (void)ar_page(12);
    return sum;
}

static long ar_places(int n)
{
    ArNest nests[2] = { { 1, { { 1 }, { 2 }, { 3 } } }, { 2, { { 4 }, { 5 }, { 6 } } } };
    ArNest* p = nests;
    ArNest** const pp = &p;
    Ar32* q = nests[1].in;
    p[n & 1].in[(n >> 1) & 1] = ar_32(n);
    (*pp)->in[ar_next(n) + 1] = ar_64(n).k > 2 ? ar_32(n + 1) : *q;
    *q++ = ar_32(n + 2);
    *++q = (*pp)[1].in[1] = ar_32(n + 3);
    p += 1;
    p[-1] = ar_nest(n + 4);
    long sum = ar_elements(nests[0].in, 3) * 3 + ar_elements(nests[1].in, 3) + p->c + (q - p->in);
    __auto_type t = ar_wide(n);
    const __typeof__(ar_64(n)) u = ar_64(n);
    sum = sum * 3 + ar_sum_of(t) + u.k + (long)sizeof(ar_page(n)) + _Generic(ar_wide(n), ArWide: 1, default: 2);
    switch (ar_32(n).k)
    {
        case 1: sum += ar_32(n).high; break;
        case 2: sum += (long)ar_wide(n).v[1]; break;
        default: sum += !ar_32(n).k; break;
    }
    if ((ar_32(n).k && ar_64(n - 1).k) || ar_attr(n - 3).k == 0)
    {
        sum += 7;
    }
    double d = ar_wide(n).v[0];
    d += ar_wide(n).v[1] * d - ar_wide(n + 1).v[n & 3];
    nests[ar_32(1).k].in[ar_32(2).k].k += ar_32(n).k;
    return sum * 3 + (long)d + nests[1].in[2].k;
}

static long ar_members(int n)
{
    long sum = (long)ar_wide(n).v[3] + ar_wide(n + 1).k;
    sum = sum * 3 + n * (long)ar_wide(n + 2).v[ar_next(n)] - ar_64(n).c[69] * ar_64(n + 1).k;
    sum = sum * 3 + ar_32(n).high + (long)ar_32(n + 1).low * ar_page(n).k;
    sum = sum * 3 + ar_attr(n).k + ar_union(n).k + ar_union(n + 1).c[0];
    sum = sum * 3 + ar_nest(n).in[1].k + ar_nest(n).in[ar_next(n)].k + ar_nest(n).c;
    sum = sum * 3 + ar_values(ar_wide(n + 3).v) + ar_elements(ar_nest(n + 4).in, 3) + ar_elements(ar_nest(n).in + 1, 2);
    sum = sum * 3 + (long)*(ar_wide(n).v + 2) + (long)(2 + ar_wide(n).v)[1];
    sum = sum * 3 + ((n + sum) ^ ((n - sum) & ((n * 3) | ar_64(n + (int)ar_wide(n).v[1]).k)));
    return sum + ar_mem(n).v[1];
}

static long ar_operands(int n)
{
    ArWide s = ar_wide(n);
    long sum = ar_sum_of(ar_sum(ar_wide(1), ar_wide(n)));
    sum = sum * 3 + ar_sum_of(ar_sum(ar_sum(s, ar_wide(2)), ar_sum(ar_wide(3), s)));
    sum = sum * 3 + ar_sum_of(ar_after_registers(1, 2, 3, 4, 5, 6, ar_32(n).k, ar_mem(n), ar_64(n)));
    sum = sum * 3 + ar_sum_of(n > 3 ? ar_wide(4) : s) + ar_sum_of(n > 3 ? s : ar_wide(5));
    sum = sum * 3 + (n > 2 ? ar_wide(6) : ar_wide(7)).k + (n > 5 ? ar_wide(8) : ar_wide(9)).k;
    sum = sum * 3 + (ar_32(1), ar_wide(n)).k + (ar_next(n), ar_64(n)).k;
    sum = sum * 3 + ar_unnamed(2, ar_32(n), n, ar_recurse(1), 5).k;
    sum = sum * 3 + ({ ar_32(n); ar_32(n + 1); }).k + ({ ArWide t = ar_wide(n); t; }).k;
    sum = sum * 3 + ar_sum_of(ar_forward(n)) + ar_choose(n).k + ar_choose(n + 3).c[0];
    sum = sum * 3 + ar_sum_of(ar_old_style(n, 2.5)) + (s = ar_wide(n + 1)).k;
    for (int i = 0; ar_32(i).k < 3 && ar_wide(i).k != n; i += 1)
    {
        sum += ar_64(i).c[69];
    }
    return sum;
}

static long ar_pointers(int n)
{
    const ArTable table = { 1, ar_wide, { ar_32, ar_recurse } };
    const ArTable* const t = &table;
    ArWide (*const wide)(double x) = n > 1 ? ar_forward : ar_wide;
    ArWide (*volatile spilled)(double x) = ar_wide;
    long sum = ar_sum_of(wide(n)) + wide(n).k;
    sum = sum * 3 + n * (*wide)(n + 1).k + ar_sum_of(spilled(n));
    sum = sum * 3 + t->wide(n).k + t->few[n & 1](n & 1).k + table.few[ar_next(n)](1).k * t->few[0](2).k;
    ArWide s = t->wide(n + 2);
    return sum * 3 + ar_sum_of(s);
}

// Here because clang returns a vector of 32 bytes in two registers where gcc and wavefront use memory.
static ArVec ar_vector(double x)
{
    ArVec r = { x, x * 2, x * 3, x * 4 };
    ar_note(&r, 32);
    return r;
}

static long ar_vectors(int n)
{
    ArVec v = ar_vector(n);
    v = v + ar_vector(n + 1) * ar_vector(2);
    v += ar_vector(3) - v;
    const ArVec w = -ar_vector(n) + v * 2.0 - 3.0 * ar_vector(4) + (n > 2 ? ar_vector(5) : v);
    const ArLongs less = ar_vector(n) < ar_vector(2);
    const ArLongs bits = (ArLongs)ar_vector(n) & less;
    return less[0] + 3 * less[3] + (bits[3] >> 40) + (long)(v[0] + 3 * v[3] + 5 * w[1] + 7 * w[2] + ar_vector(n)[1] + ar_vector(n)[n & 3]);
}

// Frames that aren't realigned.
static long ar_in_variadic(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long sum = ar_wide(va_arg(ap, int)).k + ar_64(n).k;
    sum = sum * 3 + ar_sum_of(ar_wide(va_arg(ap, double))) + ar_page(n).k;
    va_end(ap);
    return sum;
}

static long ar_beside_arguments(ArBig b, int n)
{
    return ar_sum_of(ar_wide(n)) + b.v[13] + ar_64(n).c[69] + (long)b.v[0] * ar_page(n).k;
}

// Frames that are, by a local and by an argument.
static long ar_beside_local(int n)
{
    _Alignas(128) char local[3];
    local[2] = (char)n;
    const ArWide s = ar_wide(local[2]);
    return ar_sum_of(s) + ar_64(local[2]).k + (long)((unsigned long)local % 128u);
}

static long ar_beside_argument(Ar64 a, int n)
{
    const Ar64 s = ar_64(n);
    return s.k * a.k + ar_wide(a.c[69]).k + ar_page(n).k;
}

static long ar_beside_array(int n)
{
    int a[n + 1];
    a[n] = n;
    const ArWide s = ar_wide(a[n]);
    return ar_sum_of(s) + ar_64(a[n]).k;
}

void ar_report(int n)
{
    const ArBig b = { .v[0] = 3, .v[13] = 5 };
    printf("stores %ld\n", ar_stores(n));
    printf("places %ld\n", ar_places(n));
    printf("members %ld\n", ar_members(n));
    printf("operands %ld\n", ar_operands(n));
    printf("pointers %ld\n", ar_pointers(n));
    printf("vectors %ld\n", ar_vectors(n));
    printf("variadic %ld\n", ar_in_variadic(n, n + 1, 2.0));
    printf("arguments %ld\n", ar_beside_arguments(b, n));
    printf("local %ld\n", ar_beside_local(n));
    printf("argument %ld\n", ar_beside_argument(ar_64(n), n));
    printf("array %ld\n", ar_beside_array(n));
    printf("misaligned %lu\n", AR_REPORTS_MISALIGNMENT ? ar_misaligned : 0u);
}
