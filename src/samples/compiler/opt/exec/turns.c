// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops: one jump a turn (#6076), and what is the same in each turn in front of them (#7030), but not what could fault if there is no turn.
#include "pairs.h"

// CODE sum jumps<=2 loads==1
long F(sum)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i];
    }
    return s;
}

// Three jumps: into the loop, back, and out of it in the middle.
// CODE search jumps<=3
long F(search)(int* p, int* q, long n, long k)
{
    int i = 0;
    while (i < n && p[i] != k)
    {
        i += 1;
    }
    return i;
}

// CODE middle jumps<=2
long F(middle)(int* p, int* q, long n, long k)
{
    long s = k & 1023;
    for (;;)
    {
        s += p[s & 15] & 255;
        s += 9;
        if (s > 1500)
        {
            break;
        }
        s ^= 3;
    }
    return s;
}

// Q is read once, and not at all if there is no turn.
// CODE fixed inside==1
long F(fixed)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i] + *q;
    }
    return s;
}

// CODE product inside==1 imul<=1
long F(product)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i] ^ (k * 7 + (k >> 2));
    }
    return s;
}

// CODE bound inside<=1
long F(bound)(int* p, int* q, long n, long k)
{
    long s = 0;
    const int* const end = q + 1;
    for (int i = 0; i < (*end & 15); i += 1)
    {
        s += p[i];
    }
    return s;
}

// The store may change what Q has.
// CODE stored inside==1
long F(stored)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += *q;
        p[i] = (int)s;
    }
    return s;
}

// This one doesn't.
// CODE beside inside==0
long F(beside)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s = s * 3 + p[2];
        p[3] = (int)s;
    }
    return s;
}

// CODE again inside>=1
long F(again)(int* p, int* q, long n, long k)
{
    volatile int* const v = p;
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += v[1];
    }
    return s;
}

// Nor does a load leave a loop with a fence, which another thread's store may come behind.
// CODE fenced inside==1
long F(fenced)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += *q;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    }
    return s;
}

long F(calls)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += outside(k * 9) + *q;
    }
    return s;
}

// The loop can end before Q is read.
long F(early)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < 20; i += 1)
    {
        if (i >= n)
        {
            break;
        }
        if (p[i] == k)
        {
            continue;
        }
        s += *q;
    }
    return s;
}

// A division that can't be done if there is no turn.
long F(divides)(int* p, int* q, long n, long k)
{
    long s = 0;
    const long d = n < 1 ? 0 : (k | 1) == -1 ? 3 : k | 1;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i] + 1000 / d;
    }
    return s;
}

// CODE nested imul<=1
long F(nested)(int* p, int* q, long n, long k)
{
    const int w = (int)(n & 3);
    const int h = (int)(k & 7);
    long s = 0;
    for (int y = 0; y < h; y += 1)
    {
        for (int x = 0; x < w; x += 1)
        {
            s = (s & 0xffffffff) * 3 + p[y * w + x];
        }
        s ^= y;
    }
    return s;
}

// The value in front of the loop is the one that is written there.
long F(written)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int round = 0; round < 3; round += 1)
    {
        k = (k & 0xffff) * 2 + round;
        for (int i = 0; i < n; i += 1)
        {
            s += p[i] * (k + 5);
        }
        n = n / 2;
    }
    return s;
}

long F(until)(int* p, int* q, long n, long k)
{
    long s = k;
    do
    {
        s = s / 2 + p[n & 15] + *q;
        n -= 1;
    } while (n > 0);
    return s;
}

long F(into)(int* p, int* q, long n, long k)
{
    long s = 0;
    long i = n & 7;
    if (k > 2)
    {
        goto inside;
    }
    while (i < 12)
    {
        s += p[i] + k * 11;
    inside:
        s += i;
        i += 1;
    }
    return s;
}

long F(many)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        switch ((p[i] + k) & 7)
        {
            case 0: s += 1; continue;
            case 1: s ^= 2; continue;
            case 2: if (s > 5) { continue; } s += i; break;
            case 3: s -= *q; continue;
            case 4: break;
            case 5: s *= 3; continue;
            default: s += k; continue;
        }
        s += 100;
    }
    return s;
}

long F(back)(int* p, int* q, long n, long k)
{
    unsigned long s = (unsigned long)k;
    int tries = 0;
again:
    s = s * 5 + (unsigned long)p[tries & 3];
    if ((s & 3) == 1 && tries < n)
    {
        tries += 1;
        goto again;
    }
    return (long)(s >> 1) + tries;
}

long F(floats)(int* p, int* q, long n, long k)
{
    const double a = (double)k;
    double s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += (a * 0.5 + 3.0) * p[i];
    }
    return s > 1e15 || s < -1e15 ? 1 : (long)s;
}

long F(counted)(int* p, int* q, long n, long k)
{
    long s = 0;
    while (n-- > 0)
    {
        s += *q * (n + 1);
    }
    return s + n;
}

#define ALL(X) \
    X(sum, 0) X(search, 0) X(middle, 0) X(fixed, 1) X(product, 0) X(bound, 0) X(stored, 1) X(beside, 0) X(again, 0) X(fenced, 1) X(calls, 1) X(early, 1) X(divides, 0) X(nested, 0) X(written, 0) X(until, 0) X(into, 0) \
        X(many, 1) X(back, 0) X(floats, 0) X(counted, 1)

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
