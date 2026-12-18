// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int sl_check_int(int x);
double sl_check_fp(double x);
int sl_gnu_inl(int x);
int sl_plain_global(int x);

int main(void)
{
    printf("%d %d %.6f %.6f %d %d\n",
           sl_check_int(3), sl_check_int(-5),
           sl_check_fp(1.5), sl_check_fp(-4.0),
           sl_gnu_inl(9), sl_plain_global(11));
    return 0;
}
