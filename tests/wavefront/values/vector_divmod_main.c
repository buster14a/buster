// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

void vdm_c8(const signed char*, const signed char*, signed char*, signed char*);
void vdm_c16(const signed char*, const signed char*, signed char*, signed char*);
void vdm_c32(const signed char*, const signed char*, signed char*, signed char*);
void vdm_c64(const signed char*, const signed char*, signed char*, signed char*);
void vdm_uc8(const unsigned char*, const unsigned char*, unsigned char*, unsigned char*);
void vdm_uc16(const unsigned char*, const unsigned char*, unsigned char*, unsigned char*);
void vdm_uc32(const unsigned char*, const unsigned char*, unsigned char*, unsigned char*);
void vdm_uc64(const unsigned char*, const unsigned char*, unsigned char*, unsigned char*);
void vdm_s8(const short*, const short*, short*, short*);
void vdm_s16(const short*, const short*, short*, short*);
void vdm_s32(const short*, const short*, short*, short*);
void vdm_s64(const short*, const short*, short*, short*);
void vdm_us8(const unsigned short*, const unsigned short*, unsigned short*, unsigned short*);
void vdm_us16(const unsigned short*, const unsigned short*, unsigned short*, unsigned short*);
void vdm_us32(const unsigned short*, const unsigned short*, unsigned short*, unsigned short*);
void vdm_us64(const unsigned short*, const unsigned short*, unsigned short*, unsigned short*);
void vdm_i8(const int*, const int*, int*, int*);
void vdm_i16(const int*, const int*, int*, int*);
void vdm_i32(const int*, const int*, int*, int*);
void vdm_i64(const int*, const int*, int*, int*);
void vdm_u8(const unsigned*, const unsigned*, unsigned*, unsigned*);
void vdm_u16(const unsigned*, const unsigned*, unsigned*, unsigned*);
void vdm_u32(const unsigned*, const unsigned*, unsigned*, unsigned*);
void vdm_u64(const unsigned*, const unsigned*, unsigned*, unsigned*);
void vdm_l8(const long long*, const long long*, long long*, long long*);
void vdm_l16(const long long*, const long long*, long long*, long long*);
void vdm_l32(const long long*, const long long*, long long*, long long*);
void vdm_l64(const long long*, const long long*, long long*, long long*);
void vdm_ul8(const unsigned long long*, const unsigned long long*, unsigned long long*, unsigned long long*);
void vdm_ul16(const unsigned long long*, const unsigned long long*, unsigned long long*, unsigned long long*);
void vdm_ul32(const unsigned long long*, const unsigned long long*, unsigned long long*, unsigned long long*);
void vdm_ul64(const unsigned long long*, const unsigned long long*, unsigned long long*, unsigned long long*);
void vdm_lg16(const long*, const long*, long*, long*);
void vdm_ulg16(const unsigned long*, const unsigned long*, unsigned long*, unsigned long*);
void vdm_c16_scalar(const signed char*, const signed char*, signed char, signed char*);
void vdm_uc16_scalar(const unsigned char*, const unsigned char*, unsigned char, unsigned char*);
void vdm_s16_scalar(const short*, const short*, short, short*);
void vdm_us16_scalar(const unsigned short*, const unsigned short*, unsigned short, unsigned short*);
void vdm_i16_scalar(const int*, const int*, int, int*);
void vdm_u16_scalar(const unsigned*, const unsigned*, unsigned, unsigned*);
void vdm_l16_scalar(const long long*, const long long*, long long, long long*);
void vdm_ul16_scalar(const unsigned long long*, const unsigned long long*, unsigned long long, unsigned long long*);
void vdm_lg16_scalar(const long*, const long*, long, long*);
void vdm_ulg16_scalar(const unsigned long*, const unsigned long*, unsigned long, unsigned long*);
void vdm_u16_expr(const unsigned*, const unsigned*, const unsigned*, unsigned*);
void vdm_l16_expr(const long long*, const long long*, const long long*, long long*);

static void out_c(const signed char* q, const signed char* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)r[i]);
    }
    printf("\n");
}

