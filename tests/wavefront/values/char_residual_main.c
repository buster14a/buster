// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function and object of char_residual.c; the values suite builds this with clang.
#include <stdio.h>
int cr_types(int);
int cr_types_count(void);
long cr_expr(int);
int cr_expr_count(void);
int cr_case(long);
unsigned cr_pp(void);
extern const long cr_init_long[6];
extern const unsigned short cr_init_ushort[3];
extern const int cr_init_enums[2];
extern const long cr_neg_long[7];
extern const long cr_neg_run[21];
extern const unsigned long cr_neg_ulong[2];
extern const long long cr_neg_llong[3];
extern const int cr_neg_int[2];
extern const short cr_neg_short[2];
extern const long cr_neg_scalar;
long cr_neg_local(int);
int main(void)
{
    for (int i = 0; i < cr_types_count(); i += 1)
    {
        printf("types %d %d\n", i, cr_types(i));
    }
    for (int i = 0; i < cr_expr_count(); i += 1)
    {
        printf("expr %d %ld\n", i, cr_expr(i));
    }
    const long probes[] = { 97, 98, 99, -1, 4294967295, 0 };
    for (unsigned i = 0; i < sizeof probes / sizeof probes[0]; i += 1)
    {
        printf("case %ld %d\n", probes[i], cr_case(probes[i]));
    }
    for (unsigned i = 0; i < 6; i += 1)
    {
        printf("init_long %u %ld\n", i, cr_init_long[i]);
    }
    printf("ushort %u %u %u enums %d %d\n", cr_init_ushort[0], cr_init_ushort[1], cr_init_ushort[2], cr_init_enums[0], cr_init_enums[1]);
    for (unsigned i = 0; i < 7; i += 1)
    {
        printf("neg_long %u %ld\n", i, cr_neg_long[i]);
    }
    for (unsigned i = 0; i < 21; i += 1)
    {
        printf("neg_run %u %ld\n", i, cr_neg_run[i]);
    }
    printf("neg %lu %lu | %lld %lld %lld | %d %d | %d %d | %ld | %ld %ld %ld\n", cr_neg_ulong[0], cr_neg_ulong[1], cr_neg_llong[0], cr_neg_llong[1], cr_neg_llong[2], cr_neg_int[0], cr_neg_int[1], cr_neg_short[0], cr_neg_short[1], cr_neg_scalar, cr_neg_local(0), cr_neg_local(1), cr_neg_local(2));
    printf("pp 0x%x\n", cr_pp());
    return 0;
}
