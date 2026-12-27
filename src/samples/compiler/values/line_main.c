// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the #line values of line.c; the values suite builds this with clang.

#include <stdio.h>

int line_direct_7(void);
int line_direct_10(void);
int line_macro_7(void);
int line_macro_10(void);
int line_direct_9(void);
int line_macro_9(void);
int line_direct_long(void);
int line_macro_long(void);

int main(void)
{
    printf("%d %d %d %d %d %d %d %d\n", line_direct_7(), line_direct_10(), line_macro_7(), line_macro_10(),
           line_direct_9(), line_macro_9(), line_direct_long(), line_macro_long());
    return 0;
}
