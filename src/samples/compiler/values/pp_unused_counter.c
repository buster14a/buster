// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An argument that the text doesn't use isn't replaced, so a __COUNTER__ in it counts nothing (C17 6.10.3.1p1), also where the macro has no plan, as one
// whose text ends with the name of a function-like macro.

int PP_U_CALLED(int x)
{
    return x;
}
#define PP_U_CALLED(x) x
#define PP_U_NAMES(x) PP_U_CALLED
#define PP_U_TWICE(x) x == x
#define PP_U_NOTHING(x)

int pp_unused_first(void)
{
    return __COUNTER__;
}
int pp_unused_counter(int which)
{
    const int one = (PP_U_NAMES(__COUNTER__) != 0) * 10 + __COUNTER__;
    const int two = (PP_U_TWICE(PP_U_NAMES(__COUNTER__))) * 10 + __COUNTER__;
    const int three = 10 PP_U_NOTHING(__COUNTER__) + __COUNTER__;
    return which == 0 ? one : which == 1 ? two : three;
}
