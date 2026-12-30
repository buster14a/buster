// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of scopes.c (#6202, T4).

#include <stdio.h>

int scopes_values(long *out);
int sc_object = 9;

int sc_function(int a)
{
    return a + 1;
}

double sc_waits(double a)
{
    return a * 2;
}

int main(void)
{
    long values[64];
    const int n = scopes_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("scopes %d %ld\n", i, values[i]);
    }
    return 0;
}
