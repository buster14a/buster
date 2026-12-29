// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of builtins.c; the values suite builds this with clang.
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int bi_expect(int);
int bi_clz(unsigned);
int bi_clzll(unsigned long long);
int bi_ctz(unsigned);
int bi_ctzll(unsigned long long);
int bi_popcount(unsigned);
int bi_popcountl(unsigned long);
int bi_popcountll(unsigned long long);
int bi_bswap16(unsigned short);
unsigned bi_bswap32(unsigned);
unsigned long long bi_bswap64(unsigned long long);
unsigned bi_rotl32(unsigned, int);
unsigned long long bi_rotl64(unsigned long long, int);
unsigned bi_rotr32(unsigned, int);
unsigned long long bi_rotr64(unsigned long long, int);
int bi_floor_ceil(void);
struct bi_bits
{
    int a : 7;
    int b : 9;
};
double bi_floor_of(int, int, unsigned long, float, long double, struct bi_bits);
double bi_ceil_of(int, int, unsigned long, float, long double, struct bi_bits);
int bi_infs(void);
int bi_offsetof(void);
int bi_va_list_size(void);
int bi_va(int, ...);
int bi_atomic(void);
int bi_trap_unreachable(int);
int bi_typeof(int);
int bi_signbit_double(double);
int bi_signbit_float(float);
int bi_signbit_long_double(long double);
int bi_signbit_direct(double, float, long double);
int bi_signbit_effects(void);
int bi_signbit_consts(void);
float bi_powif(float, int);
double bi_powi(double, int);
long double bi_powil(long double, int);
double bi_powi_conv(int, unsigned long, float, double, long double, struct bi_bits);
int bi_powi_effects(void);

static unsigned bi_f32_bits(float x)
{
    unsigned u = 0;
    memcpy(&u, &x, 4);
    return u;
}

static unsigned long long bi_f64_bits(double x)
{
    unsigned long long u = 0;
    memcpy(&u, &x, 8);
    return u;
}

static void bi_f80_bits(long double x, unsigned long long* mant, unsigned short* exp)
{
    unsigned char raw[16] = { 0 };
    memcpy(raw, &x, 10);
    memcpy(mant, raw, 8);
    memcpy(exp, raw + 8, 2);
}

int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d %u %llu %u %llu %u %llu %d %d %d %d %d %d %d %d\n",
           bi_expect(4), bi_clz(0x10u), bi_clzll(0x100000000ull), bi_ctz(0x20u), bi_ctzll(0x200000000ull),
           bi_popcount(0xf0u), bi_popcountl(0xf0ul), bi_popcountll(0xf00f00full),
           bi_bswap16(0x1234), bi_bswap32(0x12345678u), bi_bswap64(0x123456789abcdef0ull),
           bi_rotl32(0x80000001u, 1), bi_rotl64(0x8000000000000001ull, 4),
           bi_rotr32(0x80000001u, 1), bi_rotr64(0x8000000000000001ull, 4),
           bi_floor_ceil(), bi_infs(), bi_offsetof(), bi_va_list_size(),
           bi_va(1, 2, 3), bi_atomic(), bi_trap_unreachable(5), bi_typeof(7));
    const double ds[] = {-0.0, 0.0, -1.5, 1.5, -1e-320, 1e-320, -INFINITY, INFINITY, -NAN, NAN};
    const float fs[] = {-0.0f, 0.0f, -1.5f, 1.5f, -1e-40f, 1e-40f, -INFINITY, INFINITY, -NAN, NAN};
    const long double lds[] = {-0.0L, 0.0L, -1.5L, 1.5L, -1e-4900L, 1e-4900L, -INFINITY, INFINITY, -NAN, NAN};
    for (int i = 0; i < 10; i++)
    {
        printf("%d%d%d", bi_signbit_double(ds[i]), bi_signbit_float(fs[i]), bi_signbit_long_double(lds[i]));
    }
    printf(" %d %d %d %d %d\n", bi_signbit_direct(-0.0, -0.0f, -0.0L),
           bi_signbit_direct(1.5, 1.5f, 1.5L), bi_signbit_direct(-1.5, 1.5f, -2.5L),
           bi_signbit_effects(), bi_signbit_consts());
    for (int kind = 0; kind < 5; kind++)
    {
        const struct bi_bits s = {1, -9};
        printf("%.17g %.17g ", bi_floor_of(kind, -70000, 0xfedcba9876543210ul, 2.75f, 5.25L, s), bi_ceil_of(kind, 7, 9, -2.75f, 5.25L, s));
    }
    printf("\n");
    const double pxs[] = { 0.0, -0.0, 1.0, -1.0, 2.0, -2.0, 0.5, 3.0, -3.0, INFINITY, -INFINITY, NAN };
    const int pks[] = { 0, 1, -1, 2, -2, 3, -3, INT_MAX, INT_MIN, INT_MIN + 1 };
    for (int i = 0; i < 12; i++)
    {
        for (int j = 0; j < 10; j++)
        {
            const float rf = bi_powif((float)pxs[i], pks[j]);
            const double rd = bi_powi(pxs[i], pks[j]);
            const long double rl = bi_powil((long double)pxs[i], pks[j]);
            unsigned long long lm = 0;
            unsigned short le = 0;
            bi_f80_bits(rl, &lm, &le);
            printf("%08x %016llx %04x:%016llx ", bi_f32_bits(rf), bi_f64_bits(rd), (unsigned)le, lm);
        }
    }
    const struct bi_bits pbf = { -3, 2 };
    printf("\n%016llx %d\n", bi_f64_bits(bi_powi_conv(3, 8ul, 1.5f, -3.9, 2.0L, pbf)), bi_powi_effects());
    return 0;
}
