// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every bit-field promotion expression of bitfield_promote.c; the values suite builds this with clang.

#include <stdio.h>

void bp_values(long* longs, double* doubles);
int bp_types(long* out);
int bp_auto_types(long* out);

int main(void)
{
    long longs[64];
    double doubles[12];
    bp_values(longs, doubles);
    for (int i = 0; i < 64; i += 1)
    {
        printf("l %d %ld\n", i, longs[i]);
    }
    for (int i = 0; i < 12; i += 1)
    {
        printf("d %d %a\n", i, doubles[i]);
    }
    long types[512];
    const int count = bp_types(types);
    for (int i = 0; i < count; i += 1)
    {
        printf("t %d %ld\n", i, types[i]);
    }
    const int auto_count = bp_auto_types(types);
    for (int i = 0; i < auto_count; i += 1)
    {
        printf("a %d %ld\n", i, types[i]);
    }
    return 0;
}
