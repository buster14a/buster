// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef int v4i __attribute__((__vector_size__(16)));
typedef unsigned int v4u __attribute__((__vector_size__(16)));

static v4i __attribute__((__always_inline__, __nodebug__)) pick(v4i a, v4u b)
{
    return __builtin_shufflevector(a, b, 0, 1, 4, 5);
}

long run(long x)
{
    v4i a = { 1, 2, 3, 4 };
    v4u b = { 5, 6, 7, 8 };
    v4i r = pick(a, b);
    return r[1] + x;
}
