// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __int128 values passed and returned by the x86-64 ABI (two registers, or 16 aligned bytes of the stack where
// fewer than two are left), and shifted by a variable count.

typedef __int128 i128;
typedef unsigned __int128 u128;

static __attribute__((noinline)) u128 mix(u128 a, long b, u128 c)
{
    return (a << 3) + (u128)b + (c >> 1);
}

// The fourth 128-bit value has one register left, so it and every later one go on the stack.
static __attribute__((noinline)) i128 many(long a, i128 b, i128 c, i128 d, i128 e, long f)
{
    return b * 2 - c + d * 3 - e + a + f;
}

static __attribute__((noinline)) u128 shifted(u128 v, unsigned left, unsigned right)
{
    return (v << left) ^ (v >> right);
}

static __attribute__((noinline)) long fold(u128 v)
{
    return (long)(unsigned long)(v ^ (v >> 64)) & 0x3fffffffffffl;
}

long run(long x)
{
    const u128 big = ((u128)0x0123456789abcdefull << 64) | 0xfedcba9876543210ull;
    const i128 negative = -((i128)x << 70);
    long total = fold(mix(big, x, big >> 3));
    total = total * 7 + fold((u128)many(x, negative, (i128)big, 5, -(i128)x, 9));
    for (unsigned i = 0; i < 128; i += 13)
    {
        total = total * 3 + fold(shifted(big, i, 127 - i));
    }
    return total & 0x7fffffffffffffl;
}
