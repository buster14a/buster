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
extern long ga_typeof(short, int, const double*);

int ga_real_impl(int v)
{
    return v + 17;
}

// What ga_held_int does, without inline assembly.
static int held_int(int v, int x, int s)
{
    v += 1;
    const int before = v;
    v += x;
    x = before;
    v = (v & -3) | s;
    const int t = v - 1; // cmpxchg found the value that it compares with, and left it in t
    v -= 100;
    return v * 10000 + x * 100 + t;
}

// And ga_held_long: cmpxchg finds l one less than old, leaves it alone and loads it.
static long held_long(long l, unsigned u)
{
    l -= 1;
    return l * 3 + l * 5 + (long)(u + 1u);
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
    const int held[5] = {
        ga_held_int(5, 9, 0x40) == held_int(5, 9, 0x40),
        ga_held_int(-7, 2, 1) == held_int(-7, 2, 1),
        ga_held_long(7, 0xffffffffu) == held_long(7, 0xffffffffu),
        ga_held_long(0x100000000L, 5u) == held_long(0x100000000L, 5u),
        ga_held_pointer(&two[1], &two[0]) == &two[1],
    };
    printf("%d %d %d %d %d\n", held[0], held[1], held[2], held[3], held[4]);
    printf("%u %u %u\n", ga_cpuid_plus(), ga_cpuid_header(), ga_cpuid_header_dialects());
    printf("%ld %ld\n", ga_typeof(7, 9, &(double){ 3.5 }), ga_typeof(-300, 70000, &(double){ -3.5 }));
    // All five have to be right, whatever the reference prints.
    return held[0] && held[1] && held[2] && held[3] && held[4] ? 0 : 1;
}
