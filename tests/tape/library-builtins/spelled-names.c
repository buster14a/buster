// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Names spelled __builtin_ that declare no builtin with linkage stay on the path (#4721): a block's object, a
// parameter, a typedef, and a function clang has no builtin of.
typedef int __builtin_count;
int __builtin_unknown_helper(int x);
int __builtin_unknown_helper(int x)
{
    return x + 1;
}
static int twice(int __builtin_popcount)
{
    return __builtin_popcount * 2;
}
long run(long n)
{
    __builtin_count __builtin_strlen = (int)n;
    return twice(__builtin_strlen) + __builtin_unknown_helper(3) + __builtin_popcount(7u);
}
