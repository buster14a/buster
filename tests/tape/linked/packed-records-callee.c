// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4696, #4697: this callee is cross-linked with the other compiler's caller.

#include "packed-records.h"

struct ShortsPack2 give_shorts_pack2(long a)
{
    struct ShortsPack2 r = { 0, 0, 0, { (unsigned)a + 1 } };
    return r;
}

long take_shorts_pack2(struct ShortsPack2 a, long b)
{
    return a.a + a.b + a.c + a.m1.m0 + b;
}

long take_char_packed(struct CharPacked a, long b)
{
    return a.c + a.n.a + b;
}

long take_short_packed(struct ShortPacked a, long b)
{
    return a.s + a.n.a + a.l + b;
}

long take_int_packed(struct IntPacked a, long b)
{
    return a.i + a.n.a + b;
}

long take_two_shorts_packed(struct TwoShortsPacked a, long b)
{
    return a.s + a.t + a.n.a + b;
}

long take_short_two_shorts(struct ShortTwoShorts a, long b)
{
    return a.x + a.m.s + a.m.t + a.m.n.a + b;
}

long take_bits_packed_double(struct BitsPackedDouble a, long b)
{
    return a.a + a.b + (long)a.m1.m0 + a.m2[0] + b;
}

long take_int_packed_union(struct IntPackedUnion a, long b)
{
    return a.i + (long)a.u.m0 + b;
}

long take_packed_array(struct PackedArray a, long b)
{
    return a.c + a.n[0].a + a.n[1].a + a.d + b;
}

struct CharPacked give_char_packed(long a)
{
    struct CharPacked r = { (char)a, { (int)-a } };
    return r;
}

struct IntPackedUnion give_int_packed_union(long a)
{
    struct IntPackedUnion r = { (int)a, { a * 0.5 } };
    return r;
}

long take_zero_int(struct ZeroInt a, long b)
{
    return a.c * 10 + a.d + b;
}

long take_zero_long(struct ZeroLong a, long b)
{
    return a.c * 10 + a.d + b;
}

long take_zero_middle(struct ZeroMiddle a, long b)
{
    return a.m0 * 1000 + a.m1_0 * 100 + a.m1_2 * 10 + a.m2 + b;
}

long take_zero_short(struct ZeroShort a, long b)
{
    return a.c * 10 + a.d + b;
}

long take_zero_pragma(struct ZeroPragma a, long b)
{
    return a.c * 10 + a.d + b;
}

struct ZeroLong give_zero_long(long a)
{
    struct ZeroLong r = { (char)a, (char)(a + 1) };
    return r;
}

struct ZeroMiddle give_zero_middle(long a)
{
    struct ZeroMiddle r = { a, (unsigned)a + 1, (unsigned)a + 2, (int)a + 3 };
    return r;
}
