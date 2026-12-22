// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of declarator_types.c (#5594); the values suite builds this with clang.

#include <stdio.h>

int dt_values(long* out);

int main(void)
{
    long values[32];
    const int n = dt_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("dt %d %ld\n", i, values[i]);
    }
    return 0;
}
