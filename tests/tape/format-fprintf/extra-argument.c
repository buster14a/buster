// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

long run(long x)
{
    fprintf(stdout, "%d\n", 1, 2);
    return x;
}
