// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU alternate keyword `asm` and empty inline-asm barriers (#5588): the barrier's operand must keep its value,
// including when `asm` is used as a trailing symbol-rename keyword. The x87 supported templates (#5574) also
// keep their values. gnu_asm_main.c prints the results and check.sh compares them with clang's.

int ga_barrier(int x)
{
    asm volatile ("" : : "g" (x) : "memory");
    return x;
}

int ga_barrier_two(int x, int y)
{
    int v = x;
    asm volatile ("" : : "g" (v), "r" (y) : "memory");
    return v + y;
}

int ga_barrier_rw(int x)
{
    int v = x * 3 + 5;
    asm volatile ("" : "+r" (v) : : "memory");
    return v;
}

int ga_underscore_barrier(int x)
{
    __asm__ volatile ("" : : "g" (x) : "memory");
    return x;
}

int ga_renamed(int v) asm ("ga_real_impl");

int ga_use_rename(int v)
{
    return ga_renamed(v);
}

#define GA_BARRIER(x) asm volatile ("" : "+r" (x) : : "memory")
int ga_macro_barrier(int v)
{
    GA_BARRIER(v);
    return v;
}

long double ga_fabsl(long double x)
{
    __asm__("fabs" : "+t"(x));
    return x;
}

long double ga_sqrtl(long double x)
{
    __asm__("fsqrt" : "+t"(x));
    return x;
}

long double ga_rintl(long double x)
{
    __asm__("frndint" : "+t"(x));
    return x;
}

long long ga_llrintl(long double x)
{
    long long r;
    __asm__("fistpll %0" : "=m"(r) : "t"(x) : "st");
    return r;
}

long double ga_fmodl(long double x, long double y)
{
    unsigned short fpsr;
    do
    {
        __asm__("fprem; fnstsw %%ax" : "+t"(x), "=a"(fpsr) : "u"(y));
    }
    while (fpsr & 0x400);
    return x;
}

long double ga_remainderl(long double x, long double y)
{
    unsigned short fpsr;
    do
    {
        __asm__("fprem1; fnstsw %%ax" : "+t"(x), "=a"(fpsr) : "u"(y));
    }
    while (fpsr & 0x400);
    return x;
}
