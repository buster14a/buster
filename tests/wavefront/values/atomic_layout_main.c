// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of atomic_layout.c; the values suite builds this with clang.
#include <stdio.h>

unsigned al_sizes(void);
int al_globals(void);
unsigned al_locals(void);
long al_named_types(long);

int main(void)
{
    printf("sizes %u\n", al_sizes());
    printf("globals %d\n", al_globals());
    printf("locals %u\n", al_locals());
    printf("named types %ld\n", al_named_types(3L << 40));
    return 0;
}
