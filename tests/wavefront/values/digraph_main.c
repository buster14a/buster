// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
extern int dg_hdr_once;
extern int dg_hdr_twice;
extern int dg_a;
extern int dg_b[2];
extern int dg_good;
extern int dg_m;
extern int dg_sz;
extern int dg_flags;
extern const char* dg_s1;
extern const char* dg_s2;
extern const char* dg_s3;
extern const char* dg_s4;
int dg_get(int i);
int dg_mm(int v);
int dg_lt(int a, int b);
int dg_cond(int c);
int dg_pc(int q);
int dg_attr(void);
int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d\n", dg_hdr_once, dg_hdr_twice, dg_a, dg_b[0], dg_b[1], dg_get(1), dg_good, dg_m, dg_sz);
    printf("%d [%s] [%s] [%s] [%s]\n", dg_flags, dg_s1, dg_s2, dg_s3, dg_s4);
    printf("%d %d %d %d %d %d\n", dg_mm(10), dg_lt(1, 2), dg_cond(0), dg_pc(7), dg_cond(1), dg_attr());
    return 0;
}
