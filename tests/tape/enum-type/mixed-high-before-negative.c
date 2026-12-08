// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: the same two enumerators in the other order.
enum E { HIGH = 0xffffffffu, LOW = -1 };
enum E object = LOW;

long run(long x)
{
    return (long)sizeof(enum E) * 1000 + ((long)object == -1L) * 100 + ((long)HIGH == 4294967295L) * 10 + (LOW == -1) + x * 0;
}
