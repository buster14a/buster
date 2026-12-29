// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for math_rel.c (#6742, #5565): checks every result and verifies
// FE_INVALID == 0 on quiet NaNs across float, double and long double (direct, macro, negated, branched).

#include <fenv.h>
#include <math.h>
#include <stdio.h>

typedef __int128 MrS128;
typedef unsigned __int128 MrU128;

enum MrEnum
{
    MR_E_NEG = -3,
    MR_E_ZERO = 0,
    MR_E_FIVE = 5,
};

struct MrBits
{
    int s5 : 5;
    unsigned u3 : 3;
    unsigned u32 : 32;
    long long s40 : 40;
};

int mr_repro_lg(double a, double b);
int mr_has_builtins(void);
int mr_f_builtin(float a, float b);
int mr_f_macro(float a, float b);
int mr_d_builtin(double a, double b);
int mr_d_macro(double a, double b);
int mr_ld_builtin(long double a, long double b);
int mr_ld_macro(long double a, long double b);
int mr_f_neg(float a, float b);
int mr_d_neg(double a, double b);
int mr_ld_neg(long double a, long double b);
int mr_f_branch(float a, float b);
int mr_d_branch(double a, double b);
int mr_ld_branch(long double a, long double b);
int mr_d_cond_logic(double a, double b, double c);
int mr_mix_floats(float f, double d, long double ld);
int mr_mix_precision(int i, float f, double d, unsigned long long u, long double ld);
int mr_mix_ints(signed char sc, unsigned char uc, short sh, unsigned short us, unsigned ui, long long ll, _Bool b,
                enum MrEnum e, float f, double d, long double ld);
int mr_mix_bitfields(struct MrBits s, float f, double d, long double ld);
int mr_mix_i128(MrS128 s128, MrU128 u128, float f, double d, long double ld);
int mr_mix_atomic(float f, double d);
int mr_eval_once_builtin(double a, double b, float fa, long double la, int ia, int* ca, int* cb);
int mr_eval_once_macro(double a, double b, float fa, long double la, int ia, int* ca, int* cb);
int mr_volatile_once(volatile double* pa, volatile double* pb);
int mr_live_outer(int k, double a, double b, long double la, long double lb);
int mr_unevaluated(double a, float b, long double c, int* counter);
extern const int mr_const_tbl[];
extern const int mr_const_count;
int mr_static_local_consts(void);

static void mr_inv_f(int (*fn)(float, float), float a, float b, int* out, int* setup_fail, int* inv_sum)
{
    const int clr = feclearexcept(FE_ALL_EXCEPT);
    const int pre = fetestexcept(FE_INVALID);
    *setup_fail += (clr != 0) + (pre != 0);
    *out = fn(a, b);
    *inv_sum += fetestexcept(FE_INVALID) != 0;
}

static void mr_inv_d(int (*fn)(double, double), double a, double b, int* out, int* setup_fail, int* inv_sum)
{
    const int clr = feclearexcept(FE_ALL_EXCEPT);
    const int pre = fetestexcept(FE_INVALID);
    *setup_fail += (clr != 0) + (pre != 0);
    *out = fn(a, b);
    *inv_sum += fetestexcept(FE_INVALID) != 0;
}

static void mr_inv_ld(int (*fn)(long double, long double), long double a, long double b, int* out, int* setup_fail, int* inv_sum)
{
    const int clr = feclearexcept(FE_ALL_EXCEPT);
    const int pre = fetestexcept(FE_INVALID);
    *setup_fail += (clr != 0) + (pre != 0);
    *out = fn(a, b);
    *inv_sum += fetestexcept(FE_INVALID) != 0;
}

