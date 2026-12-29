// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of list_names.c (#6202, T4).

#include <stdio.h>

int list_names_values(long *out);

int ln_unread(void *p)
{
    return p == 0;
}

int main(void)
{
    long values[64];
    const int n = list_names_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("list_names %d %ld\n", i, values[i]);
    }
    return 0;
}
