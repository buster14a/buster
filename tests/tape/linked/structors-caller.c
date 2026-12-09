// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this unit is cross-linked with the other compiler's. main returns 7; its destructor of the lowest priority,
// which runs after every other, ends the program with 0 where the others ran and the constructors ran in their order.

#include "structors.h"

void _exit(int status);

extern struct StructorItem __start_tape_structor_items[];
extern struct StructorItem __stop_tape_structor_items[];

struct StructorItem caller_item __attribute__((section("tape_structor_items"))) = { 300, "caller" };
// The specifiers' section is both declarators', and a declarator's own its alone (#4252).
__attribute__((section("tape_structor_items"))) struct StructorItem caller_pair_a = { 1000, "pair_a" }, caller_pair_b = { 2000, "pair_b" };
struct StructorItem caller_own __attribute__((section("tape_structor_items"))) = { 4000, "own" }, caller_outside = { 8000, "outside" };
static const long caller_limits[] __attribute__((section("tape_structor_limits"))) = { 1, 2, 3 };

static void __attribute__((constructor(130))) caller_middle(void)
{
    structor_note('c');
}

static void __attribute__((destructor(300))) caller_last(void)
{
    _exit(structor_destructed == 3 ? 0 : 1);
}

static int same(const char* a, const char* b)
{
    while (*a != 0 && *a == *b)
    {
        a += 1;
        b += 1;
    }
    return *a == *b;
}

int main(void)
{
    long ids = 0;
    long count = 0;
    for (const struct StructorItem* item = __start_tape_structor_items; item < __stop_tape_structor_items; item += 1)
    {
        ids += item->id;
        count += item->name[0] != 0;
    }
    const int ordered = same(structor_log, "acbz");
    return ids == 7330 && count == 6 && caller_outside.id == 8000 && caller_limits[2] == 3 && ordered ? 7 : 2;
}
