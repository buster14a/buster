// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for expr_depth.c (#5437): prints every result so the values suite compares wavefront against clang.
#include <stdio.h>

#define ED_TERMS 63

extern int ed_g[ED_TERMS];
extern int ed_a[ED_TERMS];
int ed_tern(void);
int ed_gnu(void);
int ed_andor(void);
int ed_assign(int v);
int ed_unary(int x);
int ed_cast(int x);

static void ed_print_all(void)
{
    printf("%d %d %d\n", ed_tern(), ed_gnu(), ed_andor());
}

int main(void)
{
    ed_print_all();
    for (int i = ED_TERMS - 1; i >= 0; i -= 1)
    {
        ed_g[i] = i + 2;
        ed_print_all();
    }
    for (int i = 0; i < ED_TERMS; i += 1)
    {
        ed_g[i] = 0;
        ed_print_all();
    }
    unsigned s = 1u;
    for (int t = 0; t < 256; t += 1)
    {
        for (int i = 0; i < ED_TERMS; i += 1)
        {
            s = s * 1103515245u + 12345u;
            ed_g[i] = ((s >> 16) & 3u) == 0u ? (int)((s >> 20) & 7u) : 0;
        }
        ed_print_all();
    }
    int sum = 0;
    printf("%d\n", ed_assign(42));
    for (int i = 0; i < ED_TERMS; i += 1)
    {
        sum += ed_a[i];
    }
    printf("%d\n", sum);
    printf("%d %d %d\n", ed_unary(0), ed_unary(5), ed_unary(-123456));
    printf("%d %d %d\n", ed_cast(300), ed_cast(-129), ed_cast(127));
    return 0;
}
