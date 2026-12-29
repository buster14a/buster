// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __COUNTER__ in macro arguments (#5332): each expansion takes the next value in source order, exactly once.
// A direct __COUNTER__ argument before an argument whose macro expands __COUNTER__ took one value twice (a fast path
// expanded the first argument, gave up on the second and expanded the call again), and a parameter used twice
// expanded its argument once per use. Rows 0 to 5 are #5332's table; the rest are nearby shapes. The counter runs
// on from row to row, so the first wrong row shows in the diff and moves every row after it.

#define CA_ONE(a) a
#define CA_ID(x) x
#define CA_TWO(a, b) a, b
#define CA_THREE(a, b, c) a, b, c
#define CA_FOUR(a, b, c, d) a, b, c, d
#define CA_MC __COUNTER__
#define CA_MC2 CA_MC
#define CA_MF() __COUNTER__
#define CA_K 7
#define CA_STR(a) #a
#define CA_XSTR(a) CA_STR(a)
#define CA_STRV(...) #__VA_ARGS__
#define CA_XSTRV(...) CA_STRV(__VA_ARGS__)
#define CA_CAT(a, b) a##b
#define CA_XCAT(a, b) CA_CAT(a, b)
#define CA_STRLEN(a, b) ((int)sizeof(#a) * 100 + (b))
#define CA_PCAT(a, b) ((a) + CA_CAT(1, b))
#define CA_VA(...) __VA_ARGS__
#define CA_VA1(x, ...) x, __VA_ARGS__
#define CA_GNU(x, ...) x, ##__VA_ARGS__
#define CA_SWAP(a, b) b, a
#define CA_DUP(a, b) a, a, b, b
#define CA_NEST(a, b) CA_TWO(a, b)
#define CA_NEST3(a, b, c) CA_THREE(CA_ID(a), b, CA_ONE(c))

// #5332's table.
int ca_r0[] = { CA_TWO(__COUNTER__, CA_MC) };
int ca_r1[] = { CA_TWO(__COUNTER__, CA_MC + 0) };
int ca_r2[] = { CA_THREE(__COUNTER__, 1, CA_MC) };
int ca_r3[] = { CA_TWO(CA_MC, __COUNTER__) };
int ca_r4[] = { CA_TWO(__COUNTER__, CA_K) };
int ca_r5[] = { CA_TWO(CA_MC, CA_MC) };

// Both kinds of expansion inside one argument, and through a chain or a function-like macro.
int ca_r6[] = { CA_ONE(__COUNTER__ + CA_MC) };
int ca_r7[] = { CA_TWO(__COUNTER__, CA_MC2) };
int ca_r8[] = { CA_TWO(__COUNTER__, CA_MF()) };

// Nested calls.
int ca_r9[] = { CA_ID(CA_ID(__COUNTER__) + CA_MC) };
int ca_r10[] = { CA_TWO(CA_ID(__COUNTER__), CA_MC) };
int ca_r11[] = { CA_NEST(__COUNTER__, CA_MC) };
int ca_r12[] = { CA_NEST3(__COUNTER__, CA_MC, CA_MC) };
int ca_r13[] = { CA_TWO(CA_TWO(__COUNTER__, CA_MC), CA_MC) };

// More than two arguments.
int ca_r14[] = { CA_THREE(__COUNTER__, __COUNTER__, CA_MC) };
int ca_r15[] = { CA_FOUR(__COUNTER__, CA_K, CA_MC, __COUNTER__) };
int ca_r16[] = { CA_VA(__COUNTER__, CA_MC) };
int ca_r17[] = { CA_VA1(__COUNTER__, CA_MC, CA_MC) };
int ca_r18[] = { CA_GNU(__COUNTER__, CA_MC) };

// #a and a##b uses of the argument: neither is macro-replaced, so neither takes a value.
int ca_r19[] = { CA_STRLEN(__COUNTER__, CA_MC) };
int ca_r20[] = { CA_PCAT(__COUNTER__, CA_MC) };
int ca_r21[] = { CA_TWO(CA_XCAT(1, __COUNTER__), CA_MC) };
int ca_r22[] = { CA_TWO((int)sizeof(CA_STR(__COUNTER__)), CA_MC) };

