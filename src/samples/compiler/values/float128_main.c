// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for float128.c (#5600): prints the bits of every binary128 result.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef __float128 Q;
typedef __int128 F128S128;
typedef unsigned __int128 F128U128;

struct F128Pair
{
    int tag;
    Q value;
    double d;
};

struct F128One
{
    Q v;
};

Q f128_add(Q a, Q b);
Q f128_sub(Q a, Q b);
Q f128_mul(Q a, Q b);
Q f128_div(Q a, Q b);
Q f128_neg(Q a);
Q f128_pos(Q a);
int f128_eq(Q a, Q b);
int f128_ne(Q a, Q b);
int f128_lt(Q a, Q b);
int f128_le(Q a, Q b);
int f128_gt(Q a, Q b);
int f128_ge(Q a, Q b);
int f128_not(Q a);
int f128_and(Q a, Q b);
int f128_or(Q a, Q b);
int f128_if(Q a);
_Bool f128_to_bool(Q a);
Q f128_cond(int c, Q a, double b);
Q f128_from_s8(signed char x);
Q f128_from_u8(unsigned char x);
Q f128_from_s16(short x);
Q f128_from_u16(unsigned short x);
Q f128_from_s32(int x);
Q f128_from_u32(unsigned int x);
Q f128_from_s64(long long x);
Q f128_from_u64(unsigned long long x);
Q f128_from_s128(F128S128 x);
Q f128_from_u128(F128U128 x);
Q f128_from_f(float x);
Q f128_from_d(double x);
Q f128_from_ld(long double x);
Q f128_from_bool(_Bool x);
signed char f128_to_s8(Q x);
unsigned char f128_to_u8(Q x);
short f128_to_s16(Q x);
unsigned short f128_to_u16(Q x);
int f128_to_s32(Q x);
unsigned int f128_to_u32(Q x);
long long f128_to_s64(Q x);
unsigned long long f128_to_u64(Q x);
F128S128 f128_to_s128(Q x);
F128U128 f128_to_u128(Q x);
float f128_to_f(Q x);
double f128_to_d(Q x);
long double f128_to_ld(Q x);
Q f128_mix_ld(Q a, long double b);
Q f128_mix_int(Q a, int b);
Q f128_mix_double(double a, Q b);
int f128_mix_cmp(Q a, double b);
Q f128_compound(Q a, int n);
Q f128_incdec(Q a);
Q f128_locals(int k);
Q f128_globals(int i);
int f128_sizeof_macro(void);
int f128_generic(Q a, long double b);
Q f128_ptr(Q* p, int n);
Q f128_many(Q a0, Q a1, Q a2, Q a3, Q a4, Q a5, Q a6, Q a7, Q a8, Q a9);
Q f128_mixed_args(int a, Q b, double c, Q d, long e, float f, Q g);
double f128_stack_mix(double d0, double d1, double d2, double d3, double d4, double d5, double d6, Q q7, Q q8, double d9);
Q f128_sum_va(int n, ...);
struct F128One f128_one(struct F128One s);
struct F128Pair f128_pair(struct F128Pair p);
Q f128_callers(int k);
Q f128_callers_ext(int k);
int f128_rel(Q a, Q b);
int f128_rel_mix(Q a, double d, long double ld, int i, F128S128 s128, int* ca, int* cb);

Q f128_h_mixed(int a, Q b, double c, Q d, long e, float f, Q g)
{
    return b * a + d * c + e + f + g;
}

Q f128_h_many(Q a0, Q a1, Q a2, Q a3, Q a4, Q a5, Q a6, Q a7, Q a8, Q a9)
{
    return a0 - a1 + a2 - a3 + a4 - a5 + a6 - a7 + a8 - a9 * 3;
}

Q f128_h_sum_va(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    Q s = 0;
    for (int i = 0; i < n; i++)
    {
        if ((i % 3) == 1)
        {
            s += va_arg(ap, double);
        }
        else if ((i % 3) == 2)
        {
            s += va_arg(ap, int);
        }
        else
        {
            s += va_arg(ap, Q);
        }
    }
    va_end(ap);
    return s;
}

struct F128One f128_h_one(struct F128One s)
{
    s.v = -s.v * 2;
    return s;
}

static void pq(const char* name, Q v)
{
    unsigned long long w[2];
    memcpy(w, &v, 16u);
    printf("%s %016llx%016llx\n", name, w[1], w[0]);
}

static void pld(const char* name, long double v)
{
    unsigned long long lo = 0u;
    unsigned short hi = 0u;
    memcpy(&lo, &v, 8u);
    memcpy(&hi, (const char*)&v + 8, 2u);
    printf("%s %04x%016llx\n", name, hi, lo);
}

