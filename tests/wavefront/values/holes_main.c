// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of holes.c; the values suite builds this with clang.

#include <stdio.h>

double h0(double); double h1(double); double h2(double); float h3(float); double h4(double, int);
double h5(double); double h6(double);

int main(void)
{
    printf("%a %a %a %a %a %a %a %a\n", h0(1.75), h1(1.75), h2(1.75), (double)h3(1.75f), h4(1.75, 1), h4(1.75, 0), h5(1.75), h6(1.75));
    return 0;
}
