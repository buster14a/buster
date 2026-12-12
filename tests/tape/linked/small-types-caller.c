// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this caller is cross-linked with the other compiler's callee.

#include "small-types.h"

_Static_assert(sizeof(struct HalfShort) == 4 && sizeof(struct BrainFloats) == 8 && sizeof(struct HalfPair) == 16 && sizeof(struct Bits) == 24, "the records' sizes");

static unsigned short bits_of(const void* p)
{
    return *(const unsigned short*)p;
}

int main(void)
{
    long errors = 0;
    struct HalfShort s;
    *(unsigned short*)&s.a = 0x3c01;
    s.b = 7;
    struct HalfShort r = half_short(s, 5);
    errors += bits_of(&r.a) != 0x3c01 || r.b != 12;
    struct BrainFloats u;
    *(unsigned short*)&u.a = 0x1234;
    *(unsigned short*)&u.b = 0x4321;
    u.c = 1.5f;
    struct BrainFloats v = brain_floats(u);
    errors += bits_of(&v.a) != 0x4321 || bits_of(&v.b) != 0x1234 || v.c != 3.0f;
    struct HalfPair p;
    struct HalfPair q;
    *(unsigned short*)&p.a = 0x7c00;
    p.b = 2.5;
    *(unsigned short*)&q.a = 0xfe23;
    q.b = 0.25;
    struct HalfPair w = half_pair(p, q);
    errors += bits_of(&w.a) != 0xfe23 || w.b != 2.75;
    struct Bits b = { (_BitInt(37))-5, (unsigned _BitInt(100))((unsigned __int128)1 << 99) };
    struct Bits c = bits(b, 9);
    errors += (long)c.a != 4 || (unsigned __int128)c.b != ((unsigned __int128)1 << 99) + 9;
    return errors != 0;
}
