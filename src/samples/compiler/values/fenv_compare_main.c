// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Drives fenv_compare.c, printing result and FE_INVALID state for every operator, type and context.

#include <fenv.h>
#include <stdio.h>

#pragma STDC FENV_ACCESS ON

#define DECL_OPS(P, T)                                 \
    int P##_lt(T a, T b);                              \
    int P##_le(T a, T b);                              \
    int P##_gt(T a, T b);                              \
    int P##_ge(T a, T b);                              \
    int P##_eq(T a, T b);                              \
    int P##_ne(T a, T b);                              \
    int P##_not(T a);                                  \
    int P##_bool(T a);                                 \
    int P##_if_val(T a);                               \
    int P##_br_lt(T a, T b);                           \
    int P##_br_le(T a, T b);                           \
    int P##_br_gt(T a, T b);                           \
    int P##_br_ge(T a, T b);                           \
    int P##_br_eq(T a, T b);                           \
    int P##_tern_lt(T a, T b);                         \
    int P##_tern_ge(T a, T b);                         \
    int P##_not_lt(T a, T b);                          \
    int P##_not_le(T a, T b);                          \
    int P##_not_gt(T a, T b);                          \
    int P##_not_ge(T a, T b);                          \
    int P##_not_eq(T a, T b);                          \
    void P##_unused_lt(T a, T b);                      \
    void P##_unused_eq(T a, T b);                      \
    int P##_bar_br_lt(T a, T b);

DECL_OPS(f, float)
DECL_OPS(d, double)
DECL_OPS(l, long double)

int const_nan_lt_f(void);
int const_nan_lt_d(void);
int const_nan_lt_l(void);
int const_div_nan_lt_d(void);
int const_finite_lt_d(void);
int const_nan_eq_d(void);
int body_off_in_file_on(double a, double b);
int after_body_off_still_on(double a, double b);
int body_default_in_file_on(double a, double b);
int after_body_default_still_on(double a, double b);
int nested_off_then_outer_on(double a, double b);
int off_lt_f(float a, float b);
int off_lt_d(double a, double b);
int off_lt_l(long double a, long double b);
int body_on_lt_d(double a, double b);
int nested_on_in_file_off(double a, double b);
int pragma_op_on_lt_d(double a, double b);
int after_body_off_lt_d(double a, double b);
int call_inline_on_from_off(double a, double b);
int call_inline_on_nested_off_from_off(double a, double b);
int call_inline_body_on_from_off(double a, double b);
int call_always_inline_on_from_off(double a, double b);
int check_with_fetest(double a, double b);
int re_on_lt_d(double a, double b);
int call_inline_off_from_on(double a, double b);
int call_always_inline_off_from_on(double a, double b);
int default_lt_d(double a, double b);

#define RUN2(TAG, FN, A, B)                                                         \
    do                                                                              \
    {                                                                               \
        feclearexcept(FE_ALL_EXCEPT);                                               \
        const int r = FN((A), (B));                                                 \
        const int inv = fetestexcept(FE_INVALID) != 0;                              \
        printf("%s %d %d\n", TAG, r, inv);                                          \
    }                                                                               \
    while (0)

#define RUN1(TAG, FN, A)                                                            \
    do                                                                              \
    {                                                                               \
        feclearexcept(FE_ALL_EXCEPT);                                               \
        const int r = FN((A));                                                      \
        const int inv = fetestexcept(FE_INVALID) != 0;                              \
        printf("%s %d %d\n", TAG, r, inv);                                          \
    }                                                                               \
    while (0)

#define RUNV2(TAG, FN, A, B)                                                        \
    do                                                                              \
    {                                                                               \
        feclearexcept(FE_ALL_EXCEPT);                                               \
        FN((A), (B));                                                               \
        const int inv = fetestexcept(FE_INVALID) != 0;                              \
        printf("%s %d\n", TAG, inv);                                                \
    }                                                                               \
    while (0)

#define RUN0(TAG, FN)                                                               \
    do                                                                              \
    {                                                                               \
        feclearexcept(FE_ALL_EXCEPT);                                               \
        const int r = FN();                                                         \
        const int inv = fetestexcept(FE_INVALID) != 0;                              \
        printf("%s %d %d\n", TAG, r, inv);                                          \
    }                                                                               \
    while (0)

