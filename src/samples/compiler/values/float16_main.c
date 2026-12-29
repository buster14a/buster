// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for float16.c (#6814): prints exact bits of every IEEE binary16 result.

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef _Float16 H;
typedef __int128 F16S128;
typedef unsigned __int128 F16U128;

struct F16H1
{
    H a;
};

struct F16H3
{
    H a;
    H b;
    H c;
};

struct F16H4
{
    H a[4];
};

struct F16H5
{
    H a[5];
};

struct F16H8
{
    H a[8];
};

struct F16H9
{
    H a[9];
};

struct F16IntHalf
{
    int a;
    H b;
};

struct F16LongHalf
{
    long a;
    H b;
};

struct F16HalfLong
{
    H a;
    long b;
};

extern const char* f16_g_predef_spell_max;
extern const char* f16_g_predef_spell_min;
extern const char* f16_g_predef_spell_eps;
extern const char* f16_g_predef_spell_denorm;

int f16_repro_6814(void);
int f16_sse2_coexist(H x);
H f16_add(H a, H b);
H f16_sub(H a, H b);
H f16_mul(H a, H b);
H f16_div(H a, H b);
H f16_neg(H a);
H f16_pos(H a);
int f16_eq(H a, H b);
int f16_ne(H a, H b);
int f16_lt(H a, H b);
int f16_le(H a, H b);
int f16_gt(H a, H b);
int f16_ge(H a, H b);
int f16_not(H a);
int f16_and(H a, H b);
int f16_or(H a, H b);
int f16_signbit(H a);
int f16_if(H a);
_Bool f16_to_bool(H a);
H f16_cond_h(int c, H a, int b);
float f16_cond_f(int c, H a, float b);
H f16_elvis(H a, H b);
H f16_from_s8(signed char x);
H f16_from_u8(unsigned char x);
H f16_from_s16(short x);
H f16_from_u16(unsigned short x);
H f16_from_s32(int x);
H f16_from_u32(unsigned int x);
H f16_from_s64(long long x);
H f16_from_u64(unsigned long long x);
H f16_from_s128(F16S128 x);
H f16_from_u128(F16U128 x);
H f16_from_f(float x);
H f16_from_d(double x);
H f16_from_ld(long double x);
H f16_from_f128(__float128 x);
H f16_from_bool(_Bool x);
signed char f16_to_s8(H x);
unsigned char f16_to_u8(H x);
short f16_to_s16(H x);
unsigned short f16_to_u16(H x);
int f16_to_s32(H x);
unsigned int f16_to_u32(H x);
long long f16_to_s64(H x);
unsigned long long f16_to_u64(H x);
F16S128 f16_to_s128(H x);
F16U128 f16_to_u128(H x);
float f16_to_f(H x);
double f16_to_d(H x);
long double f16_to_ld(H x);
__float128 f16_to_f128(H x);
int f16_uac_int_ovf(H a);
float f16_mix_float(H a, float b);
double f16_mix_double(double a, H b);
long double f16_mix_ld(H a, long double b);
__float128 f16_mix_f128(H a, __float128 b);
int f16_mix_cmp(H a, double b);
H f16_compound(H a, int n);
H f16_incdec(H a);
H f16_atomic_ops(H init, H delta);
H f16_locals(int k);
H f16_globals(int i);
int f16_generic(H a, float f, double d, short s, unsigned short u);
H f16_ptr(H* p, int n);
H f16_many(H a0, H a1, H a2, H a3, H a4, H a5, H a6, H a7, H a8, H a9);
H f16_mixed_args(int a, H b, double c, H d, long e, float f, H g);
double f16_stack_mix(double d0, double d1, double d2, double d3, double d4, double d5, double d6, H h7, H h8, double d9);
H f16_sum_va(int n, ...);
struct F16H1 f16_s_h1(struct F16H1 s);
struct F16H3 f16_s_h3(struct F16H3 s);
struct F16H4 f16_s_h4(struct F16H4 s);
struct F16H5 f16_s_h5(struct F16H5 s);
struct F16H8 f16_s_h8(struct F16H8 s);
struct F16H9 f16_s_h9(struct F16H9 s);
struct F16IntHalf f16_s_ih(struct F16IntHalf s);
struct F16LongHalf f16_s_lh(struct F16LongHalf s);
struct F16HalfLong f16_s_hl(struct F16HalfLong s);
H f16_callers(int k);
H f16_callers_ext(int k);
int f16_plain_helper(int x);

