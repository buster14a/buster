// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Relational floating-point comparisons with NaN under #pragma STDC FENV_ACCESS ON (#6796):
// <, <=, > and >= raise FE_INVALID (comiss/comisd/fcomip), while ==, !=, truth conversions and
// FENV_ACCESS OFF stay quiet (ucomiss/ucomisd/fucomip). Covers float, double, long double,
// branches, ?:, !, unused comparisons, barrier separation, folded constants and body/inline pragmas.

#include <fenv.h>

#pragma STDC FENV_ACCESS ON

#define DEFINE_OPS(P, T)                                                   \
    int P##_lt(T a, T b) { return a < b; }                                 \
    int P##_le(T a, T b) { return a <= b; }                                \
    int P##_gt(T a, T b) { return a > b; }                                 \
    int P##_ge(T a, T b) { return a >= b; }                                \
    int P##_eq(T a, T b) { return a == b; }                                \
    int P##_ne(T a, T b) { return a != b; }                                \
    int P##_not(T a) { return !a; }                                        \
    int P##_bool(T a) { return (_Bool)a; }                                 \
    int P##_if_val(T a) { return a ? 11 : 22; }                            \
    int P##_br_lt(T a, T b) { if (a < b) { return 10; } return 20; }       \
    int P##_br_le(T a, T b) { if (a <= b) { return 10; } return 20; }      \
    int P##_br_gt(T a, T b) { if (a > b) { return 10; } return 20; }       \
    int P##_br_ge(T a, T b) { if (a >= b) { return 10; } return 20; }      \
    int P##_br_eq(T a, T b) { if (a == b) { return 10; } return 20; }      \
    int P##_tern_lt(T a, T b) { return (a < b) ? 3 : 4; }                  \
    int P##_tern_ge(T a, T b) { return (a >= b) ? 3 : 4; }                 \
    int P##_not_lt(T a, T b) { return !(a < b); }                          \
    int P##_not_le(T a, T b) { return !(a <= b); }                         \
    int P##_not_gt(T a, T b) { return !(a > b); }                          \
    int P##_not_ge(T a, T b) { return !(a >= b); }                         \
    int P##_not_eq(T a, T b) { return !(a == b); }                         \
    void P##_unused_lt(T a, T b) { (void)(a < b); }                        \
    void P##_unused_eq(T a, T b) { (void)(a == b); }                       \
    int P##_bar_br_lt(T a, T b)                                            \
    {                                                                      \
        const int c = (a < b);                                             \
        const int f = fetestexcept(FE_INVALID) != 0;                       \
        if (c)                                                             \
        {                                                                  \
            return 100 + f;                                                \
        }                                                                  \
        return 200 + f;                                                    \
    }

DEFINE_OPS(f, float)
DEFINE_OPS(d, double)
DEFINE_OPS(l, long double)

int const_nan_lt_f(void) { return __builtin_nanf("") < 1.0f; }
int const_nan_lt_d(void) { return (double)__builtin_nanf("") < 1.0; }
int const_nan_lt_l(void) { return (long double)__builtin_nanf("") < 1.0L; }
int const_div_nan_lt_d(void) { return (0.0 / 0.0) < 1.0; }
int const_finite_lt_d(void) { return 1.0 < 2.0; }
int const_nan_eq_d(void) { return (double)__builtin_nanf("") == 1.0; }

static inline int inline_on_lt(double a, double b)
{
    return a < b;
}

#pragma STDC FENV_ACCESS OFF

int off_lt_f(float a, float b) { return a < b; }
int off_lt_d(double a, double b) { return a < b; }
int off_lt_l(long double a, long double b) { return a < b; }

int body_on_lt_d(double a, double b)
{
#pragma STDC FENV_ACCESS ON
    return a < b;
}

int pragma_op_on_lt_d(double a, double b)
{
    _Pragma("STDC FENV_ACCESS ON")
    return a < b;
}

int after_body_off_lt_d(double a, double b)
{
    return a < b;
}

int call_inline_on_from_off(double a, double b)
{
    return inline_on_lt(a, b);
}

int check_with_fetest(double a, double b)
{
#pragma STDC FENV_ACCESS ON
    feclearexcept(FE_ALL_EXCEPT);
    const int c = a < b;
    return (fetestexcept(FE_INVALID) != 0 ? 2 : 0) | c;
}
