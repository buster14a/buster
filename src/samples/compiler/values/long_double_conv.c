// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary scalar conversions between integers and long double (#5575), plus _Bool, float and double: every
// 64-bit-or-narrower conversion goes directly through x87 fild/fistp (and exact width fld/fstp), never through
// double; __int128 uses libgcc's x87 long double helpers as clang does. Covers all integer widths and signedness,
// signed/unsigned 64-bit boundaries, __int128, truncation, assignment (including bit-field and __int128 compound
// assignment), automatic bit-field initialization, integer constant expressions whose casts convert floating
// constants (enums, array bounds, case labels and _Static_assert), argument, return and conditional conversions,
// bit-fields, and long double truth in casts, !, &&, ||, ?: and statements.
// long_double_conv_main.c prints every function's value; the values suite compares it with clang -O0.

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

// Integer constant expressions with floating constants as cast operands (#5575): _Bool tests the untruncated
// value, unsigned 64-bit keeps values at or above 2^63, and enum, array-bound and case evaluation agree with clang.
enum LdcCeBool
{
    LDC_CE_BOOL_HALF = (_Bool)0.5L,
    LDC_CE_BOOL_NEG_HALF = (_Bool)-0.5L,
    LDC_CE_BOOL_ZERO = (_Bool)0.0L,
    LDC_CE_BOOL_TINY = (_Bool)1e-4000L,
};

enum LdcCeInt
{
    LDC_CE_S64 = (long long)9007199254740993.0L,
    LDC_CE_U64_EXACT = (unsigned long long)9007199254740993.0L,
    LDC_CE_U64_MAX = (unsigned long long)18446744073709551615.0L,
};

_Static_assert((_Bool)0.5L, "long double _Bool cast is nonzero");
_Static_assert((_Bool)-0.5L, "negative long double _Bool cast is nonzero");
_Static_assert(!(_Bool)0.0L, "zero long double _Bool cast is false");
_Static_assert((long long)9007199254740993.0L == 9007199254740993LL, "long double signed cast keeps low bits");
_Static_assert((unsigned long long)9007199254740993.0L == 9007199254740993ULL,
               "long double unsigned cast keeps low bits");
_Static_assert((unsigned long long)18446744073709551615.0L == 18446744073709551615ULL,
               "long double unsigned cast keeps the full 64 bits");
_Static_assert((_Bool)__imag__ 1.5L == 0, "long double __imag__ constant is zero");
_Static_assert((unsigned long long)__imag__ 18446744073709551615.0L == 0ULL,
               "long double __imag__ ignores the real value in a cast");
_Static_assert((_Bool)__real__ 0.5L == 1, "long double __real__ constant keeps its value");

static int ldc_ce_array[(_Bool)0.5L + 1];

int ldc_ce_bool_half(void) { return (int)LDC_CE_BOOL_HALF; }
int ldc_ce_bool_neg_half(void) { return (int)LDC_CE_BOOL_NEG_HALF; }
int ldc_ce_bool_zero(void) { return (int)LDC_CE_BOOL_ZERO; }
int ldc_ce_bool_tiny(void) { return (int)LDC_CE_BOOL_TINY; }
long long ldc_ce_s64(void) { return (long long)LDC_CE_S64; }
unsigned long long ldc_ce_u64_exact(void) { return (unsigned long long)LDC_CE_U64_EXACT; }
unsigned long long ldc_ce_u64_max(void) { return (unsigned long long)LDC_CE_U64_MAX; }
int ldc_ce_array_size(void) { return (int)(sizeof ldc_ce_array / sizeof ldc_ce_array[0]); }
int ldc_ce_case(int x)
{
    switch (x)
    {
        case (int)1.9L: return 1;
        case (int)2.9L: return 2;
        default: return 0;
    }
}
int ldc_ce_case_u64(unsigned long long x)
{
    switch (x)
    {
        case (unsigned long long)9007199254740993.0L: return 2;
        case (unsigned long long)18446744073709551615.0L: return 1;
        default: return 0;
    }
}

