// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of always_inline_paren.c and defines its extern helpers; the values suite builds this with clang.
#include <stdio.h>

typedef struct { int a, b; } Pair;

int aip_log;
int aip_arr[6] = { 10, 20, 30, 40, 50, 60 };
Pair aip_pair = { 77, 88 };

int aip_mul3(int x) { return x * 3; }
int aip_mul5(int x) { return x * 5; }
void aip_note(int x) { aip_log = aip_log * 7 % 1000003 + x; }

int aip_shadow_and_control(int x);
int aip_cleanup_and_vla(int x);
int aip_va_caller(int n, ...);
int aip_dead_and_noreturn(int c, int x);
int aip_exprs(int x);
int aip_types_and_static(int x);

int main(void)
{
    for (int x = -1; x < 6; x += 1)
    {
        printf("%d: %d %d %d %d %d %d %d\n",
               x,
               aip_shadow_and_control(x),
               aip_cleanup_and_vla(x),
               aip_va_caller(2, x + 2, x + 4),
               aip_dead_and_noreturn(x, x + 3),
               aip_exprs(x),
               aip_types_and_static(x),
               aip_log);
    }
    return 0;
}
