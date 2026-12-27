// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the value fixture's results; the values suite builds this with clang.
#include <stdio.h>

unsigned ar_single(void);
unsigned ar_floating(void);
int ar_threaded(void);

int main(void)
{
    printf("single %u\n", ar_single());
    printf("floating %u\n", ar_floating());
    const int threaded = ar_threaded();
    printf("threaded %d\n", threaded);
    return threaded ? 0 : 1;
}