// A parameter used twice, or not in its own place, gets its argument's one expansion.
int ca_r23[] = { CA_SWAP(__COUNTER__, CA_MC) };
int ca_r24[] = { CA_DUP(__COUNTER__, CA_MC) };
int ca_r25[] = { CA_DUP(CA_MC, 5) };
int ca_r26[] = { CA_DUP(CA_MF(), CA_MC2) };
int ca_r27[] = { CA_DUP(CA_TWO(CA_MC, __COUNTER__), CA_MC) };
int ca_r28[] = { CA_TWO(CA_DUP(CA_MC, CA_MC), CA_MC) };
int ca_r29[] = { CA_DUP(CA_VA(CA_MC), CA_MC) };

// Parameters discarded directly vs through an inner macro (#6634): direct discards do not expand
// __COUNTER__; outer uses forwarded to a discarding inner macro prescan their argument first.
#define CA_ONE_DROP(p) 1
#define CA_USE(x) CA_ONE_DROP(x)
#define CA_USE2(x) CA_USE(x)
#define CA_SINK(a, b) b
#define CA_FWD(a, b) CA_SINK(a, b)
#define CA_AGAIN(a, b) CA_FWD(a, b)
#define CA_EMPTY(...)
#define CA_EMPTY1(a)
#define CA_REPLACE(x) CA_EMPTY(x)
#define CA_REPLACE1(x) CA_EMPTY1(x)
#define CA_VAR_DIRECT(...) 42
#define CA_VAR_ONE(...) CA_ONE_DROP(__VA_ARGS__)
#define CA_VAR_SINK(a, ...) CA_SINK(__VA_ARGS__, 9)
#define CA_CONST_WRAP(a) CA_ONE_DROP(0)
#define CA_STR_DROP(x) CA_ONE_DROP(#x)
#define CA_OUTER_STR(y) CA_STR_DROP(y)
#define CA_PASTE_USE(x) (CA_ONE_DROP(x) + x##_var)
#define CA_EMPTY_OBJ
#define CA_DIRECT_EMPTY(x) CA_EMPTY_OBJ
#define CA_BAD(a) __COUNTER__
#define CA_BAD_ALIAS CA_BAD
#define CA_GIVE_BAD() CA_BAD
#define CA_ARGS (1)
#define CA_XL_ITEM(a, b) CA_FWD(a, b) +
#define CA_XL_DROP \
    CA_XL_ITEM(__COUNTER__, 1) CA_XL_ITEM(2, 3) CA_XL_ITEM(4, 5) CA_XL_ITEM(6, 7) \
    CA_XL_ITEM(8, 9) CA_XL_ITEM(10, 11) CA_XL_ITEM(12, 13) CA_XL_ITEM(14, 15) \
    CA_XL_ITEM(CA_MF(), 16) 0
enum { __COUNTER___var = 7 };

// Direct discard controls (must not advance __COUNTER__).
int ca_r30[] = { CA_SINK(__COUNTER__, 9), __COUNTER__ };
int ca_r31[] = { CA_ONE_DROP(__COUNTER__), __COUNTER__ };
int ca_r32[] = { CA_EMPTY(__COUNTER__) 9, CA_VAR_DIRECT(__COUNTER__), CA_CONST_WRAP(__COUNTER__), CA_STR_DROP(__COUNTER__), CA_DIRECT_EMPTY(__COUNTER__) 3, __COUNTER__ };

