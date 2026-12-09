// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code clang -O0 doesn't emit (#4590): internal functions nothing emitted calls (unused, static inline, a chain, a
// recursive one, one an unused object names, one only dead code calls), a constant condition's branch, and statements
// after a return, a break, a continue, a goto or a noreturn call. Only that code names `missing`, which nothing
// defines: the tape path's object must not name it, as clang's doesn't. The code after them that a jump reaches (a
// for's step after a continue, a do's condition, a switch's dispatch after a return) runs; run's result is clang's.
// stdio.h's asm labels (glibc's redirections) join no internal function: they don't keep the unused ones.
#include <stdio.h>

extern long missing(void);

static long unused_helper(void)
{
    return missing();
}

static inline long unused_inline(void)
{
    return missing();
}

static long chain_tail(void)
{
    return missing();
}

static long chain_head(void)
{
    return chain_tail();
}

static long recursive(long n)
{
    return n != 0 ? recursive(n - 1) : missing();
}

static long (*const unused_table[])(void) = { unused_helper };

static long only_dead_calls(void)
{
    return missing();
}

static long live_step(long x)
{
    return x * 3;
}

static long live_more(long r)
{
    return r < 40;
}

static _Noreturn void halt(void)
{
    for (;;)
    {
    }
}

static long dispatch(long x)
{
    long r = 0;
    switch (x)
    {
        case 0:
            r += 1;
            break;
        case 1:
            r += 3;
            break;
        case 2:
            r += 5;
            break;
        case 3:
            r += 7;
            break;
        case 4:
            r += 9;
            break;
        default:
            return r + 11;
            r += missing();
    }
    return r;
}

long run(long x)
{
    long r = x;
    if (0)
    {
        r += missing();
        r += only_dead_calls();
    }
    if (sizeof(int) == 4)
    {
        r += 1;
    }
    else
    {
        r += missing();
    }
    if (1.0 == 0)
    {
        r += missing();
    }
    r += live_step(x);
    switch (x)
    {
        case 1:
            return 1;
            r += missing();
        default:
            break;
    }
    for (long i = 0; i < 4; i += 1)
    {
        if (i == 1)
        {
            continue;
        }
        r += i;
        continue;
        r += missing();
    }
    do
    {
        r += 10;
        if (r < 30)
        {
            continue;
        }
        break;
        r += missing();
    } while (live_more(r));
    goto skip;
    r += missing();
skip:
    if (x == 99)
    {
        halt();
        r += missing();
    }
    r = r * 100 + dispatch(x % 7);
    return r;
    r += missing();
}
