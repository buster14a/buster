// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of builtins.c; the values suite builds this with clang.
#include <math.h>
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
int bi_nans_types(void);
float bi_nansf_return(void);
double bi_nans_return(void);
long double bi_nansl_return(void);
void bi_nans_bits(unsigned*, unsigned long long*, unsigned char*);
void bi_nans_forms(unsigned*, unsigned long long*, unsigned char*);
int bi_nans_fenv(void);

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
    printf("%u %u %llu %llu\n", bi_rotl32(0x80000001u, 32), bi_rotr32(3u, 33),
           bi_rotl64(0x8000000000000001ull, 65), bi_rotr64(3ull, 64));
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
    unsigned nans_f[3] = {0};
    unsigned long long nans_d[3] = {0};
    unsigned char nans_ld[48] = {0};
    const size_t ld_bytes = sizeof(long double) == 16u ? 10u : sizeof(long double);
    printf("nans %d %d\n", bi_nans_types(), bi_nans_fenv());
    bi_nans_bits(nans_f, nans_d, nans_ld);
    printf("nans_bits %08x %08x %016llx %016llx ", nans_f[0], nans_f[1], nans_d[0], nans_d[1]);
    for (size_t i = 0; i < 2u * ld_bytes; i++)
    {
        printf("%02x", nans_ld[i]);
    }
    printf("\n");
    memset(nans_f, 0, sizeof nans_f);
    memset(nans_d, 0, sizeof nans_d);
    memset(nans_ld, 0, sizeof nans_ld);
    bi_nans_forms(nans_f, nans_d, nans_ld);
    printf("nans_forms %08x %08x %08x %016llx %016llx %016llx ", nans_f[0], nans_f[1], nans_f[2], nans_d[0], nans_d[1], nans_d[2]);
    for (size_t i = 0; i < 3u * ld_bytes; i++)
    {
        printf("%02x", nans_ld[i]);
    }
    printf("\n");
    {
        const float rf = bi_nansf_return();
        const double rd = bi_nans_return();
        const long double rld = bi_nansl_return();
        unsigned rf_bits = 0u;
        unsigned long long rd_bits = 0ull;
        unsigned char rld_bits[16] = {0};
        memcpy(&rf_bits, &rf, 4u);
        memcpy(&rd_bits, &rd, 8u);
        memcpy(rld_bits, &rld, ld_bytes);
        printf("nans_return %08x %016llx ", rf_bits, rd_bits);
        for (size_t i = 0; i < ld_bytes; i++)
        {
            printf("%02x", rld_bits[i]);
        }
        printf("\n");
    }
    return 0;
}
