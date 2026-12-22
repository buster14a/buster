// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of array_typedef_ptr.c (#5589); the values suite builds this with clang.

#include <stdio.h>

int atp_values(long* out);

int main(void)
{
    long values[96];
    const int n = atp_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("atp %d %ld\n", i, values[i]);
    }
    return 0;
}