static void out_c_scalar(const signed char* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)v[i]);
    }
    printf("\n");
}

static void out_uc(const unsigned char* q, const unsigned char* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)r[i]);
    }
    printf("\n");
}

static void out_uc_scalar(const unsigned char* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)v[i]);
    }
    printf("\n");
}

static void out_s(const short* q, const short* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)r[i]);
    }
    printf("\n");
}

static void out_s_scalar(const short* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)v[i]);
    }
    printf("\n");
}

static void out_us(const unsigned short* q, const unsigned short* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)r[i]);
    }
    printf("\n");
}

static void out_us_scalar(const unsigned short* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)v[i]);
    }
    printf("\n");
}

static void out_i(const int* q, const int* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)r[i]);
    }
    printf("\n");
}

static void out_i_scalar(const int* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %d", (int)v[i]);
    }
    printf("\n");
}

static void out_u(const unsigned* q, const unsigned* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %u", (unsigned)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %u", (unsigned)r[i]);
    }
    printf("\n");
}

static void out_u_scalar(const unsigned* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %u", (unsigned)v[i]);
    }
    printf("\n");
}

static void out_l(const long long* q, const long long* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %lld", (long long)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %lld", (long long)r[i]);
    }
    printf("\n");
}

static void out_l_scalar(const long long* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %lld", (long long)v[i]);
    }
    printf("\n");
}

static void out_ul(const unsigned long long* q, const unsigned long long* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %llu", (unsigned long long)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %llu", (unsigned long long)r[i]);
    }
    printf("\n");
}

static void out_ul_scalar(const unsigned long long* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %llu", (unsigned long long)v[i]);
    }
    printf("\n");
}

static void out_lg(const long* q, const long* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %ld", (long)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %ld", (long)r[i]);
    }
    printf("\n");
}

static void out_lg_scalar(const long* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %ld", (long)v[i]);
    }
    printf("\n");
}

static void out_ulg(const unsigned long* q, const unsigned long* r, int n, const char* name)
{
    printf("%s q", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %lu", (unsigned long)q[i]);
    }
    printf(" r");
    for (int i = 0; i < n; i++)
    {
        printf(" %lu", (unsigned long)r[i]);
    }
    printf("\n");
}

static void out_ulg_scalar(const unsigned long* v, int n, const char* name)
{
    printf("%s scalar", name);
    for (int i = 0; i < n; i++)
    {
        printf(" %lu", (unsigned long)v[i]);
    }
    printf("\n");
}

