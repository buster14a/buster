// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary arithmetic in floating static initializers (#5585): precedence, left associativity, parentheses, unary
// signs, casts and integer subexpressions at file scope and in static locals. float_init_main.c prints every value;
// The values suite compares them bit for bit with clang -ffp-contract=off.

#define FI_D_COUNT 33
#define FI_F_COUNT 18
#define FI_LD_COUNT 4
#define FI_REC_COUNT 3
#define FI_STATIC_D_COUNT 4
#define FI_STATIC_F_COUNT 4

double fi_d[FI_D_COUNT] = {
    1.0 + 2.0 * 3.0,
    (1.0 + 2.0) * 3.0,
    10.0 - 3.0 - 2.0,
    24.0 / 6.0 / 2.0,
    1.0 + 8.0 / 2.0 * 3.0 - 4.0,
    2.0 * (3.0 + 4.0 * (5.0 - 2.0)),
    -2.0 * -3.0 + 4.0,
    1 + 2 * 3.5,
    5 / 2 + 0.25,
    5 / 2.0 + 0.25,
    7 / 2,
    (int)7.9 / 2 + 0.75,
    1.0 + (2 + 3 * 4) / 2,
    -2.0 + -3.0 * -4.0,
    (unsigned)-1 + 0.5,
    -1u / 2u + 0.5,
    (1u - 2u) + 3u + 0.5,
    0.1 + 0.2 * 0.3,
    1.0 / (2.0 + 3.0),
    (1.0 + 2.0) * (3.0 + 4.0) / 2.0,
    1.0 / 2.0 / 4.0,
    -(unsigned)-1 + 0.5,
    -(unsigned char)300 + 0.5,
    (signed char)-129 + 0.5,
    1 + 2 * 3 + 4 * 5,
    1.0 + (int)(7 / 2) * 0.5,
    (double)1 / 3,
    (1 << 4) + 0.5,
    ((1u - 2u) % 5u) + 0.5,
    (sizeof(int) - 5) + 0.5,
    7 % 3 + 0.5,
    (unsigned)7 % 3 * 2 + 0.5,
};

float fi_f[FI_F_COUNT] = {
    1.0f + 2.0f * 3.0f,
    (1.0f + 2.0f) * 3.0f,
    10.0f - 3.0f - 2.0f,
    24.0f / 6.0f / 2.0f,
    1 + 2 * 3.5f,
    5 / 2 + 0.25f,
    5 / 2.0f + 0.25f,
    -(unsigned char)300 + 0.5f,
    (unsigned short)-1 / 2.0f,
    1.0f + 8.0f / 2.0f * 3.0f - 4.0f,
    2.0f * (3.0f + 4.0f * (5.0f - 2.0f)),
    0.1f + 0.2f * 0.3f,
    1.0f / (2.0f + 3.0f),
    (1.0f + 2.0f) * (3.0f + 4.0f) / 2.0f,
    -(unsigned)-1 + 0.5f,
    (signed char)-129 + 0.25f,
    (float)1 / 3.0f,
    ((1u - 2u) + 3u) + 0.5f,
};

long double fi_ld[FI_LD_COUNT] = {
    (long double)1 / 3,
    1 + 2 * 3,
    (long double)(1 + 2 * 3) / 4,
    (long double)2 / 3,
};

struct FiRec
{
    double d;
    float f;
};

struct FiRec fi_recs[FI_REC_COUNT] = {
    {1.0 + 2.0 * 3.0, 1.0f + 2.0f * 3.0f},
    {(1.0 + 2.0) * 3.0, (1.0f + 2.0f) * 3.0f},
    {5 / 2 + 0.25, 5 / 2.0f + 0.25f},
};

double fi_scalar_d = 1.0 + 8.0 / 2.0 * 3.0 - 4.0;
float fi_scalar_f = 2.0f * (3.0f + 4.0f * (5.0f - 2.0f));
long double fi_scalar_ld = (long double)5 / 2 + 0.25;

double fi_static_arr_d(int i)
{
    static double s[FI_STATIC_D_COUNT] = {
        1.0 + 2.0 * 3.0,
        (1.0 + 2.0) * 3.0,
        5 / 2 + 0.25,
        (1u - 2u) + 3u + 0.5,
    };
    return s[i];
}

float fi_static_arr_f(int i)
{
    static float s[FI_STATIC_F_COUNT] = {
        1.0f + 2.0f * 3.0f,
        (1.0f + 2.0f) * 3.0f,
        5 / 2 + 0.25f,
        0.1f + 0.2f * 0.3f,
    };
    return s[i];
}

double fi_static_scalar_d(int i)
{
    static double a = 1.0 + 2.0 * 3.0;
    static double b = (1.0 + 2.0) * 3.0;
    static double c = 5 / 2 + 0.25;
    static double d = (unsigned)-1 + 0.5;
    return i == 0 ? a : (i == 1 ? b : (i == 2 ? c : d));
}

float fi_static_scalar_f(int i)
{
    static float a = 1.0f + 2.0f * 3.0f;
    static float b = (1.0f + 2.0f) * 3.0f;
    static float c = 5 / 2.0f + 0.25f;
    static float d = (unsigned short)-1 / 2.0f;
    return i == 0 ? a : (i == 1 ? b : (i == 2 ? c : d));
}

long double fi_static_scalar_ld(void)
{
    static long double v = (long double)5 / 2 + 0.25;
    return v;
}

double fi_min_i64 = 1.0 + (long long)(-0x1p63);
