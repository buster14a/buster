// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

static long put(FILE* f, long x)
{
    fprintf(f, "%d %d", 1);
    return x;
}

long run(long x)
{
    return put(stdout, x);
}
