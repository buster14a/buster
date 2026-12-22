// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

#define VA_INT_BANDS 58
#define VA_FLT_BANDS 40

void va_c8(const signed char*, const signed char*, const signed char*, const signed char*, signed char*);
void va_uc8(const unsigned char*, const unsigned char*, const unsigned char*, const unsigned char*, unsigned char*);
void va_s8(const short*, const short*, const short*, const short*, short*);
void va_us8(const unsigned short*, const unsigned short*, const unsigned short*, const unsigned short*, unsigned short*);
void va_i8(const int*, const int*, const int*, const int*, int*);
void va_u8(const unsigned*, const unsigned*, const unsigned*, const unsigned*, unsigned*);
void va_l8(const long long*, const long long*, const long long*, const long long*, long long*);
void va_ul8(const unsigned long long*, const unsigned long long*, const unsigned long long*, const unsigned long long*, unsigned long long*);
void va_c16(const signed char*, const signed char*, const signed char*, const signed char*, signed char*);
void va_uc16(const unsigned char*, const unsigned char*, const unsigned char*, const unsigned char*, unsigned char*);
void va_s16(const short*, const short*, const short*, const short*, short*);
void va_us16(const unsigned short*, const unsigned short*, const unsigned short*, const unsigned short*, unsigned short*);
void va_i16(const int*, const int*, const int*, const int*, int*);
void va_u16(const unsigned*, const unsigned*, const unsigned*, const unsigned*, unsigned*);
void va_l16(const long long*, const long long*, const long long*, const long long*, long long*);
void va_ul16(const unsigned long long*, const unsigned long long*, const unsigned long long*, const unsigned long long*, unsigned long long*);
void va_c32(const signed char*, const signed char*, const signed char*, const signed char*, signed char*);
void va_uc32(const unsigned char*, const unsigned char*, const unsigned char*, const unsigned char*, unsigned char*);
void va_s32(const short*, const short*, const short*, const short*, short*);
void va_us32(const unsigned short*, const unsigned short*, const unsigned short*, const unsigned short*, unsigned short*);
void va_i32(const int*, const int*, const int*, const int*, int*);
void va_u32(const unsigned*, const unsigned*, const unsigned*, const unsigned*, unsigned*);
void va_l32(const long long*, const long long*, const long long*, const long long*, long long*);
void va_ul32(const unsigned long long*, const unsigned long long*, const unsigned long long*, const unsigned long long*, unsigned long long*);
void va_c64(const signed char*, const signed char*, const signed char*, const signed char*, signed char*);
void va_uc64(const unsigned char*, const unsigned char*, const unsigned char*, const unsigned char*, unsigned char*);
void va_s64(const short*, const short*, const short*, const short*, short*);
void va_us64(const unsigned short*, const unsigned short*, const unsigned short*, const unsigned short*, unsigned short*);
void va_i64(const int*, const int*, const int*, const int*, int*);
void va_u64(const unsigned*, const unsigned*, const unsigned*, const unsigned*, unsigned*);
void va_l64(const long long*, const long long*, const long long*, const long long*, long long*);
void va_ul64(const unsigned long long*, const unsigned long long*, const unsigned long long*, const unsigned long long*, unsigned long long*);
void va_f4_ops(const float*, const float*, float*);
void va_f8_ops(const float*, const float*, float*);
void va_d8_ops(const double*, const double*, double*);
void va_f16_ops(const float*, const float*, float*);
void va_d16_ops(const double*, const double*, double*);
void va_f32_ops(const float*, const float*, float*);
void va_d32_ops(const double*, const double*, double*);
void va_f64_ops(const float*, const float*, float*);
void va_d64_ops(const double*, const double*, double*);
void va_f4_neg(const float*, float*);
void va_f8_neg(const float*, float*);
void va_d8_neg(const double*, double*);
void va_f16_neg(const float*, float*);
void va_d16_neg(const double*, double*);
void va_f8_cmp(const float*, const float*, float*);
void va_d8_cmp(const double*, const double*, double*);
void va_f16_cmp(const float*, const float*, float*);
void va_d16_cmp(const double*, const double*, double*);
void va_ucmp_compose(const unsigned*, const unsigned*, unsigned*);
void va_ucmp_shift(const unsigned*, const unsigned*, unsigned*);
int va_cmp_type_check(const unsigned*, const unsigned*, const float*, const float*);


