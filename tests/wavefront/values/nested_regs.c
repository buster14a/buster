// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression and soundness fixture for #5300: register homing for nested-block locals and
// for-loop counters across both wf_stmt_local_decl_warm and wf_lower_local_decl_loop_cold,
// block-exit register reuse with #5302 fn_peak_callee tracking, goto/label reuse suppression,
// inner/outer shadowing, switch block locals, volatile + setjmp/longjmp + &x stack pinning,
// >5 concurrent locals spilling cleanly, sub-32-bit register narrowing, GNU ({ ... }) reentrancy,
// and scalar braced initializers.

#include <setjmp.h>
#include <stdint.h>

typedef volatile int NrVolInt;
typedef int (*NrBinFn)(int, int);

extern void nr_bump_int(int* p, int d);
extern long nr_clobber_call(long x);
extern void nr_do_longjmp(jmp_buf env, int code);
extern int nr_add_fn(int a, int b);
extern int nr_mul_fn(int a, int b);

// --- 1. Minimal functions checked by objdump for register homing vs stack pinning ---

// #5300 repro: for-loop counter declared inside `for (...)` must stay in a callee-saved reg (no rbp access in loop).
long nr_for_inside(long n)
{
    long t = 0;
    for (long i = 0; i < n; i += 1)
    {
        t += i * 3;
    }
    return t;
}

// #5300 repro: nested-block locals inside `if` (wf_stmt_local_decl_warm) must take callee-saved regs.
long nr_nested_warm(long n, const long* a)
{
    long t = 0;
    if (n > 0)
    {
        long s = 0;
        long j = 0;
        while (j < n)
        {
            s += a[j];
            j += 1;
        }
        t = s;
    }
    return t;
}

// 8 sibling for-loops (> 5): with block-exit reuse, every counter reuses %r14 (peak = 3: n, sum, counter).
long nr_sibling_fors_reuse(long n)
{
    long sum = 0;
    for (long i0 = 0; i0 < n; i0 += 1)
    {
        sum += nr_clobber_call(i0);
    }
    for (long i1 = 0; i1 < n; i1 += 1)
    {
        sum += nr_clobber_call(i1 + 10);
    }
    for (long i2 = 0; i2 < n; i2 += 1)
    {
        sum += nr_clobber_call(i2 + 20);
    }
    for (long i3 = 0; i3 < n; i3 += 1)
    {
        sum += nr_clobber_call(i3 + 30);
    }
    for (long i4 = 0; i4 < n; i4 += 1)
    {
        sum += nr_clobber_call(i4 + 40);
    }
    for (long i5 = 0; i5 < n; i5 += 1)
    {
        sum += nr_clobber_call(i5 + 50);
    }
    for (long i6 = 0; i6 < n; i6 += 1)
    {
        sum += nr_clobber_call(i6 + 60);
    }
    for (long i7 = 0; i7 < n; i7 += 1)
    {
        sum += nr_clobber_call(i7 + 70);
    }
    return sum;
}

// Sibling warm nested blocks reaching peak 4 callee-saved regs (a, b, t0, t1) then popping back to 2 before return:
// #5302 MUST save/restore peak (4), NEVER post-pop fn_next_callee (2)!
long nr_peak_after_pop(long a, long b)
{
    if (a > 0)
    {
        long t0 = nr_clobber_call(a + 1);
        long t1 = nr_clobber_call(b + 2);
        a += t0 ^ t1;
    }
    if (b > 0)
    {
        long u0 = nr_clobber_call(a - 3);
        long u1 = nr_clobber_call(b - 4);
        b += u0 + u1;
    }
    return a * 7 + b * 11;
}

// Nothing to keep: no saved register, and no room on the stack.
long nr_no_frame(void)
{
    return nr_clobber_call(9) + 1;
}

// Volatile nested locals (all syntactic forms) MUST stay on stack (0 callee-saved regs used in body!).
long nr_volatile_nested_zero(void)
{
    long out = 0;
    {
        volatile long a = nr_clobber_call(1);
        long volatile b = nr_clobber_call(2);
        long volatile c = nr_clobber_call(3), d = nr_clobber_call(4);
        NrVolInt e = (int)nr_clobber_call(5);
        long* volatile p = &out;
        *p = a + b * 2 + c * 3 + d * 4 + (long)e * 5;
    }
    return out;
}

// Address-taken nested local MUST stay on stack while non-address-taken sibling gets a register.
long nr_addr_taken_nested(long n)
{
    long acc = 0;
    if (n > 0)
    {
        int x = (int)n;
        long k = nr_clobber_call(n + 5);
        nr_bump_int(&x, 19);
        acc = (long)x + k * 3;
    }
    return acc;
}

// --- 2. Nested for-loops, multi-declarator for-init, break/continue, single-statement for ---

