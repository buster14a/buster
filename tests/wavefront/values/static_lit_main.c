// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of static_lit.c; the values suite builds this with clang.
#include <stdio.h>
int sl_chain_sum(void);
int sl_holder_value(int, int);
int sl_holder_sel_index(void);
int sl_table_value(int, int);
int sl_paren_value(void);
int sl_str_char(int, int);
int sl_extra_value(int);

int main(void)
{
    printf("chain %d\n", sl_chain_sum());
    for (int i = 0; i < 3; i += 1)
    {
        for (int f = 0; f < 6; f += 1)
        {
            printf("holder %d %d %d\n", i, f, sl_holder_value(i, f));
        }
    }
    printf("holder sel %d\n", sl_holder_sel_index());
    printf("table %d %d %d %d\n", sl_table_value(0, 0), sl_table_value(1, 0), sl_table_value(1, 1), sl_table_value(2, 0));
    printf("paren %d\n", sl_paren_value());
    printf("strs %d %d %d\n", sl_str_char(0, 0), sl_str_char(1, 2), sl_str_char(2, 0));
    for (int i = 0; i < 12; i += 1)
    {
        printf("extra %d %d\n", i, sl_extra_value(i));
    }
    return 0;
}
