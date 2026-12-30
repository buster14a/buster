// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of array_param.c for three seeds (#5531); the values suite builds this with clang.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

uint32_t ap_plain(int32_t a, const uint8_t t[16], size_t i, uint32_t b);
uint32_t ap_static(int32_t a, const uint8_t t[static 16], size_t i, uint32_t b);
uint32_t ap_static_simple(const uint8_t t[static 16], size_t i);
uint32_t ap_qualifiers(const uint8_t a[16], const uint8_t b[16], const uint8_t c[16], const uint8_t d[16], const uint8_t e[16], const uint8_t f[16]);
uint32_t ap_const(int32_t a, const uint8_t t[const 16], size_t i, uint32_t b);
uint32_t ap_restrict(int32_t a, const uint8_t t[restrict 16], size_t i, uint32_t b);
uint32_t ap_volatile(int32_t a, const uint8_t t[volatile 16], size_t i, uint32_t b);
uint32_t ap_static_const_restrict(int32_t a, const uint8_t t[static const restrict 16], size_t i, uint32_t b);
uint32_t ap_const_static(int32_t a, const uint8_t t[const static 16], size_t i, uint32_t b);
uint32_t ap_restrict_static(int32_t a, const uint8_t t[restrict static 24], size_t i, uint32_t b);
uint32_t ap_static_volatile_const(int32_t a, const uint8_t t[static volatile const 16], size_t i, uint32_t b);
uint32_t ap_static_expr(int32_t a, const uint8_t t[static sizeof(uint64_t) * 2], size_t i, uint32_t b);
uint32_t ap_unnamed_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b);
uint32_t ap_2d(int32_t a, const uint8_t t[static 8][4], size_t i, uint32_t b);
uint32_t ap_multi(int32_t a, const uint8_t x[static 16], int32_t b, const int16_t y[const 12], size_t i, const uint32_t z[restrict static 10], uint64_t tail);
uint64_t ap_many(const uint8_t t[static 16], int32_t a, uint32_t b, int64_t c, uint32_t d, uint32_t e, uint32_t f, size_t i, uint64_t g);
double ap_mix(int32_t a, const uint8_t t[const 16], double x, size_t i, float y, uint32_t b);
uint32_t ap_ptr_array(int32_t a, const uint16_t (*p)[3], size_t i, int32_t b);
uint32_t ap_proto_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b);
uint32_t ap_star_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b);
uint32_t ap_sizeof(uint8_t a, const uint8_t t[][3], const uint16_t* p, const uint8_t u[][2][3], size_t i);

uint32_t ap_star_callee(int32_t a, const uint8_t t[16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 73u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_const_star_callee(int32_t a, const uint8_t t[16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 79u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_unnamed_callee(int32_t a, const uint8_t t[16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 83u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

int main(void)
{
    uint8_t bytes[64];
    int16_t words[32];
    uint32_t longs[32];
    uint8_t grid[8][4];
    uint16_t rows[2][3];
    for (size_t k = 0; k < 64u; k += 1u)
    {
        bytes[k] = (uint8_t)((k * 37u + 11u) & 0xffu);
    }
    for (size_t k = 0; k < 32u; k += 1u)
    {
        words[k] = (int16_t)((int32_t)k * 101 - 731);
        longs[k] = (uint32_t)(k * UINT32_C(2654435761));
    }
    for (size_t r = 0; r < 8u; r += 1u)
    {
        for (size_t c = 0; c < 4u; c += 1u)
        {
            grid[r][c] = (uint8_t)(r * 16u + c * 3u + 1u);
        }
    }
    for (size_t r = 0; r < 2u; r += 1u)
    {
        for (size_t c = 0; c < 3u; c += 1u)
        {
            rows[r][c] = (uint16_t)(r * 4096u + c * 513u + 7u);
        }
    }
    const double x = 1.25;
    const float y = -2.5f;
    for (int32_t seed = 0; seed < 3; seed += 1)
    {
        const int32_t a = seed * 7 - 5;
        const uint32_t b = (uint32_t)seed * 1000003u + 17u;
        const size_t i = (size_t)seed * 13u + 3u;
        const int32_t sb = seed * 11 - 3;
        printf("seed %d plain %u static %u simple %u const %u restrict %u volatile %u scr %u cs %u rs %u svc %u expr %u unnamed %u 2d %u\n",
               seed,
               ap_plain(a, bytes, i, b),
               ap_static(a, bytes, i, b),
               ap_static_simple(bytes, i),
               ap_const(a, bytes, i, b),
               ap_restrict(a, bytes, i, b),
               ap_volatile(a, bytes, i, b),
               ap_static_const_restrict(a, bytes, i, b),
               ap_const_static(a, bytes, i, b),
               ap_restrict_static(a, bytes, i, b),
               ap_static_volatile_const(a, bytes, i, b),
               ap_static_expr(a, bytes, i, b),
               ap_unnamed_caller(a, bytes, i, b),
               ap_2d(a, grid, i, b));
        printf("seed %d multi %u many %llu mix %.17g ptr %u proto %u star %u\n",
               seed,
               ap_multi(a, bytes, sb, words, i, longs, UINT64_C(0x123456789) + b),
               (unsigned long long)ap_many(bytes, a, b, (int64_t)seed * INT64_C(1000000007) - 13,
                                           (uint32_t)seed + 21u, (uint32_t)seed + 22u, (uint32_t)seed + 23u, i,
                                           UINT64_C(0xfedcba987) + (uint64_t)seed),
               ap_mix(a, bytes, x + (double)seed, i, y + (float)seed, b),
               ap_ptr_array(a, rows, i, sb),
               ap_proto_caller(a, bytes, i, b),
               ap_star_caller(a, bytes, i, b));
        printf("seed %d sizeof %u\n", seed, ap_sizeof((uint8_t)(a & 0x7f), (const uint8_t(*)[3])bytes, rows[0], (const uint8_t(*)[2][3])bytes, i));
    }
    printf("qualifiers %u\n", ap_qualifiers(bytes, bytes, bytes, bytes, bytes, bytes));
    return 0;
}
