// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary scalar conversions between integers and long double (#5575), plus _Bool, float and double: every
// 64-bit-or-narrower conversion goes directly through x87 fild/fistp (and exact width fld/fstp), never through
// double; __int128 uses libgcc's x87 long double helpers as clang does. Covers all integer widths and signedness,
// signed/unsigned 64-bit boundaries, __int128, truncation, assignment, argument, return and conditional conversions,
// bit-fields, and long double truth in casts, !, &&, ||, ?: and statements.
// long_double_conv_main.c prints every function's value; check.sh compares it with clang -O0.

typedef __int128 LdcS128;
typedef unsigned __int128 LdcU128;

static volatile long long ldc_nested_g[8] = { 11, 22, 33, 44, 55, 66, 77, 88 };

struct LdcBits
{
    unsigned long long u : 63;
    long long s : 63;
    unsigned int u32 : 32;
    int s32 : 31;
    unsigned char u8 : 7;
    signed char s8 : 5;
};

struct LdcBits ldc_bits = { 1234567890123456789ULL, -1234567890123456789LL, 4000000000u, -1000000000, 120, -17 };

long double ldc_s64(long long x) { return x; }
long double ldc_u64(unsigned long long x) { return x; }
long double ldc_s32(int x) { return x; }
long double ldc_u32(unsigned int x) { return x; }
long double ldc_s16(short x) { return x; }
long double ldc_u16(unsigned short x) { return x; }
long double ldc_s8(signed char x) { return x; }
long double ldc_u8(unsigned char x) { return x; }
long double ldc_f(float x) { return x; }
long double ldc_d(double x) { return x; }
long double ldc_s128(LdcS128 x) { return x; }
long double ldc_u128(LdcU128 x) { return x; }

long long ldc_to_s64(long double x) { return x; }
unsigned long long ldc_to_u64(long double x) { return x; }
int ldc_to_s32(long double x) { return x; }
unsigned int ldc_to_u32(long double x) { return x; }
short ldc_to_s16(long double x) { return x; }
unsigned short ldc_to_u16(long double x) { return x; }
signed char ldc_to_s8(long double x) { return x; }
unsigned char ldc_to_u8(long double x) { return x; }
double ldc_to_d(long double x) { return x; }
float ldc_to_f(long double x) { return x; }
LdcS128 ldc_to_s128(long double x) { return x; }
LdcU128 ldc_to_u128(long double x) { return x; }

static long double ldc_keep_ld(long double x) { return x; }
// Nested right-associated expressions keep volatile array addresses live in the expression tree registers
// (rdi/rsi among them) while the i128 conversion calls its helper.
long long ldc_nested_s128(LdcS128 x)
{
    return ldc_nested_g[0] + (ldc_nested_g[1] + (ldc_nested_g[2] + (ldc_nested_g[3] + (ldc_nested_g[4] + (long long)ldc_keep_ld((long double)x)))));
}
long long ldc_nested_u128(LdcU128 x)
{
    return ldc_nested_g[0] + (ldc_nested_g[1] + (ldc_nested_g[2] + (ldc_nested_g[3] + (ldc_nested_g[4] + (long long)ldc_keep_ld((long double)x)))));
}
long long ldc_nested_s128_direct(LdcS128 x)
{
    return ldc_nested_g[0] + (ldc_nested_g[1] + (ldc_nested_g[2] + (ldc_nested_g[3] + (ldc_nested_g[4] + (long long)(long double)x))));
}

int ldc_to_b(long double x) { return (_Bool)x ? 1 : 0; }
int ldc_to_b_assign(long double x) { _Bool b = x; return b ? 1 : 0; }
int ldc_lnot(long double x) { return !x; }
int ldc_truth(long double x) { return x ? 1 : 0; }
int ldc_if(long double x) { if (x) return 1; return 0; }
int ldc_and(long double x) { return (x && 1) ? 1 : 0; }
int ldc_or(long double x) { return (x || 1) ? 1 : 0; }
int ldc_while(long double x)
{
    int n = 0;
    while (x && n < 2) { n += 1; x = 0; }
    return n;
}

long double ldc_assign_u64(unsigned long long x) { long double r = 0; r = x; return r; }
unsigned long long ldc_ret_u64(long double x) { return x; }
long double ldc_compound(unsigned long long x) { long double r = 2; r += x; return r; }
int ldc_cmp_u64(long double x, unsigned long long y) { return x == y; }
long double ldc_cond_arm(int c, unsigned long long x, long double y) { return c ? x : y; }

static long double ldc_take_ld(long double x) { return x + 1; }
static unsigned long long ldc_take_u64(unsigned long long x) { return x; }
long double ldc_arg_ld(unsigned long long x) { return ldc_take_ld(x); }
unsigned long long ldc_arg_u64(long double x) { return ldc_take_u64(x); }

long double ldc_bf_u(void) { return ldc_bits.u; }
long double ldc_bf_s(void) { return ldc_bits.s; }
long double ldc_bf_u32(void) { return ldc_bits.u32; }
long double ldc_bf_s32(void) { return ldc_bits.s32; }
long double ldc_bf_u8(void) { return ldc_bits.u8; }
long double ldc_bf_s8(void) { return ldc_bits.s8; }

static struct LdcBits ldc_store_bits_val;

void ldc_store_bits(long double u, long double s, long double u32, long double s32)
{
    ldc_store_bits_val.u = u;
    ldc_store_bits_val.s = s;
    ldc_store_bits_val.u32 = u32;
    ldc_store_bits_val.s32 = s32;
}

unsigned long long ldc_bits_u(void) { return ldc_store_bits_val.u; }
long long ldc_bits_s(void) { return ldc_store_bits_val.s; }
unsigned int ldc_bits_u32(void) { return ldc_store_bits_val.u32; }
int ldc_bits_s32(void) { return ldc_store_bits_val.s32; }
