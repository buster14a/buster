// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: conditionals of 128-bit integers (c_builtin.c's overflow folds: `an == bn ? a + b : (a >= b ? a - b : b - a)`).
// Each arm is an object whose address the result's register holds; an integer second arm is widened first. run's
// values are clang -O0's.
typedef unsigned __int128 u128;
typedef __int128 i128;
static u128 magnitude(u128 a, u128 b, int an, int bn)
{
    return an == bn ? a + b : (a >= b ? a - b : b - a);
}
static i128 pick(int c, i128 a, unsigned long b)
{
    return c ? a : b;
}
static u128 mixed(int c, i128 a, u128 b)
{
    return c > 1 ? a : b;
}
long run(long x)
{
    u128 big = (u128)x << 70;
    u128 m1 = magnitude(big, 3, 0, 0);
    u128 m2 = magnitude(big, 3, 0, 1);
    u128 m3 = magnitude(3, big, 1, 0);
    i128 p = pick(x > 3, -(i128)x << 66, 7ul);
    i128 q = pick(x > 9, -(i128)x << 66, 0xfffffffffffffff0ul);
    u128 r = mixed((int)x, -(i128)1, 5);
    long h = (long)(m1 >> 64) ^ (long)(m2 >> 60) ^ (long)(m3 >> 62) ^ (long)(m1 + m2 + m3);
    h = h * 31 + (long)(p >> 64) + (long)p;
    h = h * 31 + (long)(q >> 64) + (long)q;
    h = h * 31 + (long)(r >> 64) + (long)(r >> 1);
    return h;
}
