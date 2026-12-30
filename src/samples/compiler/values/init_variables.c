// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Initializers and constants of a function's objects, for buster-opt's sake (slice O2 of #6202). It keeps scalars and small structures in
// variables when nothing takes their address, so the other initializer fixtures, which compare an object's bytes, never see those. Members are
// read by name here. The last functions ask for the values of `const` objects and for what the engine's readers answer in ordinary code.

#include <stddef.h>

typedef int V4 __attribute__((vector_size(16)));
typedef struct
{
    int x, y;
} Point;
typedef struct
{
    Point p;
    float f;
    short s;
} Nested;
typedef struct
{
    int before;
    V4 v;
    int after;
} WithVector;
typedef struct
{
    int id;
    int rows[4];
    Point at[3];
} Record;

int iv_calls;

static int iv_call(int x)
{
    iv_calls += 1;
    return x + 1;
}

static Point iv_point(int x)
{
    return (Point){ x, iv_call(x) };
}

static unsigned long iv_nested(Nested n)
{
    return (((unsigned long)n.p.x * 31u + (unsigned long)n.p.y) * 31u + (unsigned long)(long)(n.f * 4.0f)) * 31u + (unsigned long)n.s;
}

// ---------------------------------------------------------------------------
// Structures that are split into variables
// ---------------------------------------------------------------------------

unsigned long iv_split(int which, int a, int b)
{
    unsigned long r = 0u;
    switch (which)
    {
        case 0: { Nested n = { { a, b }, 1.5f, 7 }; r = iv_nested(n); } break;
        case 1: { Nested n = { a, b, 2.5f, 8 }; r = iv_nested(n); } break;
        case 2: { Nested n = { .p.y = a, .s = b, .p = { .x = b } }; r = iv_nested(n); } break;
        case 3: { Nested n = { .p = { a, b }, .p.x = 0, 9, .f = a }; r = iv_nested(n); } break;
        case 4: { Nested n = { iv_point(a), b, a }; r = iv_nested(n); } break;
        case 5: { Nested n = { .p = iv_point(a), .p.y = 5 }; r = iv_nested(n); } break;
        case 6: { Nested n = { (Point){ a, b }, { b }, { a } }; r = iv_nested(n); } break;
        case 7: { Nested n = {}; r = iv_nested(n); n = (Nested){ .f = 3, a }; r += iv_nested(n); } break;
        case 8: { Nested n = { { a > b ? a : b, a && b }, .f = ({ int k = a; for (int i = 0; i < 3; i += 1) k += b; k; }) }; r = iv_nested(n); } break;
        case 9: { int n = { a }; int m = { 0 }, k = {}; r = (unsigned long)(n * 100 + m + k); } break;
        case 10: { Point q = { a, b }, s = a > 1 ? q : (Point){ .y = a }; r = (unsigned long)(s.x * 100 + s.y); } break;
        default: break;
    }
    return r;
}

