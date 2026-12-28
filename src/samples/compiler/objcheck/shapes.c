// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Every shape that wf_objcheck's rules look at (#5837), so that each of its seeded faults (src/tests/
// compiler/objcheck_faults.c) has a place in this unit's object. wf_gates' objcheck gate compiles it with both paths and with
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

extern void abort(void) __attribute__((noreturn));

static unsigned oc_cpuid_out[4];
static __int128 oc_cx16_cell;
static __int128 oc_cx16_exp;

// Zero prologue callee-saved pushes: -O0 borrows rbx on the stack (DW_CFA_expression) and -O2 in r9 (DW_CFA_register).
void oc_cpuid_nosave(void)
{
    __asm__ __volatile__("cpuid"
                         : "=a"(oc_cpuid_out[0]), "=b"(oc_cpuid_out[1]), "=c"(oc_cpuid_out[2]), "=d"(oc_cpuid_out[3])
                         : "a"(0u), "c"(0u));
}

// Live locals across cpuid so prologue pushes rbx and keeps its CFA-24 slot.
unsigned oc_cpuid_saved(unsigned leaf, unsigned a, unsigned b, unsigned c)
{
    unsigned r0, r1, r2, r3;
    unsigned kept = a * 3u + b * 5u + c * 7u;
    __asm__ __volatile__("cpuid" : "=a"(r0), "=b"(r1), "=c"(r2), "=d"(r3) : "a"(leaf), "c"(0u));
    return r0 + r1 + r2 + r3 + kept;
}

// Zero prologue pushes with lock cmpxchg16b borrowing rbx.
int oc_cmpxchg16b_nosave(void)
{
    return __atomic_compare_exchange_n(&oc_cx16_cell, &oc_cx16_exp, (__int128)7, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// Realigned frame with a 7th stack argument copied by the realignment stub and modified in the body.
long oc_aligned_arg7(long a, long b, long c, long d, long e, long f, long g)
{
    _Alignas(64) long buf[8];
    g += a + f;
    buf[0] = b + c;
    buf[1] = d + e + g;
    external((int)g, buf);
    return buf[0] + buf[1] + g;
}

// Multiple return sites (mid-function and trailing ret in -O2).
long oc_multi_ret(long x, long y)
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

// Function with no reachable ret in -O2.
void oc_noreturn(int x)
{
    if (x)
    {
        abort();
    }
    abort();
}

int (*const oc_pointers[3])(int, int) = { oc_leaf, oc_table, oc_leaf };
