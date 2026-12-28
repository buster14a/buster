// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for limits.c (#5607): clang's callers and callees, and every result.
#include <stdarg.h>
#include <stdio.h>
#include "limits.h"

char lim_base[256];
int lim_call_mixed(void);
int lim_call_mixed_pointer(int (*f)(LIM_127(LIM_TYPE, LIM_COMMA)));
int lim_call_old(void);
unsigned long lim_call_ints(void);
long lim_call_variable(void);
long lim_macro(void);
long lim_nested(void* p);
int lim_pointers(void);
int lim_mixed_declarators(void);
long lim_dimension_values(void);

LIM_MIXED(lim_clang_mixed)
LIM_OLD(lim_clang_old)

long lim_clang_variable(int count, ...)
{
    long sum = 0;
    va_list ap;
    va_start(ap, count);
    for (int i = 1; i < (count > 1 ? count : 127); i += 1)
    {
        sum = sum * 3 + (count > 1 && i % 5 == 0 ? (long)va_arg(ap, double) : va_arg(ap, int));
    }
    va_end(ap);
    return sum;
}

int main(void)
{
    static long nested[4096];
    printf("%d %d %d\n", lim_call_mixed(), lim_call_mixed_pointer(lim_clang_mixed), lim_call_mixed_pointer(lim_ours_mixed));
    printf("%d\n", lim_ours_mixed(LIM_127(LIM_VALUE, LIM_COMMA)));
    printf("%d %d\n", lim_call_old(), lim_ours_old(LIM_127(LIM_OLD_VALUE, LIM_COMMA)));
    printf("%lu %ld %ld\n", lim_call_ints(), lim_call_variable(), lim_ours_variable(11, 1, 2, 3, 4, 5.0, 6, 7, 8, 9, 10.0));
    printf("%ld\n", lim_macro());
    printf("%ld\n", lim_nested(nested));
    printf("%d\n", lim_pointers());
    printf("%d\n", lim_mixed_declarators());
    printf("%ld\n", lim_dimension_values());
    return 0;
}