// Harness-side callees exercised from float16.c.
H f16_h_many(H a0, H a1, H a2, H a3, H a4, H a5, H a6, H a7, H a8, H a9)
{
    H r = a0 - a1;
    r = r + a2;
    r = r - a3;
    r = r + a4;
    r = r - a5;
    r = r + a6;
    r = r - a7;
    r = r + a8;
    H t = a9 * 3.0f16;
    return r - t;
}

H f16_h_mixed(int a, H b, double c, H d, long e, float f, H g)
{
    H t0 = b * (H)a;
    H t1 = d * (H)c;
    H r = t0 + t1;
    r = r + (H)e;
    r = r + (H)f;
    return r + g;
}

H f16_h_sum_va(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    H s = 0;
    for (int i = 0; i < n; i++)
    {
        if ((i % 3) == 1)
        {
            s = s + (H)va_arg(ap, double);
        }
        else if ((i % 3) == 2)
        {
            s = s + (H)va_arg(ap, int);
        }
        else
        {
            s = s + va_arg(ap, H);
        }
    }
    va_end(ap);
    return s;
}

struct F16H1 f16_h_s_h1(struct F16H1 s)
{
    s.a = -s.a;
    return s;
}

struct F16H3 f16_h_s_h3(struct F16H3 s)
{
    s.a = s.a + 1.0f16;
    s.b = -s.b;
    s.c = s.c * 2.0f16;
    return s;
}

struct F16H5 f16_h_s_h5(struct F16H5 s)
{
    for (int i = 0; i < 5; i++)
    {
        s.a[i] = -s.a[i];
    }
    return s;
}

struct F16H9 f16_h_s_h9(struct F16H9 s)
{
    for (int i = 0; i < 9; i++)
    {
        s.a[i] = s.a[i] + 0.5f16;
    }
    return s;
}

struct F16LongHalf f16_h_s_lh(struct F16LongHalf s)
{
    s.b = s.b + (H)s.a;
    s.a -= 2;
    return s;
}

struct F16HalfLong f16_h_s_hl(struct F16HalfLong s)
{
    s.a = s.a + (H)s.b;
    s.b += 3;
    return s;
}

static H from_bits(uint16_t b)
{
    H v;
    memcpy(&v, &b, 2u);
    return v;
}

static uint16_t to_bits(H v)
{
    uint16_t b = 0u;
    memcpy(&b, &v, 2u);
    return b;
}

static void ph(const char* name, H v)
{
    const uint16_t b = to_bits(v);
    if ((b & 0x7fffu) > 0x7c00u)
    {
        printf("%s nan\n", name);
    }
    else
    {
        printf("%s %04x\n", name, (unsigned)b);
    }
}

static void ph_exact(const char* name, H v)
{
    printf("%s %04x\n", name, (unsigned)to_bits(v));
}

static void pf32(const char* name, float v)
{
    uint32_t b = 0u;
    memcpy(&b, &v, 4u);
    if ((b & 0x7fffffffu) > 0x7f800000u)
    {
        printf("%s nan\n", name);
    }
    else
    {
        printf("%s %08x\n", name, (unsigned)b);
    }
}

static void pf64(const char* name, double v)
{
    uint64_t b = 0u;
    memcpy(&b, &v, 8u);
    if ((b & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000))
    {
        printf("%s nan\n", name);
    }
    else
    {
        printf("%s %016llx\n", name, (unsigned long long)b);
    }
}