// Compound assignments of long double values to bit-fields do the operation in long double and convert back to
// the field's declared type and width (C17 6.5.16.2); which selects `+=`, `-=`, `*=` or `/=`.
void ldc_bf_compound(int which, unsigned long long out[6])
{
    struct LdcBits b = { 1000ULL, -1000LL, 1000U, -1000, 40, -4 };
    if (which == 0)
    {
        b.u += 2.5L;
        b.s += 2.5L;
        b.u32 += 2.5L;
        b.s32 += 2.5L;
        b.u8 += 2.5L;
        b.s8 += 2.5L;
    }
    else if (which == 1)
    {
        b.u -= 2.5L;
        b.s -= 2.5L;
        b.u32 -= 2.5L;
        b.s32 -= 2.5L;
        b.u8 -= 2.5L;
        b.s8 -= 2.5L;
    }
    else if (which == 2)
    {
        b.u *= 2.5L;
        b.s *= 2.5L;
        b.u32 *= 2.5L;
        b.s32 *= 2.5L;
        b.u8 *= 2.5L;
        b.s8 *= 2.5L;
    }
    else
    {
        b.u /= 2.0L;
        b.s /= 2.0L;
        b.u32 /= 2.0L;
        b.s32 /= 2.0L;
        b.u8 /= 2.0L;
        b.s8 /= 2.0L;
    }
    out[0] = b.u;
    out[1] = (unsigned long long)b.s;
    out[2] = b.u32;
    out[3] = (unsigned long long)(long long)b.s32;
    out[4] = b.u8;
    out[5] = (unsigned long long)(long long)b.s8;
}

// Automatic bit-field initialization from long double values: `which` selects positional, designated and
// compound-literal initializers.
void ldc_bf_init(int which, unsigned long long out[6])
{
    struct LdcBits b;
    if (which == 0)
    {
        struct LdcBits v = { 9007199254740993.0L, -9007199254740993.0L, 100.9L, -100.9L, 40.9L, -4.9L };
        b = v;
    }
    else if (which == 1)
    {
        struct LdcBits v = { .u = 9007199254740993.0L, .s = -9007199254740993.0L, .u32 = 100.9L,
                             .s32 = -100.9L, .u8 = 40.9L, .s8 = -4.9L };
        b = v;
    }
    else
    {
        struct LdcBits v = (struct LdcBits){ 9007199254740993.0L, -9007199254740993.0L, 100.9L, -100.9L, 40.9L, -4.9L };
        b = v;
    }
    out[0] = b.u;
    out[1] = (unsigned long long)b.s;
    out[2] = b.u32;
    out[3] = (unsigned long long)(long long)b.s32;
    out[4] = b.u8;
    out[5] = (unsigned long long)(long long)b.s8;
}

int ldc_bf_bool_compound(void)
{
    struct LdcBitsBool { _Bool flag : 1; } f = { 0 };
    f.flag += 0.5L;
    return f.flag ? 1 : 0;
}

// Compound assignments of long double values to __int128: the operation is in long double and the result converts
// back to __int128 (C17 6.5.16.2, 6.3.1.8); which selects `+=`, `-=`, `*=` or `/=`.
void ldc_i128_compound(int which, LdcS128* s_out, LdcU128* u_out)
{
    LdcS128 s = -9007199254740993LL;
    LdcU128 u = 9007199254740993ULL;
    if (which == 0)
    {
        s += 2.5L;
        u += 2.5L;
    }
    else if (which == 1)
    {
        s -= 2.5L;
        u -= 2.5L;
    }
    else if (which == 2)
    {
        s *= 2.5L;
        u *= 2.5L;
    }
    else
    {
        s /= 2.0L;
        u /= 2.0L;
    }
    *s_out = s;
    *u_out = u;
}

// The same __int128 compound assignments with double and float right operands share the floating common-type
// path (the long double values above cover its x87 branch).
void ldc_i128_compound_fp(int which, LdcS128* s_out, LdcU128* u_out)
{
    LdcS128 s = -9007199254740993LL;
    LdcU128 u = 9007199254740993ULL;
    if (which == 0)
    {
        s += 2.5;
        u *= 2.5f;
    }
    else
    {
        s -= 2.5f;
        u /= 2.0;
    }
    *s_out = s;
    *u_out = u;
}

// Conversions between floating types and unsigned 64-bit integers under FENV_ACCESS ON must not
// execute speculative out-of-range arithmetic that raises FE_INEXACT on exact values (#6579).
#pragma STDC FENV_ACCESS ON
unsigned long long ldc_fenv_d_to_u64(double x) { return (unsigned long long)x; }
unsigned long long ldc_fenv_f_to_u64(float x) { return (unsigned long long)x; }
unsigned long long ldc_fenv_ld_to_u64(long double x) { return (unsigned long long)x; }
long double ldc_fenv_u64_to_ld(unsigned long long x) { return (long double)x; }
#pragma STDC FENV_ACCESS OFF
