// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this callee is cross-linked with the other compiler's caller.

#include "bitints.h"

unsigned long bits_small(_BitInt(7) a, unsigned _BitInt(1) b, unsigned _BitInt(37) c, _BitInt(48) d, unsigned _BitInt(64) e)
{
    return (unsigned long)(long)a * 3 + (unsigned long)b * 5 + (unsigned long)c * 7 + (unsigned long)(long)d * 11 + (unsigned long)e * 13;
}

unsigned __int128 bits_wide(unsigned _BitInt(65) a, _BitInt(100) b, unsigned _BitInt(128) c)
{
    return (unsigned __int128)a * 3 + (unsigned __int128)(__int128)b * 5 + (unsigned __int128)c * 7;
}

long bits_stack(long a, long b, long c, long d, long e, _BitInt(48) f, unsigned _BitInt(100) g, _BitInt(9) h, _BitInt(128) i)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + (long)f * 6 + (long)(unsigned long)g * 7 + (long)h * 8 + (long)(__int128)i * 9;
}

_BitInt(7) bits_return7(long x)
{
    return (_BitInt(7))x;
}

unsigned _BitInt(37) bits_return37(long x)
{
    return (unsigned _BitInt(37))x;
}

_BitInt(100) bits_return100(long x)
{
    return (_BitInt(100))x;
}

unsigned _BitInt(128) bits_return128(long x)
{
    return (unsigned _BitInt(128))((unsigned __int128)(unsigned long)x << 64 | (unsigned long)~x);
}
