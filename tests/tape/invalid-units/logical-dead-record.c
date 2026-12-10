// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operand 1 || doesn't evaluate is a scalar all the same (#4720): clang says "invalid operands to binary expression".
struct S
{
    int a;
};
int run(struct S s)
{
    return 1 || s;
}
