// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every initializer of float_init.c; the values suite builds this with clang.

#include <stdio.h>

#define FI_D_COUNT 33
#define FI_F_COUNT 18
#define FI_LD_COUNT 4
#define FI_REC_COUNT 3
#define FI_STATIC_D_COUNT 4
#define FI_STATIC_F_COUNT 4

extern double fi_d[FI_D_COUNT];
extern float fi_f[FI_F_COUNT];
extern long double fi_ld[FI_LD_COUNT];
struct FiRec
{
    double d;
    float f;
};
extern struct FiRec fi_recs[FI_REC_COUNT];
extern double fi_scalar_d;
extern double fi_min_i64;
extern float fi_scalar_f;
extern long double fi_scalar_ld;

double fi_static_arr_d(int i);
float fi_static_arr_f(int i);
double fi_static_scalar_d(int i);
float fi_static_scalar_f(int i);
long double fi_static_scalar_ld(void);

int main(void)
{
    for (int i = 0; i < FI_D_COUNT; i += 1)
    {
        printf("d %d %a\n", i, fi_d[i]);
    }
    for (int i = 0; i < FI_F_COUNT; i += 1)
    {
        printf("f %d %a\n", i, (double)fi_f[i]);
    }
    for (int i = 0; i < FI_LD_COUNT; i += 1)
    {
        printf("ld %d %La\n", i, fi_ld[i]);
    }
    for (int i = 0; i < FI_REC_COUNT; i += 1)
    {
        printf("r %d %a %a\n", i, fi_recs[i].d, (double)fi_recs[i].f);
    }
    printf("sd %a\n", fi_scalar_d);
    printf("mi %a\n", fi_min_i64);
    printf("sf %a\n", (double)fi_scalar_f);
    printf("sld %La\n", fi_scalar_ld);
    for (int i = 0; i < FI_STATIC_D_COUNT; i += 1)
    {
        printf("sad %d %a\n", i, fi_static_arr_d(i));
    }
    for (int i = 0; i < FI_STATIC_F_COUNT; i += 1)
    {
        printf("saf %d %a\n", i, (double)fi_static_arr_f(i));
    }
    for (int i = 0; i < 4; i += 1)
    {
        printf("ssd %d %a\n", i, fi_static_scalar_d(i));
        printf("ssf %d %a\n", i, (double)fi_static_scalar_f(i));
    }
    printf("ssld %La\n", fi_static_scalar_ld());
    return 0;
}
