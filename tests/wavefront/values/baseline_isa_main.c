// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for baseline_isa.c.
#include <fenv.h>
#include <stdio.h>
#include <string.h>

typedef unsigned long long U64;
typedef long long S64;

void cmp_s1(const S64* a, const S64* b, S64* o);
void cmp_s2(const S64* a, const S64* b, S64* o);
void cmp_s4(const S64* a, const S64* b, S64* o);
void cmp_s8(const S64* a, const S64* b, S64* o);
void cmp_u1(const U64* a, const U64* b, S64* o);
void cmp_u2(const U64* a, const U64* b, S64* o);
void cmp_u4(const U64* a, const U64* b, S64* o);
void cmp_u8(const U64* a, const U64* b, S64* o);
void mul_u1(const unsigned* a, const unsigned* b, unsigned* o);
void mul_u2(const unsigned* a, const unsigned* b, unsigned* o);
void mul_u4(const unsigned* a, const unsigned* b, unsigned* o);
void mul_u8(const unsigned* a, const unsigned* b, unsigned* o);
void mul_u16(const unsigned* a, const unsigned* b, unsigned* o);
int count32(unsigned x);
int count64(unsigned long x);
int count64ll(U64 x);
U64 count_deep(U64 a, U64 b, U64 c);
int count_places(U64 a, U64 b, int* out);
U64 count_assign(U64 a, U64 b, U64 c, U64 d, int e, U64* p);
double floor_of(double x);
double ceil_of(double x);
double rounded_apart(double x, float y);

// Halves that are zero, one, all ones and on either side of the sign bit, in both places.
static const unsigned halves[8] = { 0u, 1u, 2u, 0x7FFFFFFFu, 0x80000000u, 0x80000001u, 0xFFFFFFFEu, 0xFFFFFFFFu };

static U64 hash = 14695981039346656037ull;

static U64 bits(double x)
{
    U64 result;
    memcpy(&result, &x, sizeof(result));
    return result;
}

static void add(U64 v)
{
    hash = (hash ^ v) * 1099511628211ull;
    hash ^= hash >> 29;
}

int main(void)
{
    static void (*const cs[4])(const S64*, const S64*, S64*) = { cmp_s1, cmp_s2, cmp_s4, cmp_s8 };
    static void (*const cu[4])(const U64*, const U64*, S64*) = { cmp_u1, cmp_u2, cmp_u4, cmp_u8 };
    static void (*const mu[5])(const unsigned*, const unsigned*, unsigned*) = { mul_u1, mul_u2, mul_u4, mul_u8, mul_u16 };
    U64 v[64];
    for (int i = 0; i < 64; i++)
    {
        v[i] = (U64)halves[i / 8] << 32 | halves[i % 8];
    }
    // Every pair of the 64 values, in every lane.
    for (int w = 0; w < 4; w++)
    {
        for (int sign = 0; sign < 2; sign++)
        {
            for (int i = 0; i < 64; i++)
            {
                for (int j = 0; j < 64; j++)
                {
                    U64 a[8], b[8];
                    S64 sa[8], sb[8], o[48];
                    for (int k = 0; k < 1 << w; k++)
                    {
                        a[k] = v[(i + 5 * k) % 64];
                        b[k] = v[(j + 11 * k) % 64];
                        sa[k] = (S64)a[k];
                        sb[k] = (S64)b[k];
                    }
                    if (sign)
                    {
                        cs[w](sa, sb, o);
                    }
                    else
                    {
                        cu[w](a, b, o);
                    }
                    for (int k = 0; k < 6 << w; k++)
                    {
                        add((U64)o[k]);
                    }
                }
            }
            printf("compare %d %d %llx\n", 1 << w, sign, hash);
        }
    }
    for (int w = 0; w < 5; w++)
    {
        for (unsigned i = 0; i < 256; i++)
        {
            unsigned a[16], b[16], o[16];
            for (unsigned k = 0; k < 1u << w; k++)
            {
                a[k] = halves[(i + k) % 8] + (i >> 6) * 0x01234567u;
                b[k] = halves[(i / 8 + 3 * k) % 8] - k * 0x00010203u;
            }
            mu[w](a, b, o);
            for (unsigned k = 0; k < 1u << w; k++)
            {
                add(o[k]);
            }
        }
        printf("multiply %d %llx\n", 1 << w, hash);
    }
    // One bit, the bits below it, and mixed ones.
    U64 mixed = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i <= 64; i++)
    {
        const U64 one = i < 64 ? 1ull << i : 0;
        const U64 low = one - 1;
        int out[5];
        mixed = mixed * 6364136223846793005ull + 1442695040888963407ull;
        printf("count %d %d %d %d %d %d %d", count32((unsigned)one), count32((unsigned)low), count64(one), count64(low),
               count64ll(low), count32((unsigned)(mixed >> 13)), count64ll(mixed));
        const int sum = count_places(mixed, low, out);
        printf(" %llx %d %d %d %d %d %d", count_deep(mixed, low, ~mixed), sum, out[0], out[1], out[2], out[3], out[4]);
        U64 stored = 0;
        const U64 beside = count_assign(mixed, low, one, ~mixed >> 9, i, &stored);
        printf(" %llx %llx\n", beside, stored);
    }
    // Zero, the smallest value, halves, neighbours of 1, of 2^51 to 2^53 and of 2^63, the largest value, infinity,
    // a quiet NaN and two signaling ones, which come back quiet and raise FE_INVALID.
    static const U64 edges[] = {
        0x0000000000000000ull, 0x0000000000000001ull, 0x000FFFFFFFFFFFFFull, 0x3FDFFFFFFFFFFFFFull, 0x3FE0000000000000ull,
        0x3FE0000000000001ull, 0x3FEFFFFFFFFFFFFFull, 0x3FF0000000000000ull, 0x3FF0000000000001ull, 0x3FF8000000000000ull,
        0x4004000000000000ull, 0x41DFFFFFFFE00000ull, 0x431FFFFFFFFFFFFFull, 0x4320000000000001ull, 0x432FFFFFFFFFFFFFull,
        0x4330000000000000ull, 0x4330000000000001ull, 0x4340000000000001ull, 0x43DFFFFFFFFFFFFFull, 0x43E0000000000000ull,
        0x7FEFFFFFFFFFFFFFull, 0x7FF0000000000000ull, 0x7FF8000000000123ull, 0x7FF0000000000001ull, 0x7FF4000000000123ull,
    };
    static const int modes[4] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    for (int m = 0; m < 4; m++)
    {
        for (unsigned i = 0; i < 2 * sizeof(edges) / sizeof(edges[0]); i++)
        {
            const U64 e = edges[i / 2] | (U64)(i % 2) << 63;
            double x;
            memcpy(&x, &e, sizeof(x));
            fesetround(modes[m]);
            feclearexcept(FE_ALL_EXCEPT);
            const double f = floor_of(x);
            const double c = ceil_of(x);
            const int raised = fetestexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW) != 0;
            fesetround(FE_TONEAREST);
            printf("round %d %llx %llx %llx %d\n", m, e, bits(f), bits(c), raised);
        }
    }
    for (int i = -40; i < 40; i++)
    {
        printf("apart %g\n", rounded_apart(i * 0.375, (float)i * 0.3f));
    }
    return 0;
}
