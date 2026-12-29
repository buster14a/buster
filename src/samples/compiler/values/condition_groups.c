// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which group a condition takes where a macro stands behind `0 &&` or `1 ||` (#5916). Its replacement gets no parentheses, so that a
// `||` or a `?:` in it takes in the text around: `0 && F(1)` is `(0 && 1) ? 2 : 3` if F(a) is `a ? 2 : 3`. Then conditions of 15 to
// 66 tokens, with their parentheses and their `?:` over the edges of 16, 32, 48 and 64, where the form is checked 64 tokens at
// once, unary operators in front of a comparison or a sum, and directives of a skipped group that only begin like #else (#4961).
// condition_groups_main.c prints the groups, and the values suite compares clang's.

#define OR(a) a || 1
#define CHOICE 1 ? 0 : 1

const unsigned char cg_calls[] = {
#define F(a) a
#include "condition_groups.h"
#define F(a) a || 1
#include "condition_groups.h"
#define F(a) a || 0
#include "condition_groups.h"
#define F(a) a && 1
#include "condition_groups.h"
#define F(a) a ? 2 : 3
#include "condition_groups.h"
#define F(a) a ? 0 : 0
#include "condition_groups.h"
#define F(a) (a ? 2 : 3)
#include "condition_groups.h"
#define F(a) (a || 1)
#include "condition_groups.h"
#define F(a) a == 1
#include "condition_groups.h"
#define F(a) a + 1
#include "condition_groups.h"
#define F(a) !a
#include "condition_groups.h"
#define F(a) (a) || (1)
#include "condition_groups.h"
#define F(a) a != a || 1
#include "condition_groups.h"
#define F(a) a | 1
#include "condition_groups.h"
#define F(a) a ? 1 : a ? 2 : 0
#include "condition_groups.h"
#define F(a) OR(a)
#include "condition_groups.h"
#define F(a) CHOICE
#include "condition_groups.h"
#define F(a) (OR(a))
#include "condition_groups.h"
#define F(a) a && 0 || 1
#include "condition_groups.h"
#define F(a) UNKNOWN
#include "condition_groups.h"
#define F(a) ((a) + (1 || 0))
#include "condition_groups.h"
#define F(a) a ? (1) : (0 || a)
#include "condition_groups.h"
};
const unsigned cg_call_count = sizeof cg_calls;

