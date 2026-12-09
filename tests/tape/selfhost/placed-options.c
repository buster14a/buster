// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252's named sections under #4251's options (c_tape_test.c's tape_test_placed_options): five sections the unit
// names, two with relocations, so that their places in the file are those the thread-local sections, -fcf-protection's
// note and -fpatchable-function-entry's table have where a unit has them; a function aligned to 64; a tentative object
// of external linkage, a common symbol under -fcommon; and with PLACED_TLS a thread-local object.
struct Pair
{
    long a;
    const char* name;
};

static long one __attribute__((section("opt_one"))) = 5;
static long* one_place __attribute__((section("opt_one"))) = &one;
static const long table[] __attribute__((section("opt_table"))) = { 2, 3, 5, 7, 11 };
static struct Pair pairs[] __attribute__((section("opt_pairs"))) = { { 1, "a" }, { 2, "bb" } };
static long zeros[4] __attribute__((section(".bss.opt_zeros")));
static const char text[] __attribute__((section("opt_text"))) = "options";
long tentative;
#ifdef PLACED_TLS
static __thread long per_thread = 9;
#endif

static __attribute__((noinline, aligned(64))) long scaled(long x)
{
    return x * *one_place + table[x & 3];
}

long run(long x)
{
    zeros[x & 3] = x;
    tentative += x;
    long sum = scaled(x) + pairs[x & 1].a * 100 + (long)text[x & 3] * 1000 + zeros[x & 3] * 10000 + tentative * 100000;
    sum += pairs[1].name[1] * 1000000L;
#ifdef PLACED_TLS
    per_thread += x;
    sum += per_thread * 100000000L;
#endif
    return sum;
}
