// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of builtins.c; the values suite builds this with clang.
#include <math.h>
#include <stdio.h>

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
unsigned bi_nan_f_bits(int, const char*, void*);
unsigned long long bi_nan_d_bits(int, const char*, void*);
void bi_nan_l_bits(int, const char*, void*, unsigned long long*, unsigned short*);
int bi_nan_meta(void);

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
    char tag_buf[] = "0x34";
    for (int k = 0; k < 38; k++)
    {
        printf("%08x%s", bi_nan_f_bits(k, "0x33", tag_buf), k == 37 ? "\n" : " ");
    }
    for (int k = 0; k < 48; k++)
    {
        printf("%016llx%s", bi_nan_d_bits(k, "0x44", tag_buf), k == 47 ? "\n" : " ");
    }
    for (int k = 0; k < 42; k++)
    {
        unsigned long long lo = 0ull;
        unsigned short hi = 0u;
        bi_nan_l_bits(k, "0x55", tag_buf, &lo, &hi);
        printf("%04x:%016llx%s", (unsigned)hi, lo, k == 41 ? "\n" : " ");
    }
    printf("nan_meta %d\n", bi_nan_meta());
    return 0;
}
