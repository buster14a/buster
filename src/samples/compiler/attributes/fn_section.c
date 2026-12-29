// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions placed by __attribute__((section("NAME"))) (#5792): custom executable sections, calls to and from them,
// static and always_inline functions, alignment, realigned frames, computed goto, TLS, constructors, aliases,
// explicit .text, and a dead function dropped by --gc-sections.

#include <stdint.h>

extern int fs_ext_add(int a, int b);
extern int fs_ext_weak(void) __attribute__((weak));

__thread int fs_tls = 100;
int fs_ctor_ran;

__attribute__((section(".text.fs_hot"))) int fs_hot(int x, int y)
{
    return x + y + fs_ext_add(1, 2);
}

int fs_fwd(int x) __attribute__((section(".text.fs_fwd")));

int fs_fwd(int x)
{
    return fs_hot(x, 10) + x * 3;
}

int fs_def(int x);

__attribute__((section(".text.fs_def"))) int fs_def(int x)
{
    return x * 5;
}

__attribute__((section(".text"))) int fs_plain_text(int x)
{
    return x + 7;
}

__attribute__((section("fs_custom"))) int fs_cust_a(int x)
{
    return x + 11;
}

__attribute__((section("fs_custom"))) int fs_cust_b(int x)
{
    return fs_cust_a(x) + 13;
}

static int fs_local_plain(int x)
{
    return x * 2 + 1;
}

static __attribute__((noinline, section(".text.fs_stat1"))) int fs_stat1(int x)
{
    return fs_local_plain(x) + 4;
}

static __attribute__((noinline, section(".text.fs_stat2"))) int fs_stat2(int x)
{
    return fs_stat1(x) + 6;
}

int fs_call_statics(int x)
{
    return fs_stat2(x) + fs_local_plain(x);
}

static inline __attribute__((always_inline, section(".text.fs_ai"))) int fs_ai_small(int x)
{
    return x + 19;
}

static inline __attribute__((always_inline, section(".text.fs_ai_big"))) int fs_ai_switch(int x)
{
    switch (x & 3)
    {
        case 0:
            return 10;
        case 1:
            return 20;
        case 2:
            return 30;
        default:
            return 40;
    }
}

int fs_test_ai(int x)
{
    int (*fp)(int) = fs_ai_small;
    return fs_ai_small(x) + fp(x + 1) + fs_ai_switch(x);
}

__attribute__((section(".text.fs_al"), aligned(64))) int fs_aligned_a(int x)
{
    return x + 1;
}

__attribute__((section(".text.fs_al"), aligned(128))) int fs_aligned_b(int x)
{
    return x + 2;
}

int fs_test_aligned(void)
{
    uintptr_t a = (uintptr_t)(void*)fs_aligned_a;
    uintptr_t b = (uintptr_t)(void*)fs_aligned_b;
    return ((a & 63u) == 0u ? 1 : 0) + ((b & 127u) == 0u ? 2 : 0) + fs_aligned_a(3) + fs_aligned_b(4);
}

__attribute__((section(".text.fs_realign"), noinline)) int fs_realign(int n)
{
    _Alignas(64) int buf[16];
    buf[0] = n;
    return (((uintptr_t)(void*)buf & 63u) == 0u ? 100 : 0) + buf[0];
}

__attribute__((section(".text.fs_cg"), noinline)) int fs_cgoto(int n)
{
    static void* tab[] = { &&l0, &&l1, &&l2 };
    goto *tab[n % 3];
l0:
    return 101;
l1:
    return 202;
l2:
    return 303;
}

__attribute__((section(".text.fs_tls"), noinline)) int fs_tls_ext(int d)
{
    fs_tls += d;
    int (*p)(int, int) = fs_ext_add;
    int non_null = (fs_ext_add != 0) ? 1 : 0;
    int weak_null = (fs_ext_weak != 0) ? 10 : 0;
    return fs_tls + p(2, 3) + non_null + weak_null;
}

__attribute__((constructor(150), section(".text.fs_ctor"))) static void fs_ctor(void)
{
    fs_ctor_ran += 77;
}

__attribute__((section(".text.fs_alias"), noinline)) int fs_alias_target(int x)
{
    return x + 55;
}

int fs_alias(int x) __attribute__((alias("fs_alias_target")));

// An alias that asks for more than its target: the section takes it. clang and gcc differ, so only our objects are checked.
__attribute__((section(".text.fs_far"), noinline)) int fs_far_target(int x)
{
    return x + 23;
}

int fs_far(int x) __attribute__((aligned(4096), alias("fs_far_target")));

__attribute__((section(".text.fs_dead"))) int fs_dead_gc(int x)
{
    return x + 999;
}
