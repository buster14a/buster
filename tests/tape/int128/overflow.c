// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Generic overflow builtins with a 128-bit operand or result beside narrower results and operands of the other
// signedness (#4246): the exact result, which can need 129 bits (add, subtract) or twice as many (multiply),
// fits the result's type or not, its low bits stored either way, as clang -O0 and -O2 decide (#4252's wide code
// took the same-signedness 128-bit results). The typed builtins' constant 128-bit operands truncate to their
// prototype's type, as the full pipeline folds them; a runtime one's conversion there is unsupported.
long run(long x)
{
    __int128 sr = 0;
    unsigned __int128 ur = 0;
    long lr = 0;
    int ir = 0;
    unsigned long ul = 0;
    unsigned int ui = 0;
    long total = 0;
    total += __builtin_add_overflow((__int128)x * 3 - 5, (__int128)(x + 2) << 60, &sr) * 100;
    total += (long)(sr >> 64) + (long)sr % 991;
    total += __builtin_sub_overflow((unsigned __int128)(unsigned long)(x + 3) << 60, 7, &ur) * 10;
    total += (long)(ur >> 64) + (long)ur % 983;
    total += __builtin_mul_overflow((__int128)x - 100, (__int128)x + 7, &sr) * 100;
    total += (long)(sr >> 64) + (long)sr % 977;
    total += __builtin_mul_overflow(((unsigned __int128)(unsigned long)(x + 3) << 64) | 7u, (unsigned __int128)(unsigned long)(x + 1), &ur) * 10;
    total += (long)(ur >> 64) + (long)ur % 971;
    // A narrower result: the exact result decided past 128 bits for the products.
    total += __builtin_add_overflow((__int128)x * 1000000, (__int128)7, &lr) * 1000;
    total += lr % 961;
    total += __builtin_mul_overflow((__int128)x, 3, &lr) * 100;
    total += lr % 953;
    total += __builtin_mul_overflow((__int128)x, (__int128)x, &ir) * 10;
    total += ir % 947;
    total += __builtin_sub_overflow((__int128)x * 1000000, 9, &ul) * 1000;
    total += (long)(ul % 941);
    total += __builtin_add_overflow((unsigned __int128)(unsigned long)x, 1, &ui) * 10;
    total += ui % 937;
    // Operands of the other signedness than the 128-bit result's.
    total += __builtin_add_overflow(x, 1, &ur) * 100;
    total += (long)(ur >> 64) + (long)ur % 929;
    total += __builtin_sub_overflow((unsigned __int128)(unsigned long)x, 1, &sr) * 10;
    total += (long)(sr >> 64) + (long)sr % 919;
    total += __builtin_mul_overflow(x, -2, &ur);
    total += (long)(ur >> 64) + (long)ur % 911;
    total += __builtin_mul_overflow((unsigned __int128)(unsigned long)(x + 1), -3, &sr);
    total += (long)(sr >> 64) + (long)sr % 907;
    // A typed builtin's constant 128-bit operand, truncated to its type.
    total += __builtin_sadd_overflow((__int128)2000000000, 1, &ir) * 1000;
    total += ir % 887;
    total += __builtin_uaddl_overflow((unsigned __int128)4000000000u, 2, &ul);
    total += (long)(ul % 881);
    return total;
}
