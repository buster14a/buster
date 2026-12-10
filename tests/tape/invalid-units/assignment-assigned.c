// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The value of an assignment is no object (#4719): clang says "expression is not assignable".
int run(int a, int b)
{
    (a = b) = 7;
    return a;
}
