// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: enumerators take the enum's type once one of them leaves int; they stay int when all fit.
#define IS(x, T) _Generic((x), T: 1, default: 0)
enum Wide { SMALL = 1, HUGE = 0xffffffffu };
enum Narrow { NEG = -1, FITS = 2147483647 };
enum Signed { LOW = -1, WIDE = 0xffffffffu };

long run(long x)
{
    return IS(SMALL, unsigned int) * 1000000 + IS(HUGE, unsigned int) * 100000 + IS(NEG, int) * 10000 + IS(FITS, int) * 1000 +
           IS(LOW, long) * 100 + IS(WIDE, long) * 10 + (long)sizeof(SMALL) * 0 + x * 0;
}
