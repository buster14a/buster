// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef int v4i __attribute__((__vector_size__(16)));
typedef long long v2l __attribute__((__vector_size__(16)));

static v4i __attribute__((__always_inline__, __nodebug__)) four(v4i a, v4i b)
{
    return __builtin_shufflevector(a, b, -1, 4, 0, -1);
}

static v2l __attribute__((__always_inline__, __nodebug__)) two(v2l c, v2l d)
{
    return __builtin_shufflevector(c, d, -1, (unsigned)3);
}

long run(long x)
{
    v4i a = { 1, 2, 3, 4 };
    v4i b = { 5, 6, 7, 8 };
    v2l c = { 10, 20 };
    v2l d = { 30, 40 };
    v4i r = four(a, b);
    v2l s = two(c, d);
    return r[1] * 10 + r[2] + s[1] + x;
}
