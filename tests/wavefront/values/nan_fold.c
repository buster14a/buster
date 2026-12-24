// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// NaNs in folded floating constants (#6266): an invalid operation gives the positive quiet NaN without a payload, where
// x86's instruction gives the negative one. A NaN operand is passed on with its sign, the first one of two, and a
// negation flips the sign. nan_fold_main.c prints every value's bytes; the values suite compares them with clang's.

// The invalid operations of a type, whose infinity is I and whose suffix is S.
#define INVALID(I, S)                                                                                                  \
    0.0##S / 0.0##S, -0.0##S / 0.0##S, 0.0##S / -0.0##S, (I) - (I), -(I) + (I), (I) + -(I), 0.0##S * (I), (I) * -0.0##S, \
        (I) / (I), -(I) / (I), -(0.0##S / 0.0##S), -((I) - (I)), - -(0.0##S / 0.0##S), +(0.0##S * (I))

// Every operator with a NaN of either sign on either side, and on both.
#define PASSED(N, I, S)                                                                                                \
    (N) + 1.0##S, 1.0##S + (N), (N) - 1.0##S, 1.0##S - (N), (N) * -2.0##S, -2.0##S * (N), (N) / -3.0##S, -3.0##S / (N), \
        -(N) + 1.0##S, 1.0##S + -(N), -(N) - 1.0##S, 1.0##S - -(N), -(N) * -2.0##S, -2.0##S * -(N), -(N) / -3.0##S,    \
        -3.0##S / -(N), (N) + -(N), -(N) + (N), (N) - (N), -(N) - (N), (N) * -(N), -(N) * (N), (N) / -(N), -(N) / (N), \
        (N) * 0.0##S, 0.0##S / -(N), (I) - (N), (I) * -(N), 1 ? -(N) : 0.0##S, 0 + (N), -(N) * 2

#define FINF (1e38f * 10.0f)
#define DINF (1e308 * 10.0)
#define LINF (1e4932L * 10.0L)
#define QINF (1e4932q * 10.0q)
#define FNAN (0.0f / 0.0f)
#define DNAN (0.0 / 0.0)
#define LNAN (0.0L / 0.0L)
#define QNAN (0.0q / 0.0q)

float nan_f[] = {
    INVALID(FINF, f),
    PASSED(FNAN, FINF, f),
    DNAN,
    -DNAN,
    LNAN,
    -LNAN,
    QNAN,
    -QNAN,
    (float)DNAN,
    (float)-(double)FNAN,
};

double nan_d[] = {
    INVALID(DINF, ),
    PASSED(DNAN, DINF, ),
    1e308 * 10 - 1e308 * 10,
    FNAN,
    -FNAN,
    LNAN,
    -LNAN,
    QNAN,
    -QNAN,
    FNAN + 1.0,
    1.0f - -DNAN,
    (double)(float)-DNAN,
};

long double nan_ld[] = {
    INVALID(LINF, L),
    PASSED(LNAN, LINF, L),
    FNAN,
    -FNAN,
    DNAN,
    -DNAN,
    QNAN,
    -QNAN,
    DNAN + 1.0L,
    1 - -FNAN * 1.0L,
    (long double)(float)-LNAN,
};

__float128 nan_q[] = {
    INVALID(QINF, q),
    PASSED(QNAN, QINF, q),
    FNAN,
    -FNAN,
    DNAN,
    -DNAN,
    LNAN,
    -LNAN,
    LNAN + 1.0q,
    1.0q - -FNAN,
    (__float128)(double)-QNAN,
};

_Complex float nan_cf[] = { (1.0if - 1.0if) / 0.0f, (0.0f + 1.0if) * FINF, (2.0f + 3.0if) * -FNAN };
_Complex double nan_cd[] = { (1.0i - 1.0i) / 0.0, (0.0 + 1.0i) * DINF, (2.0 + 3.0i) * -DNAN, (DINF + 1.0i) - DINF,
    0.0 / (0.0 + 0.0i), (DINF + 1.0i) * (0.0 + 1.0i), (DNAN + 1.0i) * (1.0 + 1.0i), (-DNAN + 1.0i) * (1.0 + 1.0i),
    (1.0 + 1.0i) * (-DNAN + 1.0i), (-DNAN + 1.0i) / (1.0 + 1.0i), (1.0 + 1.0i) / (-DNAN + 1.0i), 1.0 / (-DNAN + 1.0i) };
_Complex long double nan_cl[] = { (1.0iL - 1.0iL) / 0.0L, (0.0L + 1.0iL) * LINF, (2.0L + 3.0iL) * -LNAN };

int nan_i[] = {
    __builtin_signbit(DNAN),
    __builtin_signbit(-DNAN),
    __builtin_signbit(DINF - DINF),
    DNAN == DNAN,
    DNAN != DNAN,
    DNAN < 1.0,
    !DNAN,
    DNAN ? 3 : 4,
    DNAN && 1,
};

const unsigned nan_counts[] = {
    sizeof(nan_f) / sizeof(nan_f[0]),
    sizeof(nan_d) / sizeof(nan_d[0]),
    sizeof(nan_ld) / sizeof(nan_ld[0]),
    sizeof(nan_q) / sizeof(nan_q[0]),
    sizeof(nan_cf) / sizeof(nan_cf[0]),
    sizeof(nan_cd) / sizeof(nan_cd[0]),
    sizeof(nan_cl) / sizeof(nan_cl[0]),
    sizeof(nan_i) / sizeof(nan_i[0]),
};

double nan_static(int i)
{
    static double a = 0.0 / 0.0;
    static double b = -(0.0 / 0.0);
    static const float c = 0.0f / 0.0f;
    return i == 0 ? a : (i == 1 ? b : c);
}
