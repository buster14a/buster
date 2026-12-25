// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of pp_number.c; the values suite builds this with clang.

#include <stdio.h>

extern const char* const pn_text[];
extern const unsigned pn_text_count;
extern const char* const pn_body[];
extern const unsigned pn_body_count;
extern int pn_dropped[9];
extern int pn_line;
extern int pn_valid[7];
extern int pn_hex4[57];
extern double pn_float[17];

int main(void)
{
    for (unsigned i = 0; i < pn_text_count; i++)
    {
        printf("text %u [%s]\n", i, pn_text[i]);
    }
    for (unsigned i = 0; i < pn_body_count; i++)
    {
        printf("body %u [%s]\n", i, pn_body[i]);
    }
    for (int i = 0; i < 9; i++)
    {
        printf("dropped %d %d\n", i, pn_dropped[i]);
    }
    printf("line %d\n", pn_line);
    for (int i = 0; i < 7; i++)
    {
        printf("valid %d %d\n", i, pn_valid[i]);
    }
    for (int i = 0; i < 57; i++)
    {
        printf("hex4 %d %d\n", i, pn_hex4[i]);
    }
    for (int i = 0; i < 17; i++)
    {
        printf("float %d %a\n", i, pn_float[i]);
    }
    return 0;
}
