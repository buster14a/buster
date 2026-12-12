// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this callee is cross-linked with the other compiler's caller.

#include "small-types.h"

struct HalfShort half_short(struct HalfShort s, long k)
{
    s.b = (short)(s.b + k);
    return s;
}

struct BrainFloats brain_floats(struct BrainFloats s)
{
    struct BrainFloats r = s;
    r.a = s.b;
    r.b = s.a;
    r.c = s.c * 2;
    return r;
}

struct HalfPair half_pair(struct HalfPair s, struct HalfPair t)
{
    struct HalfPair r = { t.a, s.b + t.b };
    return r;
}

struct Bits bits(struct Bits s, long k)
{
    struct Bits r = { (_BitInt(37))((long)s.a + k), (unsigned _BitInt(100))((unsigned __int128)s.b + (unsigned __int128)k) };
    return r;
}