#define ID(x) x
const unsigned char cg_lengths[] = {
#if ID(!0 & !0 == (0) ? !1 : !1)
    1,
#else
    0,
#endif
#if ID(((1 || 1) & !0) & (!0))
    1,
#else
    0,
#endif
#if ID((!1 ? 0 : 1) + (!0) + 0)
    1,
#else
    0,
#endif
#if ID((1 == (!((0) == (0)))))
    1,
#else
    0,
#endif
#if ID((0 == (((!0) ? 1 : 1))))
    1,
#else
    0,
#endif
#if ID((!(((0 && 0 && 0) == 1))))
    1,
#else
    0,
#endif
#if ID((((0)) + (!!1 ? 0 : 0)))
    1,
#else
    0,
#endif
#if ID(((1 == !0 == (!1 ? 1 : 1))))
    1,
#else
    0,
#endif
#if ID(0 ? !0 : 0 ? 0 : 1 == ((!1)))
    1,
#else
    0,
#endif
#if ID(!0 & !0 ? 1 < 1 : 0 == ((((1 || !0) ? 1 : !0 == 0))))
    1,
#else
    0,
#endif
#if ID((((((!!1))))) == (0 || (0 == !1) || (!(0))))
    1,
#else
    0,
#endif
#if ID((!((1 && (1)) && 0) && 0 || ((1 == !1))) ? !1 : !1)
    1,
#else
    0,
#endif
#if ID((((0 == 1 && 0)) || (((0) ? 1 : !1 && ((0) && 1)))))
    1,
#else
    0,
#endif
#if ID((!0 == 1 && (1 == 1) ? 0 : (0)) && !((1 & 0 + !1 + 0)))
    1,
#else
    0,
#endif
#if ID((1) < ((((!1 ? !0 & 1 : (!1 && !1)) ? !1 : 0))))
    1,
#else
    0,
#endif
#if ID(!((!!1 ? !1 == (!1 && !1) ? 1 : (!1) : (!0) && 1)))
    1,
#else
    0,
#endif
#if ID(0 && ((((1 < !0)) < (!!!!0 ? (0) & 0 : 0))) < !1)
    1,
#else
    0,
#endif
#if ID((!0 && ((!0))) && ((((1 < (0)) + 0 + 1 + 0 && 0))))
    1,
#else
    0,
#endif
#if ID(((((0 || !1 == !(!!0 && !!0 ? ((1 || 0)) < (0) : (!1) == 0 == (!1)))))))
    1,
#else
    0,
#endif
#if ID(((((((!0 == 0) + (0 ? 0 : 1 || (0 < 1)) < 0 ? !(!0) == 1 : !1 & 1))) == 1)))
    1,
#else
    0,
#endif
#if ID((((((((!1) + !1)))))) ? (((0 < ((0 + !1)))) == !0 + !1) : !1 < 1)
    1,
#else
    0,
#endif
#if ID(!(!1 + (!1)) & (!((((((0 + !0 & !1) + 0)))) < (((0 == !0)) == 1))))
    1,
#else
    0,
#endif
#if ID((!(!1 + 0) ? !!0 ? 0 : 1 : (1 == 1) || 0) && ((!1 || 0 ? 1 : 0)) + !!!!(0 & 0))
    1,
#else
    0,
#endif
#if ID((((((((1 + !1 < !0)))))) || !0 < !0 == ((0 == 1 + (!0 & !1)) ? !0 : 0)))
    1,
#else
    0,
#endif
#if ID(!!(((!(!0 && 0 == !0 ? (!!0 || 1 ? 1 : 1) : (1 && !1) + ((1) + 0)))) + (1)))
    1,
#else
    0,
#endif
#if ID(((1 & 0)) && (((!0))) ? 1 < 1 + (((!0 + !1)) ? 1 || 1 : !!1) : (!1 < 1) < 0)
    1,
#else
    0,
#endif
#if ID(1 < (((((!0 && 1) < 0) || (!(0 && 0) ? !1 : 0) == (0)) ? 0 : (((!(1)))))))
    1,
#else
    0,
#endif
#if ID((1 & !1 && !0) || ((((1))) + (((!(0) ? 0 ? !0 == (1) : 1 : !0) || ((((1 & 1 < 1)) && 1)) && !0))))
    1,
#else
    0,
#endif
#if ID(!(0 && (!1 ? ((1) ? 0 : !0) : 1 == (1))) || (!((!1) == !0)) & !1 == 0 || ((1 & 1)) ? !1 : 0 + ((1)))
    1,
#else
    0,
#endif
#if ID((!((1 & 0)) ? ((!1 ? 0 : (1)) + (0 || 0)) : 0) || ((!0) || (0)) && ((!0 < !1 == !0)) || (1) == (1))
    1,
#else
    0,
#endif
#if ID((((0 ? !0 : !1) && (0) == !0) == ((1 & !0 && 0 + 1 & (0 ? !0 : 0 & (1 == 0) & 1) || 0 ? ((!1) < 1) : !0))))
    1,
#else
    0,
#endif
#if ID(((((!(!1 || 1 ? 1 : 1 || (0 == !0)) && 1)) ? 0 && !1 : 0 == (1)) == ((!1 || 0 ? (!1 & !0) : 1 ? 1 : 0) && 1)))
    1,
#else
    0,
#endif
#if ID((((1 && 1 ? !1 : !0) ? ((((!(((0) + (!1))) == !0)) == 1 == (!1))) : ((1 ? !1 || 1 : 0 || (1))))))
    1,
#else
    0,
#endif
#if ID(!!!(1) & ((0)) & (!0) || ((!1)) + ((!(0) ? !0 ? 1 : 1 : 0 == 0)) || (((0)) ? 0 : 1 || (!1 ? 1 : 1)))
    1,
#else
    0,
#endif
#if ID(((1) + 1) + ((!!1 == 1) == ((!0))) || ((1) ? 1 : 1 + ((!0))) < (((((!(!1 < !0 & !0)) + 0)))))
    1,
#else
    0,
#endif
#if ID((((((((0 & 1 < (0 && 0))) ? !!1 : (0)))) + ((!0 + 0 < (!0))) && !1 ? !1 || 0 : 0 || 0)) || 0 & 1 < (1))
    1,
#else
    0,
#endif
#if ID((!(!0 || 1)) || ((0 ? 0 : 1)) < ((!(1) && 1 ? 0 : !0) ? (!1 + 1) + (((1 && ((1) ? 1 : 1 || (0))))) : 0))
    1,
#else
    0,
#endif
#if ID(!(!(0)) < ((0 < 0)) ? (!(!0)) ? (0) : !(0 ? 1 : !0) : (!1) == (0) < (0) && (0 & (!1)) < (0 < !1))
    1,
#else
    0,
#endif
#if ID(!(!(1) ? !((0 ? 1 : 0 ? (0 + !1) : 0 + 1)) ? 1 : (1) ? !0 : !1 : (!0 & !0 == (0 || 0))) ? (((0))) : !1)
    1,
#else
    0,
#endif
// Comma in the middle operand of `?:` and around nested `?:` (#6636).
#if 0 ? 1, 0 : 1
    1,
#else
    0,
#endif
#if 1 ? 1, 0 : 1
    1,
#else
    0,
#endif
#if 1 ? 0, 1 : 0
    1,
#else
    0,
#endif
#if 0 ? 1, 2, 0 : 1
    1,
#else
    0,
#endif
#if 0 ? 1 / 0, 0 : 1
    1,
#else
    0,
#endif
#if (0 ? 1 : 0, 1)
    1,
#else
    0,
#endif
#if (1 ? 1 : 0, 0)
    1,
#else
    0,
#endif
#if (0 ? 1, 2 : 0, 1)
    1,
#else
    0,
#endif
#if 0 ? 1 ? 2, 3 : 4, 5 : 6
    1,
#else
    0,
#endif
#if 1 ? 0 ? 1, 2 : 3, 0 : 1
    1,
#else
    0,
#endif
#if 1 ? 0 ? 1, 0 : 0, 1 : 0
    1,
#else
    0,
#endif
#if 0 ? 1, 2 : 1 ? 3, 0 : 1
    1,
#else
    0,
#endif
#if 0 ? 1, 2 : 0 ? 3, 0 : 1
    1,
#else
    0,
#endif
#if (0 ? 1, 0 : 1)
    1,
#else
    0,
#endif
#if 0 ? 1, (2 ? 3, 0 : 4) : 1
    1,
#else
    0,
#endif
#if (1, 0 ? 1, 0 : 1)
    1,
#else
    0,
#endif
#if (0 ? 1, 0u : -1) > 0
    1,
#else
    0,
#endif
#if (0 ? 0u, 1 : -1) < 0
    1,
#else
    0,
#endif
#if 0 && (0 ? 1, 0 : 1)
    1,
#else
    0,
#endif
#if 1 || (0 ? 1, 0 : 1)
    1,
#else
    0,
#endif
#if 0
    0,
#elif 0 ? 1, 0 : 1
    1,
#else
    0,
#endif
#define CG_COMMA_PAIR 1, 0
#if 0 ? CG_COMMA_PAIR : 1
    1,
#else
    0,
#endif
#if 1 ? CG_COMMA_PAIR : 1
    1,
#else
    0,
#endif
#undef CG_COMMA_PAIR

// A `!`, `~` or `-` belongs to the operand behind it and not to the comparison or the sum.
#if !!2 == 2
    1,
#else
    0,
#endif
#if !!2 == 1
    1,
#else
    0,
#endif
#if !1 + 1
    1,
#else
    0,
#endif
#if !0 == 0
    1,
#else
    0,
#endif
#if !0 + 1 == 2
    1,
#else
    0,
#endif
#if !!3 > 2
    1,
#else
    0,
#endif
#if -!0 < 0
    1,
#else
    0,
#endif
#if ~!0 == -2
    1,
#else
    0,
#endif
#if !2 * 3 + 1
    1,
#else
    0,
#endif
#if !defined CG_NO_SUCH_NAME == 1
    1,
#else
    0,
#endif
#if !(2) == 2
    1,
#else
    0,
#endif
#if 2 == !!2
    1,
#else
    0,
#endif

// In a skipped group a directive's name counts whole. These have 34 to 38 letters and begin as #if, #ifdef, #ifndef, #elif, #else and #endif do.
#if 0
#else________________________________
    9,
#elif________________________________
    9,
#if________________________________
    9,
#ifdef________________________________
    9,
#ifndef________________________________
    9,
#endif________________________________
    9,
#else
    1,
#endif
};
const unsigned cg_length_count = sizeof cg_lengths;

