// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Macros that become a `)`, a `(` or a `,`. A call's arguments are found before their macros are replaced (C17 6.10.3p10), so such a macro in them changes
// nothing about the call. In what an argument became, it does: the call that is made of that is found after it was replaced. The plans that are read
// again had that the other way round in each of these uses. research/wf0c-next/macros/separators.py has all combinations.

#define PP_M_JOIN(a, b) a##b
#define PP_M_SAME(x) x
#define PP_M_CALL(f, x) f(x)
#define PP_M_END )
#define PP_M_BEGIN + (3
#define PP_M_FIVE , 5
#define PP_M_TWO 5, 6
#define PP_M_DROPS(x)
#define PP_M_REST(x, ...) __VA_ARGS__
#define PP_M_FIRST(x, ...) x
#define PP_M_TENS(x) (x) * 10

// The name that `##` makes in an argument is replaced before the call is made, and ends it or divides its arguments, also those that the callee drops.
#define PP_M_ENDED (3 + 4 PP_M_CALL(PP_M_DROPS, PP_M_JOIN(PP_M_, END)) * 2
#define PP_M_DIVIDED (1 + PP_M_CALL(PP_M_REST, PP_M_JOIN(PP_M_, TWO)))
#define PP_M_KEPT (1 + PP_M_CALL(PP_M_FIRST, PP_M_JOIN(PP_M_, TWO)))
#define PP_M_ENDS(x) )
#define PP_M_PARAMETER(f) (3 + 4 PP_M_CALL(PP_M_DROPS, f(1)) * 3
int pp_moved_before(int which)
{
    return which == 0 ? PP_M_ENDED : which == 1 ? PP_M_DIVIDED : which == 2 ? PP_M_KEPT : PP_M_PARAMETER(PP_M_ENDS);
}

// What a call, a word or a `##` leaves is called with the text behind it: the macros in there are replaced after the arguments are found.
#define PP_M_OPENED PP_M_SAME(PP_M_TENS)(1 PP_M_BEGIN) * 2)
#define PP_M_ONE (PP_M_SAME(PP_M_FIRST)(4 PP_M_FIVE))
#define PP_M_MADE (PP_M_JOIN(PP_M_, FIRST)(4 PP_M_FIVE))
#define PP_M_OWN (PP_M_##FIRST(4 PP_M_FIVE))
#define PP_M_TWICE (PP_M_CALL(PP_M_SAME, PP_M_FIRST)(4 PP_M_FIVE))
#define PP_M_INNER (PP_M_SAME(PP_M_SAME(PP_M_FIRST)(4 PP_M_FIVE)))
int pp_moved_behind(int which)
{
    return which == 0 ? PP_M_OPENED : which == 1 ? PP_M_ONE : which == 2 ? PP_M_MADE : which == 3 ? PP_M_OWN : which == 4 ? PP_M_TWICE : PP_M_INNER;
}
