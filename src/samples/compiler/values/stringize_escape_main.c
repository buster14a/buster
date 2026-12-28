// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of stringize_escape.c (#5917); the values suite builds this with clang.

#include <stdio.h>

int stringize_escape_values(long* out);

int main(void)
{
    long values[512];
    const int n = stringize_escape_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("stringize_escape %d %ld\n", i, values[i]);
    }
    return 0;
}