int main(void)
{
    const signed char a_c[64] = {
        -128, 127, -127, 126, -100, 100, -7, 7, -3, 3, -1, 1, 42, -42, 64, -64,
        -128, 127, -127, 126, -100, 100, -7, 7, -3, 3, -1, 1, 42, -42, 64, -64,
        -128, 127, -127, 126, -100, 100, -7, 7, -3, 3, -1, 1, 42, -42, 64, -64,
        -128, 127, -127, 126, -100, 100, -7, 7, -3, 3, -1, 1, 42, -42, 64, -64
    };
    const signed char b_c[64] = {
        3, -3, 7, -7, 127, -127, 5, -5, 11, -11, 2, -2, 13, -13, 4, -4,
        3, -3, 7, -7, 127, -127, 5, -5, 11, -11, 2, -2, 13, -13, 4, -4,
        3, -3, 7, -7, 127, -127, 5, -5, 11, -11, 2, -2, 13, -13, 4, -4,
        3, -3, 7, -7, 127, -127, 5, -5, 11, -11, 2, -2, 13, -13, 4, -4
    };
    signed char q_c[64], r_c[64];
    const unsigned char a_uc[64] = {
        1, 2, 3, 7, 15, 127, 128, 129, 200, 255, 254, 100, 42, 64, 13, 251,
        1, 2, 3, 7, 15, 127, 128, 129, 200, 255, 254, 100, 42, 64, 13, 251,
        1, 2, 3, 7, 15, 127, 128, 129, 200, 255, 254, 100, 42, 64, 13, 251,
        1, 2, 3, 7, 15, 127, 128, 129, 200, 255, 254, 100, 42, 64, 13, 251
    };
    const unsigned char b_uc[64] = {
        1, 2, 3, 5, 7, 15, 16, 127, 128, 129, 200, 255, 254, 100, 42, 13,
        1, 2, 3, 5, 7, 15, 16, 127, 128, 129, 200, 255, 254, 100, 42, 13,
        1, 2, 3, 5, 7, 15, 16, 127, 128, 129, 200, 255, 254, 100, 42, 13,
        1, 2, 3, 5, 7, 15, 16, 127, 128, 129, 200, 255, 254, 100, 42, 13
    };
    unsigned char q_uc[64], r_uc[64];
    const short a_s[64] = {
        -32768, 32767, -32767, 32766, -12345, 12345, -7, 7, -3, 3, -1, 1, 300, -300, 1000, -1000,
        -32768, 32767, -32767, 32766, -12345, 12345, -7, 7, -3, 3, -1, 1, 300, -300, 1000, -1000,
        -32768, 32767, -32767, 32766, -12345, 12345, -7, 7, -3, 3, -1, 1, 300, -300, 1000, -1000,
        -32768, 32767, -32767, 32766, -12345, 12345, -7, 7, -3, 3, -1, 1, 300, -300, 1000, -1000
    };
    const short b_s[64] = {
        3, -3, 7, -7, 300, -300, 1000, -1000, 32767, -32767, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 300, -300, 1000, -1000, 32767, -32767, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 300, -300, 1000, -1000, 32767, -32767, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 300, -300, 1000, -1000, 32767, -32767, 5, -5, 11, -11, 2, -2
    };
    short q_s[64], r_s[64];
    const unsigned short a_us[64] = {
        1, 2, 3, 7, 15, 300, 1000, 32767, 32768, 65535, 65534, 12345, 40000, 255, 256, 60000,
        1, 2, 3, 7, 15, 300, 1000, 32767, 32768, 65535, 65534, 12345, 40000, 255, 256, 60000,
        1, 2, 3, 7, 15, 300, 1000, 32767, 32768, 65535, 65534, 12345, 40000, 255, 256, 60000,
        1, 2, 3, 7, 15, 300, 1000, 32767, 32768, 65535, 65534, 12345, 40000, 255, 256, 60000
    };
    const unsigned short b_us[64] = {
        1, 2, 3, 5, 7, 16, 300, 1000, 32767, 32768, 65535, 65534, 12345, 255, 256, 42,
        1, 2, 3, 5, 7, 16, 300, 1000, 32767, 32768, 65535, 65534, 12345, 255, 256, 42,
        1, 2, 3, 5, 7, 16, 300, 1000, 32767, 32768, 65535, 65534, 12345, 255, 256, 42,
        1, 2, 3, 5, 7, 16, 300, 1000, 32767, 32768, 65535, 65534, 12345, 255, 256, 42
    };
    unsigned short q_us[64], r_us[64];
    const int a_i[64] = {
        (-2147483647 - 1), 2147483647, -2147483647, 2147483646, -1000000000, 1000000000, -7, 7, -3, 3, -1, 1, 123456789, -123456789, 1000, -1000,
        (-2147483647 - 1), 2147483647, -2147483647, 2147483646, -1000000000, 1000000000, -7, 7, -3, 3, -1, 1, 123456789, -123456789, 1000, -1000,
        (-2147483647 - 1), 2147483647, -2147483647, 2147483646, -1000000000, 1000000000, -7, 7, -3, 3, -1, 1, 123456789, -123456789, 1000, -1000,
        (-2147483647 - 1), 2147483647, -2147483647, 2147483646, -1000000000, 1000000000, -7, 7, -3, 3, -1, 1, 123456789, -123456789, 1000, -1000
    };
    const int b_i[64] = {
        3, -3, 7, -7, 1000, -1000, 1000000000, -1000000000, 2147483647, -2147483647, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 1000, -1000, 1000000000, -1000000000, 2147483647, -2147483647, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 1000, -1000, 1000000000, -1000000000, 2147483647, -2147483647, 5, -5, 11, -11, 2, -2,
        3, -3, 7, -7, 1000, -1000, 1000000000, -1000000000, 2147483647, -2147483647, 5, -5, 11, -11, 2, -2
    };
    int q_i[64], r_i[64];
    const unsigned a_u[64] = {
        1u, 2u, 3u, 7u, 15u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 3000000000u, 255u, 65535u, 4000000000u,
        1u, 2u, 3u, 7u, 15u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 3000000000u, 255u, 65535u, 4000000000u,
        1u, 2u, 3u, 7u, 15u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 3000000000u, 255u, 65535u, 4000000000u,
        1u, 2u, 3u, 7u, 15u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 3000000000u, 255u, 65535u, 4000000000u
    };
    const unsigned b_u[64] = {
        1u, 2u, 3u, 5u, 7u, 16u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 255u, 65535u, 42u,
        1u, 2u, 3u, 5u, 7u, 16u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 255u, 65535u, 42u,
        1u, 2u, 3u, 5u, 7u, 16u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 255u, 65535u, 42u,
        1u, 2u, 3u, 5u, 7u, 16u, 1000u, 1000000000u, 2147483647u, 2147483648u, 4294967295u, 4294967294u, 123456789u, 255u, 65535u, 42u
    };
    unsigned q_u[64], r_u[64];
    const long long a_l[64] = {
        (-9223372036854775807LL - 1), 9223372036854775807LL, -9223372036854775807LL, 9223372036854775806LL, -1000000000000000000LL, 1000000000000000000LL, -7LL, 7LL, -3LL, 3LL, -1LL, 1LL, 123456789012345LL, -123456789012345LL, 1000LL, -1000LL,
        (-9223372036854775807LL - 1), 9223372036854775807LL, -9223372036854775807LL, 9223372036854775806LL, -1000000000000000000LL, 1000000000000000000LL, -7LL, 7LL, -3LL, 3LL, -1LL, 1LL, 123456789012345LL, -123456789012345LL, 1000LL, -1000LL,
        (-9223372036854775807LL - 1), 9223372036854775807LL, -9223372036854775807LL, 9223372036854775806LL, -1000000000000000000LL, 1000000000000000000LL, -7LL, 7LL, -3LL, 3LL, -1LL, 1LL, 123456789012345LL, -123456789012345LL, 1000LL, -1000LL,
        (-9223372036854775807LL - 1), 9223372036854775807LL, -9223372036854775807LL, 9223372036854775806LL, -1000000000000000000LL, 1000000000000000000LL, -7LL, 7LL, -3LL, 3LL, -1LL, 1LL, 123456789012345LL, -123456789012345LL, 1000LL, -1000LL
    };
    const long long b_l[64] = {
        3LL, -3LL, 7LL, -7LL, 1000LL, -1000LL, 1000000000000000000LL, -1000000000000000000LL, 9223372036854775807LL, -9223372036854775807LL, 5LL, -5LL, 11LL, -11LL, 2LL, -2LL,
        3LL, -3LL, 7LL, -7LL, 1000LL, -1000LL, 1000000000000000000LL, -1000000000000000000LL, 9223372036854775807LL, -9223372036854775807LL, 5LL, -5LL, 11LL, -11LL, 2LL, -2LL,
        3LL, -3LL, 7LL, -7LL, 1000LL, -1000LL, 1000000000000000000LL, -1000000000000000000LL, 9223372036854775807LL, -9223372036854775807LL, 5LL, -5LL, 11LL, -11LL, 2LL, -2LL,
        3LL, -3LL, 7LL, -7LL, 1000LL, -1000LL, 1000000000000000000LL, -1000000000000000000LL, 9223372036854775807LL, -9223372036854775807LL, 5LL, -5LL, 11LL, -11LL, 2LL, -2LL
    };
    long long q_l[64], r_l[64];
    const unsigned long long a_ul[64] = {
        1ULL, 2ULL, 3ULL, 7ULL, 15ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 10000000000ULL, 255ULL, 65535ULL, 4000000000ULL,
        1ULL, 2ULL, 3ULL, 7ULL, 15ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 10000000000ULL, 255ULL, 65535ULL, 4000000000ULL,
        1ULL, 2ULL, 3ULL, 7ULL, 15ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 10000000000ULL, 255ULL, 65535ULL, 4000000000ULL,
        1ULL, 2ULL, 3ULL, 7ULL, 15ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 10000000000ULL, 255ULL, 65535ULL, 4000000000ULL
    };
    const unsigned long long b_ul[64] = {
        1ULL, 2ULL, 3ULL, 5ULL, 7ULL, 16ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 255ULL, 65535ULL, 42ULL,
        1ULL, 2ULL, 3ULL, 5ULL, 7ULL, 16ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 255ULL, 65535ULL, 42ULL,
        1ULL, 2ULL, 3ULL, 5ULL, 7ULL, 16ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 255ULL, 65535ULL, 42ULL,
        1ULL, 2ULL, 3ULL, 5ULL, 7ULL, 16ULL, 1000ULL, 1000000000000000000ULL, 9223372036854775807ULL, 9223372036854775808ULL, 18446744073709551615ULL, 18446744073709551614ULL, 123456789012345ULL, 255ULL, 65535ULL, 42ULL
    };
    unsigned long long q_ul[64], r_ul[64];
    const long a_lg[64] = {
        (-9223372036854775807L - 1), 9223372036854775807L, -9223372036854775807L, 9223372036854775806L, -1000000000000000000L, 1000000000000000000L, -7L, 7L, -3L, 3L, -1L, 1L, 123456789012345L, -123456789012345L, 1000L, -1000L,
        (-9223372036854775807L - 1), 9223372036854775807L, -9223372036854775807L, 9223372036854775806L, -1000000000000000000L, 1000000000000000000L, -7L, 7L, -3L, 3L, -1L, 1L, 123456789012345L, -123456789012345L, 1000L, -1000L,
        (-9223372036854775807L - 1), 9223372036854775807L, -9223372036854775807L, 9223372036854775806L, -1000000000000000000L, 1000000000000000000L, -7L, 7L, -3L, 3L, -1L, 1L, 123456789012345L, -123456789012345L, 1000L, -1000L,
        (-9223372036854775807L - 1), 9223372036854775807L, -9223372036854775807L, 9223372036854775806L, -1000000000000000000L, 1000000000000000000L, -7L, 7L, -3L, 3L, -1L, 1L, 123456789012345L, -123456789012345L, 1000L, -1000L
    };
    const long b_lg[64] = {
        3L, -3L, 7L, -7L, 1000L, -1000L, 1000000000000000000L, -1000000000000000000L, 9223372036854775807L, -9223372036854775807L, 5L, -5L, 11L, -11L, 2L, -2L,
        3L, -3L, 7L, -7L, 1000L, -1000L, 1000000000000000000L, -1000000000000000000L, 9223372036854775807L, -9223372036854775807L, 5L, -5L, 11L, -11L, 2L, -2L,
        3L, -3L, 7L, -7L, 1000L, -1000L, 1000000000000000000L, -1000000000000000000L, 9223372036854775807L, -9223372036854775807L, 5L, -5L, 11L, -11L, 2L, -2L,
        3L, -3L, 7L, -7L, 1000L, -1000L, 1000000000000000000L, -1000000000000000000L, 9223372036854775807L, -9223372036854775807L, 5L, -5L, 11L, -11L, 2L, -2L
    };
    long q_lg[64], r_lg[64];
    const unsigned long a_ulg[64] = {
        1UL, 2UL, 3UL, 7UL, 15UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 10000000000UL, 255UL, 65535UL, 4000000000UL,
        1UL, 2UL, 3UL, 7UL, 15UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 10000000000UL, 255UL, 65535UL, 4000000000UL,
        1UL, 2UL, 3UL, 7UL, 15UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 10000000000UL, 255UL, 65535UL, 4000000000UL,
        1UL, 2UL, 3UL, 7UL, 15UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 10000000000UL, 255UL, 65535UL, 4000000000UL
    };
    const unsigned long b_ulg[64] = {
        1UL, 2UL, 3UL, 5UL, 7UL, 16UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 255UL, 65535UL, 42UL,
        1UL, 2UL, 3UL, 5UL, 7UL, 16UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 255UL, 65535UL, 42UL,
        1UL, 2UL, 3UL, 5UL, 7UL, 16UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 255UL, 65535UL, 42UL,
        1UL, 2UL, 3UL, 5UL, 7UL, 16UL, 1000UL, 1000000000000000000UL, 9223372036854775807UL, 9223372036854775808UL, 18446744073709551615UL, 18446744073709551614UL, 123456789012345UL, 255UL, 65535UL, 42UL
    };
    unsigned long q_ulg[64], r_ulg[64];

    vdm_c8(a_c, b_c, q_c, r_c);
    out_c(q_c, r_c, 8, "vdm_c8");
    vdm_c16(a_c, b_c, q_c, r_c);
    out_c(q_c, r_c, 16, "vdm_c16");
    vdm_c32(a_c, b_c, q_c, r_c);
    out_c(q_c, r_c, 32, "vdm_c32");
    vdm_c64(a_c, b_c, q_c, r_c);
    out_c(q_c, r_c, 64, "vdm_c64");
    vdm_uc8(a_uc, b_uc, q_uc, r_uc);
    out_uc(q_uc, r_uc, 8, "vdm_uc8");
    vdm_uc16(a_uc, b_uc, q_uc, r_uc);
    out_uc(q_uc, r_uc, 16, "vdm_uc16");
    vdm_uc32(a_uc, b_uc, q_uc, r_uc);
    out_uc(q_uc, r_uc, 32, "vdm_uc32");
    vdm_uc64(a_uc, b_uc, q_uc, r_uc);
    out_uc(q_uc, r_uc, 64, "vdm_uc64");
    vdm_s8(a_s, b_s, q_s, r_s);
    out_s(q_s, r_s, 4, "vdm_s8");
    vdm_s16(a_s, b_s, q_s, r_s);
    out_s(q_s, r_s, 8, "vdm_s16");
    vdm_s32(a_s, b_s, q_s, r_s);
    out_s(q_s, r_s, 16, "vdm_s32");
    vdm_s64(a_s, b_s, q_s, r_s);
    out_s(q_s, r_s, 32, "vdm_s64");
    vdm_us8(a_us, b_us, q_us, r_us);
    out_us(q_us, r_us, 4, "vdm_us8");
    vdm_us16(a_us, b_us, q_us, r_us);
    out_us(q_us, r_us, 8, "vdm_us16");
    vdm_us32(a_us, b_us, q_us, r_us);
    out_us(q_us, r_us, 16, "vdm_us32");
    vdm_us64(a_us, b_us, q_us, r_us);
    out_us(q_us, r_us, 32, "vdm_us64");
    vdm_i8(a_i, b_i, q_i, r_i);
    out_i(q_i, r_i, 2, "vdm_i8");
    vdm_i16(a_i, b_i, q_i, r_i);
    out_i(q_i, r_i, 4, "vdm_i16");
    vdm_i32(a_i, b_i, q_i, r_i);
    out_i(q_i, r_i, 8, "vdm_i32");
    vdm_i64(a_i, b_i, q_i, r_i);
    out_i(q_i, r_i, 16, "vdm_i64");
    vdm_u8(a_u, b_u, q_u, r_u);
    out_u(q_u, r_u, 2, "vdm_u8");
    vdm_u16(a_u, b_u, q_u, r_u);
    out_u(q_u, r_u, 4, "vdm_u16");
    vdm_u32(a_u, b_u, q_u, r_u);
    out_u(q_u, r_u, 8, "vdm_u32");
    vdm_u64(a_u, b_u, q_u, r_u);
    out_u(q_u, r_u, 16, "vdm_u64");
    vdm_l8(a_l, b_l, q_l, r_l);
    out_l(q_l, r_l, 1, "vdm_l8");
    vdm_l16(a_l, b_l, q_l, r_l);
    out_l(q_l, r_l, 2, "vdm_l16");
    vdm_l32(a_l, b_l, q_l, r_l);
    out_l(q_l, r_l, 4, "vdm_l32");
    vdm_l64(a_l, b_l, q_l, r_l);
    out_l(q_l, r_l, 8, "vdm_l64");
    vdm_ul8(a_ul, b_ul, q_ul, r_ul);
    out_ul(q_ul, r_ul, 1, "vdm_ul8");
    vdm_ul16(a_ul, b_ul, q_ul, r_ul);
    out_ul(q_ul, r_ul, 2, "vdm_ul16");
    vdm_ul32(a_ul, b_ul, q_ul, r_ul);
    out_ul(q_ul, r_ul, 4, "vdm_ul32");
    vdm_ul64(a_ul, b_ul, q_ul, r_ul);
    out_ul(q_ul, r_ul, 8, "vdm_ul64");
    vdm_lg16(a_lg, b_lg, q_lg, r_lg);
    out_lg(q_lg, r_lg, 2, "vdm_lg16");
    vdm_ulg16(a_ulg, b_ulg, q_ulg, r_ulg);
    out_ulg(q_ulg, r_ulg, 2, "vdm_ulg16");

    signed char os_c[224];
    vdm_c16_scalar(a_c, b_c, (signed char)-7, os_c);
    out_c_scalar(os_c, 224, "vdm_c16_scalar");
    unsigned char os_uc[224];
    vdm_uc16_scalar(a_uc, b_uc, (unsigned char)7, os_uc);
    out_uc_scalar(os_uc, 224, "vdm_uc16_scalar");
    short os_s[112];
    vdm_s16_scalar(a_s, b_s, (short)-7, os_s);
    out_s_scalar(os_s, 112, "vdm_s16_scalar");
    unsigned short os_us[112];
    vdm_us16_scalar(a_us, b_us, (unsigned short)7, os_us);
    out_us_scalar(os_us, 112, "vdm_us16_scalar");
    int os_i[56];
    vdm_i16_scalar(a_i, b_i, (int)-7, os_i);
    out_i_scalar(os_i, 56, "vdm_i16_scalar");
    unsigned os_u[56];
    vdm_u16_scalar(a_u, b_u, (unsigned)7u, os_u);
    out_u_scalar(os_u, 56, "vdm_u16_scalar");
    long long os_l[28];
    vdm_l16_scalar(a_l, b_l, (long long)-7LL, os_l);
    out_l_scalar(os_l, 28, "vdm_l16_scalar");
    unsigned long long os_ul[28];
    vdm_ul16_scalar(a_ul, b_ul, (unsigned long long)7ULL, os_ul);
    out_ul_scalar(os_ul, 28, "vdm_ul16_scalar");
    long os_lg[28];
    vdm_lg16_scalar(a_lg, b_lg, (long)-7L, os_lg);
    out_lg_scalar(os_lg, 28, "vdm_lg16_scalar");
    unsigned long os_ulg[28];
    vdm_ulg16_scalar(a_ulg, b_ulg, (unsigned long)7UL, os_ulg);
    out_ulg_scalar(os_ulg, 28, "vdm_ulg16_scalar");

    const unsigned ea[4] = { 100u, 7u, 2147483648u, 12345u };
    const unsigned eb[4] = { 9u, 3u, 17u, 5u };
    const unsigned ec[4] = { 4u, 5u, 11u, 2u };
    unsigned eo[32];
    vdm_u16_expr(ea, eb, ec, eo);
    printf("vdm_u16_expr");
    for (int i = 0; i < 32; i++)
    {
        printf(" %u", eo[i]);
    }
    printf("\n");
    const long long la[2] = { -1000000LL, 123456789LL };
    const long long lb[2] = { 3LL, -7LL };
    const long long lc[2] = { 11LL, -13LL };
    long long lo[16];
    vdm_l16_expr(la, lb, lc, lo);
    printf("vdm_l16_expr");
    for (int i = 0; i < 16; i++)
    {
        printf(" %lld", lo[i]);
    }
    printf("\n");
    return 0;
}
