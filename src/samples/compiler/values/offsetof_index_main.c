// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the offsets of offsetof_index.c; the values suite builds this with clang.
#include <stdio.h>

unsigned long ox_one(int n);
unsigned long ox_three(int i, long j, unsigned char k);
unsigned long ox_some(int* p);
unsigned long ox_odd(unsigned n);
long ox_negative(signed char n);
unsigned long ox_calls(int n, int m);
int ox_argument(int n);
unsigned long ox_effect(int n);
int ox_condition(int n);
unsigned long ox_eight(int* i);
unsigned long ox_hidden(int n);
unsigned long ox_constant(int n);
extern unsigned long ox_wide_init_4g;
extern unsigned long ox_wide_init_2g;
extern unsigned long ox_wide_init_u32;
extern unsigned long ox_wide_init_neg1u;
extern unsigned long ox_wide_init_szmix;
unsigned long ox_wide_4g(void);
unsigned long ox_wide_2g(void);
unsigned long ox_wide_2g_plus(void);
unsigned long ox_wide_max31(void);
unsigned long ox_wide_u32(void);
unsigned long ox_wide_neg1u(void);
unsigned long ox_wide_u32_add(void);
unsigned long ox_wide_neg1(void);
unsigned long ox_wide_neg2(void);
unsigned long ox_wide_neg_big(void);
unsigned long ox_wide_bit63(void);
unsigned long ox_wide_zlow(void);
int ox_wide_truth(void);
unsigned long ox_wide_mix(unsigned long base);
unsigned long ox_wide_dyn(unsigned long n);
unsigned long ox_wide_switch(unsigned long x);
unsigned long ox_wide_call(void);

int ox_id(int x)
{
    return x;
}

unsigned long ox_id64(unsigned long x)
{
    return x;
}

int ox_add(int a, long b, int c)
{
    return a * 10000 + (int)b * 10 + c;
}

int main(void)
{
    for (int n = 1; n < 5; n += 1)
    {
        int p[2] = {n % 3, n - 1};
        printf("%d: %lu %lu %lu %lu %ld\n", n, ox_one(n), ox_three(n - 1, n % 3, (unsigned char)n), ox_some(p), ox_odd((unsigned)n), ox_negative((signed char)n));
        printf("   %lu %d %lu %d %lu %lu\n", ox_calls(n, n - 1), ox_argument(n), ox_effect(n), ox_condition(n - 1), ox_hidden(n), ox_constant(n));
    }
    for (int bit = -1; bit < 8; bit += 1)
    {
        int i[8] = {0};
        for (int k = 0; k < 8; k += 1)
        {
            i[k] = k == bit;
        }
        printf("eight: %lu\n", ox_eight(i));
    }
    printf("wide init: %lu %lu %lu %lu %lu\n", ox_wide_init_4g, ox_wide_init_2g, ox_wide_init_u32, ox_wide_init_neg1u, ox_wide_init_szmix);
    printf("wide fn:   %lu %lu %lu %lu %lu %lu %lu\n", ox_wide_4g(), ox_wide_2g(), ox_wide_2g_plus(), ox_wide_max31(), ox_wide_u32(), ox_wide_neg1u(), ox_wide_u32_add());
    printf("wide neg:  %lu %lu %lu %lu %lu %d\n", ox_wide_neg1(), ox_wide_neg2(), ox_wide_neg_big(), ox_wide_bit63(), ox_wide_zlow(), ox_wide_truth());
    printf("wide mix:  %lu %lu %lu %lu\n", ox_wide_mix(100UL), ox_wide_dyn(1073741824UL), ox_wide_dyn(3UL), ox_wide_call());
    printf("wide sw:   %lu %lu %lu %lu\n", ox_wide_switch(4294967300UL), ox_wide_switch(2147483648UL), ox_wide_switch(4UL), ox_wide_switch(0UL));
    return 0;
}