#define TEST_TYPE(P, T, QNAN, INF)                                                  \
    do                                                                              \
    {                                                                               \
        const T pairs[8][2] = {                                                     \
            { (T)1.0, (T)2.0 },     { (T)2.0, (T)2.0 },   { (T)3.0, (T)2.0 },       \
            { (T)-0.0, (T)0.0 },    { -(INF), (INF) },    { (QNAN), (T)1.0 },       \
            { (T)1.0, (QNAN) },     { (QNAN), (QNAN) },                             \
        };                                                                          \
        for (int i = 0; i < 8; i += 1)                                              \
        {                                                                           \
            const T a = pairs[i][0];                                                \
            const T b = pairs[i][1];                                                \
            printf("%s[%d]\n", #P, i);                                              \
            RUN2("lt", P##_lt, a, b);                                               \
            RUN2("le", P##_le, a, b);                                               \
            RUN2("gt", P##_gt, a, b);                                               \
            RUN2("ge", P##_ge, a, b);                                               \
            RUN2("eq", P##_eq, a, b);                                               \
            RUN2("ne", P##_ne, a, b);                                               \
            RUN2("br_lt", P##_br_lt, a, b);                                         \
            RUN2("br_le", P##_br_le, a, b);                                         \
            RUN2("br_gt", P##_br_gt, a, b);                                         \
            RUN2("br_ge", P##_br_ge, a, b);                                         \
            RUN2("br_eq", P##_br_eq, a, b);                                         \
            RUN2("tern_lt", P##_tern_lt, a, b);                                     \
            RUN2("tern_ge", P##_tern_ge, a, b);                                     \
            RUN2("not_lt", P##_not_lt, a, b);                                       \
            RUN2("not_le", P##_not_le, a, b);                                       \
            RUN2("not_gt", P##_not_gt, a, b);                                       \
            RUN2("not_ge", P##_not_ge, a, b);                                       \
            RUN2("not_eq", P##_not_eq, a, b);                                       \
            RUNV2("unused_lt", P##_unused_lt, a, b);                                \
            RUNV2("unused_eq", P##_unused_eq, a, b);                                \
            RUN2("bar_br_lt", P##_bar_br_lt, a, b);                                 \
        }                                                                           \
        const T vals[4] = { (T)0.0, (T)-0.0, (T)1.5, (QNAN) };                      \
        for (int i = 0; i < 4; i += 1)                                              \
        {                                                                           \
            printf("%s_u[%d]\n", #P, i);                                            \
            RUN1("not", P##_not, vals[i]);                                          \
            RUN1("bool", P##_bool, vals[i]);                                        \
            RUN1("if_val", P##_if_val, vals[i]);                                    \
        }                                                                           \
    }                                                                               \
    while (0)

int main(void)
{
    volatile double z = 0.0;
    const float qf = (float)(z / z);
    const double qd = z / z;
    const long double ql = (long double)(z / z);

    TEST_TYPE(f, float, qf, __builtin_inff());
    TEST_TYPE(d, double, qd, __builtin_inf());
    TEST_TYPE(l, long double, ql, __builtin_infl());

    RUN0("const_nan_lt_f", const_nan_lt_f);
    RUN0("const_nan_lt_d", const_nan_lt_d);
    RUN0("const_nan_lt_l", const_nan_lt_l);
    RUN0("const_div_nan_lt_d", const_div_nan_lt_d);
    RUN0("const_finite_lt_d", const_finite_lt_d);
    RUN0("const_nan_eq_d", const_nan_eq_d);

    printf("body_off_in_file_on_val %d %d\n", body_off_in_file_on(1.0, 2.0), body_off_in_file_on(qd, 1.0));
    RUN2("after_body_off_still_on", after_body_off_still_on, qd, 1.0);
    printf("body_default_in_file_on_val %d %d\n", body_default_in_file_on(1.0, 2.0), body_default_in_file_on(qd, 1.0));
    RUN2("after_body_default_still_on", after_body_default_still_on, qd, 1.0);
    RUN2("nested_off_then_outer_on", nested_off_then_outer_on, qd, 1.0);
    RUN2("off_lt_f", off_lt_f, qf, 1.0f);
    RUN2("off_lt_d", off_lt_d, qd, 1.0);
    RUN2("off_lt_l", off_lt_l, ql, 1.0L);
    RUN2("body_on_lt_d", body_on_lt_d, qd, 1.0);
    RUN2("nested_on_in_file_off", nested_on_in_file_off, qd, 1.0);
    RUN2("pragma_op_on_lt_d", pragma_op_on_lt_d, qd, 1.0);
    RUN2("after_body_off_lt_d", after_body_off_lt_d, qd, 1.0);
    RUN2("call_inline_on_from_off", call_inline_on_from_off, qd, 1.0);
    RUN2("call_inline_on_nested_off_from_off", call_inline_on_nested_off_from_off, qd, 1.0);
    RUN2("call_inline_body_on_from_off", call_inline_body_on_from_off, qd, 1.0);
    RUN2("call_always_inline_on_from_off", call_always_inline_on_from_off, qd, 1.0);
    RUN2("re_on_lt_d", re_on_lt_d, qd, 1.0);
    RUN2("call_inline_off_from_on", call_inline_off_from_on, qd, 1.0);
    RUN2("call_always_inline_off_from_on", call_always_inline_off_from_on, qd, 1.0);
    RUN2("default_lt_d", default_lt_d, qd, 1.0);

    printf("fetest_nan %d\n", check_with_fetest(qd, 1.0));
    printf("fetest_ord %d\n", check_with_fetest(1.0, 2.0));
    return 0;
}
