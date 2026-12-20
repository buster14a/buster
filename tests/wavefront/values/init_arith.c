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

int ia_static(void)
{
    static int s_sum = 1.9999 + 0.0001;
    static int s_mul = 0.5 * 4;
    static double s_div = 1 / 3;
    static _Bool s_b = 0.5;
    static struct IaBits b = { .b = 3.9, .u = 7.5 };
    return (s_sum << 16) | (s_mul << 12) | (s_b << 8) | ((int)(s_div * 2) << 4) | b.b + b.u;
}
