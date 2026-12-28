// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Declarations and compound literals that a `goto` runs again in their block (#6323). The object lives on (C17 6.2.4p6), so a value in its initializer
// list may read what it has from the last time, by name or through a pointer: here always a constant that the list gives it each time, so the
// order of the list's stores (6.7.9p23) makes no difference. The zeros of the rest came first and were read. init_again_main.c prints what each
// function returns.

#include "init_again.h"

typedef struct { int a, b; } Pair;
typedef struct { char tag; Pair pair[2]; double d; long double ld; unsigned f : 5, g : 9; } Mixed;
typedef union { long l; Pair pair; } Either;
typedef int Lanes __attribute__((vector_size(16)));
typedef struct { _Alignas(64) int a; int b[16]; } Wide;

static const int* seen;
static __attribute__((noinline)) int through(int otherwise) { return seen != 0 ? *seen : otherwise; }

static long by_name(int x)
{
    int n = 0;
    long sum = 0;
again:;
    Pair s = { n != 0 ? s.b + x : 1, 7 };
    sum = sum * 100 + s.a;
    s.a = 50;
    if (++n < 3) { goto again; }
    return sum;
}

static long array(int x)
{
    int n = 0;
    long sum = 0;
again:;
    int v[4] = { n != 0 ? v[3] + x : 1, 3, 4, 7 };
    sum = sum * 100 + v[0] + v[1] + v[2];
    if (++n < 3) { goto again; }
    return sum;
}

static long by_pointer(int x)
{
    int n = 0;
    long sum = 0;
    Pair* p = 0;
again:;
    Pair s = { p != 0 ? p->b + x : 1, 7 };
    p = &s;
    sum = sum * 100 + p->a;
    if (++n < 3) { goto again; }
    return sum;
}

static long by_call(int x)
{
    int n = 0;
    long sum = 0;
    seen = 0;
again:;
    Pair s = { .b = 11, .a = through(5) + x };
    seen = &s.b;
    sum = sum * 100 + s.a;
    if (++n < 3) { goto again; }
    return sum;
}

static long mixed(int x)
{
    int n = 0;
    double sum = 0;
again:;
    Mixed m = { 'q', { { n != 0 ? m.pair[1].b + x : 1, 2 }, { 3, 9 } }, n != 0 ? m.d + 0.5 : 2.5, 1.25L, 21, n != 0 ? m.f : 6 };
    m.d = m.pair[0].a + m.pair[0].b + m.pair[1].a + m.g;
    sum = sum * 100 + m.d + (double)m.ld;
    m.d = 2.5;
    if (++n < 3) { goto again; }
    return (long)(sum * 4);
}

static long either(int x)
{
    int n = 0;
    long sum = 0;
again:;
    Either e = { .pair = { n != 0 ? e.pair.b + x : 1, 6 } };
    sum = sum * 100 + e.pair.a;
    if (++n < 3) { goto again; }
    return sum;
}

static long braced_scalar(int x)
{
    int n = 0;
    long sum = 0;
    int* p = 0;
again:;
    int v = { p != 0 ? *p : x };
    int w = { n != 0 ? w : 3 };
    p = &v;
    sum = sum * 100 + v + w;
    if (++n < 3) { goto again; }
    return sum;
}

static long large(int x)
{
    int n = 0;
    long sum = 0;
again:;
    int v[24] = { n != 0 ? v[23] + x : 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23 };
    sum = sum * 1000;
    for (int i = 0; i < 24; i += 1) { sum += v[i]; }
    if (++n < 3) { goto again; }
    return sum;
}

static long aligned(int x)
{
    int n = 0;
    long sum = 0;
again:;
    Wide w = { n != 0 ? w.b[15] + x : 1, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 } };
    ia_keep(&w);
    sum = sum * 100 + w.a + ((unsigned long)&w % 64 != 0);
    if (++n < 3) { goto again; }
    return sum;
}

static long lanes(int x)
{
    int n = 0;
    long sum = 0;
again:;
    Lanes v = { n != 0 ? v[3] + x : 1, 2, 3, 8 };
    sum = sum * 100 + v[0] + v[1] + v[2];
    if (++n < 3) { goto again; }
    return sum;
}

static long literal(int x)
{
    int n = 0;
    long sum = 0;
    Pair* p = 0;
again:
    p = &(Pair){ p != 0 ? p->b + x : 1, 7 };
    sum = sum * 100 + p->a;
    if (++n < 3) { goto again; }
    return sum;
}

static long literal_array(int x)
{
    int n = 0;
    long sum = 0;
    int* p = 0;
again:
    p = (int[3]){ p != 0 ? p[2] + x : 1, 5, 6 };
    sum = sum * 100 + p[0] + p[1];
    if (++n < 3) { goto again; }
    return sum;
}

// C17 6.5.2.5p16: both passes make the same object, so both pointers are equal and find the last value.
static long literal_same(int x)
{
    struct S { int i; } *p = 0, *q;
    int j = x;
again:
    q = p, p = &((struct S){ j++ });
    if (j < x + 2) { goto again; }
    return (p == q) * 100 + q->i;
}

