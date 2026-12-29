// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Drives flt_rounds.c across all four x86-64 rounding modes, preserving the original FP environment.

#include <fenv.h>
#include <stdio.h>

#pragma STDC FENV_ACCESS ON

int flt_rounds_macro(void);
int flt_rounds_builtin(void);
int flt_rounds_const_p_macro(void);
int flt_rounds_const_p_builtin(void);
int flt_rounds_across_call(int next_mode);
int flt_rounds_inline_across_call(int next_mode);
void flt_rounds_loop(const int* modes, int* out, int count);
int flt_rounds_reg_pressure(int a, int b, int c, int d, int shift);
int flt_rounds_unused(int v);
int flt_rounds_fenv_on(double a, double b);
int flt_rounds_fenv_off(double a, double b);
int flt_rounds_fenv_default(void);

void flt_rounds_ext_set(int mode)
{
    (void)fesetround(mode);
}

int main(void)
{
    fenv_t saved_env;
    (void)fegetenv(&saved_env);
    const int saved_round = fegetround();
    const int modes[4] = {
        FE_TONEAREST,
        FE_DOWNWARD,
        FE_UPWARD,
        FE_TOWARDZERO,
    };

    printf("const_p %d %d unused %d\n", flt_rounds_const_p_macro(), flt_rounds_const_p_builtin(), flt_rounds_unused(41));

    for (int i = 0; i < 4; i += 1)
    {
        const int rc = fesetround(modes[i]);
        const int m = flt_rounds_macro();
        const int b = flt_rounds_builtin();
        const int d = flt_rounds_fenv_default();
        const int p = flt_rounds_reg_pressure(3, 5, 16, 7, 2);
        printf("mode %d rc %d macro %d bi %d def %d press %d\n", i, rc, m, b, d, p);
    }

    (void)fesetround(FE_TONEAREST);
    printf("across %d\n", flt_rounds_across_call(FE_UPWARD));
    (void)fesetround(FE_DOWNWARD);
    printf("inline_across %d\n", flt_rounds_inline_across_call(FE_TOWARDZERO));

    int out[4] = { -1, -1, -1, -1 };
    flt_rounds_loop(modes, out, 4);
    printf("loop %d %d %d %d\n", out[0], out[1], out[2], out[3]);

    (void)fesetround(FE_UPWARD);
    const double qnan = __builtin_nan("");
    feclearexcept(FE_ALL_EXCEPT);
    const int on_v = flt_rounds_fenv_on(qnan, 1.0);
    const int on_inv = fetestexcept(FE_INVALID) != 0;
    feclearexcept(FE_ALL_EXCEPT);
    const int off_v = flt_rounds_fenv_off(qnan, 1.0);
    const int off_inv = fetestexcept(FE_INVALID) != 0;
    printf("fenv_on %d %d fenv_off %d %d\n", on_v, on_inv, off_v, off_inv);

    (void)fesetenv(&saved_env);
    printf("restored %d %d\n", fegetround() == saved_round ? 1 : 0, flt_rounds_macro());
    return 0;
}
