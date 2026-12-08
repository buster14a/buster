// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: INT_MAX + 1 beside a negative value needs 33 bits.
enum E { NEG = -2, BIG = 2147483648 };
enum E object = BIG;

long run(long x)
{
    return (long)sizeof(enum E) * 1000 + ((long)object == 2147483648L) * 100 + (NEG == -2) * 10 + x * 0;
}
