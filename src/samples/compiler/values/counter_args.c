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
};
const int ca_row_count = (int)(sizeof(ca_rows) / sizeof(ca_rows[0]));

// The spelling of an argument that expands to __COUNTER__, through #, and of a value taken after it.
const char ca_s0[] = CA_XSTR(__COUNTER__);
const char ca_s1[] = CA_XSTRV(CA_TWO(__COUNTER__, CA_MC));
const char ca_s2[] = CA_XSTRV(CA_DUP(CA_MC, 3));
const int ca_after = __COUNTER__;
