// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// typeof of an expression after qualifiers in an expression's type name (#4622): a cast's, a compound literal's,
// sizeof's and _Alignof's, read ahead by the engine's frame.
long run(long x)
{
    long total = (const typeof(x * 2))x + (volatile typeof(x + 1))(x + 3);
    total += (const volatile typeof((short)x))x * 23;
    total += (long)sizeof(const typeof(x + 1)) * 3 + (long)sizeof(volatile typeof((short)x)) * 5;
    total += (long)_Alignof(const typeof((char)x)) * 7;
    total += (long)sizeof(const volatile __typeof__(x + 1)) * 19;
    total += (long)_Alignof(const volatile __typeof__((short)x)) * 29;
    total += (const typeof((int)x)){ 11 } * 13;
    const long* p = &x;
    total += *(const typeof(x)*)p * 17 + (long)(const volatile __typeof__(x + 2))x;
    total += (long)sizeof(const volatile restrict __typeof__(p)) * 31;
    return total;
}
