// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: __auto_type's deductions from va_arg (an int, an _Atomic long, a restrict pointer, a const
// double) and typeof's, their values read from a variadic call's arguments, through the builtins (no headers here).
static int summed(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    int total = 0;
    for (int i = 0; i < n; i += 1)
    {
        __auto_type v = __builtin_va_arg(ap, int);
        _Atomic __auto_type w = __builtin_va_arg(ap, long);
        __auto_type restrict p = __builtin_va_arg(ap, int *);
        const __auto_type q = __builtin_va_arg(ap, double);
        __typeof__(__builtin_va_arg(ap, unsigned)) t = __builtin_va_arg(ap, unsigned);
        total += v * 3 + (int)w + *p * 5 + (int)(q * 4) + (int)t;
    }
    __builtin_va_end(ap);
    return total;
}

int tested(int n)
{
    int a = n + 2;
    int b = n - 7;
    return summed(2, n, (long)n * 3, &a, 2.5, 4u, n + 1, 7L, &b, -1.5, 9u);
}
