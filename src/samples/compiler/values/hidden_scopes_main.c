// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of hidden_scopes.c; the values suite builds this with clang.

#include <stdio.h>

int hidden_scopes_values(long *out);

// The types of hidden_scopes.c, where that has them (C17 6.2.7p1).
struct hs_holder
{
    int (*call)(struct hs_first *, struct hs_third *);
    int count[3];
};

struct hs_outer
{
    int (*call)(struct hs_fourth *, char (*)[sizeof(struct hs_holder)]);
    struct hs_holder inner[2];
};

int hs_takes(struct hs_first *a, struct hs_second *b)
{
    return a == 0 && b == 0 ? 21 : 0;
}

int hs_nests(struct hs_fifth *a, char (*b)[sizeof(struct hs_outer)])
{
    return a == 0 && b == 0 ? 22 : 0;
}

long hs_wide(long a)
{
    return a * 3;
}

long hs_narrow(short a, char b)
{
    return a + b;
}

long hs_late(short a)
{
    return a + 1000L;
}

long (*hs_late_type(void))(short)
{
    return hs_late;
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
