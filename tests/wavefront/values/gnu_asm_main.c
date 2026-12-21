// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of gnu_asm.c; check.sh builds this with clang.
#include <stdio.h>

extern int ga_barrier(int);
extern int ga_barrier_two(int, int);
extern int ga_barrier_rw(int);
extern int ga_underscore_barrier(int);
extern int ga_use_rename(int);
extern int ga_macro_barrier(int);
extern long double ga_fabsl(long double);
extern long double ga_sqrtl(long double);
extern long double ga_rintl(long double);
extern long long ga_llrintl(long double);
extern long double ga_fmodl(long double, long double);
extern long double ga_remainderl(long double, long double);

int ga_real_impl(int v)
{
    return v + 17;
}

int main(void)
{
    printf("%d %d %d %d %d %d\n",
           ga_barrier(37),
           ga_barrier_two(11, 5),
           ga_barrier_rw(-4),
           ga_underscore_barrier(-9),
           ga_use_rename(25),
           ga_macro_barrier(13));
    printf("%Lf %Lf %Lf %lld %Lf %Lf\n",
           ga_fabsl(-3.5L),
           ga_sqrtl(9.0L),
           ga_rintl(-2.6L),
           ga_llrintl(-2.6L),
           ga_fmodl(7.5L, 2.0L),
           ga_remainderl(7.5L, 2.0L));
    return 0;
}