// Indirect and forwarded discards (must advance __COUNTER__ once each).
int ca_r33[] = { CA_USE(__COUNTER__), __COUNTER__ };
int ca_r34[] = { CA_USE2(__COUNTER__), __COUNTER__ };
int ca_r35[] = { CA_FWD(__COUNTER__, 9), __COUNTER__ };
int ca_r36[] = { CA_AGAIN(__COUNTER__, 9), __COUNTER__ };
int ca_r37[] = { CA_FWD(CA_MF(), 9), __COUNTER__ };
int ca_r38[] = { CA_FWD(CA_ID(__COUNTER__), 9), __COUNTER__ };
int ca_r39[] = { CA_REPLACE(__COUNTER__) 9, CA_REPLACE1(__COUNTER__) 8, __COUNTER__ };
int ca_r40[] = { CA_FWD(CA_MC, 9), CA_FWD(CA_MC2, 9), CA_OUTER_STR(__COUNTER__), __COUNTER__ };
int ca_r41[] = { CA_USE(CA_CAT(__COUN, TER__)), CA_USE(CA_BAD CA_ARGS), CA_USE(CA_BAD_ALIAS(1)), CA_USE(CA_GIVE_BAD()(1)), __COUNTER__ };
int ca_r42[] = { CA_VAR_ONE(__COUNTER__), CA_VAR_SINK(1, __COUNTER__), CA_PASTE_USE(__COUNTER__), __COUNTER__ };
int ca_r43[] = { CA_USE(CA_EMPTY1(__COUNTER__)), CA_USE(CA_BAD CA_EMPTY_OBJ (1)), CA_XL_DROP, __COUNTER__ };

// First unmatched-parenthesis macro in this unit (#6634): a dropped argument with `1)(2` must
// prescan and divide the inner discarding call even while pp_has_split_parens starts false.
#define CA_LIST 1)(2
#define CA_LIST2 1) + (2
#define CA_DROP(a) 5 -
#define CA_DROP5(a) 5
#define CA_SHOW(x) (CA_DROP(x) - 1)
#define CA_BOTH(x) (CA_DROP5(x) + x)
#define CA_LP (
#define CA_RP )
#define CA_L2() CA_LIST
#define CA_SHOW_E1(x) (5 - CA_REPLACE1(x) - 1)
#define CA_SHOW_EV(x) (5 - CA_REPLACE(x) - 1)
int ca_r44[] = { CA_SHOW(CA_LIST), CA_SHOW(1 CA_RP CA_LP 2), CA_SHOW(CA_L2()), CA_BOTH(CA_LIST2) };
int ca_r45[] = { CA_SHOW_E1(CA_LIST), CA_SHOW_EV(CA_LIST), CA_DROP(CA_LIST) 1, CA_STR_DROP(CA_LIST) };

#define CA_ROW(r) { r, (int)(sizeof(r) / sizeof(r[0])) }

const struct ca_row
{
    const int* v;
    int n;
} ca_rows[] = {
    CA_ROW(ca_r0), CA_ROW(ca_r1), CA_ROW(ca_r2), CA_ROW(ca_r3), CA_ROW(ca_r4), CA_ROW(ca_r5),
    CA_ROW(ca_r6), CA_ROW(ca_r7), CA_ROW(ca_r8), CA_ROW(ca_r9), CA_ROW(ca_r10), CA_ROW(ca_r11),
    CA_ROW(ca_r12), CA_ROW(ca_r13), CA_ROW(ca_r14), CA_ROW(ca_r15), CA_ROW(ca_r16), CA_ROW(ca_r17),
    CA_ROW(ca_r18), CA_ROW(ca_r19), CA_ROW(ca_r20), CA_ROW(ca_r21), CA_ROW(ca_r22), CA_ROW(ca_r23),
    CA_ROW(ca_r24), CA_ROW(ca_r25), CA_ROW(ca_r26), CA_ROW(ca_r27), CA_ROW(ca_r28), CA_ROW(ca_r29),
    CA_ROW(ca_r30), CA_ROW(ca_r31), CA_ROW(ca_r32), CA_ROW(ca_r33), CA_ROW(ca_r34), CA_ROW(ca_r35),
    CA_ROW(ca_r36), CA_ROW(ca_r37), CA_ROW(ca_r38), CA_ROW(ca_r39), CA_ROW(ca_r40), CA_ROW(ca_r41),
    CA_ROW(ca_r42), CA_ROW(ca_r43), CA_ROW(ca_r44), CA_ROW(ca_r45),
};
const int ca_row_count = (int)(sizeof(ca_rows) / sizeof(ca_rows[0]));

// The spelling of an argument that expands to __COUNTER__, through #, and of a value taken after it.
const char ca_s0[] = CA_XSTR(__COUNTER__);
const char ca_s1[] = CA_XSTRV(CA_TWO(__COUNTER__, CA_MC));
const char ca_s2[] = CA_XSTRV(CA_DUP(CA_MC, 3));
const int ca_after = __COUNTER__;
