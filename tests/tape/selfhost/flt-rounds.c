// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __builtin_flt_rounds (c_builtin_rounds_helper_test.c's, main_unit_backend.c) under each x87 rounding mode
// the control word sets. run's value is clang -O0's.

long run(long x)
{
    long r = 0;
    for (int mode = 0; mode < 4; mode += 1)
    {
        unsigned short cw;
        __asm__ volatile("fnstcw %0" : "=m"(cw));
        unsigned short set = (unsigned short)((cw & ~0x0c00) | ((mode ^ (int)(x & 3)) << 10));
        __asm__ volatile("fldcw %0" : : "m"(set));
        r = r * 7 + __builtin_flt_rounds();
        __asm__ volatile("fldcw %0" : : "m"(cw));
    }
    return r;
}
