// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The functions that transparent_union.c calls, and what its own return; the values suite builds this with clang.
#include <stdarg.h>
#include <stdio.h>

#include "transparent_union.h"

long tu_family(int s, Pointer u, unsigned bytes)
{
    return u.address->family * 2 + s + bytes;
}

long tu_number(Pointer u, int x)
{
    return u.any == 0 ? -100 - x : *u.number * 10 + x;
}

long tu_text(int x, Pointer u)
{
    return u.text[0] * 100 + u.text[1] * 10 + x;
}

long tu_on_stack(int a, int b, int c, int d, int e, int f, Pointer u, Pointer v)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + *u.number * 100 + (v.any != 0 ? *v.number : -9) * 1000;
}

long tu_word(Word u, Word v)
{
    return u.i * 7L + v.i;
}

long tu_long(Long u, int x, Long v)
{
    return (u.l >> 9) + x * 3 + (v.l >> 7);
}

long tu_wide(int x, Wide u, Wide v)
{
    return x + u.two.low * 3 + u.two.high * 5 + v.two.low * 7 + v.two.high * 11;
}

long tu_wide_on_stack(int a, int b, int c, int d, int e, Wide u, int f, Wide v)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + u.two.low * 7 + u.two.high * 8 + v.two.low * 9 + v.two.high * 10;
}

long tu_eight(union Eight u, int x, union Eight v)
{
    return u.pair.a + u.pair.b * 3L + x * 5 + v.pair.a * 7L + v.pair.b * 11L;
}

long tu_variadic(Pointer u, ...)
{
    va_list list;
    va_start(list, u);
    long result = *u.number + va_arg(list, int) * 10;
    result += (long)(va_arg(list, double) * 100);
    result += *va_arg(list, int*) * 1000;
    va_end(list);
    return result;
}

int tu_one(int x)
{
    return x + 1;
}

int main(void)
{
    int a[4] = { 9, 8, 7, 6 };
    for (int i = 0; i < tu_case_count; i += 1)
    {
        printf("%d: %ld %ld\n", i, tu_cases[i](1, 1.5f, 2.25, a), tu_cases[i](5, -3.75f, 1e10, a));
    }
    printf("take: %ld %ld\n", tu_take(4, (Pointer){ .number = a }, (Word){ .i = -3 }, (Long){ .l = 77 }), tu_take(4, (Pointer){ .any = 0 }, (Word){ .f = 2.5f }, (Long){ .d = -2.5 }) >> 5);
    return 0;
}
