// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pragmas inside function bodies (#6124): `#pragma STDC` changes no layout, and `#pragma pack` keeps its stack there.
// The second half has what a body's pragma leaves for the declarations after it (#6139).
// pragma_in_body_main.c prints the sizes and offsets; the values suite builds it with clang.
#define PAIR(tag) struct tag { char c; double d; }
#define SIZE(tag) (int)(sizeof(struct tag) * 100 + __builtin_offsetof(struct tag, d))

int pb_contract_default(void)
{
#pragma STDC FP_CONTRACT DEFAULT
    PAIR(A);
    return SIZE(A);
}

int pb_contract_on(void)
{
#pragma STDC FP_CONTRACT ON
    PAIR(A);
    return SIZE(A);
}

int pb_contract_off(void)
{
#pragma STDC FP_CONTRACT OFF
    PAIR(A);
    return SIZE(A);
}

int pb_fenv(void)
{
#pragma STDC FENV_ACCESS ON
    PAIR(A);
    return SIZE(A);
}

// The structure's bytes, which pragma_in_body_main.c reads at the offset that the layout should have.
double pb_read(const void* p);
double pb_bytes(void)
{
#pragma STDC FP_CONTRACT ON
    PAIR(Inside);
    struct Inside v = { 1, 2.5 };
    return pb_read(&v);
}

// push and pop in a body, under a packing from file scope that pop goes back to.
#pragma pack(push, 4)
int pb_nested(void)
{
    PAIR(A);
#pragma pack(push, 1)
    PAIR(B);
#pragma pack(push)
#pragma pack(2)
    PAIR(C);
#pragma pack(pop)
    PAIR(D);
#pragma pack(pop)
    PAIR(E);
    return SIZE(A) + 3 * SIZE(B) + 5 * SIZE(C) + 7 * SIZE(D) + 11 * SIZE(E);
}
#pragma pack(pop)

// Static functions are compiled when something uses them, after the rest of the file, with the packing of their place.
#pragma pack(push, 2)
static int late(int x)
{
    PAIR(A);
#pragma pack(push, 1)
    PAIR(B);
#pragma pack(pop)
    PAIR(C);
    return x + SIZE(A) + 3 * SIZE(B) + 5 * SIZE(C);
}
#pragma pack(pop)
int pb_late(void)
{
    return late(1);
}

// _Pragma, in a block, in a loop and in a block of its own.
int pb_places(int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
    {
        _Pragma("pack(push, 1)")
        PAIR(A);
        _Pragma("pack(pop)")
        PAIR(B);
        s += SIZE(A) + 3 * SIZE(B);
    }
    {
        _Pragma("STDC FENV_ACCESS ON")
        PAIR(C);
        s += SIZE(C);
    }
    return s;
}

// A body that the optimizer leaves to -O0's code: a _Complex value.
#pragma pack(push, 4)
int pb_fallback(void)
{
#pragma STDC FENV_ACCESS ON
    _Complex double z = 1.0;
    PAIR(A);
    PAIR(B);
#pragma pack(push, 1)
    PAIR(C);
#pragma pack(pop)
    PAIR(D);
    return SIZE(A) + 3 * SIZE(B) + 5 * SIZE(C) + 7 * SIZE(D) + (int)__real__ z;
}
#pragma pack(pop)

// A pack holds from its place on, past its function's end. A push and its pop in two bodies, with a push and a pop of its own in
// a third, and functions without a pragma around them.
PAIR(Start);
int pb_first(void)
{
    PAIR(A);
    return SIZE(A);
}
int pb_opens(void)
{
    PAIR(A);
#pragma pack(push, 1)
    PAIR(B);
    return SIZE(A) + 3 * SIZE(B);
}
PAIR(Opened);
int pb_inside(void)
{
    PAIR(A);
    return SIZE(A);
}
int pb_own(void)
{
    PAIR(A);
#pragma pack(push, 2)
    PAIR(B);
#pragma pack(pop)
    PAIR(C);
    return SIZE(A) + 3 * SIZE(B) + 5 * SIZE(C);
}
PAIR(Owned);
int pb_shuts(int n)
{
    PAIR(A);
    if (n)
    {
        for (;;)
        {
#pragma pack(pop)
            break;
        }
    }
    PAIR(B);
    return SIZE(A) + 3 * SIZE(B) + n;
}
PAIR(Shut);

