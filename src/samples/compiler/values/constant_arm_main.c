// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the answers of constant_arm.c for each way its conditions can go; the values suite builds this with clang.

#include <stdio.h>

int constant_arm_values(long* out, int i);

extern int ca_k, ca_a, ca_b;
extern char ca_c;

int main(void)
{
    for (int t = 0; t < 32; t += 1)
    {
        long values[128];
        ca_k = t & 1;
        ca_a = t & 2;
        ca_b = t & 4;
        ca_c = (char)(t & 8);
        const int n = constant_arm_values(values, t & 16);
        printf("constant_arm %d:", t);
        for (int i = 0; i < n; i += 1)
        {
            printf(" %ld", values[i]);
        }
        printf("\n");
    }
    return 0;
}
