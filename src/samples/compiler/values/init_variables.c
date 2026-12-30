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

const int fixed[3] = { 1, 2, 3 };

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
// Structures that are split into variables, and scalars with braces. Each has a function of its own, since only so many are split in one.
// ---------------------------------------------------------------------------

#define IV_SPLIT(n, ...) \
    static unsigned long iv_split_##n(int a, int b) \
    { \
        Nested s = __VA_ARGS__; \
        return iv_nested(s) + (unsigned long)(a - b); \
    }
IV_SPLIT(0, { { a, b }, 1.5f, 7 })
IV_SPLIT(1, { a, b, 2.5f, 8 })
IV_SPLIT(2, { .p.y = a, .s = b, .p = { .x = b } })
IV_SPLIT(3, { .p = { a, b }, .p.x = 0, 9, .f = a })
IV_SPLIT(4, { iv_point(a), b, a })
IV_SPLIT(5, { .p = iv_point(a), .p.y = 5 })
IV_SPLIT(6, { (Point){ a, b }, { b }, { a } })
IV_SPLIT(7, {})
IV_SPLIT(8, { { a > b ? a : b, a && b }, .f = ({ int k = a; for (int i = 0; i < 3; i += 1) k += b; k; }) })
IV_SPLIT(9, a > 1 ? (Nested){ { 1, a }, b } : (Nested){ .f = 3, a })
IV_SPLIT(10, { .p = { a, b }, .f = 1, .p = { .y = 3 } })

static unsigned long iv_scalars(int a, int b)
{
    int n = { a }, m = { 0 }, k = {};
    double d = { b };
    int* p = { &m };
    return (unsigned long)(n * 100 + m + k) + (unsigned long)(d * 2.0) + (unsigned long)(*p == 0);
}

