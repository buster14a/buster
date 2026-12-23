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

int ox_id(int x)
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
    return 0;
}
