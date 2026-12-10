// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: objects in a section of zeros (".bss.NAME", SHT_NOBITS) with an initializer that is a zero alone, as lane.c's
// BUSTER_START_DATA objects are (`check_tier1_ready = 0`, in main_unit_checker.c): `0`, `{ 0 }` and `{ }`, beside one
// without, written and read. run's value is clang -O0's.

static __attribute__((section(".bss.tape_zeros"), aligned(64))) _Bool ready = 0;
static __attribute__((section(".bss.tape_zeros"), aligned(64))) long counts[4] = { 0 };
static __attribute__((section(".bss.tape_zeros"))) struct Pair { long a; int b; } pair = { };
static __attribute__((section(".bss.tape_zeros"))) int plain;

long run(long x)
{
    const long before = ready + counts[0] + counts[3] + pair.a + pair.b + plain;
    ready = x > 0;
    counts[x & 3] = x * 3;
    pair.b = (int)x;
    plain = (int)(x * 5);
    return before * 1000 + ready * 100 + counts[x & 3] + pair.b + plain;
}
