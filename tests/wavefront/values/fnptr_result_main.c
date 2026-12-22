// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the results of fnptr_result.c (#5829); the values suite builds this with clang.

#include <stdio.h>

int fr_results(long* out);

int main(void)
{
    long out[16];
    const int n = fr_results(out);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d %ld\n", i, out[i]);
    }
    return 0;
}
