// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

long double ld_lit_15(void);
long double ld_lit_01(void);
long double ld_lit_third(void);
long double ld_lit_pi(void);
long double ld_lit_big(void);
long double ld_lit_denorm(void);
long double ld_lit_hex(void);
long double ld_lit_neg(void);
long double ld_macro_val(void);
long double ld_macro_sum(void);
long double ld_ldbl_max(void);
long double ld_ldbl_min(void);
long double ld_ldbl_eps(void);
long double ld_global_arr(int i);
long double ld_global_s(void);
double ld_global_d(void);
float ld_global_f(void);
long double ld_global_rec_x(void);
double ld_global_rec_d(void);
int ld_global_rec_i(void);
int ld_global_cmp(void);
long double ld_global_cond(void);
long double ld_global_math(void);
unsigned long ld_sizeof_lit(void);
unsigned long ld_sizeof_sum(void);
unsigned long ld_sizeof_neg(void);
unsigned long ld_sizeof_f(void);
unsigned long ld_sizeof_d(void);
int ld_generic_lit(void);
int ld_generic_f(void);
int ld_generic_d(void);
int ld_generic_sum(void);
int ld_generic_neg(void);
long double ld_call_lit_id(void);
long double ld_call_lit_sum(void);
long double ld_call_lit_pi(void);
double ld_call_lit_double(void);
float ld_call_lit_float(void);
int ld_call_lit_int(void);
int ld_third_ne_double(void);
int ld_tenth_ne_double(void);
int ld_tenth_eq_lit(void);
int ld_range_gt_double(void);
long double ld_local_mix(void);
long double ld_static_local(int i);
long double ld_local_struct(void);
long double ld_cond(int c);
double ld_cond_double(int c);
long double ld_compare(void);
long double ld_arith(void);

static void pl(const char* name, long double v)
{
    printf("%s %La\n", name, v);
}

int main(void)
{
    pl("15", ld_lit_15());
    pl("01", ld_lit_01());
    pl("third", ld_lit_third());
    pl("pi", ld_lit_pi());
    pl("big", ld_lit_big());
    pl("denorm", ld_lit_denorm());
    pl("hex", ld_lit_hex());
    pl("neg", ld_lit_neg());
    pl("macro", ld_macro_val());
    pl("macro_sum", ld_macro_sum());
    pl("ldbl_max", ld_ldbl_max());
    pl("ldbl_min", ld_ldbl_min());
    pl("ldbl_eps", ld_ldbl_eps());
    for (int i = 0; i < 7; i += 1)
    {
        pl("arr", ld_global_arr(i));
    }
    pl("global_s", ld_global_s());
    printf("global_d %a global_f %a rec_d %a rec_i %d\n", ld_global_d(), ld_global_f(), ld_global_rec_d(), ld_global_rec_i());
    pl("rec_x", ld_global_rec_x());
    printf("global_cmp %d\n", ld_global_cmp());
    pl("global_cond", ld_global_cond());
    pl("global_math", ld_global_math());
    printf("sizeof %lu %lu %lu %lu %lu\n", ld_sizeof_lit(), ld_sizeof_sum(), ld_sizeof_neg(), ld_sizeof_f(), ld_sizeof_d());
    printf("generic %d %d %d %d %d\n", ld_generic_lit(), ld_generic_f(), ld_generic_d(), ld_generic_sum(), ld_generic_neg());
    pl("call_id", ld_call_lit_id());
    pl("call_sum", ld_call_lit_sum());
    pl("call_pi", ld_call_lit_pi());
    printf("call_lit %a %a %d\n", ld_call_lit_double(), (double)ld_call_lit_float(), ld_call_lit_int());
    printf("cmp %d %d %d %d\n", ld_third_ne_double(), ld_tenth_ne_double(), ld_tenth_eq_lit(), ld_range_gt_double());
    pl("local_mix", ld_local_mix());
    pl("static0", ld_static_local(0));
    pl("static1", ld_static_local(1));
    pl("local_struct", ld_local_struct());
    pl("cond0", ld_cond(0));
    pl("cond1", ld_cond(1));
    printf("cond_double %a %a\n", ld_cond_double(0), ld_cond_double(1));
    pl("compare", ld_compare());
    pl("arith", ld_arith());
    return 0;
}
