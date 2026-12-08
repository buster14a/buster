// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: this unit is cross-linked with the other compiler's: objects in a section both units name, constructors and
// destructors with priorities and without.

#include "structors.h"

char structor_log[16];
unsigned structor_count;
int structor_destructed;

void structor_note(char letter)
{
    if (structor_count < sizeof(structor_log) - 1u)
    {
        structor_log[structor_count] = letter;
        structor_count += 1;
    }
}

struct StructorItem callee_first __attribute__((section("tape_structor_items"))) = { 10, "first" };
struct StructorItem callee_second __attribute__((section("tape_structor_items"))) = { 20, "second" };
long callee_zeros[4] __attribute__((section(".bss.tape_structor_zeros")));

static void __attribute__((constructor(150))) callee_late(void)
{
    structor_note('b');
}

__attribute__((constructor(120))) void callee_early(void)
{
    structor_note('a');
}

static void callee_plain(void) __attribute__((constructor));

static void callee_plain(void)
{
    structor_note('z');
}

static void __attribute__((destructor(400))) callee_destructed_first(void)
{
    structor_destructed |= 1;
}

static void __attribute__((destructor)) callee_destructed_before(void)
{
    structor_destructed |= 2;
}