static void pu128(const char* name, F128U128 v)
{
    printf("%s %016llx%016llx\n", name, (unsigned long long)(v >> 64), (unsigned long long)v);
}

int main(void)
{
    const Q vals[] = { 0, -0.0q, 1, -1, 0.1q, 1.0q / 3, 1e300q * 1e300q, -2.5q, 1e-4940q, 4294967296.75q,
                       -9223372036854775808.0q, 18446744073709551615.0q, 170141183460469231731687303715884105727.0q,
                       1e4932q * 10, 0.0q / 0.0q };
    const unsigned nv = (unsigned)(sizeof(vals) / sizeof(vals[0]));
    char name[64];
    for (unsigned i = 0u; i < nv; i += 1u)
    {
        for (unsigned j = 0u; j < nv; j += 1u)
        {
            snprintf(name, sizeof(name), "add %u %u", i, j);
            pq(name, f128_add(vals[i], vals[j]));
            snprintf(name, sizeof(name), "sub %u %u", i, j);
            pq(name, f128_sub(vals[i], vals[j]));
            snprintf(name, sizeof(name), "mul %u %u", i, j);
            pq(name, f128_mul(vals[i], vals[j]));
            snprintf(name, sizeof(name), "div %u %u", i, j);
            pq(name, f128_div(vals[i], vals[j]));
            printf("cmp %u %u %d%d%d%d%d%d %d%d %d\n", i, j, f128_eq(vals[i], vals[j]), f128_ne(vals[i], vals[j]),
                   f128_lt(vals[i], vals[j]), f128_le(vals[i], vals[j]), f128_gt(vals[i], vals[j]), f128_ge(vals[i], vals[j]),
                   f128_and(vals[i], vals[j]), f128_or(vals[i], vals[j]), f128_rel(vals[i], vals[j]));
        }
        snprintf(name, sizeof(name), "neg %u", i);
        pq(name, f128_neg(vals[i]));
        snprintf(name, sizeof(name), "pos %u", i);
        pq(name, f128_pos(vals[i]));
        printf("truth %u %d %d %d\n", i, f128_not(vals[i]), f128_if(vals[i]), (int)f128_to_bool(vals[i]));
        snprintf(name, sizeof(name), "cond %u", i);
        pq(name, f128_cond((int)i & 1, vals[i], 0.75));
        printf("to %u %d %u %d %u %d %u %lld %llu\n", i, f128_to_s8(vals[i] / 1e300q), f128_to_u8(vals[i] / 1e300q),
               f128_to_s16(vals[i] / 1e300q), f128_to_u16(vals[i] / 1e300q), f128_to_s32(vals[i] / 1e300q),
               f128_to_u32(vals[i] / 1e300q), f128_to_s64(vals[i] / 1e300q), f128_to_u64(vals[i] / 1e300q));
        snprintf(name, sizeof(name), "tof %u", i);
        pq(name, (Q)f128_to_f(vals[i]));
        snprintf(name, sizeof(name), "tod %u", i);
        pq(name, (Q)f128_to_d(vals[i]));
        snprintf(name, sizeof(name), "told %u", i);
        pld(name, f128_to_ld(vals[i]));
        snprintf(name, sizeof(name), "mixld %u", i);
        pq(name, f128_mix_ld(vals[i], 1.0L / 3));
        if (vals[i] == vals[i])
        {
            // clang folds b - a * b into b + -a * b, which gives a NaN operand the other sign.
            snprintf(name, sizeof(name), "mixint %u", i);
            pq(name, f128_mix_int(vals[i], -7));
        }
        snprintf(name, sizeof(name), "mixd %u", i);
        pq(name, f128_mix_double(0.1, vals[i]));
        printf("mixcmp %u %d\n", i, f128_mix_cmp(vals[i], 0.1));
        snprintf(name, sizeof(name), "compound %u", i);
        pq(name, f128_compound(vals[i] / 1e300q, 5));
        snprintf(name, sizeof(name), "incdec %u", i);
        pq(name, f128_incdec(vals[i]));
    }
    const Q ints[] = { 0, 1.75q, -1.75q, 100.5q, -100.5q, 65535.9q, 2147483647.5q, -2147483648.0q, 4294967295.0q,
                       9223372036854775807.0q, 18446744073709551615.0q, 1e30q, -1e30q };
    for (unsigned i = 0u; i < sizeof(ints) / sizeof(ints[0]); i += 1u)
    {
        const Q x = ints[i];
        if (x >= -128 && x < 128)
        {
            printf("ts8 %u %d\n", i, f128_to_s8(x));
        }
        if (x >= 0 && x < 256)
        {
            printf("tu8 %u %u\n", i, f128_to_u8(x));
        }
        if (x >= -32768 && x < 32768)
        {
            printf("ts16 %u %d\n", i, f128_to_s16(x));
        }
        if (x >= 0 && x < 65536)
        {
            printf("tu16 %u %u\n", i, f128_to_u16(x));
        }
        if (x >= -2147483648.0q && x < 2147483648.0q)
        {
            printf("ts32 %u %d\n", i, f128_to_s32(x));
        }
        if (x >= 0 && x < 4294967296.0q)
        {
            printf("tu32 %u %u\n", i, f128_to_u32(x));
        }
        if (x >= -9223372036854775808.0q && x < 9223372036854775808.0q)
        {
            printf("ts64 %u %lld\n", i, f128_to_s64(x));
        }
        if (x >= 0 && x < 18446744073709551616.0q)
        {
            printf("tu64 %u %llu\n", i, f128_to_u64(x));
        }
        pu128("ts128", (F128U128)f128_to_s128(x));
        if (x >= 0)
        {
            pu128("tu128", f128_to_u128(x));
        }
    }
    pq("from_s8", f128_from_s8(-128));
    pq("from_u8", f128_from_u8(255));
    pq("from_s16", f128_from_s16(-32768));
    pq("from_u16", f128_from_u16(65535));
    pq("from_s32", f128_from_s32(-2147483647 - 1));
    pq("from_u32", f128_from_u32(4294967295u));
    pq("from_s64", f128_from_s64(-9223372036854775807LL - 1));
    pq("from_s64b", f128_from_s64(1234567890123456789LL));
    pq("from_u64", f128_from_u64(18446744073709551615ULL));
    pq("from_u64b", f128_from_u64(9223372036854775809ULL));
    pq("from_s128", f128_from_s128(-((F128S128)1 << 126) - 12345));
    pq("from_u128", f128_from_u128(~(F128U128)0));
    pq("from_f", f128_from_f(0.1f));
    pq("from_d", f128_from_d(0.1));
    pq("from_ld", f128_from_ld(0.1L));
    pq("from_ld_den", f128_from_ld(0x1p-16440L));
    pq("from_bool", f128_from_bool(1));
    for (int i = 0; i < 13; i += 1)
    {
        snprintf(name, sizeof(name), "global %d", i);
        pq(name, f128_globals(i));
    }
    pq("locals", f128_locals(5));
    pq("locals2", f128_locals(-3));
    printf("generic %d %d\n", f128_generic(1, 2), f128_sizeof_macro());
    Q arr[4] = { 1.5q, 2.5q, -3.25q, 0.1q };
    pq("ptr", f128_ptr(arr, 4));
    pq("ptr0", arr[0]);
    pq("ptr1", arr[1]);
    pq("many", f128_many(1, 2, 3, 4, 5, 6, 7, 8, 9, 0.1q));
    pq("mixed", f128_mixed_args(3, 1.5q, 2.5, 0.125q, 7, 0.5f, 0.1q));
    printf("stackmix %.17g\n", f128_stack_mix(1, 2, 3, 4, 5, 6, 7, 0.1q, 9, 10));
    pq("va", f128_sum_va(7, (Q)1, 2.0, 3, 0.1q, 5.0, 6, (Q)7));
    pq("va13", f128_sum_va(13, 1.0q, 1.0, 1, 2.0q, 2.0, 2, 3.0q, 3.0, 3, 4.0q, 4.0, 4, 5.0q));
    struct F128One one = { 0.1q };
    pq("one", f128_one(one).v);
    struct F128Pair pair = { 3, 0.1q, 0.5 };
    const struct F128Pair pr = f128_pair(pair);
    pq("pair", pr.value);
    printf("pair %d %g\n", pr.tag, pr.d);
    pq("callers", f128_callers(11));
    pq("callers_ext", f128_callers_ext(11));
    int rca = 0;
    int rcb = 0;
    const int rm0 = f128_rel_mix(1.0q / 3, 1.0 / 3, 1.0L / 3, 0, -((F128S128)1 << 80), &rca, &rcb);
    const int rm1 = f128_rel_mix(0.0q / 0.0q, 1.0, 1.0L, 1, 1, &rca, &rcb);
    printf("relmix %d %d %d %d\n", rm0, rm1, rca, rcb);
    return 0;
}
