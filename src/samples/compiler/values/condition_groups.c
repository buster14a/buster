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
