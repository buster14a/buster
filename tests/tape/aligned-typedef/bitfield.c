// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: a bit-field of an aligned typedef's type is placed by the typedef's alignment, which the path's storage units
// don't take: it leaves.

typedef unsigned int __attribute__((aligned(1))) u32;

struct s
{
    char c;
    u32 bits : 12;
};

long run(long x)
{
    struct s value = { 1, 5 };
    return (long)sizeof(struct s) + value.bits + x;
}
