// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// vprintf, vsprintf and vsnprintf check their literal formats as vfprintf does (#4491).
#include <stdarg.h>
#include <stdio.h>

static int put(char* buffer, va_list ap)
{
    return vprintf("%d %y\n", ap) + vsprintf(buffer, "%q", ap) + vsnprintf(buffer, 8, "%k %s", ap);
}

long run(long x)
{
    return x + (long)&put;
}
