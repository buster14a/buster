// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// va_arg's value is no object (#4719): clang says "expression is not assignable".
int run(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    __builtin_va_arg(ap, int) = 1;
    __builtin_va_end(ap);
    return n;
}
