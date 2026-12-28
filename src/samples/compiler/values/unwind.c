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

// M5 (#6568): every-instruction unwinding targets stepped instruction by instruction under SIGTRAP + _Unwind_Backtrace.
static unsigned uw_cpuid_buf[4];
static __int128 uw_cx16_cell;
static __int128 uw_cx16_exp;

// Zero prologue callee-saved pushes: -O0 borrows rbx on the stack (DW_CFA_expression) and -O2 in r9 (DW_CFA_register).
long uw_cpuid_nosave(void)
{
    __asm__ __volatile__("cpuid"
                         : "=a"(uw_cpuid_buf[0]), "=b"(uw_cpuid_buf[1]), "=c"(uw_cpuid_buf[2]), "=d"(uw_cpuid_buf[3])
                         : "a"(0u), "c"(0u));
    return (long)(uw_cpuid_buf[0] ^ uw_cpuid_buf[1] ^ uw_cpuid_buf[2] ^ uw_cpuid_buf[3]);
}

// Live parameter/locals across cpuid so the prologue pushes rbx and keeps its CFA-24 slot.
long uw_cpuid_saved(long leaf, long a, long b, long c)
{
    unsigned r0, r1, r2, r3;
    long kept = a * 3 + b * 5 + c * 7;
    __asm__ __volatile__("cpuid" : "=a"(r0), "=b"(r1), "=c"(r2), "=d"(r3) : "a"((unsigned)leaf), "c"(0u));
    return (long)(r0 ^ r1 ^ r2 ^ r3) + kept;
}

void uw_cx16_setup(long cell_lo, long cell_hi, long exp_lo, long exp_hi)
{
    uw_cx16_cell = ((__int128)(unsigned long)cell_lo) | ((__int128)cell_hi << 64);
    uw_cx16_exp = ((__int128)(unsigned long)exp_lo) | ((__int128)exp_hi << 64);
}

long uw_cx16_read_cell_lo(void)
{
    return (long)uw_cx16_cell;
}

long uw_cx16_read_exp_lo(void)
{
    return (long)uw_cx16_exp;
}

// Zero prologue pushes with lock cmpxchg16b borrowing rbx; tested on both match and mismatch outcomes.
long uw_cx16_nosave(void)
{
    return (long)__atomic_compare_exchange_n(&uw_cx16_cell, &uw_cx16_exp, ((__int128)99 << 64) | (__int128)77, 0,
                                             __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// Live locals across lock cmpxchg16b; tested on both match and mismatch outcomes.
long uw_cx16_saved(long cell_lo, long exp_lo, long des_lo, long extra)
{
    __int128 cell = (__int128)cell_lo;
    __int128 exp = (__int128)exp_lo;
    long kept = extra * 11 + des_lo * 3;
    int ok = __atomic_compare_exchange_n(&cell, &exp, (__int128)des_lo, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return (long)ok * 1000 + (long)cell + (long)exp + kept;
}

// Realigned frame with a 7th stack argument modified in the body, stepped from entry through stub, body,
// both restores of rbp (`mov rbp, [rbp]` and `leave`), and `ret` without calling external functions.
long uw_aligned_step(long a, long b, long c, long d, long e, long f, long g)
{
    _Alignas(64) long buf[8];
    g += a * 2 + f * 3;
    for (int i = 0; i < 8; i += 1)
    {
        buf[i] = g + b + c + d + e + i;
    }
    return buf[0] + buf[7] + g + (long)((unsigned long)buf % 64u);
}

// Multiple return sites (mid-function and trailing ret in -O2).
long uw_multi_ret(long x, long y)
{
    if (x > 0)
    {
        return x * 3 + y;
    }
    if (x < -10)
    {
        return y - x;
    }
    return x + y + 1;
}
