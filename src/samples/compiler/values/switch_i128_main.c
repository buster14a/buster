// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of switch_i128.c; the values suite builds this with clang.
#include <stdio.h>

#define S128_MIN (-((__int128)1 << 126) - ((__int128)1 << 126))
#define S128_MAX ((__int128)(((unsigned __int128)1 << 127) - 1u))
#define U128_MAX (~(unsigned __int128)0u)

extern __int128 sw128_global;
int sw128_signed_basic(__int128 v);
int sw128_unsigned_basic(unsigned __int128 v);
int sw128_signed_ranges(__int128 v);
int sw128_unsigned_ranges(unsigned __int128 v);
int sw128_full_signed(__int128 v);
int sw128_full_unsigned(unsigned __int128 v);
int sw128_enums_signed(__int128 v);
int sw128_enums_unsigned(unsigned __int128 v);
int sw128_fallthrough(__int128 v);
int sw128_nodefault(__int128 v);
int sw128_nested_and_loop(__int128 a, int b);
int sw128_const_ctrl(void);
int sw128_many_cases(unsigned __int128 v);
int sw128_ptr_and_global(const __int128* p);

int main(void)
{
    const __int128 h = (__int128)1 << 64;
    const unsigned __int128 uh = (unsigned __int128)1 << 64;

    const __int128 sb[] = {
        0, 1, -1, 2, h, h + 1, h - 1, -h, -h - 1, -h + 1,
        ((__int128)2 << 64) + 1, S128_MIN, S128_MIN + 1, S128_MAX, S128_MAX - 1,
    };
    for (unsigned i = 0u; i < sizeof(sb) / sizeof(sb[0]); i += 1u)
    {
        printf("sb %u %d\n", i, sw128_signed_basic(sb[i]));
    }

    const unsigned __int128 ub[] = {
        0u, 1u, (unsigned __int128)0xffffffffu, (unsigned __int128)0xffffffffffffffffULL,
        uh, uh + 1u, (unsigned __int128)1 << 100, ((unsigned __int128)1 << 100) + 1u,
        ((unsigned __int128)1 << 127) - 1u, (unsigned __int128)1 << 127,
        U128_MAX - 1u, U128_MAX,
    };
    for (unsigned i = 0u; i < sizeof(ub) / sizeof(ub[0]); i += 1u)
    {
        printf("ub %u %d\n", i, sw128_unsigned_basic(ub[i]));
    }

    const __int128 sr[] = {
        S128_MIN, S128_MIN + 2, S128_MIN + 3,
        -((__int128)1 << 65) - 6, -((__int128)1 << 65) - 5, -((__int128)1 << 65), -((__int128)1 << 65) + 5, -((__int128)1 << 65) + 6,
        -4, -3, 0, 3, 4, 50, 75, 100,
        h - 3, h - 2, h, h + 2, h + 3,
        ((__int128)7 << 70) - 1, ((__int128)7 << 70), ((__int128)7 << 70) + 1,
        ((__int128)1 << 100) - 1, ((__int128)1 << 100), ((__int128)3 << 99), ((__int128)1 << 101), ((__int128)1 << 101) + 1,
        S128_MAX - 3, S128_MAX - 2, S128_MAX,
    };
    for (unsigned i = 0u; i < sizeof(sr) / sizeof(sr[0]); i += 1u)
    {
        printf("sr %u %d\n", i, sw128_signed_ranges(sr[i]));
    }

    const unsigned __int128 ur[] = {
        0u, 1u, 5u, 6u,
        uh - 4u, uh - 3u, uh, uh + 3u, uh + 4u,
        ((unsigned __int128)1 << 80) - 1u, (unsigned __int128)1 << 80, (unsigned __int128)2 << 80, (unsigned __int128)3 << 80, ((unsigned __int128)3 << 80) + 1u,
        ((unsigned __int128)1 << 127) - 3u, ((unsigned __int128)1 << 127) - 2u, (unsigned __int128)1 << 127, ((unsigned __int128)1 << 127) + 2u, ((unsigned __int128)1 << 127) + 3u,
        U128_MAX - 3u, U128_MAX - 2u, U128_MAX,
    };
    for (unsigned i = 0u; i < sizeof(ur) / sizeof(ur[0]); i += 1u)
    {
        printf("ur %u %d\n", i, sw128_unsigned_ranges(ur[i]));
    }

    printf("full %d %d %d %d %d %d\n",
           sw128_full_signed(S128_MIN), sw128_full_signed(0), sw128_full_signed(S128_MAX),
           sw128_full_unsigned(0u), sw128_full_unsigned((unsigned __int128)1 << 127), sw128_full_unsigned(U128_MAX));

    const __int128 es[] = {
        -5, 0, 42, -1, (int)0x80000000u,
        (__int128)0x7fffffffu, (__int128)0x80000000u, (__int128)0x80000003u, (__int128)0x80000004u, (__int128)0xffffffffu,
        -5000000000L, 5000000000L,
        (__int128)0x8000000000000000UL, (__int128)0xffffffffffffffffUL,
        -(__int128)0x8000000000000000UL, h - 5, h + 42,
    };
    for (unsigned i = 0u; i < sizeof(es) / sizeof(es[0]); i += 1u)
    {
        printf("es %u %d\n", i, sw128_enums_signed(es[i]));
    }

    const unsigned __int128 eu[] = {
        (unsigned __int128)-5, 0u, 42u, U128_MAX,
        0x80000000u, 0x80000002u, 0x80000003u, 0x80000004u, 0xffffffffu,
        (unsigned __int128)-5000000000L, 5000000000UL,
        0x8000000000000000UL, 0xffffffffffffffffUL, uh + 42u,
    };
    for (unsigned i = 0u; i < sizeof(eu) / sizeof(eu[0]); i += 1u)
    {
        printf("eu %u %d\n", i, sw128_enums_unsigned(eu[i]));
    }

    printf("ft %d %d %d %d %d\n",
           sw128_fallthrough(((__int128)2 << 64) + 1),
           sw128_fallthrough(((__int128)2 << 64) + 2),
           sw128_fallthrough(((__int128)2 << 64) + 3),
           sw128_fallthrough(1),
           sw128_fallthrough(20));

    printf("nd %d %d %d\n",
           sw128_nodefault((__int128)5 << 64),
           sw128_nodefault(((__int128)5 << 64) + 1),
           sw128_nodefault(0));

    printf("nl %d %d %d\n",
           sw128_nested_and_loop(h, 1),
           sw128_nested_and_loop(h, 2),
           sw128_nested_and_loop(0, 3));

    printf("cc %d\n", sw128_const_ctrl());

    for (unsigned k = 0u; k < 52u; k += 1u)
    {
        const unsigned __int128 hit = ((unsigned __int128)k << 64) + (unsigned __int128)(k & 7u);
        const unsigned __int128 miss = ((unsigned __int128)(k + 100u) << 64) + (unsigned __int128)(k & 7u);
        printf("mc %u %d %d\n", k, sw128_many_cases(hit), sw128_many_cases(miss));
    }

    const __int128 pv = ((__int128)3 << 64) + 7;
    const __int128 pv2 = 7;
    printf("pg %d %d\n", sw128_ptr_and_global(&pv), sw128_ptr_and_global(&pv2));
    sw128_global = 7;
    printf("pg2 %d\n", sw128_ptr_and_global(&pv));
    return 0;
}
