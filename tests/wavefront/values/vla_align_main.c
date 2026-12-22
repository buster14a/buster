// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what vla_align.c's functions return and how far their arrays are from their alignment, which is 0.
#include <stdio.h>

extern int va_loop(int, int*), va_beside(int, int*), va_deep(int, int*);

int main(void)
{
    for (int n = 1; n < 12; n += 3)
    {
        int off = 0;
        const int loop = va_loop(n, &off);
        const int beside = va_beside(n, &off);
        const int deep = va_deep(n, &off);
        printf("%d %d %d %d\n", loop, beside, deep, off);
    }
    return 0;
}
