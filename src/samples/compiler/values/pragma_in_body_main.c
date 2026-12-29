// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the functions of pragma_in_body.c give; the values suite builds this with clang.
#include <fenv.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

int pb_contract_default(void);
int pb_contract_on(void);
int pb_contract_off(void);
int pb_fenv(void);
double pb_bytes(void);
int pb_nested(void);
int pb_late(void);
int pb_places(int n);
int pb_fallback(void);
int pb_first(void);
int pb_opens(void);
int pb_inside(void);
int pb_own(void);
int pb_shuts(int n);
int pb_calls(void);
int pb_old_style();
int (*pb_returns_function(void))(void);
int pb_dead(void);
int pb_value(int x);
extern const int pb_after[13];
void pb_fenv_discard_div(double a, double b);
double pb_fenv_discard_keep(double a, double b);
void pb_fenv_discard_trunc(double a);
void pb_fenv_discard_fptosi(double a);
void pb_fenv_discard_sitofp(long long a);
void pb_fenv_discard_ld_div(long double a, long double b);
int pb_fenv_cond_br(double a, double b);

struct Pair
{
    char c;
    double d;
};

// Copies the bytes: P's own type is another structure.
double pb_read(const void* p)
{
    double d;
    memcpy(&d, (const char*)p + offsetof(struct Pair, d), sizeof(d));
    return d;
}

int main(void)
{
    printf("stdc %d %d %d %d %g\n", pb_contract_default(), pb_contract_on(), pb_contract_off(), pb_fenv(), pb_bytes());
    printf("nested %d late %d places %d fallback %d\n", pb_nested(), pb_late(), pb_places(3), pb_fallback());
    printf("first %d opens %d inside %d own %d shuts %d calls %d\n", pb_first(), pb_opens(), pb_inside(), pb_own(), pb_shuts(1), pb_calls());
    printf("old style %d returned %d dead %d value %d after", pb_old_style(1, 2L), pb_returns_function()(), pb_dead(), pb_value(3));
    for (int i = 0; i < 13; i++)
    {
        printf(" %d", pb_after[i]);
    }
    printf("\n");
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_div(1.0, 3.0);
    const int d_inex = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_div(1.0, 2.0);
    const int d_exact = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_div(1.0, 0.0);
    const int d_dz = !!fetestexcept(FE_DIVBYZERO);
    feclearexcept(FE_ALL_EXCEPT);
    const double keep_v = pb_fenv_discard_keep(1.0, 3.0);
    const int d_keep = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_trunc(1.0 + 0x1p-30);
    const int t_inex = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_trunc(1.5);
    const int t_exact = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_fptosi(1.5);
    const int fi_inex = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_fptosi(2.0);
    const int fi_exact = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_sitofp(16777217LL);
    const int si_inex = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_sitofp(16777216LL);
    const int si_exact = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_ld_div(1.0L, 3.0L);
    const int ld_inex = !!fetestexcept(FE_INEXACT);
    feclearexcept(FE_ALL_EXCEPT);
    pb_fenv_discard_ld_div(1.0L, 2.0L);
    const int ld_exact = !!fetestexcept(FE_INEXACT);
    printf("fenv %d %d %d %.1f %d %d %d %d %d %d %d %d %d %d %d\n",
           d_inex, d_exact, d_dz, keep_v, d_keep, t_inex, t_exact, fi_inex, fi_exact,
           si_inex, si_exact, ld_inex, ld_exact, pb_fenv_cond_br(1.0, 2.0), pb_fenv_cond_br(2.0, 1.0));
    return 0;
}
