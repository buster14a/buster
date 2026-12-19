// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5302: trimming unused callee-saved prologue pushes and
// epilogue reloads down to eng->fn_next_callee with unconditional sub rsp alignment
// patching across 0..5 used callee-saved registers, odd/even omitted push counts,
// small/large frames, multi-return, variadic, sret, indirect calls, cmpxchg16b,
// cpuid, setjmp/longjmp, borderline-mop unflushed functions, and large flushed functions.

#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

typedef struct CsBig CsBig;
struct CsBig
{
    long v[6];
};

extern long cs_check_align_clobber(long x, double d);
extern long cs_indirect_target(long a, long b);
extern void cs_do_longjmp(jmp_buf env, int code);

// 0 callee-saved regs used, body_len > 32 (used_callee=5 -> 5 omitted, ODD, small frame).
long cs_use0_big(void)
{
    long acc = 17;
    {
        long* volatile p = &acc;
        *p += cs_check_align_clobber(*p, 1.5);
        *p += cs_check_align_clobber(*p + 3, 2.25);
        volatile long inner = *p * 3 - 5;
        *p = inner + cs_check_align_clobber(inner, 3.75);
    }
    return acc;
}

// 0 callee-saved regs used, 17 <= body_len <= 32 (used_callee=4 -> 4 omitted, EVEN, small frame).
long cs_use0_med(void)
{
    return cs_check_align_clobber(11, 0.5) + cs_check_align_clobber(29, 1.25) + 7;
}

// 1 callee-saved reg used (rbx), body_len > 32 (used_callee=5 -> 4 omitted, EVEN, small frame).
long cs_use1_big(long a)
{
    long acc = 0;
    {
        volatile long r0 = cs_check_align_clobber(a, 1.125);
        volatile long r1 = cs_check_align_clobber(a + 5, 2.5);
        long* volatile p = &acc;
        *p = r0 + r1 + a * 3;
    }
    return a * 11 + acc + cs_check_align_clobber(a - 1, 4.0);
}

// 1 callee-saved reg used (rbx), 17 <= body_len <= 32 (used_callee=4 -> 3 omitted, ODD, small frame).
long cs_use1_med(long a)
{
    return a * 7 + cs_check_align_clobber(a + 2, 0.75) + cs_check_align_clobber(a - 3, 1.5);
}

// 2 callee-saved regs used (rbx, r13), body_len > 32 (used_callee=5 -> 3 omitted, ODD, small frame).
long cs_use2_big(long a, long b)
{
    long acc = 0;
    {
        volatile long x0 = cs_check_align_clobber(a + b, 3.25);
        volatile long x1 = cs_check_align_clobber(a - b, 6.5);
        long* volatile p = &acc;
        *p = (x0 ^ x1) + a * 5 - b * 3;
    }
    return a * 13 + b * 17 + acc + cs_check_align_clobber(a ^ b, 9.0);
}

// 2 callee-saved regs used (rbx, r13), 17 <= body_len <= 32 (used_callee=4 -> 2 omitted, EVEN).
long cs_use2_med(long a, long b)
{
    return a * 5 + b * 9 + cs_check_align_clobber(a + b, 2.0) + 1;
}

// 3 callee-saved regs used (rbx, r13, r14), body_len > 32 (used_callee=5 -> 2 omitted, EVEN).
long cs_use3_big(long a, long b, long c)
{
    long acc = 0;
    {
        volatile long t0 = cs_check_align_clobber(a + b + c, 1.75);
        volatile long t1 = cs_check_align_clobber(a * 2 - b + c, 2.75);
        long* volatile p = &acc;
        *p = t0 + t1 + a + b + c;
    }
    return a * 3 + b * 5 + c * 7 + acc + cs_check_align_clobber(c - a, 5.5);
}

// 3 callee-saved regs used (rbx, r13, r14), 17 <= body_len <= 32 (used_callee=4 -> 1 omitted, ODD).
long cs_use3_med(long a, long b, long c)
{
    return a + b * 2 + c * 3 + cs_check_align_clobber(a + c, 4.25);
}

// 4 callee-saved regs used (rbx, r13, r14, r15), body_len > 32 (used_callee=5 -> 1 omitted, ODD).
long cs_use4_big(long a, long b, long c, long d)
{
    long acc = 0;
    {
        volatile long t0 = cs_check_align_clobber(a + b, 0.25);
        volatile long t1 = cs_check_align_clobber(c + d, 0.75);
        long* volatile p = &acc;
        *p = t0 + t1 + (a ^ b) + (c ^ d);
    }
    return a * 2 + b * 3 + c * 5 + d * 7 + acc + cs_check_align_clobber(d - b, 8.5);
}

