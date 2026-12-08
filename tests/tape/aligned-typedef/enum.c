// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4329: an enum's typedef aligned below its type's: enums keep their identity in copies of their own, so it leaves.

enum E
{
    E_A,
    E_B
};

typedef enum E __attribute__((aligned(1))) packed_enum;

struct s
{
    char c;
    packed_enum e;
};

long run(long x)
{
    return (long)sizeof(struct s) + x;
}
