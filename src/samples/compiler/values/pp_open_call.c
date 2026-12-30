// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A macro's text opens a call, and the tokens behind the macro's use close it. They are arguments of the call like those in the text.
// Without them the name of the called macro was left as it stands, an undeclared identifier.

#define PP_C_ID(x) x
#define PP_C_SUM(a, b, c) ((a) * 100 + (b) * 10 + (c))
#define PP_C_ALL(...) sum_of((int[]){ __VA_ARGS__ }, sizeof((int[]){ __VA_ARGS__ }) / sizeof(int))
#define PP_C_STRING(x) #x
#define PP_C_JOIN(a, b) a##b

#define PP_C_OPEN PP_C_ID(
#define PP_C_OPEN_TOO PP_C_OPEN
#define PP_C_WITH PP_C_SUM(1, (2
#define PP_C_FROM(x) PP_C_SUM(x, 7,
#define PP_C_TWICE PP_C_ID(3 + PP_C_ID(
#define PP_C_BEFORE 40 + PP_C_ID(5 +
#define PP_C_REST PP_C_ALL(1, 2,
#define PP_C_SPELL PP_C_STRING(a
#define PP_C_NAMED PP_C_JOIN(pp_c_,
#define PP_C_COUNT PP_C_ID(__COUNTER__ +

static int sum_of(const int* values, unsigned long count)
{
    int sum = 0;
    for (unsigned long i = 0u; i < count; i += 1u)
    {
        sum = sum * 3 + values[i];
    }
    return sum;
}

enum
{
    pp_c_value = 77,
};

const int pp_open_call[] = {
    PP_C_OPEN 5 ),
    PP_C_OPEN (6) + 1 ),
    PP_C_OPEN_TOO 7 ) + PP_C_OPEN 8 ),
    PP_C_WITH + 3), 4),
    PP_C_FROM(2) (9)),
    PP_C_TWICE 4 ) ) + 1,
    PP_C_BEFORE 6 ) * 2,
    PP_C_NAMED value),
    // What the call leaves can be called itself.
    PP_C_OPEN PP_C_SUM ) (1, 2, 3),
    PP_C_OPEN PP_C_FROM ) (4) 5),
    // Its tokens are looked at again with one more parenthesis each time, but counted once.
    PP_C_COUNT __COUNTER__ ), PP_C_COUNT PP_C_ID(__COUNTER__) + (1) ), __COUNTER__,
};
const unsigned pp_open_call_count = sizeof(pp_open_call) / sizeof(pp_open_call[0]);

const char pp_open_call_text[] = PP_C_SPELL + b(c, "d") ) PP_C_SPELL ) PP_C_OPEN "e" );

#define PP_C_LONG(x) x + x + x + x + x + x + x + x + x + x
#define PP_C_LONGER(x) PP_C_LONG(PP_C_LONG(x))

int pp_open_call_run(int v)
{
    int first = PP_C_REST v, v + 1);
    int second = PP_C_OPEN PP_C_LONGER(v) + PP_C_LONGER(PP_C_ID(v)) );
    if (PP_C_OPEN v ) == 3)
    {
        second += PP_C_OPEN 1000
                  + PP_C_LONG(1) );
    }
    return first * 10000 + second;
}
