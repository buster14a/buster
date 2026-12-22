// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every string of str_prefix.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* sp_strs[];
extern unsigned long sp_count;
const char* sp_local(void);

int main(void)
{
    for (unsigned long i = 0; i < sp_count; i += 1)
    {
        printf("%lu [%s]\n", i, sp_strs[i]);
    }
    printf("local [%s]\n", sp_local());
    return 0;
}
