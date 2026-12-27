// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every string of str_lit.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* sl_strs[];
extern unsigned long sl_count;
const char* sl_local(void);

int main(void)
{
    for (unsigned long i = 0; i < sl_count; i += 1)
    {
        printf("%lu [%s]\n", i, sl_strs[i]);
    }
    printf("local [%s]\n", sl_local());
    return 0;
}
