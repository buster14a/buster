// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pointer steps clang keeps quiet (#4526): back by an unsigned constant, a wrapping ~0, a small step, one in sizeof's
// operand and one no path reaches; the path writes them with warnings.
long run(long x)
{
    long a[4] = { 1, 2, 3, 4 };
    long* p = a + 2;
    long* q = p;
    q += 1;
    q -= 1;
    if (0) p = p + (1ULL << 62);
    if (0) p -= 1ULL << 62;
    if (0) q = p + 0xffffffffffffffffUL;
    if (0) q = p - (1ULL << 62);
    return x + *p + *q + (long)sizeof(p + (1ULL << 62));
}
