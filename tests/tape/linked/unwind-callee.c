// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4734: the compiled side, unwound from each of its instructions by unwind-caller.c. Its functions have one return
// and several, homes' registers restored before them, a musttail call and returns inside a switch.

#include "unwind.h"

long unwind_begin(long x)
{
    return x;
}

long unwind_leaf(long x)
{
    if (x == 99)
    {
        return 7;
    }
    return x + 1;
}

long unwind_homes(long n)
{
    long a = 1;
    long b = 2;
    long c = 3;
    for (long i = 0; i < n; i += 1)
    {
        a += b ^ i;
        b += c * i;
        c += a - i;
        if (a == 12345)
        {
            return unwind_leaf(c);
        }
    }
    return a + b + c;
}

long unwind_tail(long x)
{
    __attribute__((musttail)) return unwind_leaf(x + 2);
}

long unwind_switch(long x)
{
    switch (x & 3)
    {
        case 0:
            return unwind_leaf(x);
        case 1:
            return unwind_tail(x);
        case 2:
            return unwind_homes(x & 7);
        default:
            break;
    }
    return -x;
}

long unwind_mid(long x)
{
    long total = unwind_leaf(x) * 2;
    for (long i = 0; i < 4; i += 1)
    {
        total += unwind_switch(x + i);
    }
    return total + unwind_leaf(99);
}

long unwind_end(long x)
{
    return x;
}
