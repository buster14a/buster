// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for function_name_sum.c: both sums with 0 are the functions' addresses, which are above 4 GB with -pie.
int printf(const char*, ...);
double fn_double(void);
int fn_int(int x);
long fn_double_plus(long k);
long fn_int_plus(int k);

int main(void)
{
    volatile int zero = 0;
    printf("%d %d %d\n", fn_double_plus(zero) == (long)fn_double, fn_int_plus(zero) == (long)fn_int, (long)fn_int >> 32 != 0);
    return 0;
}
