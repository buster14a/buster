// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A va_list's printf has no data arguments to check (#4491): conversions without arguments and a format that isn't a
// literal are clang's silence, as they are here.
#include <stdarg.h>
#include <stdio.h>

static int put(FILE* f, const char* format, va_list ap)
{
    return vfprintf(f, "%d %s %d", ap) + vprintf(format, ap) + vfprintf(f, "%s %%", ap);
}

long run(long x)
{
    return x + (long)&put;
}
