// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of ternary_wide.c's functions; the values suite builds this with clang.
#include <stdio.h>

typedef __int128 S;
typedef unsigned __int128 U;

struct Fields
{
    int narrow : 5;
    unsigned full : 32;
    unsigned long wide : 40;
};

double wide_sink(int tag, double value, int last)
{
    printf("  sink %d %a %d\n", tag, value, last);
    return value / tag;
}

// The arms' values: 128-bit, floating and small whole ones. An unsigned __int128 result near 2^128 is past FLT_MAX, which
// C17 6.3.1.4p2 leaves undefined for float, so the pairs with that type have arms of 0 or more: high_values has bit 127
// set, and low_values can be doubled as a float. The SIGN functions, which convert to no floating type, take negative arms.
static const S wide_values[] = { 0, 9, -1, ((S)5 << 70) + 3, -((S)7 << 90) };
static const U high_values[] = { 0, 9, ((U)1 << 127) + 5, ((U)5 << 70) + 3, (U)3 << 126 };
static const U low_values[] = { 0, 9, ((U)1 << 125) + 5, ((U)5 << 70) + 3, (U)7 << 90 };
static const double real_values[] = { 2.5, 0, -3.25, 4e18, 2.5 };
static const int whole_values[] = { 0, 1, -7, 100, 3 };
static const int count_values[] = { 0, 1, 7, 100, 3 };

#define PAIR(NAME, A, B, VA, VB) \
    double NAME##_value(int c, A a, B b); \
    float NAME##_float(int c, A a, B b); \
    double NAME##_operand(int c, A a, B b, double x); \
    double NAME##_argument(int c, A a, B b); \
    int NAME##_test(int c, A a, B b); \
    int NAME##_type(int c, A a, B b); \
    double NAME##_memory(int c, const A* a, const B* b, double* out); \
    static void run_##NAME(void) \
    { \
        A as[7] = { 0 }; \
        B bs[7] = { 0 }; \
        for (int i = 0; i < 5; i += 1) \
        { \
            as[i] = (A)VA[i]; \
            bs[i] = (B)VB[i]; \
        } \
        for (int i = 0; i < 5; i += 1) \
        { \
            for (int j = 0; j < 5; j += 1) \
            { \
                for (int c = 0; c < 2; c += 1) \
                { \
                    double out[2] = { 1.5, 2.5 }; \
                    printf(#NAME " %d %d %d: %a %a", i, j, c, NAME##_value(c, as[i], bs[j]), (double)NAME##_float(c, as[i], bs[j])); \
                    printf(" %a %d %d", NAME##_operand(c, as[i], bs[j], 0.75), NAME##_test(c, as[i], bs[j]), NAME##_type(c, as[i], bs[j])); \
                    printf(" %a", NAME##_memory(c, as + i, bs + j, out)); \
                    printf(" %a %a\n", out[0], out[1]); \
                    printf(" %a\n", NAME##_argument(c, as[i], bs[j])); \
                } \
            } \
        } \
    }
#define PAIRS(NAME, A, B, VA, VB) PAIR(NAME, A, B, VA, VB) PAIR(NAME##_r, B, A, VB, VA)

PAIRS(s_float, S, float, wide_values, real_values)
PAIRS(s_double, S, double, wide_values, real_values)
PAIRS(s_ldouble, S, long double, wide_values, real_values)
PAIRS(u_float, U, float, low_values, real_values)
PAIRS(u_double, U, double, high_values, real_values)
PAIRS(u_ldouble, U, long double, high_values, real_values)
PAIRS(s_u, S, U, low_values, high_values)
PAIRS(s_int, S, int, wide_values, whole_values)
PAIRS(u_int, U, int, high_values, count_values)
PAIRS(s_ulong, S, unsigned long, wide_values, whole_values)
PAIRS(u_ulong, U, unsigned long, high_values, whole_values)
PAIRS(s_bool, S, _Bool, wide_values, whole_values)
PAIRS(u_schar, U, signed char, high_values, count_values)

#define SIGN(NAME, A, B) \
    unsigned long NAME##_shift(int c, A a, B b); \
    unsigned long NAME##_divide(int c, A a, B b); \
    unsigned long NAME##_rest(int c, A a, B b); \
    int NAME##_less(int c, A a, B b); \
    static void run_##NAME(void) \
    { \
        for (unsigned i = 0; i < 25; i += 1) \
        { \
            for (int c = 0; c < 2; c += 1) \
            { \
                const A a = (A)wide_values[i / 5]; \
                const B b = (B)wide_values[i % 5]; \
                printf(#NAME " %u %d: %lx %lx %lx %d\n", i, c, NAME##_shift(c, a, b), NAME##_divide(c, a, b), NAME##_rest(c, a, b), NAME##_less(c, a, b)); \
            } \
        } \
    }

SIGN(sign_su, S, U)
SIGN(sign_us, U, S)
SIGN(sign_ui, U, int)
SIGN(sign_iu, int, U)
SIGN(sign_ss, S, S)
SIGN(sign_sl, S, unsigned long)

unsigned long field_arms(int c, struct Fields* f, U u, S s);
double elvis_double(double d, S s);
double elvis_float(float f, U u);
unsigned long elvis_int(int i, U u);
double constants(int c, S s, U u);
double nested(int c, int e, S s, U u, double d, float f);
double waiting(int c, long a, long b, double d, S s, U u);
long waiting_whole(int c, long a, long b, double d, S s);
double loop(int n, S s, double d);
int void_arms(int c, long double x, S w, long double* y);

int main(void)
{
    run_s_float();
    run_s_float_r();
    run_s_double();
    run_s_double_r();
    run_s_ldouble();
    run_s_ldouble_r();
    run_u_float();
    run_u_float_r();
    run_u_double();
    run_u_double_r();
    run_u_ldouble();
    run_u_ldouble_r();
    run_s_u();
    run_s_u_r();
    run_s_int();
    run_s_int_r();
    run_u_int();
    run_u_int_r();
    run_s_ulong();
    run_s_ulong_r();
    run_u_ulong();
    run_u_ulong_r();
    run_s_bool();
    run_s_bool_r();
    run_u_schar();
    run_u_schar_r();
    run_sign_su();
    run_sign_us();
    run_sign_ui();
    run_sign_iu();
    run_sign_ss();
    run_sign_sl();
    const S s = -((S)3 << 80) - 11;
    const U u = ((U)3 << 125) + 5;
    struct Fields f = { -3, 0x80000001u, 0x8123456789 };
    for (int c = 0; c < 2; c += 1)
    {
        printf("fields %lx %lx\n", field_arms(c, &f, u, s), field_arms(c, &f, (U)s, (S)u));
        printf("elvis %a %a %lx\n", elvis_double(c * 1.5, s), elvis_float((float)c, u), elvis_int(-c, u));
        printf("constants %a\n", constants(c, s, u));
        printf("nested %a %a\n", nested(c, 0, s, u, 1.25, 7.5f), nested(c, 1, s, u, 1.25, 7.5f));
        printf("waiting %a %ld\n", waiting(c, 12, 34, 6.5, 77, 88), waiting_whole(c, 12, 34, 6.5, 77));
        printf("loop %a\n", loop(6 + c, s, 0.125));
        long double y = 0;
        const int steps = void_arms(c, 1.5L, 3, &y);
        printf("void %d %Lg\n", steps, y);
    }
    return 0;
}
