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
// Macro-produced `defined` alongside __has_include / __has_* and general-#if forms (#6197).
#define CG_HAVE_STDC defined(__STDC__)
#define CG_X 1
#define CG_HAVE_X (defined CG_X)
#define CG_Y CG_UNDEF_6197
#define CG_HAVE_Y defined(CG_Y)
#define CG_EMPTY_X
#define CG_HAVE_EMPTY defined(CG_EMPTY_X)
#define CG_HAVE_UNDEF defined(CG_UNDEF_6197)
#define CG_DEF defined
#define CG_DEF_FN() defined
#define CG_BOTH (defined(CG_X) && __has_include(<stdio.h>))
#define CG_HDR <stdio.h>
#define CG_BOTH_HDR (defined(CG_X) && __has_include(CG_HDR))
#define CG_VAR(...) (defined(CG_X) && (__VA_ARGS__))
#define CG_PASTE(a, b) a ## b
#define CG_PRE_BAR 1
#define CG_IS_PRE(a) defined(CG_PRE_ ## a)
#define CG_OBJ_DEF def ## ined
#define CG_NEST1 defined(CG_X)
#define CG_NEST2 CG_NEST1
#define CG_SELF defined(CG_SELF)
#define CG_HAVE_DEFINED defined(defined)
#define CG_HAVE_HAS_INC defined(__has_include)
#define CG_EMPTY_ARG(a) defined a
#if CG_HAVE_STDC && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_Y && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_EMPTY && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_UNDEF && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_DEF(CG_X) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_DEF CG_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_DEF_FN()(CG_X) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_DEF(CG_DEF) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_BOTH
    1,
#else
    0,
#endif
#if CG_BOTH_HDR
    1,
#else
    0,
#endif
#if CG_HAVE_X && __has_builtin(__builtin_expect)
    1,
#else
    0,
#endif
#if CG_HAVE_X && __has_attribute(unused)
    1,
#else
    0,
#endif
#if CG_HAVE_X && !__has_feature(no_such_feature_6197)
    1,
#else
    0,
#endif
#if CG_EMPTY_X CG_HAVE_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if (0, CG_HAVE_X) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_X && 1ULL
    1,
#else
    0,
#endif
#if CG_HAVE_X && 'a' == 97
    1,
#else
    0,
#endif
#if CG_HAVE_X && __LINE__ && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_VAR(1) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_PASTE(def, ined)(CG_X) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_IS_PRE(BAR) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_OBJ_DEF(CG_X) && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_NEST2 && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_SELF && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_DEFINED && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_HAVE_HAS_INC && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if CG_EMPTY_ARG() CG_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if 0
    0,
#elif CG_HAVE_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#if 0 && CG_HAVE_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#undef CG_X
#if CG_HAVE_X && __has_include(<stdio.h>)
    1,
#else
    0,
#endif
#undef CG_HAVE_STDC
#undef CG_HAVE_X
#undef CG_Y
#undef CG_HAVE_Y
#undef CG_EMPTY_X
#undef CG_HAVE_EMPTY
#undef CG_HAVE_UNDEF
#undef CG_DEF
#undef CG_DEF_FN
#undef CG_BOTH
#undef CG_HDR
#undef CG_BOTH_HDR
#undef CG_VAR
#undef CG_PASTE
#undef CG_PRE_BAR
#undef CG_IS_PRE
#undef CG_OBJ_DEF
#undef CG_NEST1
#undef CG_NEST2
#undef CG_SELF
#undef CG_HAVE_DEFINED
#undef CG_HAVE_HAS_INC
#undef CG_EMPTY_ARG
};
const unsigned cg_length_count = sizeof cg_lengths;
