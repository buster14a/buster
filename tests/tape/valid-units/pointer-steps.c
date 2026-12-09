// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pointer steps clang keeps quiet (#4526): back by an unsigned constant, a wrapping ~0, a small step, one in sizeof's
// operand, one no path reaches, and a bounded array's (-Warray-bounds-pointer-arithmetic's, off by default); the path
// writes them with warnings.
static int table[4];
static int* const beyond = table + (1ul << 62);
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
    return x + *p + *q + (long)sizeof(p + (1ULL << 62)) + (beyond != 0);
}
