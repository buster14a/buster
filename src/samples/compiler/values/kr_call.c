// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary old-style (K&R) function calls (#5614): a call before the K&R definitions in the same unit applies the
// default argument promotions, and the definitions following queued functions keep their declared parameter types.
// kr_many() spans ten float parameters so the last two arrive as promoted doubles in stack slots; kr_call_main.c
// calls kr_report(), kr_many() and kr_many_report(); the values suite compares its output with clang's.

#include <stdio.h>

double kr_scale();
int kr_count();
double kr_sum();
long kr_shift();
float kr_half();
float kr_many();

void kr_report(void)
{
    printf("scale %g %g\n", kr_scale(1.5, 2), kr_scale(-2.25, 4));
    printf("count %d %d\n", kr_count("abcb", 'b'), kr_count("z", 'x'));
    printf("sum %g %g\n", kr_sum(1.25, 2.5), kr_sum(-1.5, 4.25));
    printf("shift %ld %ld\n", kr_shift(3), kr_shift(-2));
    printf("half %g\n", kr_half(3.0f));
    printf("many_wf %g\n", kr_many(1.5f, 2.25f, 3.5f, 4.75f, 5.5f, 6.25f, 7.5f, 8.75f, 9.5f, 10.25f));
}

double kr_scale(x, n)
double x;
int n;
{
    return x * n;
}

int kr_count(s, c)
char* s;
int c;
{
    int k = 0;
    while (*s)
    {
        k += *s++ == c;
    }
    return k;
}

double kr_sum(a, b)
double a;
double b;
{
    return a + b;
}

long kr_shift(n)
int n;
{
    return (long)n << 4;
}

float kr_half(x)
float x;
{
    return x / 2.0f;
}

float kr_many(a, b, c, d, e, f, g, h, i, j)
float a;
float b;
float c;
float d;
float e;
float f;
float g;
float h;
float i;
float j;
{
    return a + b + c + d + e + f + g + h + i + j;
}

long kr_late(void)
{
    return kr_shift(-3) + kr_count("zyz", 'z');
}

float kr_late_half(void)
{
    return kr_half(5.0f);
}

float kr_many_report(void)
{
    return kr_many(1.5f, 2.25f, 3.5f, 4.75f, 5.5f, 6.25f, 7.5f, 8.75f, 9.5f, 10.25f);
}
