// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for kr_call.c (#5614).

#include <stdio.h>

void kr_report(void);
long kr_late(void);
float kr_late_half(void);
float kr_many();
float kr_many_report(void);

struct KrPair
{
    int a;
    float b;
};

double kr_block_first(float x, double d, long double l, struct KrPair p, signed char c, const float* px);
double kr_block_complex(_Complex float z, signed char c);
double kr_block_again(float x);

int main(void)
{
    kr_report();
    printf("late %ld %g\n", kr_late(), kr_late_half());
    printf("many %g %g\n", kr_many(1.5f, 2.25f, 3.5f, 4.75f, 5.5f, 6.25f, 7.5f, 8.75f, 9.5f, 10.25f), kr_many_report());
    const float two[2] = { 0.75f, -6.5f };
    _Complex float z = 1.5f;
    __imag__ z = -2.5f;
    printf("block %g %g %g\n", kr_block_first(1.5f, -2.25, 4.5L, (struct KrPair){ 3, 2.5f }, -3, two), kr_block_complex(z, -3), kr_block_again(1.5f));
    return 0;
}