int main(void)
{
    const float fvals[] = { -INFINITY, -1e20f, -1.5f, -0x1p-140f, -0.0f, 0.0f, 0x1p-140f, 1.5f, 1e20f, INFINITY, NAN, -NAN };
    const double dvals[] = { -INFINITY, -1e100, -1.5, -0x1p-1050, -0.0, 0.0, 0x1p-1050, 1.5, 1e100, INFINITY, NAN, -NAN };
    const long double ldvals[] = { -INFINITY, -1e1000L, -1.5L, -0x1p-16400L, -0.0L, 0.0L, 0x1p-16400L, 1.5L, 1e1000L, INFINITY, NAN, -NAN };
    const unsigned n = (unsigned)(sizeof(dvals) / sizeof(dvals[0]));

    printf("has %d\n", mr_has_builtins());

    int setup_fail = 0;
    int inv_sum = 0;
    for (unsigned i = 0u; i < n; i += 1u)
    {
        for (unsigned j = 0u; j < n; j += 1u)
        {
            int fb = 0;
            int fm = 0;
            int fn = 0;
            int fbr = 0;
            int db = 0;
            int dm = 0;
            int dn = 0;
            int dbr = 0;
            int dlg = 0;
            int lb = 0;
            int lm = 0;
            int ln = 0;
            int lbr = 0;
            mr_inv_f(mr_f_builtin, fvals[i], fvals[j], &fb, &setup_fail, &inv_sum);
            mr_inv_f(mr_f_macro, fvals[i], fvals[j], &fm, &setup_fail, &inv_sum);
            mr_inv_f(mr_f_neg, fvals[i], fvals[j], &fn, &setup_fail, &inv_sum);
            mr_inv_f(mr_f_branch, fvals[i], fvals[j], &fbr, &setup_fail, &inv_sum);
            mr_inv_d(mr_d_builtin, dvals[i], dvals[j], &db, &setup_fail, &inv_sum);
            mr_inv_d(mr_d_macro, dvals[i], dvals[j], &dm, &setup_fail, &inv_sum);
            mr_inv_d(mr_d_neg, dvals[i], dvals[j], &dn, &setup_fail, &inv_sum);
            mr_inv_d(mr_d_branch, dvals[i], dvals[j], &dbr, &setup_fail, &inv_sum);
            mr_inv_d(mr_repro_lg, dvals[i], dvals[j], &dlg, &setup_fail, &inv_sum);
            mr_inv_ld(mr_ld_builtin, ldvals[i], ldvals[j], &lb, &setup_fail, &inv_sum);
            mr_inv_ld(mr_ld_macro, ldvals[i], ldvals[j], &lm, &setup_fail, &inv_sum);
            mr_inv_ld(mr_ld_neg, ldvals[i], ldvals[j], &ln, &setup_fail, &inv_sum);
            mr_inv_ld(mr_ld_branch, ldvals[i], ldvals[j], &lbr, &setup_fail, &inv_sum);
            printf("m %u %u %d %d %d %d | %d %d %d %d %d | %d %d %d %d\n", i, j, fb, fm, fn, fbr, db, dm, dn, dbr, dlg, lb, lm, ln, lbr);
        }
    }
    printf("fe_setup_fail %d fe_invalid %d\n", setup_fail, inv_sum);

    printf("logic %d %d %d %d\n", mr_d_cond_logic(2.0, 1.0, 3.0), mr_d_cond_logic(1.0, 1.0, 0.5),
           mr_d_cond_logic(NAN, 1.0, 2.0), mr_d_cond_logic(1.0, NAN, NAN));

    printf("mixf %d %d %d %d\n", mr_mix_floats(16777216.0f, 16777217.0, 16777217.0L),
           mr_mix_floats(1.5f, 1.5, 1.5L), mr_mix_floats(NAN, 1.0, 2.0L), mr_mix_floats(1.0f, 9007199254740992.0, 9007199254740993.0L));

    printf("prec %d %d\n", mr_mix_precision(16777217, 16777216.0f, 16777216.0, 9223372036854775809ULL, 9223372036854775808.0L),
           mr_mix_precision(16777215, 16777216.0f, 16777216.0, 9223372036854775807ULL, 9223372036854775808.0L));

    printf("ints %d %d\n", mr_mix_ints(-5, 200, -1000, 60000, 4000000000u, -1000000000000LL, 1, MR_E_NEG, 1.0f, 2.0, 3.0L),
           mr_mix_ints(5, 0, 1000, 0, 0u, 1000000000000LL, 0, MR_E_FIVE, NAN, NAN, NAN));

    const struct MrBits bf0 = { -5, 6u, 3000000000u, -100000000000LL };
    const struct MrBits bf1 = { 7, 1u, 10u, 100000000000LL };
    printf("bf %d %d %d\n", mr_mix_bitfields(bf0, 2.5f, 2000000000.0, 0.0L), mr_mix_bitfields(bf1, NAN, 10.0, 10.0L),
           mr_mix_bitfields(bf1, 1.0f, 1e11, 1e11L));

    const MrS128 s128_lo = -((MrS128)1 << 80);
    const MrS128 s128_hi = ((MrS128)1 << 80);
    const MrU128 u128_hi = ((MrU128)1 << 100);
    printf("i128 %d %d %d\n", mr_mix_i128(s128_lo, u128_hi, 1.0f, 1e20, 1e35L),
           mr_mix_i128(s128_hi, u128_hi, 1e30f, 1e35, 1e20L), mr_mix_i128(0, 0, 0.0f, NAN, 0.0L));

    printf("atomic %d %d\n", mr_mix_atomic(16777216.0f, 16777216.0), mr_mix_atomic(3.0f, NAN));

    int ca0 = 0;
    int cb0 = 0;
    const int eb0 = mr_eval_once_builtin(2.5, 1.5, 16777216.0f, 16777216.0L, 16777217, &ca0, &cb0);
    int ca1 = 0;
    int cb1 = 0;
    const int eb1 = mr_eval_once_builtin(NAN, 1.5, NAN, 1.0L, 0, &ca1, &cb1);
    int ca2 = 0;
    int cb2 = 0;
    const int em0 = mr_eval_once_macro(2.5, 1.5, 16777216.0f, 16777216.0L, 16777217, &ca2, &cb2);
    int ca3 = 0;
    int cb3 = 0;
    const int em1 = mr_eval_once_macro(NAN, 1.5, NAN, 1.0L, 0, &ca3, &cb3);
    printf("once %d:%d:%d %d:%d:%d %d:%d:%d %d:%d:%d\n", eb0, ca0, cb0, eb1, ca1, cb1, em0, ca2, cb2, em1, ca3, cb3);

    volatile double va = 1.5;
    volatile double vb = 2.5;
    volatile double vc = NAN;
    printf("vol %d %d %d\n", mr_volatile_once(&va, &vb), mr_volatile_once(&va, &va), mr_volatile_once(&va, &vc));

    printf("live %d %d %d\n", mr_live_outer(7, 1.0, 2.0, 3.0L, 2.0L), mr_live_outer(-3, 2.0, 2.0, 1.0L, 4.0L),
           mr_live_outer(5, NAN, 2.0, 1.0L, NAN));

    int uneval_cnt = 0;
    const int ue = mr_unevaluated(1.0, 2.0f, 3.0L, &uneval_cnt);
    printf("uneval %d %d\n", ue, uneval_cnt);

    printf("consts");
    for (int i = 0; i < mr_const_count; i += 1)
    {
        printf(" %d", mr_const_tbl[i]);
    }
    printf(" | %d\n", mr_static_local_consts());
    return setup_fail != 0 || inv_sum != 0;
}