// A list that a jump comes back to: each round has the values of that round.
static unsigned long iv_again(int a, int b)
{
    unsigned long r = 0u;
    int rounds = 0;
again:;
    Nested n = { { a, rounds }, .s = iv_call(a) };
    int row[5] = { a, [3] = rounds };
    r = r * 7u + iv_nested(n) + (unsigned long)(row[0] + row[1] * 10 + row[3] * 100 + row[4]);
    a += b;
    if (rounds++ < 3)
    {
        goto again;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Lanes and rows
// ---------------------------------------------------------------------------

static unsigned long iv_with_vector(WithVector w)
{
    unsigned long r = (unsigned long)(w.before + w.after * 10);
    for (int i = 0; i < 4; i += 1)
    {
        r = r * 31u + (unsigned long)w.v[i];
    }
    return r;
}

#define IV_LANES(n, ...) \
    static unsigned long iv_lanes_##n(int a, int b) \
    { \
        WithVector w = __VA_ARGS__; \
        return iv_with_vector(w) + (unsigned long)(a - b); \
    }
IV_LANES(0, { 1, { a, b, a + b }, 9 })
IV_LANES(1, { 1, a, b, 3, 4, 9 })
IV_LANES(2, { .after = 2, .v = { a > b ? a : b, a || b, iv_call(b) } })
IV_LANES(3, { .v = { a, b }, .v = { b } })
IV_LANES(4, { .v = { a, b, 1 }, .before = b, .v = { 3, b }, 4 })
IV_LANES(5, { .v = (V4){ (V4){ b, a } }, .before = b })
IV_LANES(6, { 2, *&(V4){ a, 2, b }, (*&(V4){ b })[0] })
IV_LANES(7, { .v = { a, b, 1, 2 }, .before = b, .v = 3, a }) // the last two lanes keep their values

static unsigned long iv_vector_range(int a, int b)
{
    WithVector all[3] = { [0 ... 1] = { a, { b, a }, 1 }, [1].v = { 7 }, 8 };
    return iv_with_vector(all[a & 1]) * 31u + iv_with_vector(all[2]);
}

// Outer designators come back to a row, a union's members take turns, and ranges have rows and strings.
static unsigned long iv_record(const Record* t)
{
    unsigned long r = (unsigned long)t->id;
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

static unsigned long iv_records(int a, int b)
{
    Record all[2] = { { a, { 1, b }, { [2] = { .y = 4 } } }, { .rows = { 9 }, .rows[2] = a, b } };
    Record same[3] = { [0 ... 2] = { .at = { [0 ... 1] = { a, 3 } } }, [1].at[1].x = b };
    return iv_record(&all[a & 1]) + iv_record(&same[1]) * 3u + iv_record(&same[2]) * 5u;
}

static unsigned long iv_union(int a, int b)
{
    union
    {
        int i[2];
        struct
        {
            short s;
            Point p;
        } q;
    } u = { .q = { 1, { a, b } }, .i = { 5 } }, v = { .i = { a, b }, .q.p.y = 6 };
    return (unsigned long)(u.i[0] * 7 + u.i[1] + v.q.s * 100 + v.q.p.x * 1000 + v.q.p.y);
}

static unsigned long iv_strings(int a, int b)
{
    char rows[5][5] = { [0 ... 2] = "ab", [3] = { "xyz" }, { a, b } };
    unsigned long r = 0u;
    for (int i = 0; i < 25; i += 1)
    {
        r = r * 31u + (unsigned char)rows[i / 5][i % 5];
    }
    return r;
}

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------

// Each static object needs the value of a `const` object of the function: an automatic one, a static one, and what their addresses lead to.
static unsigned long iv_const_objects(int x, int y)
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
    a += x - y;
    return (unsigned long)(a + b * 100 + c * 10000 + d * 1000000 + (long)e[2] * 100000000 + (long)f[0] * 10000000000 + (long)(sizeof g / sizeof *g) * 10000000000000 +
           (long)(__builtin_constant_p(n) + __builtin_constant_p(fixed[0]) * 2 + __builtin_constant_p(x) * 4) * 1000000000000000);
}

// The same names or places among a function's variables, and none of them is a constant here.
static int iv_const_places(int x, int y, const int n, const int chain, const int whole, const int text)
{
    return x + y + __builtin_constant_p(n) + __builtin_constant_p(chain) * 2 + __builtin_constant_p(whole) * 4 + __builtin_constant_p(text) * 8;
}

static unsigned long iv_const_names(int n, const int chain)
{
    extern const int fixed[3];
    const int text = n;
    return (unsigned long)(__builtin_constant_p(n) + __builtin_constant_p(chain) * 2 + __builtin_constant_p(fixed[0]) * 4 + __builtin_constant_p(text) * 8 + iv_const_places(n, chain, n, chain, n, chain));
}

static unsigned long iv_answers(int x, int y)
{
    Record records[2] = { { x, { 1, 2 } }, { 4, { 5, x } } };
    int value = x;
    __builtin_choose_expr(1, value, 3) = 8 + y;
    long r = value;
    r = r * 31 + __builtin_types_compatible_p(int, const int) + __builtin_types_compatible_p(__typeof__(x), long) * 2 + __builtin_types_compatible_p(int[], int[5]) * 4 +
        __builtin_types_compatible_p(__typeof__(iv_call), int(int)) * 8 + (long)sizeof(__builtin_types_compatible_p(int(int[static 3]), int(int*)));
    r = r * 31 + __builtin_choose_expr(sizeof(long) == 8, iv_call(x), "other") + (long)sizeof(__builtin_choose_expr(0, x, 1L));
    r = r * 31 + _Generic(records[x & 1].id, int: iv_call(x), default: 0) + _Generic(&records[0], const Record*: 1, Record*: 2) * 100;
    r = r * 31 + (long)(offsetof(Record, at[x & 1].y) + offsetof(Record, rows[2]) * 100);
    r = r * 31 + (long)(sizeof records[x].at + sizeof(Record) * 100 + sizeof "text" * 10000 + _Alignof(Record) * 100000);
    r = r * 31 + (long)(sizeof(struct Inside { char c[3]; }) * 10 + sizeof(struct Inside));
    return (unsigned long)r;
}

unsigned long (*const iv_forms[])(int, int) = {
    iv_split_0, iv_split_1, iv_split_2,  iv_split_3,  iv_split_4, iv_split_5, iv_split_6, iv_split_7, iv_split_8,      iv_split_9, iv_split_10,
    iv_scalars, iv_again,   iv_lanes_0,  iv_lanes_1,  iv_lanes_2, iv_lanes_3, iv_lanes_4, iv_lanes_5, iv_lanes_6,      iv_lanes_7, iv_vector_range,
    iv_records, iv_union,   iv_strings,  iv_const_objects, iv_const_names, iv_answers,
};
const int iv_form_count = sizeof iv_forms / sizeof iv_forms[0];
