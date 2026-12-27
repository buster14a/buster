// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

unsigned dense_values(void);
int dense_calls(int);

int main(void)
{
    printf("%u %d %d\n", dense_values(), dense_calls(0), dense_calls(19));
    return 0;
}
