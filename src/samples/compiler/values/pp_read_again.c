// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Macros whose text becomes one that calls another macro, so that it has to be read again, and what is hidden there.

#define PP_A_TEXT_(...) #__VA_ARGS__
#define PP_A_TEXT(...) PP_A_TEXT_(__VA_ARGS__)

// The name of the call is an argument, as in MD5, and the call stands in another call's argument, as in Lua's op_arith.
#define PP_A_F(x, y, z) ((x & y) | (~x & z))
#define PP_A_ROUND(f, a, b, c) a += f(b, c, a);
#define PP_A_TWICE(k) PP_A_ROUND(PP_A_F, a, b, k) PP_A_ROUND(PP_A_F, b, k, a)
#define PP_A_SET(o, v) (o = (v))
#define PP_A_OP(op, x) PP_A_SET(r, op(x, 1)); PP_A_SET(s, op(x, 2))
#define PP_A_ADD(x, y) x + y
const char pp_again_calls[] = PP_A_TEXT(PP_A_TWICE(7) / PP_A_OP(PP_A_ADD, q));

// The number of the arguments makes the name, which is the caller's own in one text, as in musl's system calls.
#define PP_A_JOIN_(a, b) a##b
#define PP_A_JOIN(a, b) PP_A_JOIN_(a, b)
#define PP_A_COUNT_(a, b, c, d, n, ...) n
#define PP_A_COUNT(...) PP_A_COUNT_(__VA_ARGS__, 3, 2, 1, 0, )
#define PP_A_BY(name, ...) PP_A_JOIN(name, PP_A_COUNT(__VA_ARGS__))(__VA_ARGS__)
#define PP_A_ARG(x) ((long)(x))
#define pp_a_call1(n, a) (pp_a_call)(n, PP_A_ARG(a), 0)
#define pp_a_call2(n, a, b) pp_a_call2(n, PP_A_ARG(a), PP_A_ARG(b))
#define pp_a_call(...) PP_A_BY(pp_a_call, __VA_ARGS__)
#define PP_A_RESULT(...) result(pp_a_call(__VA_ARGS__))
const char pp_again_counted[] = PP_A_TEXT(pp_a_call(1, x) / pp_a_call(2, x, y) / PP_A_RESULT(3, pp_a_call(4, z)) / pp_a_call(5, 6));

// A word for a function-like macro, and a name of a constant that `##` makes.
#define PP_A_ALIAS PP_A_ADD
#define PP_A_ALIAS2 PP_A_ALIAS
#define PP_A_DIGITS 53
#define PP_A_TYPE(n) (PP_A_##n)
#define PP_A_WIDTH (64 - PP_A_TYPE(DIGITS))
const char pp_again_names[] = PP_A_TEXT(PP_A_ALIAS2(PP_A_ALIAS(1, 2), 3) / PP_A_WIDTH);

// The macro that is called now is in what an outer one became: its own text has that one's name, which stays, here as a function. Or its call is complete
// in an argument, and is replaced before the callee's name is hidden.
enum
{
    pp_a_sum = 3
};
int pp_a_third(int a, int b, int c, int d)
{
    return a * 1000 + b * 100 + c * 10 + d;
}
#define pp_a_sum(a, b) ((a + b) * 100000)
#define pp_a_third(a, b, c, d) c(1, 2)
#define PP_A_BACK(a, b) pp_a_third(a, b, pp_a_sum, 4)
#define PP_A_HIDDEN pp_a_third(, , PP_A_BACK, )
#define PP_A_LAST(a, b, c, d) d(7, 8)
#define PP_A_SECOND(a, b) b
#define PP_A_BEFORE PP_A_SECOND(, PP_A_LAST(, , , PP_A_SECOND))
int pp_again_hidden(void)
{
    return PP_A_HIDDEN * 10 + PP_A_BEFORE;
}

// Two macros that use each other: the one that is run with the plan of a third one doesn't know that the other one is hidden. And a macro's name that is
// left at the end of what an argument became, behind a call of that macro: the `(` that comes to stand behind it calls nothing.
#define pp_a_left(z, a) (pp_a_right)
#define pp_a_right pp_a_left(4, 1)
#define PP_A_OUTER pp_a_left(0, 0)
#define pp_a_last(a, b) b
#define PP_A_NAMED pp_a_last(, pp_a_last)
#define PP_A_CALLS(m) m(5, 6)
int (pp_a_left)(int z, int a)
{
    return z * 10 + a;
}
int (pp_a_last)(int a, int b)
{
    return a * 10 + b;
}
int pp_again_left(void)
{
    return (PP_A_OUTER + PP_A_OUTER + PP_A_OUTER) * 100 + PP_A_CALLS(PP_A_NAMED);
}

// A `##` whose other operand is empty leaves a macro's name, which is replaced; behind a call with an empty operand it leaves nothing.
#define PP_A_EMPTY
#define PP_A_LEFT(p, s) PP_A_EMPTY##s
#define PP_A_NONE()
#define PP_A_BOTH(name) PP_A_NONE()##name
#define PP_A_DROPS(a, b, c)
#define PP_A_ALL(x, y, z) PP_A_DROPS(, , )##z
const int pp_again_empty[] = { 1, PP_A_LEFT(, ) 2, PP_A_BOTH() 3, PP_A_ALL(, , ) 4 };

// A text that is too long to be written out is run with the plan, also between the parentheses of a call in an argument.
#define PP_A_ONE() 1
#define PP_A_TEN PP_A_ONE(), 2, 3, 4, 5, 6, 7, 8, 9, 10,
#define PP_A_LONG PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN PP_A_TEN
#define PP_A_LONGER 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, PP_A_LONG
#define PP_A_ARRAY(...) (const int[]){ PP_A_LONGER __VA_ARGS__ }
#define PP_A_BOTH_ENDS(begin, end) sizeof(begin) + (end)
#define PP_A_SCOPE(...) PP_A_BOTH_ENDS(PP_A_ARRAY(__VA_ARGS__), 1)
const int pp_again_long[] = { PP_A_LONGER 11 };
const unsigned long pp_again_sizes[] = { sizeof(pp_again_long), PP_A_SCOPE(1), PP_A_SCOPE(1, 2, 3), PP_A_SCOPE(1) };
