// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of inline_waiting.c, and calls each of its external functions from here; the values suite builds this with clang.
#include <stdio.h>

int iw_first(int a);
int iw_second(int a);
int iw_both(int a);
int iw_plain(int a);
int iw_last(int a);
int iw_all(void);
extern int (*const iw_pointer)(void);

int iw_scaled(double a)
{
    return (int)(a * 100.0);
}

int main(void)
{
    printf("%d %d %d %d %d %d %d\n", iw_first(1), iw_second(2), iw_both(3), iw_plain(4), iw_last(5), iw_all(), iw_pointer());
    return 0;
}
