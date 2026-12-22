// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of init_arith.c; the values suite builds this with clang.
#include <stdio.h>

struct IaBits
{
    int b : 4;
    unsigned u : 5;
};

extern double ia_d_div, ia_d_mix, ia_d_cast, ia_d_round;
extern float ia_f_shift, ia_f_neg;
extern int ia_i_sum, ia_i_mul, ia_i_cmul, ia_i_cut;
extern long ia_l_div, ia_l_frac;
extern _Bool ia_b_half, ia_b_zero;
extern unsigned ia_u_mix;
extern struct IaBits ia_bits;
extern int ia_i_cmp_lt, ia_i_cmp_gt, ia_i_cmp_le, ia_i_cmp_ge, ia_i_cmp_eq, ia_i_cmp_ne;
extern int ia_i_cond, ia_i_cond_mixed, ia_i_cond_nested, ia_i_logic;
extern double ia_d_cond_mixed;
int ia_static(void);

int main(void)
{
    printf("d %g %g %a %a\n", ia_d_div, ia_d_mix, ia_d_cast, ia_d_round);
    printf("f %g %g\n", ia_f_shift, ia_f_neg);
    printf("i %d %d %d %d %ld %ld\n", ia_i_sum, ia_i_mul, ia_i_cmul, ia_i_cut, ia_l_div, ia_l_frac);
    printf("b %d %d u %u bits %d %u static %d\n", ia_b_half, ia_b_zero, ia_u_mix, ia_bits.b, ia_bits.u, ia_static());
    printf("cmp %d %d %d %d %d %d logic %d\n", ia_i_cmp_lt, ia_i_cmp_gt, ia_i_cmp_le, ia_i_cmp_ge, ia_i_cmp_eq, ia_i_cmp_ne, ia_i_logic);
    printf("cond %d %d %g %d\n", ia_i_cond, ia_i_cond_mixed, ia_d_cond_mixed, ia_i_cond_nested);
    return 0;
}
