// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int f(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    int v = __builtin_va_arg(ap, typedef int);
    __builtin_va_end(ap);
    return v;
}
