// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4288: a negative enumerator and UINT32_MAX need 33 bits, so the enum is 8 bytes and the values are kept.
enum E { LOW = -1, HIGH = 0xffffffffu };
enum E object = HIGH;

long run(long x)
{
    return (long)sizeof(enum E) * 1000 + ((long)object == 4294967295L) * 100 + ((long)HIGH == 4294967295L) * 10 + (LOW == -1) + x * 0;
}
