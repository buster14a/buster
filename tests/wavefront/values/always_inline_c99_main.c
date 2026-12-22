// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of always_inline_c99.c and holds the function it calls; the values suite builds this with clang.
#include <stdio.h>

extern int c9_total;
double c9_va(int n, ...);
int c9_ints(int x);
double c9_values(int x);
int c9_blocks(int x, int y);
int c9_cleanup(int x);

void c9_note(int x)
{
    c9_total = c9_total * 7 % 1000003 + x;
}

int main(void)
{
    printf("%.17g\n", c9_va(2, 3, 0.5));
    for (int x = -2; x < 6; x += 1)
    {
        printf("%d: %d %.17g %d", x, c9_ints(x), c9_values(x), c9_cleanup(x));
        printf(" %d %d\n", c9_blocks(x, 5 - x), c9_total);
    }
    return 0;
}
