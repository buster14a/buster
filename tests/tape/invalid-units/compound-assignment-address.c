// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The value of a compound assignment is no object (#4719): clang says "cannot take the address of an rvalue".
int *run(int *q)
{
    return &(*q += 1);
}
