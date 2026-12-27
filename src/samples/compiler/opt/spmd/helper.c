// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Try with -fno-inline at -O0 and -O2. Definitions on both sides of
// the region, two callers of one helper, and an unrelated effect.
extern int unknown(int);
extern int square(int) __attribute__((const));
typedef volatile int Flag;
extern Flag ready;
extern int (*callback)(int);

static int leaf(int);

static int first(int i)
{
    return (leaf)(i);
}

int outside(void)
{
    return unknown(ready);
}

int sum(int n)
{
    int s = 0;
    _Foreach (int i = 0; i < n; ++i)
    {
        s += first(i) + leaf(i);
    }
    return s;
}

static int leaf(int i)
{
#if BUSTER_CASE == 0
    return square(i) + 1;
#elif BUSTER_CASE == 1
    volatile int v = i;
    return v;
#elif BUSTER_CASE == 2
    return ready;
#elif BUSTER_CASE == 3
    return unknown(i);
#elif BUSTER_CASE == 4
    return i ? first(i - 1) : 0;
#elif BUSTER_CASE == 5
    return i ? leaf(i - 1) : 0;
#elif BUSTER_CASE == 6
    return callback(i);
#elif BUSTER_CASE == 7
    static int counter;
    return ++counter;
#elif BUSTER_CASE == 8
    int t[i + 1];
    t[i] = i;
    return t[i];
#elif BUSTER_CASE == 9
#pragma STDC FENV_ACCESS ON
    return i;
#elif BUSTER_CASE == 10
    return __atomic_load_n(&ready, __ATOMIC_RELAXED);
#elif BUSTER_CASE == 11
    return sum(i);
#elif BUSTER_CASE == 12
    return (*unknown)(i);
#endif
}
