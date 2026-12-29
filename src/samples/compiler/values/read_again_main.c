// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of read_again.c; the values suite builds this with clang.

#include <stdio.h>

int read_again_values(long *out);

int main(void)
{
    long values[64];
    const int n = read_again_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("read_again %d %ld\n", i, values[i]);
    }
    return 0;
}
