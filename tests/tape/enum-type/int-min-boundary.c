// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: INT_MIN beside zero fits int; one below it needs a 64-bit type.
enum A { MIN32 = -2147483648, ZERO = 0 };
enum B { BELOW = -2147483649, ZERO2 = 0 };
enum A a_object = MIN32;
enum B b_object = BELOW;

long run(long x)
{
    return (long)sizeof(enum A) * 100000 + (long)sizeof(enum B) * 10000 + ((long)a_object == -2147483648L) * 1000 + ((long)b_object == -2147483649L) * 100 + x * 0;
}
