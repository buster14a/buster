// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: deductions from va_arg, whose value is an rvalue of its type name's type: __auto_type's, with
// the specifiers' _Atomic and restrict, typeof's and C23 auto's. Main refused the qualified ones by name and failed the
// plain one.
#include <stdarg.h>

int summed(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    __auto_type v = va_arg(ap, int);
    _Atomic __auto_type w = va_arg(ap, long);
    __auto_type restrict p = va_arg(ap, int *);
    const __auto_type q = va_arg(ap, double);
    __typeof__(va_arg(ap, unsigned)) t = 5;
    int *plain = &v;
    _Static_assert(__builtin_types_compatible_p(__typeof__(v), int), "va_arg's int");
    _Static_assert(__builtin_types_compatible_p(__typeof__(t), unsigned), "typeof of va_arg");
    va_end(ap);
    return v + (int)w + *p + (int)q + (int)t + *plain;
}