// Operators of every level, `?:` inside of groups, characters, queries behind a macro and comments (wf_if_tree, #4961).
#define CG_HAS(x) __has_attribute (x)
#define CG_HAS_TWICE(x) CG_HAS(x)
#define CG_THREE 1 + 2
#define CG_JOIN(x) CG_ ## x
#define CG_ONE 1
#define CG_TWO 2
#define CG_AT_LEAST(major, minor) ((3 << 16) + 14 >= ((major) << 16) + (minor))
const unsigned char cg_operators[] = {
#if (defined CG_NO_SUCH_NAME ? 2 : 3) == 3
    1,
#else
    0,
#endif
#if (1 ? 0 ? 5 : 6 : 7) == 6
    1,
#else
    0,
#endif
#if (0 ? 1 : 0 ? 2 : 3) == 3
    1,
#else
    0,
#endif
#if (1 ? 2 : (0 ? 3 : 4)) + 1 == 3
    1,
#else
    0,
#endif
#if 0 ? 1 : 1 && 0 ? 0 : 5
    1,
#else
    0,
#endif
#if (1 && 2) + (0 || 3) == 2
    1,
#else
    0,
#endif
#if 1 + 2 * 3 == 7
    1,
#else
    0,
#endif
#if (1 + 2) * 3 == 9
    1,
#else
    0,
#endif
#if 10 - 4 - 3 == 3
    1,
#else
    0,
#endif
#if 100 / 10 / 5 == 2
    1,
#else
    0,
#endif
#if 7 % 4 * 2 == 6
    1,
#else
    0,
#endif
#if 1 << 3 | 1 == 1
    1,
#else
    0,
#endif
#if (1 << 3 | 1) == 9
    1,
#else
    0,
#endif
#if (6 & 3 ^ 1 | 8) == 11
    1,
#else
    0,
#endif
#if ~0 == -1
    1,
#else
    0,
#endif
#if - -3 == 3
    1,
#else
    0,
#endif
#if -3 / 2 == -1
    1,
#else
    0,
#endif
#if -8 >> 1 == -4
    1,
#else
    0,
#endif
#if 1 < 2 < 3
    1,
#else
    0,
#endif
#if 3 > 2 > 1
    1,
#else
    0,
#endif
#if 2 <= 2 != 0
    1,
#else
    0,
#endif
#if !(3 - 3) * 5 == 5
    1,
#else
    0,
#endif
#if 1 || 0 && 0
    1,
#else
    0,
#endif
#if (0 && 1) + 1
    1,
#else
    0,
#endif
#if 1 && 0 || 1 && 1
    1,
#else
    0,
#endif
#if 'a' == 97
    1,
#else
    0,
#endif
#if '\0' == 0
    1,
#else
    0,
#endif
#if '\xff' < 0
    1,
#else
    0,
#endif
#if L'\xff' == 255
    1,
#else
    0,
#endif
#if L'\0' - 1 < 0
    1,
#else
    0,
#endif
#if '\101' == 'A'
    1,
#else
    0,
#endif
#if '/' == 47 && '\'' == 39
    1,
#else
    0,
#endif
#if 0 && (1 / 0)
    1,
#else
    0,
#endif
#if 1 || 1 % 0
    1,
#else
    0,
#endif
#if (0 ? 1 / 0 : 4) == 4
    1,
#else
    0,
#endif
#if (1 ? 4 : 1 << 70) == 4
    1,
#else
    0,
#endif
#if CG_HAS (packed)
    1,
#else
    0,
#endif
#if CG_HAS (no_such_attribute)
    1,
#else
    0,
#endif
#if CG_HAS(packed) && !CG_HAS( no_such_attribute )
    1,
#else
    0,
#endif
#if (CG_HAS(aligned)) == 1
    1,
#else
    0,
#endif
#if CG_HAS_TWICE(packed)
    1,
#else
    0,
#endif
#if __has_include(<stddef.h>)
    1,
#else
    0,
#endif
#if __has_include("no_such_header.h") || 0
    1,
#else
    0,
#endif
#if __has_include("no_such//header.h") + 1 == 1
    1,
#else
    0,
#endif
#if __has_include_next(<no_such_header.h>)
    1,
#else
    0,
#endif
#if CG_THREE * 2 == 5
    1,
#else
    0,
#endif
#if (CG_THREE) * 2 == 6
    1,
#else
    0,
#endif
#if -1 > 0u
    1,
#else
    0,
#endif
#if 1u - 2 > 0
    1,
#else
    0,
#endif
#if 0xffffffffffffffff == -1
    1,
#else
    0,
#endif
#if 1 /* 0 */ && /* 0 && */ 2 /**/ - 1
    1,
#else
    0,
#endif
#if 4 / 2 /* / */ == 2
    1,
#else
    0,
#endif
#if /* 0 */ 1 // 0
    1,
#else
    0,
#endif
#if 0 /* over
    lines */ || /* more \
    lines */ 1
    1,
#else
    0,
#endif
#if CG_JOIN(ONE) + CG_JOIN(TWO) == 3
    1,
#else
    0,
#endif
#if CG_AT_LEAST (3, 9) && !CG_AT_LEAST(4, 0)
    1,
#else
    0,
#endif
#if !defined(CG_A_NAME_THAT_NOTHING_DEFINES_0) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_1) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_2) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_3) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_4) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_5) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_6) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_7) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_8) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_9) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_10) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_11) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_12) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_13) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_14) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_15)
    1,
#else
    0,
#endif
#if defined(CG_A_NAME_THAT_NOTHING_DEFINES_0) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_1) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_2) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_3) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_4) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_5) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_6) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_7) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_8) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_9) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_10) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_11) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_12) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_13) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_14) && \
    !defined(CG_A_NAME_THAT_NOTHING_DEFINES_15) || CG_ONE
    1,
#else
    0,
#endif
};
const unsigned cg_operator_count = sizeof cg_operators;
