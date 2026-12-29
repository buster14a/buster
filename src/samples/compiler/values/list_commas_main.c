// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of list_commas.c and prints what they return and show.
#include <stdarg.h>
#include <stdio.h>

struct LcPair { int a, b; };
extern struct LcPair lc_static[];
extern int lc_static_size, lc_static_count[2];
int lc_table[4] = { 3, 20, 30, 40 };
int lc_count(int), lc_count_offset(void), lc_count_designated(int), lc_literal(int), lc_types(int), lc_array(int), lc_rows(int), lc_pair(int), lc_pairs(int), lc_nested(int);
int lc_arguments(int), lc_generic(int), lc_expect(int), lc_inlined(int), lc_subscripts(int), lc_subscript_count(int);
int lc_subscript_array(int), lc_subscript_pairs(int), lc_subscript_arguments(int), lc_declarators(int), lc_auto_types(int);

int lc_add(int a, int b) { return a + b; }

int lc_sum(int n, ...)
{
    int sum = 0;
    va_list list;
    va_start(list, n);
    for (int i = 0; i < n; i += 1)
    {
        sum = sum * 10 + va_arg(list, int);
    }
    va_end(list);
    return sum;
}

int lc_show(const void* bytes, unsigned long size)
{
    const int* const values = bytes;
    for (unsigned long i = 0; i < size / sizeof(int); i += 1)
    {
        printf("%d ", values[i]);
    }
    return (int)size;
}

int main(void)
{
    static int (*const functions[])(int) = {
        lc_count, lc_count_designated, lc_literal, lc_types, lc_array, lc_rows, lc_pair, lc_pairs, lc_nested, lc_arguments, lc_generic, lc_expect, lc_inlined,
        lc_subscripts, lc_subscript_count, lc_subscript_array, lc_subscript_pairs, lc_subscript_arguments, lc_declarators, lc_auto_types,
    };
    for (int x = 0; x < 2; x += 1)
    {
        for (unsigned f = 0; f < sizeof functions / sizeof functions[0]; f += 1)
        {
            printf("= %d\n", functions[f](x));
        }
    }
    printf("%d ", lc_count_offset());
    printf("= %d\n", lc_show(lc_static, (unsigned long)lc_static_size));
    printf("%d %d\n", lc_static_count[0], lc_static_count[1]);
    return 0;
}
