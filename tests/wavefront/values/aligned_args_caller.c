// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Caller side of the over-aligned argument fixture (#6029). The argument area of a call is aligned to its most aligned
// argument, whatever the stack's depth, and the stack pointer is what it was after the call: in ordinary and realigned
// frames, with values that live across the call and with calls among the arguments. aligned_args_main.c calls aa_report at
// every multiple of 16 that the stack pointer can have to 64.

#include <stdio.h>
#include "aligned_args.h"

static AaBig aa_big;

static long aa_fixed(int n)
{
    const AaWide s = { { 1, 2, 3, 4 }, 5 + n };
    const AaMem m = { { 7, 8, 9 + n } };
    const Aa16 a = { { 1, 2, 3, 11 } };
    const Aa32 t = { 13 + n };
    const Aa64 w = { .k = 17, .c[69] = 41 };
    const AaPage page = { 19 };
    const AaAttr attr = { 23 };
    const AaNest nest = { 29, { 31 } };
    const AaUnion u = { 37 };
    const AaVec v = { 1, 2, 3, 4 };
    long (*const pointer)(AaWide, int) = aa_first;
    long sum = aa_first(s, n);
    sum += n * 3 + aa_first(s, (int)aa_first(s, n + (int)aa_after_memory(m, s)));
    sum += pointer(s, 3) * (n > 1 ? pointer(s, 4) : aa_page(m, page, 59));
    sum += aa_after_registers(1, 2, 3, 4, 5, 6, 7, s, n);
    sum += aa_mixed(a, s, m, w, 53, t);
    sum += aa_after_doubles(1, 2, 3, 4, 5, 6, 7, 8, 9, t, 10);
    sum += aa_far(aa_big, m, t);
    sum += aa_kinds(attr, nest, u);
    sum += aa_long_doubles(97.0L, t, 1, 2, 3, 4, 5, 6, 101.0L, 7, w);
    sum += aa_vector(n, v, m);
    return sum;
}

static long aa_frames(int n)
{
    const AaWide s = { { 4, 3, 2, 1 }, 7 + n };
    const Aa32 t = { 43 + n };
    const Aa64 w = { .k = 47, .c[69] = 53 };
    long sum = aa_local_above(t, n) + aa_local_below(w, n) * aa_locals(t, n);
    sum += aa_first(s, n) + aa_recurse(t, 3) + aa_old_style(n, t, 61L);
    const AaMem r = aa_result(n, s);
    return sum + r.v[0] + r.v[1] + r.v[2] + aa_result(n + 1, s).v[1];
}

static long aa_unnamed(int n)
{
    const AaWide s = { { 5, 6, 7, 8 }, n };
    const AaMem m = { { 67, 71, 73 } };
    const Aa32 t = { 79 + n };
    const Aa64 w = { .k = 83, .c[69] = 89 };
    const AaPage page = { 97 };
    long sum = aa_variadic(2, t, n, m, page, 101L, 2.0, w, t, 103, m, page, 107L, 3.0, w);
    sum += aa_variadic_named(t, 3, 109L, t, 113L, t, 127L, t);
    sum += aa_variadic_local(w, n, s, w);
    sum += aa_variadic_far(aa_big, 2, 131L, m, 137L, m);
    return sum;
}

// In a frame realigned to more than the arguments ask for.
static long aa_realigned(int n)
{
    _Alignas(256) char local[3];
    const AaWide s = { { 1, 1, 1, 1 }, n };
    local[2] = (char)n;
    const long sum = aa_first(s, local[2]);
    return sum + (long)((unsigned long)local % 256u) + local[2];
}

static long aa_all(int n)
{
    return aa_fixed(n) + aa_frames(n) + aa_unnamed(n) + aa_realigned(n);
}

void aa_report(int n)
{
    aa_big.v[0] = 139;
    aa_big.v[299] = 149;
    printf("%ld\n", aa_all(n));
}
