// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: a typedef named again with another alignment, which clang takes without a word: the path leaves rather than
// choose which the name has.

typedef long __attribute__((aligned(1))) L;
typedef long __attribute__((aligned(2))) L;

long run(long x)
{
    return (long)_Alignof(L) + x;
}
