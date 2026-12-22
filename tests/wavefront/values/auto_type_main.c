// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the sizes, _Generic tags and values of auto_type.c (#5576); the values suite builds this with clang.
#include <stdio.h>

int at_sizes(long* out);
int at_arrays(long* out);
int at_values(long* longs, double* doubles);

int main(void)
{
    long sizes[64];
    const int nsizes = at_sizes(sizes);
    for (int i = 0; i < nsizes; i += 1)
    {
        printf("size %d %ld\n", i, sizes[i]);
    }
    long arrays[32];
    const int narrays = at_arrays(arrays);
    for (int i = 0; i < narrays; i += 1)
    {
        printf("array %d %ld\n", i, arrays[i]);
    }
    long longs[32];
    double doubles[4];
    const int nlongs = at_values(longs, doubles);
    for (int i = 0; i < nlongs; i += 1)
    {
        printf("long %d %ld\n", i, longs[i]);
    }
    for (int i = 0; i < 4; i += 1)
    {
        printf("double %d %g\n", i, doubles[i]);
    }
    return 0;
}