static long literal_operand(int x)
{
    int n = 0;
    long sum = 0;
    const Pair* p = 0;
again:
    sum = sum * 100 + x + (p = &(Pair){ p != 0 ? p->b : 2, 4 })->a * (n + 1);
    if (++n < 3) { goto again; }
    return sum;
}

// Literals inside a selection, an argument of a call and another list.
static __attribute__((noinline)) long first(const Pair* p) { return p->a; }
static inline __attribute__((always_inline)) long first_here(const Pair* p) { return p->a; }
static long literal_inside(int x)
{
    int n = 0;
    long sum = 0;
    const Pair* p = 0;
    const Pair* q = 0;
    const Pair* r = 0;
again:;
    p = _Generic(x, int: &(Pair){ p != 0 ? p->b + x : 1, 7 }, default: 0);
    sum = sum * 100 + p->a + first(q = &(Pair){ q != 0 ? q->b + x : 1, 8 }) + first_here(r = &(Pair){ r != 0 ? r->b + x : 1, 9 });
    struct { const Pair* at; int c; } s = { &(Pair){ n != 0 ? s.at->b + x : 1, 6 }, n != 0 ? s.c : 3 };
    sum += s.at->a + s.c;
    if (++n < 3) { goto again; }
    return sum;
}

static long nested(int x)
{
    int n = 0;
    long sum = 0;
again:;
    Pair v[2] = { { n != 0 ? v[1].b + x : 1, 2 }, { 3, ({ again_inside:; Pair t = { x, 5 }; if (t.a > 90) { goto again_inside; } t.b; }) } };
    sum = sum * 100 + v[0].a + v[1].a + v[1].b;
    if (++n < 3) { goto again; }
    return sum;
}

static long by_address(int x)
{
    static void* const labels[2] = { &&again, &&done };
    int n = 0;
    long sum = 0;
again:;
    Pair s = { n != 0 ? s.b + x : 1, 7 };
    sum = sum * 100 + s.a;
    n += 1;
    goto *labels[n == 3];
done:
    return sum;
}

// The first list sees only a forward reference to again. Its placement after the first query
// must make the second list preserve the value read through p (#6585).
static long placed_later(int x)
{
    int n = 0;
    long sum = 0;
    Pair* p = 0;
    if (x == 0)
    {
        goto again;
    }
before:;
    Pair first = { x, 9 };
    sum += first.b;
again:;
    Pair next = { p != 0 ? p->b + x : 1, 7 };
    p = &next;
    sum = sum * 100 + p->a;
    if (++n < 3)
    {
        goto again;
    }
    return sum;
}

// Two static tables use the same label names as the preceding function. B1 borrows and rewinds
// the ordinary reader's label table separately for each. The literal is reached again by address.
static long addressed_literal(int x)
{
    static void* const start[] = { &&again };
    static void* const stop[] = { &&done };
    const Pair* p = 0;
    int n = 0;
    long sum = 0;
again:;
    p = &(Pair){ p != 0 ? p->b + x : 1, 11 };
    sum = sum * 100 + p->a;
    n += 1;
    goto *(n < 3 ? start[0] : stop[0]);
done:
    return sum;
}

// What the program writes between two passes is gone afterwards, also from the parts that the list leaves out.
static long rest(int x)
{
    int n = 0;
    long sum = 0;
again:;
    struct { int a; int b[3]; char text[6]; } s = { .a = x + n, .text = "ab" };
    char text[8] = "xyz";
    sum = sum * 100 + s.a + s.b[0] + s.b[1] + s.b[2] + s.text[3] + s.text[5] + text[5] + (text[0] == 'x');
    s.a = s.b[0] = s.b[1] = s.b[2] = s.text[3] = s.text[5] = text[0] = text[5] = 1;
    if (++n < 3) { goto again; }
    return sum;
}

// Each round of a loop has an object of its own, and a jump forward runs nothing again.
static long loops(int x)
{
    long sum = 0;
    for (int i = 0; i < 3; i += 1)
    {
        Pair s = { i + x, 7 };
        if (s.a == 2) { goto next; }
        sum = sum * 100 + s.a;
    next:;
        Pair t = { s.b, s.a };
        sum += t.a * t.b;
    }
    return sum;
}

const IaCase ia_cases[] = {
    { "by_name", by_name },
    { "array", array },
    { "by_pointer", by_pointer },
    { "by_call", by_call },
    { "mixed", mixed },
    { "either", either },
    { "braced_scalar", braced_scalar },
    { "large", large },
    { "aligned", aligned },
    { "lanes", lanes },
    { "literal", literal },
    { "literal_array", literal_array },
    { "literal_same", literal_same },
    { "literal_operand", literal_operand },
    { "literal_inside", literal_inside },
    { "nested", nested },
    { "by_address", by_address },
    { "placed_later", placed_later },
    { "addressed_literal", addressed_literal },
    { "rest", rest },
    { "loops", loops },
};
const int ia_case_count = sizeof(ia_cases) / sizeof(ia_cases[0]);
