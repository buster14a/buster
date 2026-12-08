// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The issue's reproducer (#4491): glibc's vfprintf, declared with __nonnull ((1)), checks its literal format.
#include <stdarg.h>
#include <stdio.h>

int log_bad_conversion(FILE *f, va_list ap)
{
    return vfprintf(f, "%y", ap);
}

long run(long x)
{
    return x;
}
