// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls x86_builtins.c's functions and prints what they give. An instruction that this processor lacks isn't run.
#include <pthread.h>
#include <stdio.h>

typedef unsigned int U32;
typedef unsigned long long U64;
typedef unsigned __int128 U128;

extern U32 xb_ctz32(U32, U32), xb_clz32(U32, U32), xb_swap32(U32, U32), xb_swap16(U32, U32), xb_count32(U32, U32), xb_tzcnt32(U32, U32), xb_bzhi32(U32, U32);
extern U64 xb_ctz64(U64, U64), xb_clz64(U64, U64), xb_swap64(U64, U64), xb_count64(U64, U64), xb_countl(U64, U64), xb_tzcnt64(U64, U64), xb_bzhi64(U64, U64);
extern long xb_converted(signed char, short, long, int*);
extern U32 xb_rotates(U32, U32);
extern U64 xb_rotates64(U64, U64);
extern int xb_flags(U32, U32, int*), xb_masks(U64, U64), xb_prefetch(const char*, int);
extern void xb_cpuid(U32, U32, U64, U64, U32*);
extern long xb_cpuid_places(U32*, long*);
extern int xb_xgetbv(U32, U64, U64), xb_exchange(U128*, U128*, U128, U64, U64);
extern void xb_add_pairs(U128*, int);

static U128 shared;
static pthread_barrier_t together;

static void* add(void* unused)
{
    pthread_barrier_wait(&together);
    xb_add_pairs(&shared, 100000);
    return unused;
}

int main(void)
{
    static U32 (*const narrow[7])(U32, U32) = { xb_ctz32, xb_clz32, xb_swap32, xb_swap16, xb_count32, xb_tzcnt32, xb_bzhi32 };
    static U64 (*const wide[7])(U64, U64) = { xb_ctz64, xb_clz64, xb_swap64, xb_count64, xb_countl, xb_tzcnt64, xb_bzhi64 };
    static const U64 edges[10] = { 0u, 1u, 2u, 31u, 32u, 64u, 0x7fffffffu, 0x80000000u, 0xffffffffffffffffu, 0x8000000000000000u };
    const int runs[2] = { __builtin_cpu_supports("bmi") != 0, __builtin_cpu_supports("bmi2") != 0 };
    U64 seed = 0x9e3779b97f4a7c15u;
    for (int f = 0; f < 7; f++)
    {
        U64 sum = 0;
        for (int i = 0; i < 1100 && (f < 5 || runs[f - 5]); i++)
        {
            seed = seed * 6364136223846793005u + 1442695040888963407u;
            const U64 a = i < 100 ? edges[i / 10] : seed >> (i % 61);
            const U64 b = i < 100 ? edges[i % 10] : (seed ^ seed >> 29) >> (i % 57);
            sum = sum * 31 + narrow[f]((U32)a, (U32)b);
            sum = sum * 37 + wide[f](a, b);
        }
        printf("%d %llx\n", f, sum);
    }
    int out[9];
    for (int i = 0; i < 6; i++)
    {
        static const long given[6] = { 1, -1, 8, -128, 100, 0x4000 };
        const signed char c = (signed char)given[i] != 0 ? (signed char)given[i] : 3;
        printf("%lx", xb_converted(c, (short)given[i], given[i], out));
        for (int k = 0; k < 9; k++)
        {
            printf(" %d", out[k]);
        }
        printf("\n");
    }
    int total = -5;
    for (U32 i = 0; i < 70; i += 23)
    {
        printf("%x %llx %d %d\n", xb_rotates(0x80010203u, i), xb_rotates64(0x8001020304050607u, i), xb_flags(i, 46u, &total), total);
    }
    if (__builtin_cpu_supports("avx512bw"))
    {
        printf("%d %d %d\n", xb_masks(0, 0), xb_masks(0, 1ull << 40), xb_masks(3, 2));
    }
    printf("%d\n", xb_prefetch("some bytes to read", 18));
    U32 r[6];
    for (U32 i = 0; i < 5; i++)
    {
        static const U32 leaves[5][2] = { { 0u, 0u }, { 7u, 0u }, { 0x80000000u, 5u }, { 0x80000002u, 0u }, { 0x8000001du, 1u } };
        xb_cpuid(leaves[i][0], leaves[i][1], 0x123456789abcdefu * (i + 1u), 0xfedcba987654321u, r);
        printf("%x %x %x %x %x %x\n", r[0], r[1], r[2], r[3], r[4], r[5]);
    }
    U32 a[4] = { 0u };
    long b[4] = { -1, -1, -1, -1 };
    const long places = xb_cpuid_places(a, b);
    printf("%ld %x %lx %lx\n", places, a[1], b[2], b[1]);
    if (__builtin_cpu_supports("avx"))
    {
        U32 d[6] = { 0u };
        xb_cpuid(13u, 1u, 1u, 2u, d);
        printf("%d %d\n", xb_xgetbv(0u, 5u, 7u), (d[0] & 4u) != 0u ? xb_xgetbv(1u, 5u, 7u) : 15); // the second register, where there is one
    }
    U128 at = (U128)3 << 64 | 9;
    U128 expected = 5;
    for (int i = 0; i < 3; i++)
    {
        const int done = xb_exchange(&at, &expected, at * 7 + 1, 11u * (U64)i, 1ull << 50);
        printf("%d %llx %llx %llx %llx\n", done, (U64)(at >> 64), (U64)at, (U64)(expected >> 64), (U64)expected);
        expected = i == 1 ? at ^ (U128)1 << 64 : at; // the last one differs in the high half alone
    }
    pthread_t t[4];
    pthread_barrier_init(&together, NULL, 4);
    for (int i = 0; i < 4; i++)
    {
        pthread_create(&t[i], NULL, add, NULL);
    }
    for (int i = 0; i < 4; i++)
    {
        pthread_join(t[i], NULL);
    }
    printf("%llu %llu\n", (U64)(shared >> 64), (U64)shared);
    return 0;
}
