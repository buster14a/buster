// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4700: calls of always_inline C99 inline definitions, which clang inlines at -O0 too: the object refers to no
// external definition of their names, and the program links alone. The spellings glibc's headers use among them.

__attribute__((always_inline)) inline int plus_one(int x)
{
    return x + 1;
}

__attribute__((__always_inline__)) __inline__ int twice(int x)
{
    return plus_one(x) * 2;
}

inline int __attribute__((always_inline)) thrice(int x)
{
    return x * 3;
}

int main(void)
{
    return plus_one(2) + twice(3) + thrice(1) - 14;
}
