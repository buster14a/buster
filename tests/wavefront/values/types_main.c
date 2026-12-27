// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of types.c (#6202); the values suite builds this with clang.

#include <stdio.h>

int types_values(long* out);
int types_outside(int x);

int types_outside(int x)
{
    return x;
}

int main(void)
{
    long values[256];
    const int n = types_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("types %d %ld\n", i, values[i]);
    }
    return 0;
}
