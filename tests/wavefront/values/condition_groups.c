// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which group a condition takes where a macro stands behind `0 &&` or `1 ||` (#5916). Its replacement gets no parentheses, so that a
// `||` or a `?:` in it takes in the text around: `0 && F(1)` is `(0 && 1) ? 2 : 3` if F(a) is `a ? 2 : 3`. Then conditions of 15 to
// 66 tokens, with their parentheses and their `?:` over the edges of 16, 32, 48 and 64, where the form is checked 64 tokens at
// once. condition_groups_main.c prints the groups, and the values suite compares clang's.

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
};
const unsigned cg_length_count = sizeof cg_lengths;
