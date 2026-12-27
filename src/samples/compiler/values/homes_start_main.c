// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the loops of homes_start.c give; the values suite builds this with clang.
#include <stdio.h>

double hs_double_one(double p, double q, long n);
double hs_double_four(double p, double q, long n);
float hs_float_one(float p, float q, long n);
float hs_float_four(float p, float q, long n);
unsigned long hs_long_one(unsigned long p, unsigned long q, long n);
unsigned long hs_long_four(unsigned long p, unsigned long q, long n);
unsigned hs_int_one(unsigned p, unsigned q, long n);
unsigned hs_int_four(unsigned p, unsigned q, long n);
unsigned long hs_constant_switch(unsigned long p, unsigned long q, long n);
unsigned long hs_last(const int* p, long n);
long hs_frame_branch(int n, const int* a);
long hs_frame_turn(int n, const int* a);

int main(void)
{
    for (long n = 0; n < 5; n += 1)
    {
        printf("double %a %a\n", hs_double_one(0.5, 3.0, n), hs_double_four(0.5, 3.0, n));
        printf("float %a %a\n", hs_float_one(0.5f, 3.0f, n), hs_float_four(0.5f, 3.0f, n));
        printf("long %lx %lx\n", hs_long_one(7, 0x1122334455UL, n), hs_long_four(7, 0x1122334455UL, n));
        printf("int %x %x\n", hs_int_one(7, 0x112233, n), hs_int_four(7, 0x112233, n));
    }
    const int a[4] = { 3, 9, 4, 6 };
    for (int n = 0; n < 12; n += 1)
    {
        printf("switch %lx last %lx frame %ld %ld\n", hs_constant_switch(7, 0x112233, n), hs_last(a, n), hs_frame_branch(n, a), hs_frame_turn(n, a));
    }
    return 0;
}
