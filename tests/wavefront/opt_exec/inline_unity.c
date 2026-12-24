// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static functions of a unity unit get code only once something refers to them, and the last ones are looked at first (#6090). Three lines that
// include a `.c` make this file such a unit. A function that goes into its callers, or might, is read before its own code is there. If it has a
// `_Generic`, -O0's reader checks it as well, and refers to what it calls before the optimizer's code does. Each `late_` function here is
// looked at before what refers to it has code, and has to have code in the end. The program prints what clang's code does as well, with and
// without -fno-inline.
#ifndef PART
#include <stdio.h>
typedef unsigned U;
#define NOINLINE static __attribute__((noinline))
#define STEP x = (x ^ (x >> 15)) * 0x2c1b3c6du;
#define STEPS STEP STEP STEP STEP
#define CHECKED(x) _Generic(x, U: 3u, long: 5u, default: 7u) // B1 doesn't read the other two
#define PART 1
#include "inline_unity.c"
#undef PART
#define PART 2
#include "inline_unity.c"
#undef PART
#define PART 3
#include "inline_unity.c"

#elif PART == 1
// What the external functions at the end call. The functions that these call follow behind them.
NOINLINE U late_leaf(U x);
NOINLINE U late_in_turn(U x);
static U late_address(U x);
static U late_table_entry(U x);
NOINLINE U late_never(U x);
static U (*const table[2])(U) = { late_table_entry, late_address };
// Its body goes into its only caller, and with it the reference to late_leaf.
static U taken_once(U x) { return late_leaf(x) * CHECKED(x); }
// It has more than 96 rows and stays a call, but not so many tokens that it isn't read for its callers. So its own code comes after late_in_turn
// has been looked at, which nothing else calls.
static U too_large(U x) { STEPS STEPS STEPS STEPS x += late_in_turn(x) * CHECKED(x); STEPS return x; }
static U passes_on(U x) { U (*const to)(U) = x & 1u ? late_address : table[x >> 1 & 1u]; return to(x) + CHECKED(x); }
// Only -O0's code refers to late_never.
static U only_checked(U x, int k) { if (k != 0) { return late_never(x); } return x + CHECKED(x); }

#elif PART == 2
static U late_of_late(U x);
NOINLINE U late_leaf(U x) { return late_of_late(x) + 2u; }
NOINLINE U late_in_turn(U x) { return x > 9u ? late_leaf(x) : late_of_late(x + CHECKED(x)); }
static U late_address(U x) { return late_of_late(x) * 11u; }
static U late_table_entry(U x) { return x > 3u ? late_leaf(x - 3u) : x; }
NOINLINE U late_never(U x) { return late_leaf(x) - 1u; }
static U late_of_late(U x) { STEPS STEPS STEPS STEPS STEPS STEPS return x * CHECKED(x); }

#else
U by_one_body(U x) { return taken_once(x) + 1u; }
U by_a_call(U x) { return too_large(x) * 3u + too_large(x + 1u); }
U by_an_address(U x) { return passes_on(x) ^ 5u; }
U by_no_code(U x) { return only_checked(x, 0); }
int main(void)
{
    for (U x = 0u; x < 9u; x += 1u)
    {
        printf("%u %u %u %u\n", by_one_body(x), by_a_call(x), by_an_address(x), by_no_code(x));
    }
    return 0;
}
#endif
