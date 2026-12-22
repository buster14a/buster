// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the results of fn_declarators.c (#6041, #6042, #5960); the values suite builds this with clang.

#include <stdio.h>

int fd_results(int* out);

int main(void)
{
    int out[64];
    const int n = fd_results(out);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d %d\n", i, out[i]);
    }
    return 0;
}
