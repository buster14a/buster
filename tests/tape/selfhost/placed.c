// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: objects in sections they name (writable, read-only, .data.NAME and .bss.NAME, an array its initializer
// completes, a pointer to another object), functions aligned past 16, and clang's no_builtin attribute.

struct Item
{
    long id;
    const char* name;
};

static long counter __attribute__((section("tape_counters"))) = 3;
static long* counter_place __attribute__((section("tape_counters"))) = &counter;
static const long limits[] __attribute__((section("tape_limits"))) = { 4, 9, 16, 25, 36 };
static const char label[] __attribute__((section("tape_label"))) = "placed";
static long scratch[6] __attribute__((section(".bss.tape_scratch")));
static long seeded __attribute__((section(".data.tape_seeded"))) = 11;
static struct Item items[] __attribute__((section("tape_items"))) = { { 1, "one" }, { 2, "two" }, { 3, "three" } };

static __attribute__((noinline, aligned(64), no_builtin("memset"))) long clear(long* p, long n)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        p[i] = 0;
        s += i;
    }
    return s;
}

// clang's own attribute after a declarator whose parameters hold parentheses: no -Wgcc-compat (#4252).
static long placed_apply(long x, long (*step)(long)) __attribute__((no_builtin("memcpy")))
{
    return step(step(x));
}

__attribute__((aligned(256))) long placed_next(long x)
{
    return x + 1;
}

__attribute__((aligned(32))) static long placed_twice(long x);

static long placed_twice(long x)
{
    return x * 2;
}

long run(long x)
{
    long total = *counter_place + (long)sizeof(limits) + (long)sizeof(label);
    for (unsigned i = 0; i < sizeof(scratch) / sizeof(scratch[0]); i += 1)
    {
        scratch[i] = (long)i + x;
    }
    total = total * 10 + clear(scratch, 6) + scratch[5];
    for (unsigned i = 0; i < 5; i += 1)
    {
        total = total * 3 + limits[i];
    }
    for (unsigned i = 0; i < 3; i += 1)
    {
        total = total * 5 + items[i].id + items[i].name[0];
    }
    total += label[1] + seeded + placed_next(x) + placed_twice(x) + placed_apply(x, placed_next);
    const long misplaced = (long)((unsigned long)&clear & 63u) + (long)((unsigned long)&placed_next & 255u) + (long)((unsigned long)&placed_twice & 31u);
    return total + misplaced * 1000000000;
}
