// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: a pointer typedef aligned below 8 has no entry of its own in the path's types to lower: it leaves.

typedef char* __attribute__((aligned(1))) byte_pointer;

struct s
{
    char c;
    byte_pointer p;
};

long run(long x)
{
    return (long)sizeof(struct s) + x;
}