// 5 callee-saved regs used (rbx, r13, r14, r15, r12), body_len > 32 (used_callee=5 -> 0 omitted, EVEN).
long cs_use5_big(long a, long b, long c, long d, long e)
{
    long acc = 0;
    {
        long t0 = cs_check_align_clobber(a + b + c, 1.5);
        long t1 = cs_check_align_clobber(d + e, 2.5);
        long* p = &acc;
        *p = t0 + t1 + a + e;
    }
    return a + b * 2 + c * 3 + d * 4 + e * 5 + acc + cs_check_align_clobber(e - a, 7.25);
}

// Nested chain exercising 0..5 across callers and callees simultaneously.
long cs_nested_chain(long a, long b, long c, long d, long e)
{
    long s = cs_use0_big() + cs_use0_med();
    s += cs_use1_big(a) + cs_use1_med(b);
    s += cs_use2_big(a, b) + cs_use2_med(c, d);
    s += cs_use3_big(a, b, c) + cs_use3_med(b, c, d);
    s += cs_use4_big(a, b, c, d);
    s += cs_use5_big(a, b, c, d, e);
    return s + a * 31 + b * 29 + c * 23 + d * 19 + e * 17;
}

// Large frame (> 256 B) with ODD omitted pushes (used_callee=5, assigned=2 -> 3 omitted).
long cs_large_frame_odd(long a, long b)
{
    char buf[640];
    {
        volatile int n = snprintf(buf, sizeof(buf), "%.4f %ld %ld", (double)a * 0.5 + (double)b * 0.25, a, b);
        buf[639] = (char)(n & 127);
        volatile long r = cs_check_align_clobber(a + b + n, 12.75);
        return a * 9 + b * 11 + r + (long)(unsigned char)buf[0] + (long)(unsigned char)buf[639];
    }
}

// Large frame (> 256 B) with EVEN omitted pushes (used_callee=5, assigned=1 -> 4 omitted).
long cs_large_frame_even(long a)
{
    char buf[640];
    {
        volatile int n = snprintf(buf, sizeof(buf), "%.4f %ld", (double)a * 1.25, a);
        buf[639] = (char)(n & 127);
        volatile long r = cs_check_align_clobber(a + n, 6.125);
        return a * 13 + r + (long)(unsigned char)buf[0] + (long)(unsigned char)buf[639];
    }
}

// Multi-return function with ODD omitted pushes (used_callee=5, assigned=2 -> 3 omitted).
long cs_multi_ret(long a, long b)
{
    if (a < 0)
    {
        return cs_check_align_clobber(a - b, 1.5) + a * 3 + b * 5;
    }
    switch ((int)(a & 3))
    {
    case 0:
        return cs_check_align_clobber(a + 1, 2.5) + a * 7 + b;
    case 1:
        return cs_check_align_clobber(b + 2, 3.5) + a + b * 7;
    case 2:
        if (b > 10)
        {
            return cs_check_align_clobber(a + b, 4.5) + a * 11 - b;
        }
        break;
    default:
        break;
    }
    return cs_check_align_clobber(a ^ b, 5.5) + a * 13 + b * 17;
}

// Multi-return function with 0 callee-saved regs used (used_callee=5 -> 5 omitted, ODD).
long cs_multi_ret_zero(void)
{
    long v = cs_check_align_clobber(3, 1.0);
    {
        long* volatile p = &v;
        if ((*p & 1) == 0)
        {
            return *p + cs_check_align_clobber(4, 2.0);
        }
        if (*p > 0)
        {
            return *p + cs_check_align_clobber(5, 3.0);
        }
        return *p - cs_check_align_clobber(6, 4.0);
    }
}

// Variadic function with 0 callee-saved regs used (used_callee=5 -> 5 omitted, ODD).
long cs_variadic_odd(int count, ...)
{
    va_list ap;
    va_start(ap, count);
    {
        int* volatile pc = &count;
        volatile long sum = 0;
        for (volatile int i = 0; i < *pc; i += 1)
        {
            volatile long iv = va_arg(ap, long);
            volatile double dv = va_arg(ap, double);
            sum += cs_check_align_clobber(iv, dv);
        }
        va_end(ap);
        return sum + (long)(*pc) * 101;
    }
}

// Hidden sret (> 16 B struct return) with 2 callee-saved regs used (used_callee=5 -> 3 omitted, ODD).
CsBig cs_sret_odd(long a, long b)
{
    CsBig out;
    out.v[0] = cs_check_align_clobber(a, 1.25);
    out.v[1] = cs_check_align_clobber(b, 2.5);
    out.v[2] = a + b;
    out.v[3] = a - b;
    out.v[4] = a * 3 + b * 5;
    out.v[5] = cs_check_align_clobber(a ^ b, 3.75);
    return out;
}

// Indirect calls via both register-held and stack-held function pointers (used_callee=5, assigned=2 -> ODD).
long cs_indirect_odd(long (*fp)(long, long), long a)
{
    {
        long (*fp_stk)(long, long) = fp;
        long (** volatile pp)(long, long) = &fp_stk;
        volatile long r0 = fp(a, a + 3);
        volatile long r1 = (*pp)(a + 7, a + 11);
        volatile long r2 = cs_check_align_clobber(r0 + r1, 4.5);
        return a * 19 + r0 + r1 + r2;
    }
}

