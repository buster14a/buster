// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for long_double_conv.c (#5575).

#include <fenv.h>
#include <float.h>
#include <stdint.h>
#include <stdio.h>

typedef __int128 LdcS128;
typedef unsigned __int128 LdcU128;

long double ldc_s64(long long x);
long double ldc_u64(unsigned long long x);
long double ldc_s32(int x);
long double ldc_u32(unsigned int x);
long double ldc_s16(short x);
long double ldc_u16(unsigned short x);
long double ldc_s8(signed char x);
long double ldc_u8(unsigned char x);
long double ldc_f(float x);
long double ldc_d(double x);
long double ldc_s128(LdcS128 x);
long double ldc_u128(LdcU128 x);

long long ldc_to_s64(long double x);
unsigned long long ldc_to_u64(long double x);
int ldc_to_s32(long double x);
unsigned int ldc_to_u32(long double x);
short ldc_to_s16(long double x);
unsigned short ldc_to_u16(long double x);
signed char ldc_to_s8(long double x);
unsigned char ldc_to_u8(long double x);
double ldc_to_d(long double x);
float ldc_to_f(long double x);
LdcS128 ldc_to_s128(long double x);
LdcU128 ldc_to_u128(long double x);
long long ldc_nested_s128(LdcS128 x);
long long ldc_nested_u128(LdcU128 x);
long long ldc_nested_s128_direct(LdcS128 x);

int ldc_to_b(long double x);
int ldc_to_b_assign(long double x);
int ldc_lnot(long double x);
int ldc_truth(long double x);
int ldc_if(long double x);
int ldc_and(long double x);
int ldc_or(long double x);
int ldc_while(long double x);

long double ldc_assign_u64(unsigned long long x);
unsigned long long ldc_ret_u64(long double x);
long double ldc_compound(unsigned long long x);
int ldc_cmp_u64(long double x, unsigned long long y);
long double ldc_cond_arm(int c, unsigned long long x, long double y);
long double ldc_arg_ld(unsigned long long x);
unsigned long long ldc_arg_u64(long double x);

long double ldc_bf_u(void);
long double ldc_bf_s(void);
long double ldc_bf_u32(void);
long double ldc_bf_s32(void);
long double ldc_bf_u8(void);
long double ldc_bf_s8(void);
void ldc_store_bits(long double u, long double s, long double u32, long double s32);
unsigned long long ldc_bits_u(void);
long long ldc_bits_s(void);
unsigned int ldc_bits_u32(void);
int ldc_bits_s32(void);
int ldc_ce_bool_half(void);
int ldc_ce_bool_neg_half(void);
int ldc_ce_bool_zero(void);
int ldc_ce_bool_tiny(void);
long long ldc_ce_s64(void);
unsigned long long ldc_ce_u64_exact(void);
unsigned long long ldc_ce_u64_max(void);
int ldc_ce_array_size(void);
int ldc_ce_case(int x);
int ldc_ce_case_u64(unsigned long long x);
void ldc_bf_compound(int which, unsigned long long out[6]);
void ldc_bf_init(int which, unsigned long long out[6]);
int ldc_bf_bool_compound(void);
void ldc_i128_compound(int which, LdcS128* s_out, LdcU128* u_out);
void ldc_i128_compound_fp(int which, LdcS128* s_out, LdcU128* u_out);
unsigned long long ldc_fenv_d_to_u64(double x);
unsigned long long ldc_fenv_f_to_u64(float x);
unsigned long long ldc_fenv_ld_to_u64(long double x);
long double ldc_fenv_u64_to_ld(unsigned long long x);

