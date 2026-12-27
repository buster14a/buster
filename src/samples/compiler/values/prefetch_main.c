// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of prefetch.c; the values suite builds this with clang.
#include <stdio.h>
int pf_preinc(int);
int pf_assign_index(int);
int pf_comma(int, int*);
int pf_expr_stmt(int);
int pf_ptr_next(int*);
int pf_plain(int);
int pf_loop(int*, int);
int main(void)
{
    int out = 0;
    int a[2] = { 41, 42 };
    const int r_preinc = pf_preinc(7);
    const int r_assign = pf_assign_index(0);
    const int r_comma = pf_comma(5, &out);
    const int r_expr = pf_expr_stmt(9);
    const int r_ptr = pf_ptr_next(a);
    const int r_plain = pf_plain(13);
    const int r_loop = pf_loop(a, 2);
    printf("%d %d %d %d %d %d %d %d\n", r_preinc, r_assign, r_comma, out, r_expr, r_ptr, r_plain, r_loop);
    return 0;
}