#define RUN_INT(NAME, T, N, CAST, FMT) \
do { \
    T a[N], b[N], shv[N], lsh[N]; \
    T o[VA_INT_BANDS * (N)]; \
    for (int i = 0; i < (N); i++) \
    { \
        a[i] = (T)((i % 2 ? -1 : 1) * ((i % 5) + 1)); \
        b[i] = (T)((i % 4) + 1); \
        shv[i] = (T)((i % 3) + 1); \
        lsh[i] = (T)((i % 5) + 1); \
    } \
    NAME(a, b, shv, lsh, o); \
    printf("%s", #NAME); \
    for (int k = 0; k < VA_INT_BANDS; k++) \
    { \
        for (int i = 0; i < (N); i++) \
        { \
            printf(" " FMT, (CAST)o[(k * (N)) + i]); \
        } \
    } \
    printf("\n"); \
} while (0)

#define RUN_FLT(NAME, T, N) \
do { \
    T a[N], b[N]; \
    T o[VA_FLT_BANDS * (N)]; \
    for (int i = 0; i < (N); i++) \
    { \
        a[i] = (T)((i % 2 ? -1 : 1) * ((i % 5) + 2) * 0.375); \
        b[i] = (T)(((i % 4) + 1) * 0.5); \
    } \
    NAME(a, b, o); \
    printf("%s", #NAME); \
    for (int k = 0; k < VA_FLT_BANDS; k++) \
    { \
        for (int i = 0; i < (N); i++) \
        { \
            printf(" %a", (double)o[(k * (N)) + i]); \
        } \
    } \
    printf("\n"); \
} while (0)


int main(void)
{
    RUN_INT(va_c8, signed char, 8, long long, "%lld");
    RUN_INT(va_uc8, unsigned char, 8, unsigned long long, "%llu");
    RUN_INT(va_s8, short, 4, long long, "%lld");
    RUN_INT(va_us8, unsigned short, 4, unsigned long long, "%llu");
    RUN_INT(va_i8, int, 2, long long, "%lld");
    RUN_INT(va_u8, unsigned, 2, unsigned long long, "%llu");
    RUN_INT(va_l8, long long, 1, long long, "%lld");
    RUN_INT(va_ul8, unsigned long long, 1, unsigned long long, "%llu");
    RUN_INT(va_c16, signed char, 16, long long, "%lld");
    RUN_INT(va_uc16, unsigned char, 16, unsigned long long, "%llu");
    RUN_INT(va_s16, short, 8, long long, "%lld");
    RUN_INT(va_us16, unsigned short, 8, unsigned long long, "%llu");
    RUN_INT(va_i16, int, 4, long long, "%lld");
    RUN_INT(va_u16, unsigned, 4, unsigned long long, "%llu");
    RUN_INT(va_l16, long long, 2, long long, "%lld");
    RUN_INT(va_ul16, unsigned long long, 2, unsigned long long, "%llu");
    RUN_INT(va_c32, signed char, 32, long long, "%lld");
    RUN_INT(va_uc32, unsigned char, 32, unsigned long long, "%llu");
    RUN_INT(va_s32, short, 16, long long, "%lld");
    RUN_INT(va_us32, unsigned short, 16, unsigned long long, "%llu");
    RUN_INT(va_i32, int, 8, long long, "%lld");
    RUN_INT(va_u32, unsigned, 8, unsigned long long, "%llu");
    RUN_INT(va_l32, long long, 4, long long, "%lld");
    RUN_INT(va_ul32, unsigned long long, 4, unsigned long long, "%llu");
    RUN_INT(va_c64, signed char, 64, long long, "%lld");
    RUN_INT(va_uc64, unsigned char, 64, unsigned long long, "%llu");
    RUN_INT(va_s64, short, 32, long long, "%lld");
    RUN_INT(va_us64, unsigned short, 32, unsigned long long, "%llu");
    RUN_INT(va_i64, int, 16, long long, "%lld");
    RUN_INT(va_u64, unsigned, 16, unsigned long long, "%llu");
    RUN_INT(va_l64, long long, 8, long long, "%lld");
    RUN_INT(va_ul64, unsigned long long, 8, unsigned long long, "%llu");
    RUN_FLT(va_f4_ops, float, 1);
    RUN_FLT(va_f8_ops, float, 2);
    RUN_FLT(va_d8_ops, double, 1);
    RUN_FLT(va_f16_ops, float, 4);
    RUN_FLT(va_d16_ops, double, 2);
    RUN_FLT(va_f32_ops, float, 8);
    RUN_FLT(va_d32_ops, double, 4);
    RUN_FLT(va_f64_ops, float, 16);
    RUN_FLT(va_d64_ops, double, 8);
    const float fneg_in[4] = { 0.0f, -0.0f, 1.5f, -2.25f };
    float fneg_out[4] = { 0 };
    va_f16_neg(fneg_in, fneg_out);
    printf("f4neg");
    for (int i = 0; i < 4; i++) printf(" %a", (double)fneg_out[i]);
    printf("\n");
    const double dneg_in[2] = { 0.0, -0.0 };
    double dneg_out[2] = { 0 };
    va_d16_neg(dneg_in, dneg_out);
    printf("d2neg");
    for (int i = 0; i < 2; i++) printf(" %a", dneg_out[i]);
    printf("\n");
    const float f2neg_in[2] = { -0.0f, -3.0f };
    float f2neg_out[2] = { 0 };
    va_f8_neg(f2neg_in, f2neg_out);
    printf("f2neg %a %a\n", (double)f2neg_out[0], (double)f2neg_out[1]);
    const double d1neg_in[1] = { -0.0 };
    double d1neg_out[1] = { 0 };
    va_d8_neg(d1neg_in, d1neg_out);
    printf("d1neg %a\n", d1neg_out[0]);
    const float f1neg_in[1] = { -0.0f };
    float f1neg_out[1] = { 0 };
    va_f4_neg(f1neg_in, f1neg_out);
    printf("f1neg %a\n", (double)f1neg_out[0]);
    const float fs_a[4] = { __builtin_inff(), 1.0f, __builtin_nanf(""), -0.0f };
    const float fs_b[4] = { __builtin_inff(), __builtin_nanf(""), 1.0f, 0.0f };
    float fs_out[24] = { 0 };
    va_f16_cmp(fs_a, fs_b, fs_out);
    printf("f4special");
    for (int i = 0; i < 24; i++) printf(" %g", (double)fs_out[i]);
    printf("\n");
    const double ds_a[2] = { __builtin_inf(), -0.0 };
    const double ds_b[2] = { __builtin_inf(), 0.0 };
    double ds_out[12] = { 0 };
    va_d16_cmp(ds_a, ds_b, ds_out);
    printf("d2special");
    for (int i = 0; i < 12; i++) printf(" %g", ds_out[i]);
    printf("\n");
    const float f2s_a[2] = { __builtin_nanf(""), 1.0f };
    const float f2s_b[2] = { 1.0f, __builtin_nanf("") };
    float f2s_out[12] = { 0 };
    va_f8_cmp(f2s_a, f2s_b, f2s_out);
    printf("f2special");
    for (int i = 0; i < 12; i++) printf(" %g", (double)f2s_out[i]);
    printf("\n");
    const double d1s_a[1] = { __builtin_nan("") };
    const double d1s_b[1] = { __builtin_nan("") };
    double d1s_out[6] = { 0 };
    va_d8_cmp(d1s_a, d1s_b, d1s_out);
    printf("d1special");
    for (int i = 0; i < 6; i++) printf(" %g", d1s_out[i]);
    printf("\n");
    const unsigned ua[4] = { 0u, 1u, 2u, 0xffffffffu };
    const unsigned ub[4] = { 1u, 1u, 3u, 0u };
    unsigned uo[4] = { 0 };
    va_ucmp_compose(ua, ub, uo);
    printf("ucmp_compose %u %u %u %u\n", uo[0], uo[1], uo[2], uo[3]);
    va_ucmp_shift(ua, ub, uo);
    printf("ucmp_shift %u %u %u %u\n", uo[0], uo[1], uo[2], uo[3]);
    const float fa[4] = { -1.0f, 0.0f, 2.0f, -3.0f };
    const float fb[4] = { 0.0f, 0.0f, 1.0f, -2.0f };
    printf("cmp_type %d\n", va_cmp_type_check(ua, ub, fa, fb));
    return 0;
}
