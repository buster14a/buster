// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `__attribute__((cleanup(fn)))` (#5572): fn(&var) runs, innermost variable first, on every way out of the variable's
// scope: the block's closing brace, return (with the value kept across the calls: int, struct in memory and in two
// SSE registers, long double, double, __int128, void), break and continue, goto out of the scope (forward and
// backward, past a declaration), switch, do-while, if/else, and leading, middle and trailing attribute spellings over
// declarator lists. Each function leaves its trace in ac_trace for attr_cleanup_main.c to print.

#include <stdlib.h>
#include <string.h>

int ac_trace[256];
int ac_ntrace;

static void ac_note(int* p)
{
    ac_trace[ac_ntrace++] = *p;
}

static inline void ac_freep(void* p)
{
    void** q = p;
    if (*q != NULL)
    {
        ac_trace[ac_ntrace++] = 1000 + (int)strlen(*q);
    }
    free(*q);
}

static void ac_later(int* p);

struct ac_big
{
    long a, b, c;
};

struct ac_dd
{
    double x, y;
};

static void ac_note_big(struct ac_big* p)
{
    ac_trace[ac_ntrace++] = (int)(p->a + p->b + p->c);
}

int ac_loop(int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
    {
        int v __attribute__((cleanup(ac_note))) = 10 + i;
        if (i == 1)
        {
            continue;
        }
        if (i == 3)
        {
            break;
        }
        s += v;
    }
    return s;
}

int ac_nested(int n)
{
    int a __attribute__((cleanup(ac_note))) = 1;
    {
        int b __attribute__((cleanup(ac_note))) = 2;
        {
            int c __attribute__((cleanup(ac_note))) = 3;
            if (n == 0)
            {
                return 100 + a + b + c;
            }
        }
        if (n == 1)
        {
            return 101;
        }
    }
    return 102;
}

int ac_gotos(int n)
{
    int r = 0;
    int a __attribute__((cleanup(ac_note))) = 20;
again:
    {
        int b __attribute__((cleanup(ac_note))) = 21 + r;
        r++;
        if (r < 3)
        {
            goto again;
        }
        if (n)
        {
            goto out;
        }
        int c __attribute__((cleanup(ac_note))) = 30;
        (void)c;
        (void)b;
    }
out:
    return r + a;
}

int ac_goto_back_past(int n)
{
    int i = 0;
top:
    if (i < n)
    {
        int x __attribute__((cleanup(ac_note))) = 300 + i;
        i++;
        (void)x;
        goto top;
    }
    return i;
}

int ac_goto_before_decl(int n)
{
    int i = 0;
    {
    again:
        i++;
        int x __attribute__((cleanup(ac_note))) = 400 + i;
        if (i < n)
        {
            goto again;
        }
        (void)x;
    }
    return i;
}

struct ac_big ac_ret_big(void)
{
    int x __attribute__((cleanup(ac_note))) = 40;
    struct ac_big b = { 1, 2, 3 };
    (void)x;
    return b;
}

struct ac_dd ac_ret_dd(void)
{
    int x __attribute__((cleanup(ac_note))) = 41;
    struct ac_dd d = { 1.5, 2.5 };
    (void)x;
    return d;
}

long double ac_ret_ld(void)
{
    int x __attribute__((cleanup(ac_note))) = 42;
    (void)x;
    return 3.25L;
}

double ac_ret_d(void)
{
    int x __attribute__((cleanup(ac_note))) = 43;
    (void)x;
    return 4.5;
}

__int128 ac_ret_i128(void)
{
    int x __attribute__((cleanup(ac_note))) = 44;
    (void)x;
    return ((__int128)5 << 64) | 6;
}

int ac_switch(int k)
{
    int r = 0;
    switch (k)
    {
        case 1:
        {
            int x __attribute__((cleanup(ac_note))) = 50;
            r = x;
            break;
        }
        default:
            r = -1;
    }
    return r;
}

int ac_do_while(void)
{
    int i = 0;
    do
    {
        int x __attribute__((cleanup(ac_note))) = 60 + i;
        i++;
        (void)x;
    } while (i < 2);
    return i;
}

int ac_spellings(void)
{
    __attribute__((cleanup(ac_note))) int a = 70, b = 71;
    int c __attribute__((cleanup(ac_note))) = 72, d = 73;
    char* s __attribute__((cleanup(ac_freep))) = strdup("hello");
    int e __attribute__((cleanup(ac_later))) = 74;
    int __attribute__((cleanup(ac_note))) m = 75;
    struct ac_big __attribute__((cleanup(ac_note_big))) bb = { 7, 8, 9 };
    return a + b + c + d + (int)strlen(s) + e + m + (int)bb.a;
}

static void ac_later(int* p)
{
    ac_trace[ac_ntrace++] = -*p;
}

void ac_void(int n)
{
    int x __attribute__((cleanup(ac_note))) = 80;
    (void)x;
    if (n)
    {
        return;
    }
    ac_trace[ac_ntrace++] = 81;
}

int ac_if_else(int n)
{
    if (n)
    {
        int x __attribute__((cleanup(ac_note))) = 90;
        n += x;
    }
    else
    {
        int y __attribute__((cleanup(ac_note))) = 91;
        n -= y;
    }
    return n;
}

int ac_while(int n)
{
    while (n > 0)
    {
        int x __attribute__((cleanup(ac_note))) = 100 + n;
        n--;
        (void)x;
        if (n == 1)
        {
            int z __attribute__((cleanup(ac_note))) = 200;
            (void)z;
            continue;
        }
    }
    return n;
}

int ac_fall_off(int* out)
{
    int x __attribute__((cleanup(ac_note))) = 110;
    *out = x;
    {
        int y __attribute__((cleanup(ac_note))) = 111;
        *out += y;
    }
    return 0;
}