int main(void)
{
    static const long long s64s[] = {
        0LL, 1LL, -1LL, 2LL, INT64_MAX, INT64_MIN, 9007199254740993LL, -9007199254740993LL,
        1000000000000000000LL, -1000000000000000000LL, 0x123456789abcdefLL,
    };
    static const unsigned long long u64s[] = {
        0ULL, 1ULL, 2ULL, UINT64_MAX, 9007199254740993ULL, 0x8000000000000000ULL,
        0x8000000000000001ULL, 0x7fffffffffffffffULL, 1000000000000000000ULL, 1000000000000000001ULL,
        0xfedcba9876543210ULL,
    };
    static const int s32s[] = { 0, 1, -1, INT32_MAX, INT32_MIN, 0x7fffff, -0x7fffff };
    static const unsigned int u32s[] = { 0u, 1u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 0x80000001u };
    static const long double s8_in[] = { -128.9L, -127.9L, -1.9L, -0.9L, 0.0L, 0.9L, 1.9L, 127.9L };
    static const long double u8_in[] = { 0.0L, 0.9L, 1.9L, 127.9L, 255.9L };
    static const long double s16_in[] = { -32768.9L, -12345.6L, -1.9L, 0.0L, 32767.9L };
    static const long double u16_in[] = { 0.0L, 54321.9L, 65535.9L };
    static const long double s32_in[] = { -2147483648.9L, -1000000.9L, -1.9L, 0.0L, 2147483647.9L };
    static const long double u32_in[] = { 0.0L, 4000000000.9L, 4294967295.9L };
    static const long double s64_in[] = {
        -0x1p63L, -9007199254740993.0L, -1.9L, 0.0L, 9007199254740993.0L, 0x1p63L - 1.0L,
    };
    static const long double u64_in[] = {
        0.0L, 1.9L, 9007199254740993.0L, 0x1p63L - 1.0L, 0x1p63L, 0x1p63L + 1.0L, 0x1p64L - 2.0L,
        0x1p64L - 1.0L,
    };
    static const long double truths[] = {
        0.0L, -0.0L, 1.0L, -1.0L, 1e-4000L, -1e-4000L, 0x1p-16445L, LDBL_MIN, LDBL_MAX, 0.0L / 0.0L,
    };
    static const float fs[] = { 0.1f, -2.5f, 3.40282347e+38f, 1e-45f, 0.0f };
    static const double ds[] = { 0.1, -1.0 / 3.0, DBL_MAX, 5e-324, 0.0 };
    static const long double ld2d_in[] = {
        1.0L + 0x1p-53L, 1.0L + 0x1p-53L + 0x1p-105L, 1.0L + 0x1p-60L, 0x1p-1074L, 0x1p-1075L,
        0x1.8p-1074L, -0x1p-1074L, 0x1.fffffffffffff8p+0L,
    };
    static const long double ld2f_in[] = {
        1.0L + 0x1p-24L, 1.0L + 0x1p-24L + 0x1p-60L, 1.0L + 0x1p-25L, 0x1p-149L, 0x1p-150L,
        0x1.8p-149L, -0x1p-149L, 0x1.fffffep+0L,
    };

    for (unsigned i = 0; i < sizeof(s64s) / sizeof(s64s[0]); i += 1)
    {
        long double v = ldc_s64(s64s[i]);
        printf("s64 %u %La %lld %d\n", i, v, ldc_to_s64(v), ldc_to_s64(v) == s64s[i]);
    }
    for (unsigned i = 0; i < sizeof(u64s) / sizeof(u64s[0]); i += 1)
    {
        long double v = ldc_u64(u64s[i]);
        printf("u64 %u %La %llu %d\n", i, v, ldc_to_u64(v), ldc_to_u64(v) == u64s[i]);
    }
    for (unsigned i = 0; i < sizeof(s32s) / sizeof(s32s[0]); i += 1)
    {
        long double v = ldc_s32(s32s[i]);
        printf("s32 %u %La %d %d\n", i, v, ldc_to_s32(v), ldc_to_s32(v) == s32s[i]);
    }
    for (unsigned i = 0; i < sizeof(u32s) / sizeof(u32s[0]); i += 1)
    {
        long double v = ldc_u32(u32s[i]);
        printf("u32 %u %La %u %d\n", i, v, ldc_to_u32(v), ldc_to_u32(v) == u32s[i]);
    }
    printf("narrow %d %d %d %d\n", ldc_to_s16(ldc_s16(-12345)) == -12345,
           ldc_to_u16(ldc_u16(54321)) == 54321, ldc_to_s8(ldc_s8(-100)) == -100,
           ldc_to_u8(ldc_u8(250)) == 250);
    for (unsigned i = 0; i < sizeof(s8_in) / sizeof(s8_in[0]); i += 1)
    {
        printf("s8 %u %d\n", i, (int)ldc_to_s8(s8_in[i]));
    }
    for (unsigned i = 0; i < sizeof(u8_in) / sizeof(u8_in[0]); i += 1)
    {
        printf("u8 %u %u\n", i, (unsigned)ldc_to_u8(u8_in[i]));
    }
    for (unsigned i = 0; i < sizeof(s16_in) / sizeof(s16_in[0]); i += 1)
    {
        printf("s16 %u %d\n", i, (int)ldc_to_s16(s16_in[i]));
    }
    for (unsigned i = 0; i < sizeof(u16_in) / sizeof(u16_in[0]); i += 1)
    {
        printf("u16 %u %u\n", i, (unsigned)ldc_to_u16(u16_in[i]));
    }
    for (unsigned i = 0; i < sizeof(s32_in) / sizeof(s32_in[0]); i += 1)
    {
        printf("s32v %u %d\n", i, ldc_to_s32(s32_in[i]));
    }
    for (unsigned i = 0; i < sizeof(u32_in) / sizeof(u32_in[0]); i += 1)
    {
        printf("u32v %u %u\n", i, ldc_to_u32(u32_in[i]));
    }
    for (unsigned i = 0; i < sizeof(s64_in) / sizeof(s64_in[0]); i += 1)
    {
        printf("s64v %u %lld\n", i, ldc_to_s64(s64_in[i]));
    }
    for (unsigned i = 0; i < sizeof(u64_in) / sizeof(u64_in[0]); i += 1)
    {
        printf("u64v %u %llu\n", i, ldc_to_u64(u64_in[i]));
    }
    for (unsigned i = 0; i < sizeof(truths) / sizeof(truths[0]); i += 1)
    {
        long double x = truths[i];
        printf("truth %u %d %d %d %d %d %d %d %d\n", i, ldc_to_b(x), ldc_to_b_assign(x),
               ldc_lnot(x), ldc_truth(x), ldc_if(x), ldc_and(x), ldc_or(x), ldc_while(x));
    }
    for (unsigned i = 0; i < sizeof(fs) / sizeof(fs[0]); i += 1)
    {
        long double v = ldc_f(fs[i]);
        printf("f %u %La %a\n", i, v, (double)ldc_to_f(v));
    }
    for (unsigned i = 0; i < sizeof(ds) / sizeof(ds[0]); i += 1)
    {
        long double v = ldc_d(ds[i]);
        printf("d %u %La %a\n", i, v, ldc_to_d(v));
    }
    for (unsigned i = 0; i < sizeof(ld2d_in) / sizeof(ld2d_in[0]); i += 1)
    {
        printf("ld2d %u %a\n", i, ldc_to_d(ld2d_in[i]));
    }
    for (unsigned i = 0; i < sizeof(ld2f_in) / sizeof(ld2f_in[0]); i += 1)
    {
        printf("ld2f %u %a\n", i, (double)ldc_to_f(ld2f_in[i]));
    }
    printf("bits %La %La %La %La %La %La\n", ldc_bf_u(), ldc_bf_s(), ldc_bf_u32(), ldc_bf_s32(),
           ldc_bf_u8(), ldc_bf_s8());
    ldc_store_bits(9007199254740993.9L, -9007199254740993.9L, 4000000000.9L, -1000000000.9L);
    printf("store %llu %lld %u %d\n", ldc_bits_u(), ldc_bits_s(), ldc_bits_u32(), ldc_bits_s32());
    static const LdcS128 s128s[] = {
        0, 1, -1, (LdcS128)INT64_MAX, (LdcS128)INT64_MIN, ((LdcS128)1 << 64) + 1,
        ((LdcS128)1 << 126) + 12345, -((LdcS128)1 << 126) - 12345,
        (((LdcS128)1 << 127) - 1), -((LdcS128)1 << 127),
        (((LdcS128)0x0123456789abcdefLL) << 64) | 0xfedcba9876543210ULL,
    };
    for (unsigned i = 0; i < sizeof(s128s) / sizeof(s128s[0]); i += 1)
    {
        printf("s128 %u %La\n", i, ldc_s128(s128s[i]));
    }
    static const LdcU128 u128s[] = {
        0, 1, (LdcU128)UINT64_MAX, (LdcU128)1 << 63, (LdcU128)1 << 64, ((LdcU128)1 << 64) + 1,
        ((LdcU128)1 << 127) + 1, (((LdcU128)UINT64_MAX) << 64) | UINT64_MAX,
        (((LdcU128)0x0123456789abcdefULL) << 64) | 0xfedcba9876543210ULL,
    };
    for (unsigned i = 0; i < sizeof(u128s) / sizeof(u128s[0]); i += 1)
    {
        printf("u128 %u %La\n", i, ldc_u128(u128s[i]));
    }
    static const long double s128_in[] = {
        0.0L, -0.0L, 1.9L, -1.9L, 0x1p63L, -0x1p63L, 0x1p100L, -0x1p100L, -0x1p127L,
        0x1p127L - 0x1p64L, 0x1p64L, 0x1p64L - 1.0L, 1e-4000L, -1e-4000L,
    };
    for (unsigned i = 0; i < sizeof(s128_in) / sizeof(s128_in[0]); i += 1)
    {
        LdcS128 v = ldc_to_s128(s128_in[i]);
        printf("l2s128 %u %016llx%016llx\n", i,
               (unsigned long long)((LdcU128)v >> 64), (unsigned long long)(LdcU128)v);
    }
    static const long double u128_in[] = {
        0.0L, 1.9L, 0x1p63L, 0x1p64L, 0x1p64L - 1.0L, 0x1p127L, 0x1p128L - 0x1p64L,
    };
    for (unsigned i = 0; i < sizeof(u128_in) / sizeof(u128_in[0]); i += 1)
    {
        LdcU128 v = ldc_to_u128(u128_in[i]);
        printf("l2u128 %u %016llx%016llx\n", i,
               (unsigned long long)(v >> 64), (unsigned long long)v);
    }
    printf("nested128 %lld %lld %lld %lld\n", ldc_nested_s128((LdcS128)9007199254740993LL),
           ldc_nested_u128((LdcU128)12345678901234567ULL),
           ldc_nested_s128_direct((LdcS128)-9007199254740993LL),
           ldc_nested_s128((LdcS128)-1234567890123LL));
    printf("ctx %La %llu %La %llu %d %La\n", ldc_assign_u64(u64s[3]), ldc_ret_u64(0x1p64L - 1.0L),
           ldc_compound(u64s[4]), ldc_arg_u64(0x1p63L), ldc_cmp_u64(9007199254740993.0L, 9007199254740993ULL),
           ldc_cond_arm(1, u64s[5], 2.5L));
    printf("arg %La %La %d\n", ldc_arg_ld(u64s[3]), ldc_cond_arm(0, u64s[5], 2.5L),
           ldc_cmp_u64(9007199254740994.0L, 9007199254740993ULL));
    printf("ce %d %d %d %d %lld %llu %llu %d %d %d %d %d\n", ldc_ce_bool_half(), ldc_ce_bool_neg_half(),
           ldc_ce_bool_zero(), ldc_ce_bool_tiny(), ldc_ce_s64(), ldc_ce_u64_exact(), ldc_ce_u64_max(),
           ldc_ce_array_size(), ldc_ce_case(1), ldc_ce_case(2),
           ldc_ce_case_u64(9007199254740993ULL), ldc_ce_case_u64(18446744073709551615ULL));
    for (unsigned which = 0; which < 4; which += 1)
    {
        unsigned long long out[6];
        ldc_bf_compound((int)which, out);
        printf("bfca %u %llu %lld %u %d %u %d\n", which, out[0], (long long)out[1], (unsigned)out[2],
               (int)(long long)out[3], (unsigned)out[4], (int)(long long)out[5]);
    }
    for (unsigned which = 0; which < 3; which += 1)
    {
        unsigned long long out[6];
        ldc_bf_init((int)which, out);
        printf("bfinit %u %llu %lld %u %d %u %d\n", which, out[0], (long long)out[1], (unsigned)out[2],
               (int)(long long)out[3], (unsigned)out[4], (int)(long long)out[5]);
    }
    printf("bfbool %d\n", ldc_bf_bool_compound());
    for (unsigned which = 0; which < 4; which += 1)
    {
        LdcS128 s = 0;
        LdcU128 u = 0;
        ldc_i128_compound((int)which, &s, &u);
        printf("i128ca %u %016llx%016llx %016llx%016llx\n", which,
               (unsigned long long)((LdcU128)s >> 64), (unsigned long long)s,
               (unsigned long long)(u >> 64), (unsigned long long)u);
    }
    for (unsigned which = 0; which < 2; which += 1)
    {
        LdcS128 s = 0;
        LdcU128 u = 0;
        ldc_i128_compound_fp((int)which, &s, &u);
        printf("i128cafp %u %016llx%016llx %016llx%016llx\n", which,
               (unsigned long long)((LdcU128)s >> 64), (unsigned long long)s,
               (unsigned long long)(u >> 64), (unsigned long long)u);
    }
    static const int rmodes[4] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    static const double fenv_ds[] = {
        0.0, -0.0, 1.0, 42.0, 9007199254740991.0, 0x1p63 - 1024.0, 0x1p63, 0x1p63 + 2048.0,
        0x1p64 - 2048.0, 0.5, 1.5, -0.5,
    };
    static const float fenv_fs[] = {
        0.0f, -0.0f, 1.0f, 16777215.0f, 0x1p63f, 0x1p63f + 0x1p40f, 0x1p64f - 0x1p40f, 0.5f, 1.5f,
    };
    static const long double fenv_lds[] = {
        0.0L, -0.0L, 1.0L, 0x1p63L - 1.0L, 0x1p63L, 0x1p63L + 1.0L, 0x1p64L - 1.0L, 0.5L, 1.5L, 0x1p63L - 0.5L,
    };
    static const unsigned long long fenv_u64s[] = {
        0ULL, 1ULL, 42ULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL, 0x8000000000000001ULL,
        0xffffffffffffffffULL,
    };
    for (unsigned rm = 0; rm < 4; rm += 1)
    {
        fesetround(rmodes[rm]);
        for (unsigned i = 0; i < sizeof(fenv_ds) / sizeof(fenv_ds[0]); i += 1)
        {
            feclearexcept(FE_ALL_EXCEPT);
            const unsigned long long r = ldc_fenv_d_to_u64(fenv_ds[i]);
            printf("fenv_d2u %u %u %llu %d\n", rm, i, r, !!fetestexcept(FE_INEXACT));
        }
        for (unsigned i = 0; i < sizeof(fenv_fs) / sizeof(fenv_fs[0]); i += 1)
        {
            feclearexcept(FE_ALL_EXCEPT);
            const unsigned long long r = ldc_fenv_f_to_u64(fenv_fs[i]);
            printf("fenv_f2u %u %u %llu %d\n", rm, i, r, !!fetestexcept(FE_INEXACT));
        }
        for (unsigned i = 0; i < sizeof(fenv_lds) / sizeof(fenv_lds[0]); i += 1)
        {
            feclearexcept(FE_ALL_EXCEPT);
            const unsigned long long r = ldc_fenv_ld_to_u64(fenv_lds[i]);
            printf("fenv_ld2u %u %u %llu %d\n", rm, i, r, !!fetestexcept(FE_INEXACT));
        }
        for (unsigned i = 0; i < sizeof(fenv_u64s) / sizeof(fenv_u64s[0]); i += 1)
        {
            feclearexcept(FE_ALL_EXCEPT);
            const long double r = ldc_fenv_u64_to_ld(fenv_u64s[i]);
            printf("fenv_u2ld %u %u %La %d\n", rm, i, r, !!fetestexcept(FE_INEXACT));
        }
    }
    fesetround(FE_TONEAREST);
    return 0;
}
