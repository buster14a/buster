// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for limits_held.c (#5607).
#include <stdio.h>

char lim_base[256];
int lim_held(int which);

int main(void)
{
    printf("%d %d %d\n", lim_held(0), lim_held(1), lim_held(2));
    return 0;
}
