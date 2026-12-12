// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __builtin_nans and __builtin_nansl, as c_check_fp_actions_test.c's `__builtin_nansl("0x9")` (in
// main_unit_checker.c): the quiet bit clear, the payload below it, and a zero payload the bit below the quiet one, as
// clang's, in locals and a static object, their bits read back. run's value is clang -O0's.
#include <stdint.h>

static const long double table[3] = { __builtin_nansl(""), __builtin_nansl("0x9"), __builtin_nanl("3") };

long run(long x)
{
    const double d0 = __builtin_nans("");
    const double d1 = __builtin_nans("0x10");
    const long double l0 = __builtin_nansl("");
    const long double l1 = __builtin_nansl("7");
    // Their bytes read through character pointers (the driver's loader has no memcpy).
    const unsigned char* const doubles[2] = { (const unsigned char*)&d0, (const unsigned char*)&d1 };
    const unsigned char* const wide[4] = { (const unsigned char*)&l0, (const unsigned char*)&l1, (const unsigned char*)&table[1],
                                           (const unsigned char*)&table[(x & 1) * 2] };
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 2; i += 1)
    {
        for (int j = 0; j < 8; j += 1)
        {
            h = (h ^ doubles[i][j]) * 1099511628211ull;
        }
    }
    for (int i = 0; i < 4; i += 1)
    {
        for (int j = 0; j < 10; j += 1)
        {
            h = (h ^ wide[i][j]) * 1099511628211ull;
        }
    }
    return (long)(h >> 1) + x;
}
