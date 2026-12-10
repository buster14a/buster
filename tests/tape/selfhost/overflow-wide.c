// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_add_overflow, sub and mul of 128-bit integers (c_tape_values.c's folds of 128-bit constants:
// `is_signed && __builtin_add_overflow((__int128)x, (__int128)y, &signed_result)`), signed and unsigned, at the edges
// where each overflows and where it just fits. Each flag and each stored value, the wrapped one where it overflows, is
// mixed into run's result, clang -O0's; run(1) and run(-1) flip the operands' signs where they come from x.
typedef __int128 I;
typedef unsigned __int128 U;

#define MIX(v, f) (h = (h * 1000003u ^ (unsigned long)(v)) * 1000003u ^ (unsigned long)((U)(v) >> 64), h = h * 1000003u ^ (unsigned long)(f))

long run(long x)
{
    const I one = (I)(x * x);
    const I sign = (I)x;
    const I max = (I)(((U)1 << 127) - 1u);
    const I min = -max - one;
    unsigned long h = 0;
    I r = 0;
    U u = 0;
    int f = 0;
    // Signed add and subtract.
    f = __builtin_add_overflow(max, one, &r);
    MIX(r, f);
    f = __builtin_add_overflow(max - one, one, &r);
    MIX(r, f);
    f = __builtin_sub_overflow(min, one, &r);
    MIX(r, f);
    f = __builtin_sub_overflow(min + one, one, &r);
    MIX(r, f);
    f = __builtin_add_overflow(min, min, &r);
    MIX(r, f);
    f = __builtin_sub_overflow(max * sign, min, &r);
    MIX(r, f);
    // Signed multiply: MIN by -1 and by 1, -2^64 by 2^63 (exactly MIN), 2^64 by 2^63, 0 by a negative value, and
    // others either side of the edge.
    f = __builtin_mul_overflow(min, -one, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(min, one, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(-(one << 64), one << 63, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(sign * (one << 64), one << 63, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(one - one, -5 * one, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(max, max, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(min, min, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(sign * 3, one << 100, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(one << 100, sign * (one << 30), &r);
    MIX(r, f);
    f = __builtin_mul_overflow((I)0x123456789abcdef0 * sign, (I)0x0fedcba987654321 << 8, &r);
    MIX(r, f);
    f = __builtin_mul_overflow((I)0x123456789abcdef0 * sign, (I)0x0fedcba987654321 << 2, &r);
    MIX(r, f);
    // Unsigned: max + 1, 0 - 1, 2^64 by 2^64, (2^64 - 1) squared, and the cross products' carry.
    const U umax = ~(U)0;
    const U uone = (U)one;
    f = __builtin_add_overflow(umax, uone, &u);
    MIX(u, f);
    f = __builtin_add_overflow(umax - uone, uone, &u);
    MIX(u, f);
    f = __builtin_sub_overflow(uone - uone, uone, &u);
    MIX(u, f);
    f = __builtin_mul_overflow(uone << 64, uone << 64, &u);
    MIX(u, f);
    f = __builtin_mul_overflow((uone << 64) - 1u, (uone << 64) - 1u, &u);
    MIX(u, f);
    f = __builtin_mul_overflow((uone << 64) + 1u, (uone << 64) - 1u, &u);
    MIX(u, f);
    f = __builtin_mul_overflow((uone << 64) + 2u, (uone << 64) - 1u, &u);
    MIX(u, f);
    f = __builtin_mul_overflow(uone << 100, uone << 30, &u);
    MIX(u, f);
    f = __builtin_mul_overflow(uone << 3, umax >> 3, &u);
    MIX(u, f);
    f = __builtin_mul_overflow(uone << 3, (umax >> 3) + 1u, &u);
    MIX(u, f);
    // Operands of other kinds: a long, an unsigned long, a constant wider than 64 bits, and a constant that fits in 32.
    f = __builtin_add_overflow(x, (I)0x7fffffffffffffff << 64, &r);
    MIX(r, f);
    f = __builtin_mul_overflow((unsigned long)x, ((U)1 << 64) + 1u, &u);
    MIX(u, f);
    f = __builtin_sub_overflow(-7, max * sign, &r);
    MIX(r, f);
    f = __builtin_mul_overflow(5u, ((U)0x3333333333333333 << 64 | 0x3333333333333333u) + uone, &u);
    MIX(u, f);
    // Through a pointer, the result over an operand.
    I* const p = &r;
    r = ((I)0x2aaaaaaaaaaaaaaa << 64 | (I)0xaaaaaaaaaaaaaaaau) * sign;
    f = __builtin_mul_overflow(r, 3, p);
    MIX(r, f);
    f = __builtin_add_overflow(r, r, p);
    MIX(r, f);
    // Under && in a conditional, as c_tape_values.c has it.
    const int q = x > 0 && __builtin_mul_overflow(max, sign * 2, &r) ? 7 : 3;
    MIX(r, q);
    return (long)(h >> 1);
}
