// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of gnu_asm.c; the values suite builds this with clang.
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
extern int ga_store(int, int);
extern int ga_cas(int, int, int);
extern long ga_cas_long(long, long, long);
extern int ga_swap(int, int);
extern int ga_fetch_add(int, int);
extern int ga_and_or(int, int, int);
extern long ga_inc_dec(int, long);
extern int ga_held_int(int, int, int);
extern long ga_held_long(long, unsigned);
extern int* ga_held_pointer(int*, int*);
extern unsigned ga_cpuid_plus(void);
extern unsigned ga_cpuid_header(void);
extern unsigned ga_cpuid_header_dialects(void);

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
    printf("%d %d %d %ld %ld %d %d %d %ld\n",
           ga_store(5, 0),
           ga_cas(5, 5, 9),
           ga_cas(5, 4, 9),
           ga_cas_long(7, 7, 8),
           ga_cas_long(7, 6, 8),
           ga_swap(5, 9),
           ga_fetch_add(5, 9),
           ga_and_or(0x3c, 0x0f, 0x40),
           ga_inc_dec(5, 7));
    int two[2] = { 0, 0 };
    printf("%d %d %ld %ld %d\n",
           ga_held_int(5, 9, 0x40),
           ga_held_int(-7, 2, 1),
           ga_held_long(7, 0xffffffffu),
           ga_held_long(0x100000000L, 5u),
           (int)(ga_held_pointer(&two[1], &two[0]) - two));
    printf("%u %u %u\n", ga_cpuid_plus(), ga_cpuid_header(), ga_cpuid_header_dialects());
    return 0;
}