// Bodies that nothing calls, which are never compiled, and one that is, after the rest of the file, more than once.
static inline int unused(void)
{
#pragma pack(push, 4)
    return 1;
}
PAIR(AfterUnused);
static inline int unused_parameters(int a, struct AfterUnused* b)
{
#pragma pack(push, 2)
    return a + (int)sizeof(*b);
}
PAIR(AfterParameters);
static inline __attribute__((always_inline)) int expanded(int x)
{
    PAIR(A);
#pragma pack(1)
    PAIR(B);
#pragma pack(pop)
    PAIR(C);
    return x + SIZE(A) + 3 * SIZE(B) + 5 * SIZE(C);
}
PAIR(AfterExpanded);
static int plain(int x)
{
    PAIR(A);
#pragma pack(pop)
    PAIR(B);
    return x + SIZE(A) + 3 * SIZE(B);
}
PAIR(AfterPlain);
int pb_calls(void)
{
    PAIR(A);
    return expanded(1) + 7 * expanded(2) + 11 * plain(3) + 13 * SIZE(A);
}

// An old-style definition, one that returns a pointer to a function, and one whose code can't run.
int pb_old_style(a, b) int a; long b;
{
#pragma pack(push, 1)
    return a + (int)b;
}
PAIR(AfterOldStyle);
int (*pb_returns_function(void))(void)
{
#pragma pack(2)
    return pb_first;
}
PAIR(AfterReturns);
int pb_dead(void)
{
    return 5;
    if (0)
    {
#pragma pack(pop)
    }
}
PAIR(AfterDead);

// This definition spans several 64-token blocks and the small tile targets. The
// first push must survive a carry. The later _Pragma still changes the next record
// even though this inline definition is never called (#6506).
#define PB_STEP(n) n += 1; n += 2; n += 3; n += 4
#define PB_RUN(n) PB_STEP(n); PB_STEP(n); PB_STEP(n); PB_STEP(n)
static inline int pb_carried(int n)
{
#pragma pack(push, 1)
    PB_RUN(n);
    PB_RUN(n);
    PB_RUN(n);
    PB_RUN(n);
    _Pragma("pack(push, 2)")
    PB_RUN(n);
    PB_RUN(n);
    PB_RUN(n);
    PB_RUN(n);
    _Pragma("pack(pop)")
    return n;
}
PAIR(AfterCarried);
#pragma pack(pop)

const int pb_after[13] = {
    SIZE(Start), SIZE(Opened), SIZE(Owned), SIZE(Shut), SIZE(AfterUnused), SIZE(AfterParameters), SIZE(AfterExpanded),
    SIZE(AfterPlain), SIZE(AfterOldStyle), SIZE(AfterReturns), SIZE(AfterDead), sizeof(struct Owned), SIZE(AfterCarried),
};

// Discarded floating-point operations under FENV_ACCESS ON must still run for their exception flags (#6581).
void pb_fenv_discard_div(double a, double b)
{
#pragma STDC FENV_ACCESS ON
    (void)(a / b);
}

double pb_fenv_discard_keep(double a, double b)
{
#pragma STDC FENV_ACCESS ON
    (void)(a / b);
    return a + 1.0;
}

void pb_fenv_discard_trunc(double a)
{
#pragma STDC FENV_ACCESS ON
    (void)(float)a;
}

void pb_fenv_discard_fptosi(double a)
{
#pragma STDC FENV_ACCESS ON
    (void)(int)a;
}

void pb_fenv_discard_sitofp(long long a)
{
#pragma STDC FENV_ACCESS ON
    (void)(float)a;
}

void pb_fenv_discard_ld_div(long double a, long double b)
{
#pragma STDC FENV_ACCESS ON
    (void)(a / b);
}

int pb_fenv_cond_br(double a, double b)
{
#pragma STDC FENV_ACCESS ON
    return a < b ? 1 : 2;
}
