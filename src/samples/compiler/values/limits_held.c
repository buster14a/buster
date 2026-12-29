// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions with 127 and 128 parameters, one behind the other, in a unity unit, which holds static functions back until something
// names them (#5607). Each has to get its own list and its own promoted parameters.
#include "limits.h"

#define LIM_HELD_INT(d, k) int p##d##k;
#define LIM_HELD 0
#include "limits_held_body.c"
#define LIM_HELD 1
#include "limits_held_body.c"
#define LIM_HELD 2
#include "limits_held_body.c"

#define LIM_HELD_CALLS(n)                                                                                                    \
    (lim_held_last##n(LIM_127(LIM_HELD_NUMBER, LIM_COMMA), 0.5f) + 10000 * lim_held_mixed##n(LIM_127(LIM_VALUE, LIM_COMMA)) + \
     10000 * lim_held_old##n(LIM_127(LIM_OLD_VALUE, LIM_COMMA)) + 10000 * lim_held_inline##n(LIM_127(LIM_OLD_VALUE, LIM_COMMA)))
#define LIM_HELD_NUMBER(d, k) d##k

// The last one first, so that no function is read where it stands.
int lim_held(int which)
{
    return which == 2 ? LIM_HELD_CALLS(2) : which == 1 ? LIM_HELD_CALLS(1) : LIM_HELD_CALLS(0);
}
