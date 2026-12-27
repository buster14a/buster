// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

void vd_f2_div(const float*, const float*, float*);
void vd_f4_div(const float*, const float*, float*);
void vd_f8_div(const float*, const float*, float*);
void vd_f16_div(const float*, const float*, float*);
void vd_d1_div(const double*, const double*, double*);
void vd_d2_div(const double*, const double*, double*);
void vd_d4_div(const double*, const double*, double*);
void vd_d8_div(const double*, const double*, double*);
void vd_f4_scalar(const float*, float, float*);
void vd_d4_scalar(const double*, double, double*);
void vd_f4_compound(const float*, const float*, float*);
void vd_d4_compound(const double*, const double*, double*);
void vd_f4_expr(const float*, const float*, const float*, float*);
void vd_d4_expr(const double*, const double*, const double*, double*);

int main(void)
{
    const float fa[16] = {
        1.0f, -1.0f, 2.0f, -2.0f, 3.0f, -3.0f, 0.5f, -0.5f,
        10.0f, -10.0f, 1.5f, -1.5f, 7.0f, -7.0f, 0.125f, -0.125f
    };
    const float fb[16] = {
        3.0f, 7.0f, -5.0f, 8.0f, 7.0f, 9.0f, 0.25f, -0.25f,
        -4.0f, 20.0f, 3.0f, -6.0f, 11.0f, 13.0f, 0.5f, 0.0625f
    };
    const float fc[16] = {
        2.0f, 5.0f, 4.0f, 3.0f, 11.0f, 17.0f, 7.0f, 9.0f,
        3.0f, 8.0f, 13.0f, 19.0f, 23.0f, 29.0f, 31.0f, 37.0f
    };
    float fo[16] = { 0.0f };
    vd_f2_div(fa, fb, fo);
    printf("f2");
    for (int i = 0; i < 2; i++)
    {
        printf(" %a", (double)fo[i]);
    }
    printf("\n");
    vd_f4_div(fa, fb, fo);
    printf("f4");
    for (int i = 0; i < 4; i++)
    {
        printf(" %a", (double)fo[i]);
    }
    printf("\n");
    vd_f8_div(fa, fb, fo);
    printf("f8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %a", (double)fo[i]);
    }
    printf("\n");
    vd_f16_div(fa, fb, fo);
    printf("f16");
    for (int i = 0; i < 16; i++)
    {
        printf(" %a", (double)fo[i]);
    }
    printf("\n");

    const double da[8] = {
        1.0, -1.0, 3.0, -7.0, 0.1, -0.1, 1e200, -1e-200
    };
    const double db[8] = {
        3.0, 7.0, -11.0, 13.0, 0.3, 0.7, 1e100, 3e-100
    };
    const double dc[8] = {
        2.0, 5.0, 4.0, 3.0, 11.0, 17.0, 23.0, 29.0
    };
    double dout[8] = { 0.0 };
    vd_d1_div(da, db, dout);
    printf("d1 %a\n", dout[0]);
    vd_d2_div(da, db, dout);
    printf("d2");
    for (int i = 0; i < 2; i++)
    {
        printf(" %a", dout[i]);
    }
    printf("\n");
    vd_d4_div(da, db, dout);
    printf("d4");
    for (int i = 0; i < 4; i++)
    {
        printf(" %a", dout[i]);
    }
    printf("\n");
    vd_d8_div(da, db, dout);
    printf("d8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %a", dout[i]);
    }
    printf("\n");

    float fso[24] = { 0.0f };
    vd_f4_scalar(fa, -2.5f, fso);
    printf("f4scalar");
    for (int i = 0; i < 24; i++)
    {
        printf(" %a", (double)fso[i]);
    }
    printf("\n");
    double dso[24] = { 0.0 };
    vd_d4_scalar(da, -2.5, dso);
    printf("d4scalar");
    for (int i = 0; i < 24; i++)
    {
        printf(" %a", dso[i]);
    }
    printf("\n");

    vd_f4_compound(fa, fb, fo);
    printf("f4compound");
    for (int i = 0; i < 4; i++)
    {
        printf(" %a", (double)fo[i]);
    }
    printf("\n");
    vd_d4_compound(da, db, dout);
    printf("d4compound");
    for (int i = 0; i < 4; i++)
    {
        printf(" %a", dout[i]);
    }
    printf("\n");

    float feo[20] = { 0.0f };
    vd_f4_expr(fa, fb, fc, feo);
    printf("f4expr");
    for (int i = 0; i < 20; i++)
    {
        printf(" %a", (double)feo[i]);
    }
    printf("\n");
    double deo[16] = { 0.0 };
    vd_d4_expr(da, db, dc, deo);
    printf("d4expr");
    for (int i = 0; i < 16; i++)
    {
        printf(" %a", deo[i]);
    }
    printf("\n");
    return 0;
}
