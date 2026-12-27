// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `aligned` on functions (#5861): on the declaration, the definition or both, on static, inline, variadic, K&R and
// function-returning ones, in declarator lists, through function typedefs and in blocks, on the first and the last
// function of .text, with plain functions between. the suite compares `__alignof__` and the results with clang's and
// the linked addresses with the alignments.
#include "fn_align.h"

FA_ALIGN(128) int fa_first(int x)
{
    return x + 1;
}

int fa_plain1(int x)
{
    return x * 3;
}

int fa_decl(int x) FA_ALIGN(256);
int fa_plain2(int x)
{
    return x > 100 ? fa_decl(x - 100) : fa_plain1(x);
}

int fa_decl(int x)
{
    int s = 0;
    for (int i = 0; i < x; i += 1)
    {
        s += fa_plain1(i) ^ fa_first(s);
    }
    return s;
}

FA_ALIGN(64) int fa_def(int x)
{
    int r;
    switch (x)
    {
        case 1: r = 5; break;
        case 2: r = 9; break;
        case 3: r = 11; break;
        case 4: r = 7; break;
        case 5: r = 2; break;
        default: r = fa_decl(x); break;
    }
    return r;
}

int fa_big_decl(int x) FA_ALIGN(512);
FA_ALIGN(32) int fa_big_decl(int x)
{
    return x - 7;
}

int fa_big_def(int x) FA_ALIGN(32);
FA_ALIGN(512) int fa_big_def(int x)
{
    return -x;
}

static int fa_static(int x) FA_ALIGN(1024);
static int fa_static(int x)
{
    return x ^ 5;
}

static inline int fa_inline_decl(int x) FA_ALIGN(128);
static inline int fa_inline_decl(int x)
{
    return x ^ 6;
}

static inline FA_ALIGN(256) int fa_inline_def(int x)
{
    return x ^ 7;
}

static inline int fa_inline_after(int x) FA_ALIGN(2048)
{
    return x ^ 9;
}

int fa_bare(int x) __attribute__((aligned));
int fa_bare(int x)
{
    return x + 16;
}

int fa_four(int x) __attribute__((__aligned__(4)));
int fa_four(int x)
{
    return x + 4;
}

int fa_one(int x) FA_ALIGN(1);
int fa_one(int x)
{
    return x + 100;
}

FA_ALIGN(64) int fa_lead1(int x), fa_lead2(int x);
int fa_list1(int x), fa_list2(int x) FA_ALIGN(128), fa_list3(int x);
int fa_lead1(int x)
{
    return x + 21;
}

int fa_lead2(int x)
{
    return x + 22;
}

int fa_list1(int x)
{
    return x + 31;
}

int fa_list2(int x)
{
    return x + 32;
}

int fa_list3(int x)
{
    return x + 33;
}

typedef int FaPlain(int x);
typedef int FaAligned(int x) FA_ALIGN(64);
FaAligned fa_typedef;
FaPlain fa_typedef_after FA_ALIGN(128);
FA_ALIGN(32) FaPlain fa_typedef_lead;
int fa_typedef(int x)
{
    return x + 41;
}

int fa_typedef_after(int x)
{
    return x + 42;
}

int fa_typedef_lead(int x)
{
    return x + 43;
}

int (*fa_returns_fn(int x))(int) FA_ALIGN(64);
int (*fa_returns_fn(int x))(int)
{
    return x != 0 ? fa_def : fa_plain1;
}

FA_ALIGN(128) int fa_kr(x)
int x;
{
    return x - 8;
}

// The block's declarations come before the definitions, so they align them.
int fa_block(int x)
{
    int fa_inner1(int x) FA_ALIGN(256), fa_inner2(int x);
    extern FA_ALIGN(64) int fa_inner3(int x);
    FaAligned fa_inner4;
    return fa_inner1(x) + fa_inner2(x) + fa_inner3(x) + fa_inner4(x) + (int)__alignof__(fa_inner1);
}

int fa_inner1(int x)
{
    return x + 51;
}

int fa_inner2(int x)
{
    return x + 52;
}

int fa_inner3(int x)
{
    return x + 53;
}

int fa_inner4(int x)
{
    return x + 54;
}

int fa_variadic_n(int n, ...) FA_ALIGN(128);
int fa_variadic_n(int n, ...)
{
    __builtin_va_list l;
    __builtin_va_start(l, n);
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += __builtin_va_arg(l, int);
    }
    __builtin_va_end(l);
    return s;
}

int fa_variadic(int x)
{
    return fa_variadic_n(3, x, x + 1, x + 2) + (int)((unsigned long)&fa_variadic_n % 128);
}

// A frame realigned for its local (#5571) in an aligned function.
int fa_frame(int x) FA_ALIGN(64);
int fa_frame(int x)
{
    _Alignas(128) int y[4] = { x, x + 1 };
    int* volatile p = y;
    return p[1] + (int)((unsigned long)p % 128);
}

int fa_shared(int x)
{
    return x + 61;
}

_Static_assert(__alignof__(fa_decl) == 256 && __alignof__((fa_big_def)) == 512 && _Alignof fa_static == 1024 &&
               __alignof__(&fa_decl) == 8, "the largest request of each function");

int fa_returned(int x)
{
    return fa_returns_fn(x)(x) + (int)((unsigned long)&fa_returns_fn % 64);
}

#define FA_ROW(f) { #f, f, __alignof__(f) }
const FaRow fa_rows[] = {
    FA_ROW(fa_first), FA_ROW(fa_decl), FA_ROW(fa_def), FA_ROW(fa_big_decl), FA_ROW(fa_big_def), FA_ROW(fa_static),
    FA_ROW(fa_inline_decl), FA_ROW(fa_inline_def), FA_ROW(fa_inline_after), FA_ROW(fa_bare), FA_ROW(fa_four), FA_ROW(fa_one),
    FA_ROW(fa_lead1), FA_ROW(fa_lead2), FA_ROW(fa_list2), FA_ROW(fa_typedef), FA_ROW(fa_typedef_after), FA_ROW(fa_typedef_lead),
    FA_ROW(fa_kr), FA_ROW(fa_inner1), FA_ROW(fa_inner3), FA_ROW(fa_inner4), FA_ROW(fa_frame), FA_ROW(fa_shared),
    // Without the attribute only their results matter.
    { "fa_plain1", fa_plain1, 1 }, { "fa_plain2", fa_plain2, 1 }, { "fa_list1", fa_list1, 1 }, { "fa_list3", fa_list3, 1 },
    { "fa_block", fa_block, 1 }, { "fa_inner2", fa_inner2, 1 }, { "fa_variadic", fa_variadic, 1 }, { "fa_returned", fa_returned, 1 },
};
const unsigned int fa_row_count = sizeof(fa_rows) / sizeof(fa_rows[0]);

FA_ALIGN(4096) int fa_last(int x)
{
    static const void* const target[] = { &&even, &&odd };
    goto *target[x & 1];
even:
    return fa_static(x) + fa_inline_decl(x);
odd:
    return fa_inline_def(x) + fa_inline_after(x);
}
