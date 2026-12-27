// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of label_diff.c; the values suite builds this with clang.
#include <stdio.h>
int ld_int(int);
int ld_long(int);
int ld_forms(int);
int ld_mixed(int, int *);
int ld_unsigned(int, int *);
int ld_override(int, long *);
unsigned ld_big(int, unsigned);
int ld_many0(int);
int ld_many1(int);
int ld_many2(int);
int ld_many3(int);

int main(void)
{
    int sum = 0;
    long lsum = 0;
    for (int i = 0; i < 3; i++) printf("int %d %d\n", i, ld_int(i));
    for (int i = 0; i < 2; i++) printf("long %d %d\n", i, ld_long(i));
    for (int i = 0; i < 9; i++) printf("forms %d %d\n", i, ld_forms(i));
    for (int i = 0; i < 17; i++)
    {
        const int v = ld_mixed(i, &sum);
        printf("mixed %d %d %d\n", i, v, sum);
    }
    for (int i = 0; i < 3; i++)
    {
        const int v = ld_unsigned(i, &sum);
        printf("unsigned %d %d %d\n", i, v, sum);
    }
    for (int i = 0; i < 8; i++)
    {
        const int v = ld_override(i, &lsum);
        printf("override %d %d %ld\n", i, v, lsum);
    }
    for (int i = 0; i < 9; i++) printf("big %d %u\n", i, ld_big(i, 12345u));
    for (int i = 509; i < 512; i++) printf("many %d %d %d %d %d\n", i, ld_many0(i), ld_many1(i), ld_many2(i), ld_many3(i));
    return 0;
}
