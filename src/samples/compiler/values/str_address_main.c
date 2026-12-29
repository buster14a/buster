// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of str_address.c (#6167); the values suite builds this with clang.

#include <stdio.h>

int str_address_values(long* out);

int main(void)
{
    long values[512];
    const int n = str_address_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("str_address %d %ld\n", i, values[i]);
    }
    return 0;
}
