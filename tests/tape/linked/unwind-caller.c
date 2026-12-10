// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4734: steps through unwind-callee.c's code one instruction at a time (the trap flag) and, at each instruction,
// compares the frames _Unwind_Backtrace finds with the calls the steps have seen: the return addresses of the calls
// still open, innermost first. An FDE whose rows are wrong anywhere (a `ret` whose CFA is still rbp's) skips or invents
// a frame there. The result is checked against the same functions' value computed here.

#define _GNU_SOURCE

#include "unwind.h"

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include <unwind.h>

#define UNWIND_DEPTH 64

typedef struct UnwindCall UnwindCall;
struct UnwindCall
{
    uintptr_t back; // the return address
    uintptr_t sp;   // rsp at the callee's entry, where `back` is
};

static long (*const unwind_entries[UNWIND_FUNCTIONS])(long) = {
    unwind_begin, unwind_leaf, unwind_homes, unwind_tail, unwind_switch, unwind_mid, unwind_end,
};

static UnwindCall unwind_calls[UNWIND_DEPTH];
static volatile int unwind_depth;
static volatile long unwind_steps;
static volatile long unwind_failures;
static uintptr_t unwind_found[UNWIND_DEPTH + 8];
static int unwind_found_count;

static _Unwind_Reason_Code unwind_frame(struct _Unwind_Context* context, void* data)
{
    (void)data;
    _Unwind_Reason_Code reason = _URC_NO_REASON;
    if (unwind_found_count < UNWIND_DEPTH + 8)
    {
        unwind_found[unwind_found_count] = (uintptr_t)_Unwind_GetIP(context);
        unwind_found_count += 1;
    }
    else
    {
        reason = _URC_END_OF_STACK;
    }
    return reason;
}

static void unwind_step(int signal, siginfo_t* info, void* opaque)
{
    (void)signal;
    (void)info;
    const ucontext_t* const context = (const ucontext_t*)opaque;
    const uintptr_t pc = (uintptr_t)context->uc_mcontext.gregs[REG_RIP];
    const uintptr_t sp = (uintptr_t)context->uc_mcontext.gregs[REG_RSP];
    const uintptr_t low = (uintptr_t)unwind_begin;
    const uintptr_t high = (uintptr_t)unwind_end;
    int depth = unwind_depth;
    // A return to the innermost open call's caller closes it.
    if (depth > 0 && pc == unwind_calls[depth - 1].back && sp == unwind_calls[depth - 1].sp + 8u)
    {
        depth -= 1;
    }
    // An entry opens a call, or replaces the open one where its return address is in the same place (a musttail jump).
    for (int f = 0; f < UNWIND_FUNCTIONS; f += 1)
    {
        if (pc == (uintptr_t)unwind_entries[f])
        {
            const bool tail = depth > 0 && unwind_calls[depth - 1].sp == sp;
            depth -= tail ? 1 : 0;
            if (depth < UNWIND_DEPTH)
            {
                unwind_calls[depth].back = *(const uintptr_t*)sp;
                unwind_calls[depth].sp = sp;
                depth += 1;
            }
        }
    }
    unwind_depth = depth;
    if (pc >= low && pc < high)
    {
        unwind_steps += 1;
        unwind_found_count = 0;
        _Unwind_Backtrace(unwind_frame, NULL);
        // The interrupted instruction's own frame, then each open call's return address, innermost first.
        int at = 0;
        while (at < unwind_found_count && unwind_found[at] != pc)
        {
            at += 1;
        }
        bool same = at + depth < unwind_found_count;
        for (int d = 0; same && d < depth; d += 1)
        {
            same = unwind_found[at + 1 + d] == unwind_calls[depth - 1 - d].back;
        }
        if (!same)
        {
            if (unwind_failures == 0)
            {
                fprintf(stderr, "unwind: at %+ld from unwind_begin (depth %d) the frames differ:", (long)(pc - low), depth);
                for (int i = at; i < unwind_found_count && i < at + depth + 2; i += 1)
                {
                    fprintf(stderr, " %lx", (unsigned long)unwind_found[i]);
                }
                fprintf(stderr, "; expected");
                for (int d = 0; d < depth; d += 1)
                {
                    fprintf(stderr, " %lx", (unsigned long)unwind_calls[depth - 1 - d].back);
                }
                fprintf(stderr, "\n");
            }
            unwind_failures += 1;
        }
    }
}

static __attribute__((noinline)) long unwind_run(long (*function)(long), long x)
{
    unwind_depth = 0;
    __asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq" ::: "memory", "cc");
    const long result = function(x);
    __asm__ volatile("pushfq\n\tandq $-257, (%%rsp)\n\tpopfq" ::: "memory", "cc");
    return result;
}

static long expected_leaf(long x)
{
    return x == 99 ? 7 : x + 1;
}

static long expected_homes(long n)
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
            return expected_leaf(c);
        }
    }
    return a + b + c;
}

static long expected_switch(long x)
{
    long result = -x;
    switch (x & 3)
    {
        case 0:
            result = expected_leaf(x);
            break;
        case 1:
            result = expected_leaf(x + 2);
            break;
        case 2:
            result = expected_homes(x & 7);
            break;
        default:
            break;
    }
    return result;
}

static long expected_mid(long x)
{
    long total = expected_leaf(x) * 2;
    for (long i = 0; i < 4; i += 1)
    {
        total += expected_switch(x + i);
    }
    return total + expected_leaf(99);
}

int main(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = unwind_step;
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    int status = sigaction(SIGTRAP, &action, NULL) == 0 ? 0 : 1;
    for (long x = 0; x < 8 && status == 0; x += 1)
    {
        const long got = unwind_run(unwind_mid, x);
        if (got != expected_mid(x))
        {
            fprintf(stderr, "unwind: unwind_mid(%ld) is %ld, not %ld\n", x, got, expected_mid(x));
            status = 1;
        }
    }
    if (status == 0 && (unwind_failures != 0 || unwind_steps < 1000))
    {
        fprintf(stderr, "unwind: %ld of %ld instructions unwound wrongly\n", (long)unwind_failures, (long)unwind_steps);
        status = 1;
    }
    return status;
}
