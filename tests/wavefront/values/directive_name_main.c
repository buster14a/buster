// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of directive_name.c; the values suite builds this with clang.
#include <stdio.h>

extern int dn_blanks;
extern int dn_comment;
extern int dn_lists[16];
extern int dn_line;
extern int dn_line_directive;

int main(void)
{
    printf("dn_blanks = %d\n", dn_blanks);
    printf("dn_comment = %d\n", dn_comment);
    for (int i = 0; i < 16; i += 1)
    {
        printf("dn_lists[%d] = %d\n", i, dn_lists[i]);
    }
    printf("dn_line = %d\n", dn_line);
    printf("dn_line_directive = %d\n", dn_line_directive);
    return 0;
}
