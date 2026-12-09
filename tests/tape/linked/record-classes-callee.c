// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4694, #4695, #4698: this callee is cross-linked with the other compiler's caller.

#include "record-classes.h"

struct Empty give_empty(int a, long b)
{
    struct Empty e = { };
    record_classes_seen = (a == 7) + 2 * (b == 9);
    return e;
}

struct Zero give_zero(int a, long b)
{
    struct Zero z = { };
    record_classes_seen = (a == 7) + 2 * (b == 9);
    return z;
}

long take_empty(struct Empty e, int a, struct Empty f, long b)
{
    return a * 10 + b;
}

long take_inside(struct EmptyInside p)
{
    return p.m0 * 100 + (long)(p.m2 * 10) + (long)p.m3;
}

long take_first(struct EmptyFirst p)
{
    return p.a;
}

long take_last(struct EmptyLast p)
{
    return p.a;
}

long take_array(struct EmptyArray p)
{
    return (long)p.a;
}

struct EmptyLast give_last(long x)
{
    struct EmptyLast r = { x + 1, { } };
    return r;
}

struct EmptyFirst give_first(long x)
{
    struct EmptyFirst r = { { }, x + 2 };
    return r;
}

long take_pad_double(struct PadDouble s, long x, double y)
{
    return (long)s.d + x + (long)y;
}

long take_pad_long(struct PadLong s, long x)
{
    return s.l + x;
}

long take_pad_ints(struct PadInts s, long x)
{
    return (long)s.d + x;
}

long take_pad_byte(struct PadByte s, long x)
{
    return (long)s.d + x;
}

long take_pad_second(struct PadSecond s, long x)
{
    return (long)s.d + x;
}

long take_pad_only(struct PadOnly p, long x, struct PadOnlyTwo q, long y)
{
    return x * 10 + y;
}

long take_pad_late(long a, long b, long c, long d, long e, long f, struct PadLong s, long g)
{
    return a + b + c + d + e + f + s.l * 100 + g * 1000;
}

double take_pad_late_sse(double a, double b, double c, double d, double e, double f, double g, double h, struct PadDouble s, double i)
{
    return a + b + c + d + e + f + g + h + s.d * 100 + i * 1000;
}

struct PadLong give_pad_long(long x)
{
    struct PadLong r;
    r.l = x;
    return r;
}

struct PadDouble give_pad_double(long x)
{
    struct PadDouble r;
    r.d = x + 0.5;
    return r;
}

struct PadOnly give_pad_only(long x)
{
    struct PadOnly r;
    (void)x;
    return r;
}

long take_flexible(struct Flexible p)
{
    return p.m0;
}

long take_flexible_chars(struct FlexibleChars p, int x)
{
    return p.m0 + x;
}

long take_ends_flexible(struct EndsFlexible p, long x)
{
    return p.a + p.f.m0 * 10 + x;
}

long take_flexible_union(union FlexibleUnion p, long x)
{
    return p.a + x;
}

struct FlexibleChars give_flexible_chars(int x)
{
    struct FlexibleChars r = { x };
    return r;
}
