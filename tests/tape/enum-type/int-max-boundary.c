// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: INT_MAX beside a negative value still fits int: the enum stays 4 bytes.
enum E { NEG = -1, TOP = 2147483647 };
enum E object = TOP;

long run(long x)
{
    return (long)sizeof(enum E) * 1000 + ((long)object == 2147483647L) * 100 + (NEG == -1) * 10 + x * 0;
}
