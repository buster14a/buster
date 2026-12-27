// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

struct ca_row
{
    const int* v;
    int n;
};

extern const struct ca_row ca_rows[];
extern const int ca_row_count;
extern const char ca_s0[];
extern const char ca_s1[];
extern const char ca_s2[];
extern const int ca_after;

int main(void)
{
    for (int r = 0; r < ca_row_count; r += 1)
    {
        printf("row %d:", r);
        for (int i = 0; i < ca_rows[r].n; i += 1)
        {
            printf(" %d", ca_rows[r].v[i]);
        }
        printf("\n");
    }
    printf("[%s] [%s] [%s] %d\n", ca_s0, ca_s1, ca_s2, ca_after);
    return 0;
}
