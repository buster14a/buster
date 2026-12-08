// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void f(int n, ...)
{
    __builtin_va_list p;
    __builtin_va_list *pp = &p;
    __builtin_va_start(pp, n);
}
