// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: no negative value and a 64-bit one: an unsigned 8-byte enum whose enumerators are unsigned long.
#define IS(x, T) _Generic((x), T: 1, default: 0)
enum U { ONE = 1, BIG = 4294967296ull };
enum U object = BIG;

long run(long x)
{
    return (long)sizeof(enum U) * 1000 + IS(ONE, unsigned long) * 100 + ((unsigned long)object == 4294967296ull) * 10 + x * 0;
}
