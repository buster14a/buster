// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: _BitInt parameters, arguments and results of 1 to 128 bits, signed and unsigned, in registers and on the
// stack (c_check_builtin_bits_test.c's rotations of each width). run's value is clang -O0's.

typedef unsigned __int128 u128;
static __attribute__((noinline)) unsigned long p37(unsigned _BitInt(37) x, long y) { return (unsigned long)x * 3 + (unsigned long)y; }
static __attribute__((noinline)) long ps7(_BitInt(7) x) { return (long)x; }
static __attribute__((noinline)) u128 p100(unsigned _BitInt(100) x, long y) { return (u128)x + (u128)y; }
static __attribute__((noinline)) u128 ps128(_BitInt(128) x) { return (u128)x; }
static __attribute__((noinline)) unsigned _BitInt(37) r37(long y) { return (unsigned _BitInt(37))y; }
static __attribute__((noinline)) _BitInt(7) rs7(long y) { return (_BitInt(7))y; }
static __attribute__((noinline)) _BitInt(100) r100(long y) { return (_BitInt(100))(y * 3); }
static __attribute__((noinline)) unsigned _BitInt(1) r1(long y) { return (unsigned _BitInt(1))y; }
static __attribute__((noinline)) long many(long a, long b, long c, long d, long e, _BitInt(48) f, unsigned _BitInt(100) g, _BitInt(9) h)
{
    return a + b + c + d + e + (long)f + (long)(unsigned long)g + (long)h;
}
long run(long x)
{
    u128 h = 0;
    for (long i = -3; i < 4; i += 1)
    {
        const long v = x * 0x123456789 + i * 0x0fedcba98765;
        h = h * 31 + p37((unsigned _BitInt(37))v, i) + (u128)ps7((_BitInt(7))v) * 7;
        h = h * 31 + p100((unsigned _BitInt(100))v, i) + ps128((_BitInt(128))v);
        h = h * 31 + (u128)r37(v) + (u128)(long)rs7(v) * 5 + (u128)r100(v) * 3 + (u128)r1(v) * 11;
        h = h * 31 + (u128)p37(r37(v), 2) + (u128)ps7(rs7(v));
        h = h * 31 + (u128)many(1, 2, 3, 4, 5, (_BitInt(48))v, (unsigned _BitInt(100))v, (_BitInt(9))v);
    }
    return (long)(h ^ (h >> 64));
}