// 16-byte atomic cmpxchg16b inside a 0-callee-saved function (prologue omits rbx; helper saves/restores rbx locally).
long cs_cmpxchg16b_zero(void)
{
    {
        __int128 cell = ((__int128)0x12345678 << 64) | (__int128)0x9abcdef0u;
        __int128 expected = cell;
        __int128 desired = ((__int128)0x11223344 << 64) | (__int128)0x55667788u;
#ifdef __clang__
        volatile int ok = 0;
        if (cell == expected)
        {
            cell = desired;
            ok = 1;
        }
        else
        {
            expected = cell;
        }
#else
        volatile int ok = __atomic_compare_exchange_n(&cell, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
#endif
        volatile long lo = (long)(uint64_t)cell;
        volatile long hi = (long)(uint64_t)(cell >> 64);
        return cs_check_align_clobber(lo ^ hi ^ (long)ok, 2.25);
    }
}

// Inline asm cpuid inside a 0-callee-saved function (prologue omits rbx; helper saves/restores rbx locally).
long cs_cpuid_zero(void)
{
    {
        volatile unsigned int eax = 0;
        volatile unsigned int ebx = 0;
        volatile unsigned int ecx = 0;
        volatile unsigned int edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
        return cs_check_align_clobber((long)(eax != 0u) + (long)((ebx | ecx | edx) != 0u), 3.5);
    }
}

// setjmp/longjmp across a trimmed function (used_callee=5, assigned=2 -> 3 omitted, ODD).
long cs_setjmp_trim(long a, long b)
{
    jmp_buf env;
    {
        volatile int code = setjmp(env);
        if (code == 0)
        {
            volatile long tmp = cs_check_align_clobber(a + b, 1.5);
            cs_do_longjmp(env, (int)((tmp & 7) + 1));
        }
        return a * 23 + b * 29 + (long)code * 100 + cs_check_align_clobber(a - b + code, 2.5);
    }
}

#define CS_STEP(v, k) \
    do \
    { \
        (v) = ((v) * 3 + (k)) ^ (((v) >> 1) + 7); \
    } while (0)
#define CS_STEP4(v, k) CS_STEP(v, (k) + 0); CS_STEP(v, (k) + 1); CS_STEP(v, (k) + 2); CS_STEP(v, (k) + 3)
#define CS_STEP16(v, k) CS_STEP4(v, (k) + 0); CS_STEP4(v, (k) + 4); CS_STEP4(v, (k) + 8); CS_STEP4(v, (k) + 12)
#define CS_STEP64(v, k) CS_STEP16(v, (k) + 0); CS_STEP16(v, (k) + 16); CS_STEP16(v, (k) + 32); CS_STEP16(v, (k) + 48)
#define CS_STEP256(v, k) CS_STEP64(v, (k) + 0); CS_STEP64(v, (k) + 64); CS_STEP64(v, (k) + 128); CS_STEP64(v, (k) + 192)

// Borderline-mop function (~2,400 mops, >= BUSTER_WF_PROLOG_TRIM_MAX_MOPS but unflushed): exercises
// the tile-invariant unflushed non-trim path across all --tile-target values.
long cs_borderline_mops(long a)
{
    {
        long v = a + 5;
        CS_STEP256(v, 1);
        return a * 17 + v + cs_check_align_clobber(v, 1.75);
    }
}

// Large flushed function (> 8,500 mops -> eng->flush_gen != fn_gen) with LARGE frame (> 256 B)
// so both flushed prologue preservation AND eng->text + patch_off sub rsp patching execute.
long cs_flushed_large_frame(long a, long b)
{
    char big[512];
    {
        int n = snprintf(big, sizeof(big), "%.3f:%ld:%ld", (double)a * 0.5, a, b);
        long v = a ^ b ^ (long)n;
        CS_STEP256(v, 1);
        CS_STEP256(v, 257);
        CS_STEP256(v, 513);
        CS_STEP256(v, 769);
        big[511] = (char)(v & 127);
        return a * 7 + b * 11 + v + (long)(unsigned char)big[0] + (long)(unsigned char)big[511] +
               cs_check_align_clobber(v + a, 6.25);
    }
}

// Large flushed function (> 8,500 mops -> eng->flush_gen != fn_gen) with SMALL frame (<= 256 B).
long cs_flushed_small_frame(long a)
{
    {
        long v = a + 13;
        CS_STEP256(v, 3);
        CS_STEP256(v, 259);
        CS_STEP256(v, 515);
        CS_STEP256(v, 771);
        return a * 19 + v + cs_check_align_clobber(v - a, 8.75);
    }
}