// A list that a jump comes back to: each round has the values of that round.
unsigned long iv_again(int a)
{
    unsigned long r = 0u;
    int rounds = 0;
again:;
    Nested n = { { a, rounds }, .s = iv_call(a) };
    int row[5] = { a, [3] = rounds };
    r = r * 7u + iv_nested(n) + (unsigned long)(row[0] + row[1] * 10 + row[3] * 100 + row[4]);
    a += 2;
    if (rounds++ < 3)
    {
        goto again;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Lanes and rows
// ---------------------------------------------------------------------------

unsigned long iv_lanes(int which, int a, int b)
{
    unsigned long r = 0u;
    WithVector w = { 0 };
    switch (which)
    {
        case 0: w = (WithVector){ 1, { a, b, a + b }, 9 }; break;
        case 1: w = (WithVector){ 1, a, b, 3, 4, 9 }; break;
        case 2: w = (WithVector){ .after = 2, .v = { a > b ? a : b, a || b, iv_call(b) } }; break;
        case 3: { const V4 v = { b, a }; w = (WithVector){ 1, v, a }; } break;
        case 4: { const V4 v = { b, a }; w = (WithVector){ .v = (V4){ v }, .before = b }; } break;
        case 5: { WithVector all[3] = { [0 ... 1] = { a, { b, a }, 1 }, [1].v = { 7 }, 8 }; w = all[a & 1]; } break;
        case 6: { const V4* const p = &(V4){ a, 2, b }; w.v = *p; w.after = (*&(V4){ b })[0]; } break;
        default: break;
    }
    r = (unsigned long)(w.before + w.after * 10);
    for (int i = 0; i < 4; i += 1)
    {
        r = r * 31u + (unsigned long)w.v[i];
    }
    return r;
}

// Outer designators come back to a row, a union's members take turns, and ranges have rows.
unsigned long iv_records(int which, int a, int b)
{
    union
    {
        int i[2];
        struct
        {
            short s;
            Point p;
        } q;
    } u = { .q = { 1, { a, b } }, .i = { 5 } };
    Record all[2] = { { a, { 1, b }, { [2] = { .y = 4 } } }, { .rows = { 9 }, .rows[2] = a, b } };
    Record same[3] = { [0 ... 2] = { .at = { [0 ... 1] = { a, 3 } } }, [1].at[1].x = b };
    unsigned long r = (unsigned long)(u.i[0] * 7 + u.i[1]);
    const Record* const t = which < 2 ? &all[which] : &same[which - 2];
    r = r * 31u + (unsigned long)t->id;
    for (int i = 0; i < 4; i += 1)
    {
        r = r * 31u + (unsigned long)t->rows[i];
    }
    for (int i = 0; i < 3; i += 1)
    {
        r = (r * 31u + (unsigned long)t->at[i].x) * 31u + (unsigned long)t->at[i].y;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------

// Each static object needs the value of a `const` object of the function: an automatic one, a static one, and what their addresses lead to.
long iv_const_objects(int x)
{
    const int n = 5;
    const int chain = n * 2 + 1;
    static const int fixed[3] = { 7, 8, 9 };
    static const int* const to_fixed = &fixed[1];
    const char* const text = "text";
    const struct
    {
        Point p;
        const char* name;
    } whole = { { n, chain }, "whole" };
    static int a = chain, b = fixed[2], c = to_fixed[-1], d = whole.p.y;
    static const char* e = text;
    static const char* f = whole.name + 1;
    static int g[] = { [n - 2] = 4 };
    a += x;
    return a + b * 100 + c * 10000 + d * 1000000 + (long)e[2] * 100000000 + (long)f[0] * 10000000000 + (long)(sizeof g / sizeof *g) * 10000000000000 +
           (long)(__builtin_constant_p(n) + __builtin_constant_p(fixed[0]) * 2 + __builtin_constant_p(x) * 4) * 1000000000000000;
}

long iv_answers(int which, int x)
{
    long r = 0;
    Record records[2] = { { x, { 1, 2 } }, { 4, { 5, x } } };
    int lvalue = x;
    switch (which)
    {
        case 0: r = __builtin_types_compatible_p(int, const int) + __builtin_types_compatible_p(__typeof__(x), long) * 2 + __builtin_types_compatible_p(int[], int[5]) * 4; break;
        case 1: __builtin_choose_expr(1, lvalue, 3) = 8; r = lvalue; break;
        case 2: r = __builtin_choose_expr(sizeof(long) == 8, iv_call(x), "other") + (long)sizeof(__builtin_choose_expr(0, x, 1L)); break;
        case 3: r = _Generic(records[x & 1].id, int: iv_call(x), default: 0) + _Generic(&records[0], const Record*: 1, Record*: 2) * 100; break;
        case 4: r = (long)(offsetof(Record, at[x & 1].y) + offsetof(Record, rows[2]) * 100); break;
        case 5: r = (long)(sizeof records[x].at + sizeof(Record) * 100 + sizeof "text" * 10000 + _Alignof(Record) * 100000 + sizeof(struct Inside { char c[3]; }) * 1000000 + sizeof(struct Inside)); break;
        default: break;
    }
    return r;
}
