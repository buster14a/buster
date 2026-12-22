// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the results of local_sizeof.c (#5958); the values suite builds this with clang.

#include <stdio.h>

int ls_results(int* out);

int main(void)
{
    int out[32];
    const int n = ls_results(out);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d %d\n", i, out[i]);
    }
    return 0;
}
