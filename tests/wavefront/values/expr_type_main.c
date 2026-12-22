// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of expr_type.c (#5583, #5604); the values suite builds this with clang.

#include <stdio.h>

int et_tags(int* out);
int et_fnptr_checks(int* out);
int et_typeof_sizes(long* out);
void et_behavior(long* longs, double* doubles);

int main(void)
{
    int tags[128];
    const int ntags = et_tags(tags);
    for (int i = 0; i < ntags; i += 1)
    {
        printf("tag %d %d\n", i, tags[i]);
    }
    int sigs[32];
    const int nsigs = et_fnptr_checks(sigs);
    for (int i = 0; i < nsigs; i += 1)
    {
        printf("sig %d %d\n", i, sigs[i]);
    }
    long sizes[32];
    const int nsizes = et_typeof_sizes(sizes);
    for (int i = 0; i < nsizes; i += 1)
    {
        printf("size %d %ld\n", i, sizes[i]);
    }
    long longs[5];
    double doubles[2];
    et_behavior(longs, doubles);
    for (int i = 0; i < 5; i += 1)
    {
        printf("long %d %ld\n", i, longs[i]);
    }
    for (int i = 0; i < 2; i += 1)
    {
        printf("double %d %a\n", i, doubles[i]);
    }
    return 0;
}
