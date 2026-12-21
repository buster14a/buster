// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int il_provider(int x);
int il_extern_here_caller(int x);
int il_caller(int x);
int il_direct_caller(int x);

int main(void)
{
    printf("%d %d %d %d %d %d\n", il_provider(4), il_provider(-5), il_extern_here_caller(6), il_caller(7),
           il_caller(-3), il_direct_caller(8));
    return 0;
}
