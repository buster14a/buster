// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Every shape that wf_objcheck's rules look at (#5837), so that each of its seeded faults (tools/wavefront/
// wf_objcheck_faults.c) has a place in this unit's object. wf_gates' objcheck gate compiles it with both paths and with
// clang; it is never run. oc_join is named there.
extern int external(int, ...);
extern int external_data;
extern int external_more;
extern _Thread_local int external_thread;
extern int external_weak __attribute__((weak));
extern int external_unused; // no symbol for any of these (#6318)
extern _Thread_local int external_thread_unused;
extern int external_weak_unused __attribute__((weak));
extern int external_named(void); // nor for this one, whose address nothing needs (#6423)
_Bool oc_has_named = external_named;

typedef struct Big Big;
struct Big
{
    long words[6];
};

extern int take(Big value, int a, int b, int c, int d, int e, int f, long g);

static int counter;
int visible = 3;
_Thread_local int per_thread = 4;

__attribute__((noinline)) static int helper(int x)
{
    counter += x;
    return external(x, counter);
}

// A call with stack arguments on one of two paths that meet again.
int oc_join(int c, Big* big)
{
    int r = c;
    if (c > 2)
    {
        r = take(*big, 1, 2, 3, 4, 5, 6, 7L + c);
    }
    r += external(r);
    return r;
}

// Locals whose addresses leave, and values that live across calls.
int oc_frame(int a, int b, int c)
{
    int grid[24];
    long pair[2] = { a, b };
    for (int i = 0; i < 24; i += 1)
    {
        grid[i] = helper(i * c) + b;
    }
    external(a, grid, pair, b * c);
    return grid[a & 15] + (int)pair[b & 1] + c;
}

int oc_named(int x)
{
    if (external_named)
    {
        x += !external_named + (external_named == 0);
    }
    return external_named ? x : 1;
}

int oc_leaf(int a, int b)
{
    return a * b + visible + external_data + external_more + external_thread + (&external_weak != 0 ? external_weak : 0) + per_thread;
}

#define BUSTER_CASE(n) case n: r = r * 3 + external(n + 1); break;
#define BUSTER_CASES(n) BUSTER_CASE(n) BUSTER_CASE(n + 1) BUSTER_CASE(n + 2) BUSTER_CASE(n + 3) BUSTER_CASE(n + 4) BUSTER_CASE(n + 5) BUSTER_CASE(n + 6) BUSTER_CASE(n + 7)

// Enough cases for a jump table on both paths.
int oc_table(int x, int r)
{
    switch (x)
    {
        BUSTER_CASES(0)
        BUSTER_CASES(8)
        BUSTER_CASES(16)
        BUSTER_CASES(24)
        BUSTER_CASES(32)
        BUSTER_CASES(40)
        BUSTER_CASES(48)
        BUSTER_CASES(56)
        default: r = -1; break;
    }
    return r;
}

int oc_goto(int x)
{
    static void* const to[3] = { &&one, &&two, &&three };
    goto *to[x % 3];
one:
    x = external(1);
two:
    x += external(2);
three:
    return x + helper(x);
}

// Its second frame has the first one's address in it.
int oc_aligned(int x, Big big)
{
    _Alignas(64) char line[64];
    external(x, line, big.words[1]);
    return line[x & 63];
}

int oc_variadic(int n, ...)
{
    __builtin_va_list list;
    __builtin_va_start(list, n);
    int r = 0;
    while (n > 0)
    {
        r += __builtin_va_arg(list, int);
        n -= 1;
    }
    __builtin_va_end(list);
    return r;
}

int (*const oc_pointers[3])(int, int) = { oc_leaf, oc_table, oc_leaf };
