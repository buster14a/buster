// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Attributes that put things in the object (#5572): constructor and destructor functions with and without
// priorities (.init_array.N/.fini_array.N), one declared apart from its definition; objects placed by section(...)
// and walked through __start_/__stop_ (file-scope, static local, aligned, zero), integer mode(...) typedefs, and an
// ifunc whose resolver picks the implementation. attr_init_main.c prints what they did.

#include <stdio.h>

int ai_order[8];
int ai_norder;

__attribute__((constructor(200))) static void ai_ctor_200(void)
{
    ai_order[ai_norder++] = 200;
}

__attribute__((constructor(101))) static void ai_ctor_101(void)
{
    ai_order[ai_norder++] = 101;
}

static void ai_ctor_plain(void) __attribute__((constructor));

static void ai_ctor_plain(void)
{
    ai_order[ai_norder++] = 1;
}

__attribute__((destructor)) static void ai_dtor(void)
{
    printf("destructor ran after main\n");
}

struct ai_reg
{
    const char* name;
    int (*fn)(int);
};

static int ai_twice(int x)
{
    return 2 * x;
}

static int ai_thrice(int x)
{
    return 3 * x;
}

#define AI_REGISTER(n, f) static const struct ai_reg ai_reg_##n __attribute__((section("ai_regs"), used)) = { #n, f }
AI_REGISTER(twice, ai_twice);
AI_REGISTER(thrice, ai_thrice);
extern const struct ai_reg __start_ai_regs[];
extern const struct ai_reg __stop_ai_regs[];

__attribute__((section("ai_counters"))) int ai_hits[3] = { 1, 2, 3 };
__attribute__((section("ai_zeroes"))) char ai_zbuf[5];
__attribute__((aligned(64), section("ai_aligned"))) int ai_al = 7;

int ai_walk_regs(char* out, int cap)
{
    int n = 0;
    for (const struct ai_reg* r = __start_ai_regs; r < __stop_ai_regs; r++)
    {
        n += snprintf(out + n, (size_t)(cap - n), "%s:%d ", r->name, r->fn(5));
    }
    return (int)(__stop_ai_regs - __start_ai_regs);
}

int ai_counter(void)
{
    static int calls __attribute__((section("ai_counters"))) = 40;
    calls += 1;
    return calls + ai_hits[0] + ai_hits[2] + ai_zbuf[4] + ai_al + (int)((unsigned long)&ai_al % 64u);
}

typedef int ai_ti __attribute__((mode(TI)));
typedef unsigned ai_qi __attribute__((mode(QI)));
typedef unsigned int __attribute__((__mode__(__HI__))) ai_hi;
typedef int ai_di __attribute__((mode(DI)));
typedef unsigned ai_word __attribute__((mode(word)));
typedef unsigned ai_unwind_u __attribute__((__mode__(__unwind_word__)));
typedef int ai_unwind_s __attribute__((mode(unwind_word)));

int ai_modes(void)
{
    typedef int local_qi __attribute__((mode(QI)));
    ai_qi q = (ai_qi)300;
    local_qi l = (local_qi)200;
    ai_hi h = (ai_hi)70000;
    ai_ti t = 1;
    t <<= 100;
    const ai_unwind_u uu = (ai_unwind_u)-1;
    const ai_unwind_s us = (ai_unwind_s)-1;
    return (int)(sizeof(ai_ti) * 10000 + sizeof(ai_qi) * 1000 + sizeof(ai_hi) * 100 + sizeof(ai_di) * 10 + sizeof(ai_word) +
                 sizeof(ai_unwind_u) + sizeof(ai_unwind_s)) +
           q + l + h + (int)(t >> 99) + (uu > 0u ? 1 : 0) + (us < 0 ? 2 : 0);
}

static int ai_impl(int x)
{
    return x + 1000;
}

static void* ai_resolve(void)
{
    return (void*)ai_impl;
}

int ai_ifn(int x) __attribute__((ifunc("ai_resolve")));
