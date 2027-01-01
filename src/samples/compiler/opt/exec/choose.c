// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Short branches that become conditional moves (#7020), and those that must stay.
#include "pairs.h"

// CODE larger branches==0 cmov>=1
long F(larger)(int* p, int* q, long n, long k)
{
    return n > k ? n : k;
}

// CODE absolute branches==0 cmov>=1
long F(absolute)(int* p, int* q, long n, long k)
{
    if (k < 0)
    {
        k = (long)(0 - (unsigned long)k);
    }
    return k;
}

// CODE clamp branches==0 cmov>=2
long F(clamp)(int* p, int* q, long n, long k)
{
    long r = k;
    if (k > 100)
    {
        r = 100;
    }
    else if (k < -5)
    {
        r = -5;
    }
    return r;
}

// CODE nested branches==0 cmov>=2
long F(nested)(int* p, int* q, long n, long k)
{
    return k > 9 ? 9l : k < 0 ? n : k;
}

// CODE both branches==0
long F(both)(int* p, int* q, long n, long k)
{
    return n && k;
}

// CODE either branches==0
long F(either)(int* p, int* q, long n, long k)
{
    return n || k > 3;
}

// CODE exchange branches==0 cmov>=2
long F(exchange)(int* p, int* q, long n, long k)
{
    if (n < k)
    {
        const long t = n;
        n = k;
        k = t;
    }
    return n * 3 - k;
}

// CODE pointer branches==0 cmov>=1
long F(pointer)(int* p, int* q, long n, long k)
{
    return *(k > 2 ? p : q);
}

// The load is there from the test.
// CODE most branches==1 cmov>=1 loads==1
long F(most)(int* p, int* q, long n, long k)
{
    int m = (int)k;
    for (int i = 0; i < n; i += 1)
    {
        if (p[i] > m)
        {
            m = p[i];
        }
    }
    return m;
}

// CODE odd branches==1 cmov>=1 imul==0
long F(odd)(int* p, int* q, long n, long k)
{
    unsigned long x = (unsigned long)k;
    for (long i = 0; i < n; i += 1)
    {
        x = x % 2 == 0 ? x / 2 : x * 3 + 1;
    }
    return (long)x;
}

// The sum may overflow if it isn't asked for.
long F(next)(int* p, int* q, long n, long k)
{
    int x = (int)k;
    if (x < 2147483647)
    {
        x += 1;
    }
    return x;
}

// Both ways go on to a place that others lead to as well.
long F(shared)(int* p, int* q, long n, long k)
{
    long r = n;
    if (k > 1000)
    {
        r = outside(k);
    }
    else if (k > 4)
    {
        r += 1;
    }
    else if (k > 2)
    {
        r -= 1;
    }
    return r * 2;
}

// The arms read what the block in front of them writes.
long F(before)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        long t = s + p[i];
        k += 1;
        if (t > k)
        {
            t = t - k;
            s += t;
        }
        s ^= k;
    }
    return s * 7 + k;
}

// Q may be null.
// CODE loads branches>=1
long F(loads)(int* p, int* q, long n, long k)
{
    long r = 3;
    if (q)
    {
        r = q[1];
    }
    return r;
}

// CODE divides branches>=1
long F(divides)(int* p, int* q, long n, long k)
{
    return k != 0 && k != -1 ? n / k : 0;
}

// CODE stores branches>=1
long F(stores)(int* p, int* q, long n, long k)
{
    if (k > 1)
    {
        p[1] = (int)k;
    }
    return p[1];
}

// CODE seen branches>=1
long F(seen)(int* p, int* q, long n, long k)
{
    volatile int* const v = p;
    long r = n;
    if (k > 1)
    {
        r = v[2];
    }
    return r;
}

// What nobody reads in the arm is still to be seen.
// CODE effects branches>=1
long F(effects)(int* p, int* q, long n, long k)
{
    long r = n;
    if (k > 1)
    {
        outside(k);
        r = 4;
    }
    return r;
}

// Behind the jump out of the loop stands code that nothing leads to.
long F(unreached)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        const long twice = p[i] * 2;
        if (twice > k)
        {
            s += 1;
            break;
            s += twice;
        }
        s += twice;
    }
    return s;
}

// Values of floating point aren't chosen, but they may choose, also if one is no number.
// CODE floats cmov==1
long F(floats)(int* p, int* q, long n, long k)
{
    const double zero = p[0] & 1;
    const double a = p[0] / zero;
    const double b = p[1] / zero;
    return (long)((a < b ? 2.5 : 1.0) * 4) + (a <= b ? n : k);
}

// Equal takes two flags, and a jump in any case.
// CODE equal cmov==0
long F(equal)(int* p, int* q, long n, long k)
{
    const double zero = p[0] & 1;
    const double a = p[0] / zero;
    const double b = p[1] / zero;
    return (a == b ? n : k) * 3 + (a != a ? 1 : 2);
}

#define ALL(X) \
    X(larger, 0) X(absolute, 0) X(clamp, 0) X(nested, 0) X(both, 0) X(either, 0) X(exchange, 0) X(pointer, 0) X(most, 0) X(odd, 0) X(next, 0) X(shared, 0) X(before, 0) X(loads, 2) X(divides, 0) \
        X(stores, 0) X(seen, 0) X(effects, 0) X(unreached, 0) X(floats, 0) X(equal, 0)

#define EACH1(name, null) EACH(name)
ALL(EACH1)

#ifdef CALLER
#define PAIR(name, null) { #name, name, clang_##name, null },
int main(void)
{
    static const Pair pairs[] = { ALL(PAIR) };
    return pairs_run(pairs, sizeof(pairs) / sizeof(pairs[0]));
}
#endif
