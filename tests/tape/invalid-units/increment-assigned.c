// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The value of a prefix ++ is no object (#4719): clang says "expression is not assignable".
int run(int a)
{
    ++a = 5;
    return a;
}
