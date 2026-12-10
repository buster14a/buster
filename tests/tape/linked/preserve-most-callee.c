// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: preserve_most's functions, each calling back into the caller's unit, whose walk unwinds through them.

#include "preserve-most.h"

static long churn(long a, long b, long c)
{
    long t = a * 31 + b;
    for (long i = 0; i < (c & 7); i += 1)
    {
        t = t * 7 + i;
    }
    return t;
}

__attribute__((preserve_most)) void preserve_void(long* out)
{
    *out = churn(*out, 3, 5) + preserve_walk(*out);
}

__attribute__((preserve_most)) long preserve_long(long a, long b)
{
    const long kept = a - b;
    const long walked = preserve_walk(a);
    if (walked != 5)
    {
        return -1;
    }
    return kept * 3 + churn(a, b, a + b);
}

__attribute__((preserve_most)) double preserve_double(double x, long n)
{
    return x * (double)(churn(n, n, n) + preserve_walk(n) - 5);
}

__attribute__((preserve_most)) PreservePair preserve_pair(PreservePair x, long n)
{
    const long t = churn(n, 1, 2) + preserve_walk(n) - 5;
    const PreservePair add = { t, -t };
    return x + add;
}

__attribute__((preserve_most)) const char* preserve_pointer(const char* p, unsigned n)
{
    return p + (preserve_walk((long)n) == 5 ? n : 0u);
}
