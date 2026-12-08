// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef long long v2l __attribute__((__vector_size__(16)));

static v2l __attribute__((__always_inline__, __nodebug__)) pick(v2l a, v2l b)
{
    return __builtin_shufflevector(a, b, (unsigned long long)-1, 1);
}

long run(long x)
{
    v2l a = { 1, 2 };
    v2l b = { 3, 4 };
    v2l r = pick(a, b);
    return r[1] + x;
}
