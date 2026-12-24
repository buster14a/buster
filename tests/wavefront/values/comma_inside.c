// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Commas and colons in braces and brackets, which end no association of a `_Generic` and no argument (C17 6.5.1.1, 6.5.2.2). Only parentheses were
// counted: a selection of `(Triple){ 1, 2, 3 }` was `(Triple){ 1`, with zeros for the rest, and an atomic builtin took another number of
// arguments. comma_inside_main.c prints each value.

#include <stdarg.h>

typedef struct { int a, b, c; } Triple;
typedef struct { Triple t; const int* p; int n; } Outer;
typedef int Row[3];
typedef int Lanes __attribute__((vector_size(16)));

void ci_report(const char* text, long value);
#define SHOW(...) ci_report(#__VA_ARGS__, (long)(__VA_ARGS__))

static __attribute__((noinline)) int two(int v, int w) { return v * 10 + w; }
static __attribute__((noinline)) long struct_first(Triple t, int k, const int* p) { return t.a * 1000 + t.b * 100 + t.c * 10 + k + p[1]; }
static inline __attribute__((always_inline)) long expanded(Triple t, int k, const int* p) { return t.a * 1000 + t.b * 100 + t.c * 10 + k + p[1]; }
static __attribute__((noinline)) long digits(int count, ...)
{
    long r = 0;
    va_list list;
    va_start(list, count);
    for (int i = 0; i < count; i += 1) { r = r * 10 + va_arg(list, int); }
    va_end(list);
    return r;
}

// Two functions that take -O0's code in buster-wf-opt, apart from the others.
static void deduced(int x)
{
    __auto_type w = _Generic(x, int: (Triple){ 1, 2, 3 }, default: 0);
    SHOW(w.a * 100 + w.b * 10 + w.c);
}

static void complex_parts(void)
{
    const double _Complex z = __builtin_complex((double[]){ 1, 2 }[1], (double[]){ 3, 4 }[0]);
    SHOW(__real__ z * 10 + __imag__ z);
}

static void selections(int x, const int* row)
{
    const Triple t = _Generic(x, int: (Triple){ 1, 2, 3 }, default: (Triple){ 4, 5, 6 });
    const Triple u = _Generic(1L, int: (Triple){ 1, 2, 3 }, default: (Triple){ 4, 5, 6 }), v = { 7, 8, 9 };
    const Lanes lanes = _Generic(x, int: (Lanes){ 1, 2, 3, 4 }, default: (Lanes){ 5, 6, 7, 8 });
    SHOW(t.a * 100 + t.b * 10 + t.c);
    SHOW(u.a * 100 + u.b * 10 + u.c + v.b);
    SHOW(lanes[0] * 1000 + lanes[1] * 100 + lanes[2] * 10 + lanes[3]);
    SHOW(_Generic(x, int: (Triple){ 1, 2, 3 }.c, default: 9));
    SHOW(_Generic(x, long: 9, default: (Triple){ 1, 2, 3 }.c));
    SHOW(_Generic(x, default: (Triple){ 1, 2, 3 }.b, long: 9));
    SHOW(_Generic(x, int: &(Triple){ 1, 2, 3 }, default: 0)->c);
    SHOW(_Generic(x, int: (Row){ 1, 2, 3 }, default: 0)[2]);
    SHOW(_Generic(x, int: (Outer){ { 1, 2, 3 }, 0, 9 }, default: 0).t.c);
    SHOW(_Generic(x, int: x ? (Triple){ 1, 2, 3 }.b : row[1, 2], default: 0));
    SHOW(_Generic(x, int: _Generic(1L, long: (Triple){ 1, 2, 3 }, default: 0), default: 0).b);
    SHOW(_Generic((Triple){ 1, 2, 3 }, int: 1, Triple: 2, default: 3));
    SHOW(_Generic(row[0, 1], int: 1, Triple: 2, default: 3));
    SHOW(_Generic(x, int: row[0, 1], default: 3));
    SHOW(_Generic(x, struct { int a, b; int c : 3; }: 4, int: 5));
    SHOW(sizeof(_Generic(x, int: (Row){ 1, 2, 3 }, default: 0)));
    SHOW(sizeof(__typeof__(_Generic(x, int: (Triple){ 1, 2, 3 }, default: 0))));
    switch (_Generic(x, int: (Triple){ 1, 2, 3 }.b, default: 0))
    {
        case 2: { SHOW(1); } break;
        default: { SHOW(2); } break;
    }
}

static void arguments(int x, const int* row)
{
    int plain = 4;
    SHOW(two(row[0, 1], row[1, 2]));
    SHOW(two((row[0, 1]), row[1, 2]) + x);
    SHOW(struct_first((Triple){ 1, 2, 3 }, row[0, 1], (Row){ 7, 8, 9 }));
    SHOW(expanded((Triple){ 1, 2, 3 }, row[0, 1], (Row){ 7, 8, 9 }));
    SHOW(digits(3, (Triple){ 1, 2, 3 }.b, row[0, 2], (Row){ 7, 8, 9 }[1]));
    SHOW(digits(2, row[0, 1], row[1, 0]));
    SHOW(__builtin_expect((Triple){ 4, 5, 6 }.b, 1));
    SHOW(__builtin_expect(row[0, 2], 1));
    SHOW(__atomic_load_n(&(Row){ 1, 2, 3 }[1], __ATOMIC_SEQ_CST));
    __atomic_store_n(&plain, (Triple){ 4, 5, 6 }.c, __ATOMIC_SEQ_CST);
    SHOW(plain);
    SHOW(__atomic_exchange_n(&plain, row[0, 2], __ATOMIC_SEQ_CST));
    SHOW(plain);
    SHOW(__atomic_fetch_add(&(Row){ 1, 2, 3 }[1], (Triple){ 4, 5, 6 }.b, __ATOMIC_SEQ_CST));
    SHOW(__atomic_add_fetch(&plain, row[1, 0], __ATOMIC_SEQ_CST));
    SHOW(__atomic_compare_exchange_n(&plain, &(Row){ plain, 2, 3 }[0], (Triple){ 4, 5, 6 }.b, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
    SHOW(plain);
}

void ci_run(void)
{
    static const int row[3] = { 5, 6, 7 };
    deduced(1);
    complex_parts();
    selections(1, row);
    arguments(1, row);
}
