// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operand 0 && doesn't evaluate is a scalar all the same (#4720): clang says "invalid operands to binary expression".
void v(void);
int run(void)
{
    return 0 && v();
}
