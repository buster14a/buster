// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of directive_text.c; the values suite builds this with clang.
#include <stdio.h>

int dt_macro_include(void);
int dt_call_include(void);
int dt_if(void);
int dt_elif(void);
int dt_long_if(void);
int dt_has_macro(void);
int dt_line(void);
const char* dt_file(void);
int dt_long_line(void);
const char* dt_long_file(void);
int dt_has_redef(void);

int main(void)
{
    printf("include %d %d\n", dt_macro_include(), dt_call_include());
    printf("if %d %d %d\n", dt_if(), dt_elif(), dt_long_if());
    printf("macro %d\n", dt_has_macro());
    printf("line %d %s\n", dt_line(), dt_file());
    printf("line %d %s\n", dt_long_line(), dt_long_file());
    printf("redef %d\n", dt_has_redef());
    return 0;
}
