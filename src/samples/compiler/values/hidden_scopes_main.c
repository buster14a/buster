// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of hidden_scopes.c; the values suite builds this with clang.

#include <stdio.h>

int hidden_scopes_values(long *out);

int hs_takes(void *a, void *b)
{
    return a == b ? 21 : 0;
}

int hs_nests(void *a, void *b)
{
    return a == b ? 22 : 0;
}

int main(void)
{
    long values[64];
    const int n = hidden_scopes_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("hidden_scopes %d %ld\n", i, values[i]);
    }
    return 0;
}
