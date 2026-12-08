// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
static long first(__builtin_va_list ap)
{
    long a = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return a;
}
static long take(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    long a = first(ap);
    __builtin_va_end(ap);
    return a + n;
}
long run(long x)
{
    return take(2, x);
}