static void pld(const char* name, long double v)
{
    unsigned long long lo = 0u;
    unsigned short hi = 0u;
    memcpy(&lo, &v, 8u);
    memcpy(&hi, (const char*)&v + 8, 2u);
    if ((hi & 0x7fffu) == 0x7fffu && (lo & UINT64_C(0x7fffffffffffffff)) != 0u)
    {
        printf("%s nan\n", name);
    }
    else
    {
        printf("%s %04x%016llx\n", name, (unsigned)hi, lo);
    }
}

static void pf128(const char* name, __float128 v)
{
    unsigned long long w[2];
    memcpy(w, &v, 16u);
    if ((w[1] & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7fff000000000000) ||
        ((w[1] & UINT64_C(0x7fffffffffffffff)) == UINT64_C(0x7fff000000000000) && w[0] != 0u))
    {
        printf("%s nan\n", name);
    }
    else
    {
        printf("%s %016llx%016llx\n", name, w[1], w[0]);
    }
}

static void pu128(const char* name, F16U128 v)
{
    printf("%s %016llx%016llx\n", name, (unsigned long long)(v >> 64), (unsigned long long)v);
}

int main(void)
{
    printf("repro %d\n", f16_repro_6814());
    printf("sse2 %d\n", f16_sse2_coexist(3.5f16));
    printf("plain %d\n", f16_plain_helper(7));
    printf("spell %s | %s | %s | %s\n", f16_g_predef_spell_max, f16_g_predef_spell_min,
           f16_g_predef_spell_eps, f16_g_predef_spell_denorm);

    // Representative binary16 encodings: +0, -0, +min_sub, -min_sub, +max_sub, +min_norm,
    // 1.0, -1.0, 1.5, -2.5, 0.1f16, 2048.0, 65504.0, +inf, -inf, qNaN.
    const uint16_t raw_vals[] = {
        0x0000u, 0x8000u, 0x0001u, 0x8001u, 0x03ffu, 0x0400u,
        0x3c00u, 0xbc00u, 0x3e00u, 0xc100u, 0x2e66u, 0x6800u,
        0x7bffu, 0x7c00u, 0xfc00u, 0x7e00u,
    };
    const unsigned nv = (unsigned)(sizeof(raw_vals) / sizeof(raw_vals[0]));
    H vals[16];
    for (unsigned i = 0u; i < nv; i += 1u)
    {
        vals[i] = from_bits(raw_vals[i]);
    }

    char name[64];
    for (unsigned i = 0u; i < nv; i += 1u)
    {
        for (unsigned j = 0u; j < nv; j += 1u)
        {
            snprintf(name, sizeof(name), "add %u %u", i, j);
            ph(name, f16_add(vals[i], vals[j]));
            snprintf(name, sizeof(name), "sub %u %u", i, j);
            ph(name, f16_sub(vals[i], vals[j]));
            snprintf(name, sizeof(name), "mul %u %u", i, j);
            ph(name, f16_mul(vals[i], vals[j]));
            snprintf(name, sizeof(name), "div %u %u", i, j);
            ph(name, f16_div(vals[i], vals[j]));
            printf("cmp %u %u %d%d%d%d%d%d %d%d\n", i, j, f16_eq(vals[i], vals[j]), f16_ne(vals[i], vals[j]),
                   f16_lt(vals[i], vals[j]), f16_le(vals[i], vals[j]), f16_gt(vals[i], vals[j]), f16_ge(vals[i], vals[j]),
                   f16_and(vals[i], vals[j]), f16_or(vals[i], vals[j]));
        }
        snprintf(name, sizeof(name), "neg %u", i);
        ph_exact(name, f16_neg(vals[i]));
        snprintf(name, sizeof(name), "pos %u", i);
        ph_exact(name, f16_pos(vals[i]));
        printf("truth %u %d %d %d %d %d\n", i, f16_not(vals[i]), f16_if(vals[i]),
               (int)f16_to_bool(vals[i]), f16_signbit(vals[i]), f16_uac_int_ovf(vals[i]));
        snprintf(name, sizeof(name), "condh %u", i);
        ph(name, f16_cond_h((int)i & 1, vals[i], 7));
        snprintf(name, sizeof(name), "condf %u", i);
        pf32(name, f16_cond_f((int)i & 1, vals[i], 0.75f));
        snprintf(name, sizeof(name), "elvis %u", i);
        ph(name, f16_elvis(vals[i], 3.5f16));
        snprintf(name, sizeof(name), "tof %u", i);
        pf32(name, f16_to_f(vals[i]));
        snprintf(name, sizeof(name), "tod %u", i);
        pf64(name, f16_to_d(vals[i]));
        snprintf(name, sizeof(name), "told %u", i);
        pld(name, f16_to_ld(vals[i]));
        snprintf(name, sizeof(name), "tof128 %u", i);
        pf128(name, f16_to_f128(vals[i]));
        snprintf(name, sizeof(name), "mixf %u", i);
        pf32(name, f16_mix_float(vals[i], 0.1f));
        snprintf(name, sizeof(name), "mixd %u", i);
        pf64(name, f16_mix_double(0.1, vals[i]));
        snprintf(name, sizeof(name), "mixld %u", i);
        pld(name, f16_mix_ld(vals[i], 1.0L / 3.0L));
        snprintf(name, sizeof(name), "mixf128 %u", i);
        pf128(name, f16_mix_f128(vals[i], 0.1q));
        printf("mixcmp %u %d\n", i, f16_mix_cmp(vals[i], 0.1));
        if (i < 12u)
        {
            // vals[12] = 65504.0f16 would overflow 65504*3 to +inf and make `i *= r` convert +inf to int (UB).
            snprintf(name, sizeof(name), "compound %u", i);
            ph(name, f16_compound(vals[i], 3));
        }
        if (i < 13u)
        {
            snprintf(name, sizeof(name), "incdec %u", i);
            ph(name, f16_incdec(vals[i]));
            snprintf(name, sizeof(name), "atomic %u", i);
            ph(name, f16_atomic_ops(vals[i], 0.5f16));
        }
    }

    // Exact NaN payload preservation across ABI and negation.
    ph_exact("nan_pos", f16_pos(from_bits(0x7e2au)));
    ph_exact("nan_neg", f16_neg(from_bits(0x7e2au)));
    ph_exact("nan_neg2", f16_neg(from_bits(0xfe2au)));

    // Defined float16 -> integer conversions.
    const H ints[] = { 0.0f16, -0.0f16, 1.75f16, -1.75f16, 100.5f16, -100.5f16, 127.0f16, -128.0f16,
                       255.0f16, 2048.0f16, -32768.0f16, 32768.0f16, 65504.0f16, -65504.0f16 };
    for (unsigned i = 0u; i < sizeof(ints) / sizeof(ints[0]); i += 1u)
    {
        const H x = ints[i];
        if (x >= -128.0f16 && x < 128.0f16)
        {
            printf("ts8 %u %d\n", i, (int)f16_to_s8(x));
        }
        if (x >= 0.0f16 && x < 256.0f16)
        {
            printf("tu8 %u %u\n", i, (unsigned)f16_to_u8(x));
        }
        if (x >= -32768.0f16 && x < 32768.0f16)
        {
            printf("ts16 %u %d\n", i, (int)f16_to_s16(x));
        }
        if (x >= 0.0f16)
        {
            printf("tu16 %u %u\n", i, (unsigned)f16_to_u16(x));
            printf("tu32 %u %u\n", i, f16_to_u32(x));
            printf("tu64 %u %llu\n", i, f16_to_u64(x));
            pu128("tu128", f16_to_u128(x));
        }
        printf("ts32 %u %d\n", i, f16_to_s32(x));
        printf("ts64 %u %lld\n", i, f16_to_s64(x));
        pu128("ts128", (F16U128)f16_to_s128(x));
    }

    // Scalar -> _Float16 conversions including round-to-nearest-even ties and double-rounding traps.
    ph("from_s8", f16_from_s8(-128));
    ph("from_u8", f16_from_u8(255));
    ph("from_s16", f16_from_s16(-32768));
    ph("from_u16", f16_from_u16(65535));
    ph("from_s32_2049", f16_from_s32(2049));
    ph("from_s32_2051", f16_from_s32(2051));
    ph("from_s32_65519", f16_from_s32(65519));
    ph("from_s32_65520", f16_from_s32(65520));
    ph("from_s32_min", f16_from_s32(-2147483647 - 1));
    ph("from_u32_65519", f16_from_u32(65519u));
    ph("from_u32_65520", f16_from_u32(65520u));
    ph("from_s64_2049", f16_from_s64(2049LL));
    ph("from_s64_2051", f16_from_s64(2051LL));
    ph("from_s64_min", f16_from_s64(-9223372036854775807LL - 1));
    ph("from_u64_max", f16_from_u64(18446744073709551615ULL));
    ph("from_s128_2049", f16_from_s128(2049));
    ph("from_s128_2051", f16_from_s128(2051));
    ph("from_s128_65519", f16_from_s128(65519));
    ph("from_s128_65520", f16_from_s128(65520));
    ph("from_s128_big", f16_from_s128(-((F16S128)1 << 100)));
    ph("from_u128_65519", f16_from_u128(65519u));
    ph("from_u128_65520", f16_from_u128(65520u));
    ph("from_u128_max", f16_from_u128(~(F16U128)0));
    ph("from_bool0", f16_from_bool(0));
    ph("from_bool1", f16_from_bool(1));

    // Float/double/ld/f128 -> _Float16 ties, subnormals, signed zero, inf, NaN, and double-rounding traps.
    ph("from_f_p0", f16_from_f(0.0f));
    ph("from_f_m0", f16_from_f(-0.0f));
    ph("from_f_tenth", f16_from_f(0.1f));
    ph("from_f_tie0", f16_from_f(0x1.002p0f));
    ph("from_f_tie1", f16_from_f(0x1.006p0f));
    ph("from_f_sub0", f16_from_f(0x1p-25f));
    ph("from_f_sub1", f16_from_f(0x1.0001p-25f));
    ph("from_f_sub_even", f16_from_f(0x1.8p-24f));
    ph("from_f_sub_norm", f16_from_f(0x1p-14f - 0x1p-25f));
    ph("from_f_ovf", f16_from_f(65520.0f));
    ph("from_f_inf", f16_from_f(__builtin_inff()));
    ph("from_f_nan", f16_from_f(__builtin_nanf("")));

    ph("from_d_p0", f16_from_d(0.0));
    ph("from_d_m0", f16_from_d(-0.0));
    ph("from_d_dr_mid", f16_from_d(0x1.0020000000000p0));
    ph("from_d_dr_above", f16_from_d(0x1.0020000000001p0));
    ph("from_d_dr_odd", f16_from_d(0x1.0060000000000p0));
    ph("from_d_dr_sub", f16_from_d(0x1.0000000000001p-25));
    ph("from_d_ovf_below", f16_from_d(65519.99999999999));
    ph("from_d_ovf_at", f16_from_d(65520.0));

    ph("from_ld_dr_mid", f16_from_ld(0x1.0020000000000000p0L));
    ph("from_ld_dr_above", f16_from_ld(0x1.0020000000000002p0L));
    ph("from_ld_sub", f16_from_ld(0x1p-24L));
    ph("from_ld_ovf", f16_from_ld(65520.0L));

    ph("from_f128_dr_mid", f16_from_f128(0x1.0020000000000000000000000000p0q));
    ph("from_f128_dr_above", f16_from_f128(0x1.0020000000000000000000000001p0q));
    ph("from_f128_sub", f16_from_f128(0x1p-24q));
    ph("from_f128_ovf", f16_from_f128(65520.0q));

    for (int i = 0; i < 34; i += 1)
    {
        snprintf(name, sizeof(name), "global %d", i);
        ph(name, f16_globals(i));
    }
    ph("locals1", f16_locals(5));
    ph("locals2", f16_locals(-3));
    printf("generic %d\n", f16_generic(1.0f16, 2.0f, 3.0, 4, 5u));

    H arr[4] = { 1.5f16, 2.5f16, -3.25f16, 0.5f16 };
    ph("ptr", f16_ptr(arr, 4));
    ph("ptr0", arr[0]);
    ph("ptr1", arr[1]);

    ph("many", f16_many(1.0f16, 2.0f16, 3.0f16, 4.0f16, 5.0f16, 6.0f16, 7.0f16, 8.0f16, 9.0f16, 0.5f16));
    ph("mixed", f16_mixed_args(3, 1.5f16, 2.5, 0.25f16, 7, 0.5f, 0.5f16));
    pf64("stackmix", f16_stack_mix(1, 2, 3, 4, 5, 6, 7, 0.5f16, 9.0f16, 10));
    ph("va7", f16_sum_va(7, (H)1, 2.0, 3, 0.5f16, 5.0, 6, (H)7));
    ph("va13", f16_sum_va(13, 1.0f16, 1.0, 1, 2.0f16, 2.0, 2, 3.0f16, 3.0, 3, 4.0f16, 4.0, 4, 5.0f16));

    struct F16H1 s1 = f16_s_h1((struct F16H1){ 1.25f16 });
    ph("s_h1", s1.a);
    struct F16H3 s3 = f16_s_h3((struct F16H3){ 1.0f16, 2.5f16, 3.0f16 });
    ph("s_h3_a", s3.a);
    ph("s_h3_b", s3.b);
    ph("s_h3_c", s3.c);
    struct F16H4 s4 = f16_s_h4((struct F16H4){ { 1.0f16, 2.0f16, 3.0f16, 4.0f16 } });
    ph("s_h4_0", s4.a[0]);
    ph("s_h4_3", s4.a[3]);
    struct F16H5 s5 = f16_s_h5((struct F16H5){ { 1.0f16, 2.0f16, 3.0f16, 4.0f16, 5.0f16 } });
    ph("s_h5_0", s5.a[0]);
    ph("s_h5_4", s5.a[4]);
    struct F16H8 s8 = f16_s_h8((struct F16H8){ { 1, 2, 3, 4, 5, 6, 7, 8 } });
    ph("s_h8_0", s8.a[0]);
    ph("s_h8_7", s8.a[7]);
    struct F16H9 s9 = f16_s_h9((struct F16H9){ { 1, 2, 3, 4, 5, 6, 7, 8, 9 } });
    ph("s_h9_0", s9.a[0]);
    ph("s_h9_8", s9.a[8]);
    struct F16IntHalf sih = f16_s_ih((struct F16IntHalf){ 3, 0.5f16 });
    printf("s_ih %d\n", sih.a);
    ph("s_ih_b", sih.b);
    struct F16LongHalf slh = f16_s_lh((struct F16LongHalf){ 10, 1.5f16 });
    printf("s_lh %ld\n", slh.a);
    ph("s_lh_b", slh.b);
    struct F16HalfLong shl = f16_s_hl((struct F16HalfLong){ 2.5f16, 4 });
    printf("s_hl %ld\n", shl.b);
    ph("s_hl_a", shl.a);

    ph("callers", f16_callers(11));
    ph("callers_ext", f16_callers_ext(11));
    return 0;
}
