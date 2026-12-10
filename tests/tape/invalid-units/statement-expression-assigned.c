// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A statement expression's value is no object (#4719): clang says "expression is not assignable".
int run(int y)
{
    ({ y; }) = 9;
    return y;
}