long nr_nested_fors(int rows, int cols)
{
    long total = 0;
    for (int i = 0; i < rows; i += 1)
    {
        long row_sum = 0;
        for (int j = 0; j < cols; j += 1)
        {
            if (j == 2)
            {
                continue;
            }
            if (i + j > 7)
            {
                break;
            }
            for (int k = 0; k < 3; k += 1)
            {
                row_sum += (long)(i * 100 + j * 10 + k);
            }
        }
        // Sibling inner for reusing j's register while i and row_sum stay live!
        for (int a = 0, b = cols - 1; a <= b; a += 1, b -= 1)
        {
            row_sum += (long)(a * 3 + b * 5);
        }
        // Single-statement for without braces (wf_close_single_stmt_ctrl_cold)
        for (int m = 0; m < 4; m += 1)
        {
            row_sum += (long)(m + i);
        }
        for (int s = 1; s <= 3; s += 1)
            row_sum += (long)(s * 7);
        total += row_sum;
    }
    return total;
}

// --- 3. Deep shadowing: outer reg <-> inner reg, outer reg <-> inner &x, outer reg <-> for counter ---

long nr_shadowing(long x, long y)
{
    long acc = x * 3 + y * 5;
    {
        long x = y + 100;
        {
            long y = x + 200;
            x += nr_clobber_call(y);
            acc += x + y;
        }
        // Here x is inner x (not clobbered by inner y), y is outer y!
        long z = nr_clobber_call(x - y);
        acc += z * 2 + x;
    }
    // Outer x and y must be completely intact!
    acc += x * 13 + y * 17;
    {
        // Inner block shadows x with an address-taken local, then exits back to outer reg x.
        int x = 41;
        nr_bump_int(&x, 9);
        acc += (long)x * 19;
    }
    acc += x * 23;
    {
        // Outer address-taken local v shadowed by inner register local v.
        int v = 7;
        nr_bump_int(&v, 4);
        {
            long v = nr_clobber_call(x + y);
            acc += v * 29;
        }
        acc += (long)v * 31;
    }
    // Shadow outer x inside a for-loop header.
    for (long x = 1; x <= 4; x += 1)
    {
        acc += x * 37;
    }
    acc += x * 41;
    return acc;
}

// --- 4. goto forward/backward across blocks and computed goto * ---

long nr_goto_blocks(int mode)
{
    long res = 1;
    if (mode == 1)
    {
        goto skip_first;
    }
    {
        long a = nr_clobber_call(10 + mode);
        res += a * 3;
        if (mode == 2)
        {
            goto mid_label;
        }
    }
skip_first:
    {
        long b = nr_clobber_call(20 + mode);
        res += b * 5;
    }
mid_label:
    {
        int count = 0;
        long acc = 0;
    back_loop:
        {
            long step = nr_clobber_call((long)(count + mode));
            acc += step;
        }
        count += 1;
        if (count < 3)
        {
            goto back_loop;
        }
        res += acc * 7;
    }
    return res;
}

long nr_computed_goto(int sel)
{
    void* targets[3] = { &&cg0, &&cg1, &&cg2 };
    long out = 0;
    goto *targets[sel & 3 ? (sel % 3) : 0];
cg0:
    {
        long a = nr_clobber_call(11);
        out = a * 3 + 1;
        goto cg_done;
    }
cg1:
    {
        long b = nr_clobber_call(22);
        out = b * 5 + 2;
        goto cg_done;
    }
cg2:
    {
        long c = nr_clobber_call(33);
        out = c * 7 + 3;
    }
cg_done:
    return out;
}

// --- 5. switch with >5 sibling case blocks, switch-scope local, fallthrough, and Duff loop ---

long nr_switch_blocks(int k, long seed)
{
    long out = 0;
    switch (k)
    {
        long shared;
    case 0:
        shared = seed + 1;
        {
            long t = nr_clobber_call(shared);
            out = shared + t * 2;
        }
        break;
    case 1:
        shared = seed + 2;
        {
            long t = nr_clobber_call(shared + 1);
            out = shared + t * 3;
        }
        break;
    case 2:
        shared = seed + 3;
        {
            long t = nr_clobber_call(shared + 2);
            out = shared + t * 4;
        }
        break;
    case 3:
        shared = seed + 4;
        {
            long t = nr_clobber_call(shared + 3);
            out = shared + t * 5;
        }
        break;
    case 4:
        shared = seed + 5;
        {
            long t = nr_clobber_call(shared + 4);
            out = shared + t * 6;
        }
        break;
    case 5:
        shared = seed + 6;
        {
            long t = nr_clobber_call(shared + 5);
            out = shared + t * 7;
        }
        break;
    case 6:
        shared = seed + 7;
        {
            long t = nr_clobber_call(shared + 6);
            out = shared + t * 8;
        }
        /* fallthrough */
    default:
        {
            long u = nr_clobber_call(seed + 9);
            out += u * 9;
        }
        break;
    }
    // Duff-style case inside loop within switch
    long duff = 0;
    int n = (k & 3) + 1;
    switch (n & 1)
    {
    case 0:
        do
        {
            {
                long a = seed + (long)n;
                duff += a;
            }
        case 1:
            {
                long b = seed * 2 + (long)n;
                duff += b;
            }
            n -= 2;
        } while (n > 0);
        break;
    default:
        break;
    }
    return out + duff;
}

