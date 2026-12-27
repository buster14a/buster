// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C/C++ unwind interoperability fixture (#5615): wavefront compiles these plain C frames, and the C++ harness
// throws through them and walks backtraces from a callback. It covers the issue's middle/deep pair, all five
// callee-saved pushes, a static function, a weak alias, a variadic frame and a hidden memory-return aggregate, and a
// frame realigned for a 64-byte local with a stack argument (#5571).
#include <stdarg.h>
#include <string.h>

typedef struct UnwindBig UnwindBig;
struct UnwindBig
{
    long v[6];
};

int uw_middle(int (*cb)(int), int v)
{
    char buf[300];
    memset(buf, v, sizeof(buf));
    int r = cb(v + buf[7]);
    return r + buf[1];
}

int uw_deep(int (*cb)(int), int n)
{
    return n ? uw_deep(cb, n - 1) + 1 : uw_middle(cb, 3);
}

long uw_five(long (*cb)(long), long a, long b, long c, long d, long e, long f)
{
    long p = a + 1;
    long q = b + 2;
    long r = c + 3;
    long s = d + 4;
    long t = e + 5;
    long got = cb(f);
    return got + p * 3 + q * 5 + r * 7 + s * 11 + t * 13;
}

static int uw_static_middle(int (*cb)(int), int v)
{
    char buf[97];
    memset(buf, v, sizeof(buf));
    int r = cb(v + buf[5]);
    return r + buf[1];
}

int uw_static_entry(int (*cb)(int), int v)
{
    return uw_static_middle(cb, v + 1);
}

int uw_alias_target(int (*cb)(int), int v)
{
    char buf[33];
    memset(buf, v, sizeof(buf));
    return cb(v) + buf[2];
}

int uw_alias(int (*cb)(int), int v) __attribute__((weak, alias("uw_alias_target")));

int uw_variadic(int (*cb)(int), int count, ...)
{
    va_list ap;
    va_start(ap, count);
    long sum = 0;
    for (int i = 0; i < count; i += 1)
    {
        sum += va_arg(ap, long);
    }
    va_end(ap);
    return cb((int)sum) + (int)sum;
}

UnwindBig uw_big(long (*cb)(long), long v)
{
    UnwindBig out;
    long x = cb(v);
    for (int i = 0; i < 6; i += 1)
    {
        out.v[i] = x + i * 3;
    }
    return out;
}

// The frame of a function with a 64-byte-aligned local is realigned (#5571): its body runs on a second, aligned frame
// record, its FDE takes the CFA from that record's saved rbp, its stack argument is copied beside the record and its
// callee-saved registers stay where the prologue pushed them. The result holds the buffer's address modulo 64.
long uw_aligned(long (*cb)(long), long a, long b, long c, long d, long e, long g)
{
    _Alignas(64) char buf[70];
    memset(buf, (int)g, sizeof(buf));
    long p = a + 1;
    long q = b + 2;
    long r = c + 3;
    long s = d + 4;
    long t = e + 5;
    long got = cb(buf[3] + (long)((unsigned long)buf % 64u));
    return got + p * 3 + q * 5 + r * 7 + s * 11 + t * 13 + g;
}
