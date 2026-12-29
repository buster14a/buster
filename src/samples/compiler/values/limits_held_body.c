// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// limits_held.c's functions number LIM_HELD, one behind the other: which old-style parameters arrive promoted differs between them.
#define LIM_HELD_JOIN(a, b) a##b
#define LIM_HELD_NAME(a, b) LIM_HELD_JOIN(a, b)

static LIM_OLD(LIM_HELD_NAME(lim_held_old, LIM_HELD))
static LIM_MIXED(LIM_HELD_NAME(lim_held_mixed, LIM_HELD))
static inline LIM_OLD(LIM_HELD_NAME(lim_held_inline, LIM_HELD))

static int LIM_HELD_NAME(lim_held_last, LIM_HELD)(LIM_127(LIM_NAME, LIM_COMMA), last)
    LIM_127(LIM_HELD_INT, LIM_NOTHING)
    float last;
{
    enum { LIM_K = LIM_HELD };
    return (last == 0.5f) * 1000 + p126 + LIM_K;
}

#undef LIM_HELD_JOIN
#undef LIM_HELD_NAME
#undef LIM_HELD
