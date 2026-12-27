// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of hash_line.c; the values suite builds this with clang.

#include <stdio.h>

extern const int hl_directives[];
extern const char* const hl_spelled[];
extern const int hl_dropped[];
extern const int hl_if;
extern const char* const hl_body[];
extern const int hl_body_dropped[];
extern const char* const hl_pad[];
extern int hl_after;
extern int hl_after_line;
extern int hl_header1;
extern int hl_header2;
extern int hl_header3;
extern int hl_again1;
extern int hl_again2;
extern int hl_returned;
extern int hl_returned_twice;
int hl_function(int x);

int main(void)
{
    for (int i = 0; i < 11; i++)
    {
        printf("directive %d: %d\n", i, hl_directives[i]);
    }
    for (int i = 0; i < 26; i++)
    {
        printf("spelled %d: %s\n", i, hl_spelled[i]);
    }
    for (int i = 0; i < 8; i++)
    {
        printf("dropped %d: %d\n", i, hl_dropped[i]);
    }
    for (int i = 0; i < 5; i++)
    {
        printf("body %d: %s\n", i, hl_body[i]);
    }
    for (int i = 0; i < 3; i++)
    {
        printf("body dropped %d: %d\n", i, hl_body_dropped[i]);
    }
    for (int i = 0; i < 70; i++)
    {
        printf("pad %d: %s\n", i, hl_pad[i]);
    }
    printf("header %d %d %d, again %d %d, returned %d %d\n", hl_header1, hl_header2, hl_header3, hl_again1, hl_again2, hl_returned, hl_returned_twice);
    printf("%d %d %d %d\n", hl_after, hl_after_line, hl_if, hl_function(1));
    return 0;
}
