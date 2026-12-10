// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: a 128-bit integer passed for a parameter of another integer type, as assembler.c's
// link_add_fixup(..., addend) passes its __int128 addend for an int64_t: converted to the parameter's type first, as an
// assignment's value is, in a general register or on the stack, directly and through a pointer to the function.
// (Floating parameters, whose conversions call libgcc's helpers, are tests/tape/linked/wide-caller.c's.) run's values
// are clang -O0's.
static long integers(long a, int b, unsigned char c, short d, _Bool e, unsigned long f, int g, long h)
{
    unsigned long mixed = (unsigned long)a * 31u + (unsigned long)b;
    mixed = (mixed * 31u + c) * 31u + (unsigned long)d;
    mixed = (mixed * 31u + e) * 31u + (f >> 40);
    return (long)((mixed * 31u + (unsigned long)g) * 31u + (unsigned long)h);
}

static long through(long (*f)(long, int, unsigned char, short, _Bool, unsigned long, int, long), __int128 w, unsigned __int128 u)
{
    return f(w, u, w, u, w, u, w, u);
}

long run(long x)
{
    const __int128 wide = (__int128)x * 1000000007 * 1000000009;
    const unsigned __int128 unsigned_wide = (unsigned __int128)wide << 3;
    const __int128 zero = wide - wide;
    unsigned long result = (unsigned long)integers(wide, unsigned_wide, wide, unsigned_wide, wide, unsigned_wide, wide, unsigned_wide);
    result = result * 7u + (unsigned long)integers(1, 2, 3, 4, zero, 6, 7, (__int128)((unsigned __int128)x << 100) >> 100);
    result = result * 7u + (unsigned long)through(integers, wide + 3, unsigned_wide - 5);
    return (long)result;
}
