// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every string of str_int.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* si_strs[];
extern unsigned long si_count;
const char* si_local(void);

int main(void)
{
    for (unsigned long i = 0; i < si_count; i += 1)
    {
        printf("%lu [%s]\n", i, si_strs[i]);
    }
    printf("local [%s]\n", si_local());
    return 0;
}
