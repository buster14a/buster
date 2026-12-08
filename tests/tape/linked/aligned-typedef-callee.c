// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4329: this callee is cross-linked with the other compiler's caller.

#include "aligned-typedef.h"

struct Off shared_off = { 7, 0x0102030405060708ull };
struct Dbl shared_dbl = { -9, 6.25 };
u shared_u[3] = { 100, 200, 300 };
struct Vec shared_vec = { 9, { 1.0f, 2.0f, 3.0f, 4.0f } };

long take_off(long before, struct Off value, long after)
{
    return (before != 1) + (value.c != 3) + (value.v != 0x1122334455667788ull) + (after != 2);
}

long take_at(long before, struct At value, long after)
{
    return (before != 1) + (value.v != 0x8877665544332211ull) + (value.c != 4) + (after != 2);
}

long take_short(long before, struct Short value, long after)
{
    return (before != 1) + (value.c != 5) + (value.h != -1234) + (after != 2);
}

long take_int2(long before, struct Int2 value, long after)
{
    return (before != 1) + (value.s != 6) + (value.i != -123456) + (after != 2);
}

long take_dbl(long before, struct Dbl value, double after)
{
    return (before != 1) + (value.i != 7) + (value.d != 1.5) + (after != 2.5);
}

long take_s1(long before, S1 value, long after)
{
    return (before != 1) + (value.a != 0x55aa55aa55aa) + (value.b != 8) + (after != 2);
}

u take_u(u first, s1 second, d4 third)
{
    return first * 2u + (u)second + (u)third;
}

struct Off give_off(long seed)
{
    struct Off r = { (char)seed, (u)seed * 3u };
    return r;
}

struct At give_at(long seed)
{
    struct At r = { (u)seed * 5u, (char)(seed + 1) };
    return r;
}

struct Short give_short(long seed)
{
    struct Short r = { (char)seed, (s1)(seed * -7) };
    return r;
}

struct Int2 give_int2(long seed)
{
    struct Int2 r = { (short)seed, (i2)(seed * -1000) };
    return r;
}

struct Dbl give_dbl(long seed)
{
    struct Dbl r = { (int)seed, (d4)seed / 4 };
    return r;
}

S1 give_s1(long seed)
{
    S1 r = { seed * 11, (char)(seed + 2) };
    return r;
}
