// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pragmas inside function bodies (#6124): `#pragma STDC` changes no layout, and `#pragma pack` keeps its stack there.
// pragma_in_body_main.c prints the sizes and offsets; the values suite builds it with clang. What a body's pragma leaves for the
// code after it is in wf_opt_test.c.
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
