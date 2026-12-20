// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constant arithmetic slice of #5578: mixed floating and integer expressions in static initializers keep the
// expression's type until it is converted to the object's type, integer operands divide as integers, and bitwise
// expressions evaluate as integers before conversion. init_arith_main.c prints every value.

struct IaBits
{
    int b : 4;
    unsigned u : 5;
};

double ia_d_div = 1 / 3;
double ia_d_mix = 7 / 2 + 0.25;
double ia_d_cast = (float)0.1 + 2;
double ia_d_round = (float)16777217;
float ia_f_shift = 1 << 4 | 3;
int ia_i_sum = 1.9999 + 0.0001;
int ia_i_mul = 0.5 * 4;
int ia_i_cmul = (float)0.5 * 4;
long ia_l_div = 9.0 / 2;
long ia_l_frac = 9.9 / 2.5;
int ia_i_cut = 9.9 / 2.5;
_Bool ia_b_half = 0.5;
_Bool ia_b_zero = 0.0;
unsigned ia_u_mix = (unsigned char)300 + 0.5;
float ia_f_neg = (signed char)200 + 0.0f;
struct IaBits ia_bits = { .b = 3.9, .u = 7.5 };
int ia_i_cmp_lt = 0.5 < 1.0;
int ia_i_cmp_gt = 0.5 > 0.1;
int ia_i_cmp_le = 1.0 <= 1.0;
int ia_i_cmp_ge = 1.0 >= 1.1;
int ia_i_cmp_eq = 1.5 == 1.5;
int ia_i_cmp_ne = 1.5 != 2.5;
int ia_i_cond = (0.5 < 1.0) ? (0.5 * 4) : 9;
int ia_i_cond_mixed = 0 ? 2 : 3.9;
double ia_d_cond_mixed = 1 ? 2 : 3.5;
int ia_i_cond_nested = 0.5 < 0.25 ? 1 : 0.5 < 1.0 ? 2 : 3;
int ia_i_logic = !0.0 + !0.5 * 2 + (0.5 && 2);

int ia_static(void)
{
    static int s_sum = 1.9999 + 0.0001;
    static int s_mul = 0.5 * 4;
    static double s_div = 1 / 3;
    static _Bool s_b = 0.5;
    static struct IaBits b = { .b = 3.9, .u = 7.5 };
    static int s_cmp = 0.5 < 1.0;
    static int s_cond = 1 ? 2.5 : 3;
    return (s_sum << 20) | (s_mul << 16) | (s_b << 12) | ((int)(s_div * 2) << 8) | (b.b << 4) | b.u + (s_cmp << 2) + s_cond;
}
