// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of block_linkage.c (#6202, T4), and defines what only its blocks declare.

#include <stdio.h>

int block_linkage_values(long *out);
long bl_behind(void);
long bl_elsewhere;

long bl_twice(long a)
{
    return a * 2;
}

int bl_half(double a)
{
    return (int)(a * 2);
}

int bl_known(int a)
{
    return a;
}

int bl_sum(int (*rows)[3])
{
    return rows[1][0] + rows[0][2];
}

struct bl_own
{
    long value;
} bl_eight = { 8 };

struct bl_again
{
    long value;
} bl_nine = { 9 };

long bl_reads(struct bl_own *p)
{
    return p->value;
}

long bl_reads_too(struct bl_again *p)
{
    return p->value;
}

int main(void)
{
    long values[64];
    const int n = block_linkage_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("block_linkage %d %ld\n", i, values[i]);
    }
    printf("behind %ld\n", bl_behind());
    return 0;
}
