// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: monitorx and mwaitx, lane.c's wait where the target has MWAITX (the 9700X's -march=native), in a function
// whose target attribute has it. The program waits on a word with the timer only where the machine has the
// instructions (cpuid 0x80000001's ecx, bit 29), five locals live across the wait (a register home may be rbx, which
// mwaitx's timer takes), first with constant operands and then with computed ones; on another machine the same sums
// without the wait. run's value is the same either way.

#include <cpuid.h>

static unsigned word;
// Read at run time: the computed arguments' operands.
static unsigned extensions = 2u;
static unsigned hints;

__attribute__((target("mwaitx"))) static unsigned waited(unsigned* p, unsigned timer, unsigned keep)
{
    unsigned a = keep + 1u;
    unsigned b = keep + 2u;
    unsigned c = keep + 3u;
    unsigned d = keep + 4u;
    unsigned e = keep + 5u;
    a += b;
    b += c;
    c += d;
    d += e;
    e += a;
    __builtin_ia32_monitorx(p, 0, 0);
    // Extensions bit 1: the wait ends when the timer runs out, at the latest.
    __builtin_ia32_mwaitx(2, 0, timer);
    return a + b + c + d + e + *p;
}

// The same with every argument computed at run time, from objects and the live locals, so that each value is in a
// register before the instruction's registers are taken and loaded.
__attribute__((target("mwaitx"))) static unsigned computed(unsigned* p, unsigned timer, unsigned keep)
{
    unsigned a = keep + 1u;
    unsigned b = keep + 2u;
    unsigned c = keep + 3u;
    unsigned d = keep + 4u;
    unsigned e = keep + 5u;
    a += b;
    b += c;
    c += d;
    d += e;
    e += a;
    __builtin_ia32_monitorx(p + hints, hints * a, hints | (b & 0u));
    __builtin_ia32_mwaitx(extensions | hints, hints * c, timer + hints * d);
    return a + b + c + d + e + *p;
}

static unsigned summed(const unsigned* p, unsigned keep)
{
    return 11u * keep + 32u + *p;
}

long run(long x)
{
    unsigned eax = 0;
    unsigned ebx = 0;
    unsigned ecx = 0;
    unsigned edx = 0;
    const int has = __get_cpuid(0x80000001u, &eax, &ebx, &ecx, &edx) && ((ecx >> 29) & 1u) != 0;
    word = (unsigned)x;
    const unsigned keep = (unsigned)x + 5u;
    const unsigned value = has ? waited(&word, 1000u, keep) + computed(&word, 1000u, keep) : 2u * summed(&word, keep);
    return (long)value * 7;
}
