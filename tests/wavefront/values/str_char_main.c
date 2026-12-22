// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every string of str_char.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* sc_strs[];
extern unsigned long sc_count;
const char* sc_local(int i);

int main(void)
{
    for (unsigned long i = 0; i < sc_count; i += 1)
    {
        printf("%lu [%s]\n", i, sc_strs[i]);
    }
    printf("local [%s] [%s]\n", sc_local(0), sc_local(1));
    return 0;
}
