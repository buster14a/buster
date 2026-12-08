// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef __builtin_va_list va_list;
static long take(int n, ...)
{
    va_list ap;
    __builtin_va_start(ap, n);
    long a = __builtin_va_arg(ap, long);
    va_list copy;
    __builtin_va_copy(copy, ap);
    long b = __builtin_va_arg(copy, long);
    __builtin_va_end(copy);
    __builtin_va_end(ap);
    return a * 10 + b + n;
}
long run(long x)
{
    return take(2, x, x + 1);
}
