// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void f(int n, ...)
{
    int p[6];
    __builtin_va_start(p, n);
}
