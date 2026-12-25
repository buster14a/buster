// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of operand_blanks.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* const ob_text[];
extern const unsigned ob_text_count;
int ob_ranges(int a);
int ob_operators(int a, int b);

int main(void)
{
    for (unsigned i = 0; i < ob_text_count; i++)
    {
        printf("text %u [%s]\n", i, ob_text[i]);
    }
    for (int i = 0; i < 100; i++)
    {
        printf("%d", ob_ranges(i));
    }
    printf("\n");
    for (int a = 1; a < 9; a++)
    {
        for (int b = 1; b < 9; b++)
        {
            printf("%d ", ob_operators(a, b));
        }
    }
    printf("\n");
    return 0;
}
