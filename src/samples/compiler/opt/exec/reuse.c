// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values and loads that are there already (#7029, #7063), and those that only look so.
#include "pairs.h"

// CODE twice loads==1
long F(twice)(int* p, int* q, long n, long k)
{
    return (long)*p + *p;
}

// CODE fields loads==2
long F(fields)(int* p, int* q, long n, long k)
{
    return (long)p[2] + p[2] + p[3] + p[2];
}

// CODE indexes loads==2
long F(indexes)(int* p, int* q, long n, long k)
{
    const int i = (int)n;
    return (long)p[i] + p[i + 1] + p[i];
}

// The store is behind the same pointer, and goes elsewhere.
// CODE beside loads==1
long F(beside)(int* p, int* q, long n, long k)
{
    const long s = p[4];
    p[5] = (int)k;
    p[3] = (int)n;
    return s + p[4];
}

// CODE over loads>=1
long F(over)(int* p, int* q, long n, long k)
{
    const long s = p[4];
    p[4] = (int)k;
    return s * 3 + p[4];
}

// Q may be P, or one behind it.
// CODE maybe loads==2
long F(maybe)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    *q = (int)k;
    return s * 3 + p[1];
}

// CODE bytes loads==2
long F(bytes)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    ((unsigned char*)p)[5] = (unsigned char)k;
    return s * 3 + p[1];
}

// CODE indexed loads==2
long F(indexed)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    p[n & 7] = (int)k;
    return s * 3 + p[1];
}

// CODE called loads==2
long F(called)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    return s * 3 + outside(k) + p[1];
}

// CODE stays loads==2
long F(stays)(int* p, int* q, long n, long k)
{
    volatile int* const v = p;
    return (long)v[1] + v[1];
}

// Another thread may have written what P has by the time that the flag is seen, and behind a fence, and inline assembly may write it.
// CODE acquired loads==3
long F(acquired)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    const long flag = __atomic_load_n(q + 30, __ATOMIC_ACQUIRE);
    return s * 3 + p[1] + flag;
}

// CODE fenced loads==2
long F(fenced)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return s * 3 + p[1];
}

// CODE barrier loads==2
long F(barrier)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    __asm__ volatile("" ::: "memory");
    return s * 3 + p[1];
}

// CODE updated loads>=2
long F(updated)(int* p, int* q, long n, long k)
{
    const long s = p[1];
    __atomic_fetch_add(q + 1, (int)(k & 15), __ATOMIC_RELAXED);
    return s * 3 + p[1];
}

// A test and what it guards.
// CODE guarded loads==1
long F(guarded)(int* p, int* q, long n, long k)
{
    long s = k;
    if (p[1] > 1)
    {
        s += p[1] * n;
    }
    return s;
}

// CODE chain loads<=4
long F(chain)(int* p, int* q, long n, long k)
{
    long s = k;
    if (p[1] > 1)
    {
        if (p[2] > 1)
        {
            s += outside(p[1] + p[2]);
        }
        else
        {
            s -= outside(p[1] - p[2]);
        }
        s += p[1];
    }
    return s;
}

// One arm stores, and the other one doesn't.
// CODE arms loads>=2
long F(arms)(int* p, int* q, long n, long k)
{
    long s = p[1];
    if (k > 2)
    {
        *q = (int)n;
        s += p[1] * 5l;
    }
    else
    {
        s -= p[1] * 7l;
    }
    return s * 2 + p[1];
}

// The index has another value behind the test.
// CODE changed loads==2
long F(changed)(int* p, int* q, long n, long k)
{
    int i = (int)(n & 7);
    long s = 0;
    for (int turn = 0; turn < 2; turn += 1)
    {
        s = s * 5 + p[i & 15];
        if (s > k)
        {
            i += 1;
            s += p[i & 15];
        }
    }
    return s + i;
}

// CODE product imul==1
long F(product)(int* p, int* q, long n, long k)
{
    return n * k + 7 - (n * k) * 2;
}

long F(widths)(int* p, int* q, long n, long k)
{
    const unsigned char* const c = (const unsigned char*)p;
    return ((long)c[3] << 20) + ((const signed char*)c)[3] * 3 + c[3] + p[0] + (short)p[0];
}

// CODE search loads==1
long F(search)(int* p, int* q, long n, long k)
{
    int i = 0;
    while (i < 20 && p[i] != 0 && p[i] != k)
    {
        i += 1;
    }
    return i;
}

long F(local)(int* p, int* q, long n, long k)
{
    int a[4] = { (int)k, 2, 3, 4 };
    const long s = a[n & 3];
    p[2] = 77;
    a[1] = (int)n;
    return s * 11 + a[n & 3] + p[2];
}

long F(divided)(int* p, int* q, long n, long k)
{
    const int d = (int)k | 1;
    return d == -1 ? 5 : (long)(p[0] / d) * 7 + p[0] / d + p[0] % d;
}

#define ALL(X) \
    X(twice) X(fields) X(indexes) X(beside) X(over) X(maybe) X(bytes) X(indexed) X(called) X(stays) X(acquired) X(fenced) X(barrier) X(updated) X(guarded) X(chain) X(arms) X(changed) X(product) X(widths) X(search) X(local) X(divided)

ALL(EACH)

#ifdef CALLER
#define PAIR(name) { #name, name, clang_##name, 0 },
int main(void)
{
    static const Pair pairs[] = { ALL(PAIR) };
    return pairs_run(pairs, sizeof(pairs) / sizeof(pairs[0]));
}
#endif