// --- 6. >5 concurrent locals spilling cleanly + pointer at 5th slot (r12 avoidance) ---

long nr_more_than_5_concurrent(long a, long* arr)
{
    long out = 0;
    if (a > 0)
    {
        // a -> rbx (0), arr -> r13 (1), out -> r14 (2), c0 -> r15 (3),
        // p_spill cannot take r12 (slot 4) -> stack! c1 (non-pointer) takes r12 (4)!
        // c2, c3, c4 spill cleanly to stack!
        long c0 = nr_clobber_call(a + 1);
        long* p_spill = arr;
        long c1 = nr_clobber_call(a + 2);
        long c2 = nr_clobber_call(a + 3);
        long c3 = nr_clobber_call(a + 4);
        long c4 = nr_clobber_call(a + 5);
        long* p2_spill = arr + 1;
        out = c0 + c1 * 2 + c2 * 3 + c3 * 4 + c4 * 5 + p_spill[0] * 7 + p2_spill[0] * 11;
    }
    return out;
}

// --- 7. volatile nested locals across setjmp/longjmp + volatile fnptr + #5278 pointee nested ptr ---

long nr_setjmp_volatile_nested(long seed)
{
    jmp_buf env;
    long res = 0;
    if (seed != 0)
    {
        volatile long v_plain = seed;
        NrVolInt v_td = (int)seed;
        NrBinFn volatile v_fp = nr_add_fn;
        long non_vol_const = seed * 3 + 1;
        if (setjmp(env) == 0)
        {
            v_plain += 100;
            v_td += 200;
            v_fp = nr_mul_fn;
            nr_do_longjmp(env, 1);
        }
        // C17 7.13.2.1: volatile nested locals modified before longjmp MUST keep modified values;
        // unmodified non-volatile local MUST keep its pre-setjmp value!
        res = v_plain + (long)v_td + (long)v_fp(6, 7) + non_vol_const;
    }
    return res;
}

long nr_pointee_nested_ptr(int* arr, int idx)
{
    long acc = 0;
    if (idx >= 0)
    {
        int* p = arr;
        nr_bump_int(&p[idx], 5);
        acc = (long)p[idx] + (long)p[0] * 10;
    }
    return acc;
}

// --- 8. Sub-32-bit nested register locals (narrowing on warm + cold/for paths) ---

long nr_sub32_narrow(int x)
{
    long sum = 0;
    {
        uint8_t u8 = (uint8_t)x;
        int8_t s8 = (int8_t)x;
        uint16_t u16 = (uint16_t)x;
        int16_t s16 = (int16_t)x;
        _Bool b = (x != 0);
        sum += (long)u8 + (long)s8 * 3 + (long)u16 * 5 + (long)s16 * 7 + (long)b * 11;
    }
    {
        // Uncast out-of-range int -> narrow nested scalar (both warm and for-init cold paths!)
        unsigned char uc = x;
        signed char sc = x;
        unsigned short us = x;
        short ss = x;
        sum += (long)uc * 13 + (long)sc * 17 + (long)us * 19 + (long)ss * 23;
    }
    for (unsigned char c = 250; c != 4; c += 1)
    {
        sum += (long)c;
    }
    for (signed char k = -3; k < 3; k += 1)
    {
        sum += (long)k * 29;
    }
    return sum;
}

// --- 9. GNU statement expressions ({ ... }), scalar braced initializers, and nested FP locals ---

long nr_stmt_expr_and_brace(long a)
{
    // Sibling ({ ... }) returning register locals + cold multi-decl with nested ({ ... })
    long r0 = ({ long inner = nr_clobber_call(a + 1); inner * 2; }) +
              ({ long inner = nr_clobber_call(a + 2); inner * 3; });
    long r1 = 0;
    {
        long x = { a + 7 };
        long m = ({ long t = nr_clobber_call(x); t + 5; }), n = nr_clobber_call(x + 1);
        r1 = x + m * 3 + n * 5;
    }
    for (long i = { 0 }; i < 4; i += 1)
    {
        r1 += i * 11;
    }
    return r0 + r1;
}

double nr_nested_fp(int n, double base)
{
    double acc = 0.0;
    if (n > 0)
    {
        double step = base * 0.5;
        float scale = 1.25f;
        for (int i = 0; i < n; i += 1)
        {
            double term = (double)i * step + (double)scale;
            acc += term;
        }
    }
    return acc;
}
