// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of init_string.c; the values suite builds this with clang.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

const char* is_global_s1(void);
size_t is_global_s1_size(void);
const char* is_global_s2(void);
const char* is_global_comma(void);
const char* is_global_cut(void);
const char* is_global_lit(void);
char is_global_pstr1(void);
const char* is_global_nest(int i);
const char* is_global_rec(void);
int is_global_rec_tail(void);
int is_global_nested_comma(void);
int is_global_wide1(void);
const char* is_auto(void);

int main(void)
{
    const int nested = is_global_nested_comma() == 1;
    const char* const auto_result = is_auto();
    printf("s1 [%s] %zu\n", is_global_s1(), is_global_s1_size());
    printf("s2 [%s] [%s] [%s]\n", is_global_s2(), is_global_comma(), is_global_cut());
    printf("lit [%s] pstr %c nest [%s] [%s]\n", is_global_lit(), is_global_pstr1(), is_global_nest(0), is_global_nest(1));
    printf("rec [%s] %d nested %d wide %d\n", is_global_rec(), is_global_rec_tail(), nested, is_global_wide1());
    printf("auto %s\n", auto_result);
    return nested && strcmp(auto_result, "ok") == 0 ? 0 : 1;
}
