// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

typedef struct LmSmall4
{
    int a;
    short b;
    char c;
    long d;
} LmSmall4;

typedef struct LmLarge18
{
    int f0;
    int f1;
    int f2;
    int f3;
    int f4;
    int f5;
    int f6;
    int f7;
    int f8;
    int f9;
    int f10;
    int f11;
    int f12;
    int f13;
    int f14;
    int f15;
    int f16;
    long f17;
} LmLarge18;

long lm_check_small(int x);
long lm_check_large(int x);
unsigned long lm_check_packed(int x);
long lm_check_after_evict(const LmSmall4* ps, const LmLarge18* pl);
unsigned long lm_check_chain(const LmSmall4* p, const LmSmall4* other, unsigned adjust);

int main(void)
{
    const LmSmall4 s4 = { 11, -22, 33, 44444L };
    const LmLarge18 l18 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 88888L };
    printf("%ld %ld %lu %ld\n",
           lm_check_small(7), lm_check_large(13), lm_check_packed(29), lm_check_after_evict(&s4, &l18));
    printf("%ld %ld %lu\n",
           lm_check_small(-5), lm_check_large(-9), lm_check_packed(103));
    const LmSmall4 other = { 12, 123, 42, -9191L };
    printf("%lu %lu\n", lm_check_chain(&s4, &s4, 0u), lm_check_chain(&other, &s4, 0xffffffffu));
    return 0;
}
