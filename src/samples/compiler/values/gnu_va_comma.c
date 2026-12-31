// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU `, ## __VA_ARGS__` and named GNU variadic `, ## tail` comma elision and retained-comma whitespace (#6799):
// - omitted variadic arguments delete the preceding comma, while explicitly empty and expands-to-empty arguments keep it;
// - retained variadic arguments take their leading whitespace from the invocation and substitute raw (without prescan,
//   matching GCC and Clang on recursion hide sets, duplicate uses, and `__COUNTER__`), not from the macro definition;
// - standard variadic macros without `##` still take leading whitespace from the definition and keep the comma;
// - zero-fixed-parameter variadics (`...` and `t...`) elide the comma on empty `()` in GNU modes and keep it under
//   `__STRICT_ANSI__`.
// gnu_va_comma_main.c prints every string and value; the values suite compares clang's at every tile target 16..80.

#define GVC_STR_IMPL(...) #__VA_ARGS__
#define GVC_STR(...) GVC_STR_IMPL(__VA_ARGS__)
#define GVC_SHOW(x) "[" GVC_STR(x) "]"
#define GVC_SHOW_VA(...) "[" GVC_STR(__VA_ARGS__) "]"

// Issue #6799 reproducer.
#define GVC_JOIN(head, ...) head, ##__VA_ARGS__
_Static_assert(sizeof(GVC_STR(GVC_JOIN(7, 8, 9))) == sizeof("7, 8, 9"), "retained space");

// All four spacing variants around `##`, plus named GNU variadic variants (short and >8B names).
#define GVC_A(head, ...) head,##__VA_ARGS__
#define GVC_B(head, ...) head, ##__VA_ARGS__
#define GVC_C(head, ...) head,## __VA_ARGS__
#define GVC_D(head, ...) head, ## __VA_ARGS__
#define GVC_E(head, tail...) head, ##tail
#define GVC_E0(head, tail...) head,##tail
#define GVC_E2(head, tail...) head,## tail
#define GVC_E3(head, tail...) head, ## tail
#define GVC_ELONG(head, long_tail_name...) head, ##long_tail_name

// Standard variadic controls (no `##`): leading space comes from the definition, not the invocation.
#define GVC_STD_SP(head, ...) head, __VA_ARGS__
#define GVC_STD_NO(head, ...) head,__VA_ARGS__
#define GVC_STD_E_SP(head, tail...) head, tail
#define GVC_STD_E_NO(head, tail...) head,tail

// Helper macros for prescan, expands-to-empty, and empty-call cases.
#define GVC_BLANK
#define GVC_START 8
#define GVC_ID(x) x
#define GVC_EF()
#define GVC_FEMPTY(x) x
#define GVC_FSPACE() GVC_BLANK
#define GVC_LIVE_TRAIL(x) GVC_ID(8) x
#define GVC_SELF(h, ...) h, ##__VA_ARGS__
#define GVC_SELF_E(h, t...) h, ##t
#define GVC_WRAP(x) [x]
#define GVC_SP8 GVC_BLANK 8
#define GVC_NOSP8 GVC_BLANK+8

// Object-like wrappers mirroring the 20-case oracle (`#define VALUE ...`).
#define GVC_V01 GVC_A(7)
#define GVC_V02 GVC_A(7,)
#define GVC_V03 GVC_A(7,8)
#define GVC_V04 GVC_A(7, 8)
#define GVC_V05 GVC_B(7)
#define GVC_V06 GVC_B(7, )
#define GVC_V07 GVC_B(7,8)
#define GVC_V08 GVC_B(7, 8)
#define GVC_V09 GVC_C(7,8)
#define GVC_V10 GVC_C(7, 8)
#define GVC_V11 GVC_D(7,8)
#define GVC_V12 GVC_D(7, 8)
#define GVC_V13 GVC_E(7)
#define GVC_V14 GVC_E(7,)
#define GVC_V15 GVC_E(7,8)
#define GVC_V16 GVC_E(7, 8)
#define GVC_V17 GVC_B(7, GVC_BLANK)
#define GVC_V18 GVC_B(7, GVC_START, 9)
#define GVC_V19 GVC_B(7, 8, 9)
#define GVC_V20 GVC_B(7,8,9)

// Zero-fixed-parameter variadics, two-fixed-parameter variadics, digraphs, trailing tokens, duplicate uses, and __VA_OPT__.
#define GVC_Z1(...) x, ##__VA_ARGS__
#define GVC_Z1_NO(...) x,##__VA_ARGS__
#define GVC_Z1_SP(...) x,## __VA_ARGS__
#define GVC_ZN(t...) x, ##t
#define GVC_ZN_NO(t...) x,##t
#define GVC_LEAD_COMMA(...) , ##__VA_ARGS__
#define GVC_JUST_COMMA(h, ...) , ##__VA_ARGS__
#define GVC_TWO(a, b, ...) a, b, ##__VA_ARGS__
#define GVC_TWO_E(a, b, tail...) a, b, ##tail
#define GVC_BEFORE_SP(h, ...) h , ##__VA_ARGS__
#define GVC_BEFORE_SP2(h, ...) h , ## __VA_ARGS__
#define GVC_AFTER_PLUS(h, ...) h, ##__VA_ARGS__+9
#define GVC_AFTER_NO_PLUS(h, ...) h,##__VA_ARGS__+9
#define GVC_AFTER_SP_PLUS(h, ...) h, ##__VA_ARGS__ +9
#define GVC_AFTER_C_PLUS(h, ...) h, ## __VA_ARGS__+9
#define GVC_DIG(h, ...) h, %:%: __VA_ARGS__
#define GVC_DIG_NO(h, ...) h,%:%:__VA_ARGS__
#define GVC_DIG_E(h, t...) h, %:%: t
#define GVC_DUP1(h, ...) h, ##__VA_ARGS__ | h, __VA_ARGS__
#define GVC_DUP2(h, ...) h, __VA_ARGS__ | h, ##__VA_ARGS__
#define GVC_DUP3(h, ...) h, ##__VA_ARGS__ | h, ##__VA_ARGS__
#define GVC_DUP1_B(h, ...) h, ##__VA_ARGS__+1 | h, ##__VA_ARGS__+2
#define GVC_DUP2_B(h, ...) h, __VA_ARGS__+1 | h, ##__VA_ARGS__+2
#define GVC_DUP2_NB(h, ...) h,__VA_ARGS__+1 | h, ##__VA_ARGS__+2
#define GVC_MULTI(h, ...) h, ##__VA_ARGS__, ##__VA_ARGS__
#define GVC_MULTI2(h, ...) h, ##__VA_ARGS__, x, ##__VA_ARGS__
#define GVC_REV_VO(h, ...) __VA_OPT__(z) h, ##__VA_ARGS__
#define GVC_REV_VO_P(h, ...) __VA_OPT__(z) h, ##__VA_ARGS__+1
#define GVC_VO_GNU(h, ...) h, ##__VA_ARGS__ __VA_OPT__(, z)
#define GVC_VO_GNU_SP(h, ...) h, ## __VA_ARGS__ __VA_OPT__(, z)

// #if argument-count verification: omitted vs explicitly empty vs expands-to-empty.
#define GVC_CNT_IMPL(a, b, c, ...) c
#define GVC_CNT(...) GVC_CNT_IMPL(__VA_ARGS__, 2, 1, 0)
#if GVC_CNT(GVC_A(7)) != 1 || GVC_CNT(GVC_A(7,)) != 2 || GVC_CNT(GVC_A(7, 8)) != 2 || \
    GVC_CNT(GVC_E(7)) != 1 || GVC_CNT(GVC_E(7,)) != 2 || GVC_CNT(GVC_B(7, GVC_BLANK)) != 2
#error "GNU comma elision argument count failed in #if"
#endif

// Zero-fixed-parameter empty `()` differs cleanly between GNU modes and strict ISO modes.
#ifdef __STRICT_ANSI__
_Static_assert(sizeof(GVC_STR(GVC_Z1())) == sizeof("x,"), "strict ISO keeps zero-fixed comma");
_Static_assert(sizeof(GVC_STR(GVC_ZN())) == sizeof("x,"), "strict ISO keeps zero-fixed named comma");
#else
_Static_assert(sizeof(GVC_STR(GVC_Z1())) == sizeof("x"), "GNU mode elides zero-fixed comma");
_Static_assert(sizeof(GVC_STR(GVC_ZN())) == sizeof("x"), "GNU mode elides zero-fixed named comma");
#endif

// 1. Exact 20-case oracle through object-like wrappers and direct invocations.
const char* const gvc_oracle_wrapped[] = {
    GVC_SHOW_VA(GVC_V01),
    GVC_SHOW_VA(GVC_V02),
    GVC_SHOW_VA(GVC_V03),
    GVC_SHOW_VA(GVC_V04),
    GVC_SHOW_VA(GVC_V05),
    GVC_SHOW_VA(GVC_V06),
    GVC_SHOW_VA(GVC_V07),
    GVC_SHOW_VA(GVC_V08),
    GVC_SHOW_VA(GVC_V09),
    GVC_SHOW_VA(GVC_V10),
    GVC_SHOW_VA(GVC_V11),
    GVC_SHOW_VA(GVC_V12),
    GVC_SHOW_VA(GVC_V13),
    GVC_SHOW_VA(GVC_V14),
    GVC_SHOW_VA(GVC_V15),
    GVC_SHOW_VA(GVC_V16),
    GVC_SHOW_VA(GVC_V17),
    GVC_SHOW_VA(GVC_V18),
    GVC_SHOW_VA(GVC_V19),
    GVC_SHOW_VA(GVC_V20),
};
const int gvc_oracle_wrapped_count = (int)(sizeof(gvc_oracle_wrapped) / sizeof(gvc_oracle_wrapped[0]));

const char* const gvc_oracle_direct[] = {
    GVC_SHOW_VA(GVC_A(7)),
    GVC_SHOW_VA(GVC_A(7,)),
    GVC_SHOW_VA(GVC_A(7,8)),
    GVC_SHOW_VA(GVC_A(7, 8)),
    GVC_SHOW_VA(GVC_B(7)),
    GVC_SHOW_VA(GVC_B(7, )),
    GVC_SHOW_VA(GVC_B(7,8)),
    GVC_SHOW_VA(GVC_B(7, 8)),
    GVC_SHOW_VA(GVC_C(7,8)),
    GVC_SHOW_VA(GVC_C(7, 8)),
    GVC_SHOW_VA(GVC_D(7,8)),
    GVC_SHOW_VA(GVC_D(7, 8)),
    GVC_SHOW_VA(GVC_E(7)),
    GVC_SHOW_VA(GVC_E(7,)),
    GVC_SHOW_VA(GVC_E(7,8)),
    GVC_SHOW_VA(GVC_E(7, 8)),
    GVC_SHOW_VA(GVC_B(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_B(7, GVC_START, 9)),
    GVC_SHOW_VA(GVC_B(7, 8, 9)),
    GVC_SHOW_VA(GVC_B(7,8,9)),
};
const int gvc_oracle_direct_count = (int)(sizeof(gvc_oracle_direct) / sizeof(gvc_oracle_direct[0]));

// 2. Named GNU variadics, standard variadic controls, zero-fixed and two-fixed variadics.
const char* const gvc_variants[] = {
    GVC_SHOW_VA(GVC_E0(7)),
    GVC_SHOW_VA(GVC_E0(7,)),
    GVC_SHOW_VA(GVC_E0(7,8)),
    GVC_SHOW_VA(GVC_E0(7, 8)),
    GVC_SHOW_VA(GVC_E2(7,8)),
    GVC_SHOW_VA(GVC_E2(7, 8)),
    GVC_SHOW_VA(GVC_E3(7,8)),
    GVC_SHOW_VA(GVC_E3(7, 8)),
    GVC_SHOW_VA(GVC_ELONG(7)),
    GVC_SHOW_VA(GVC_ELONG(7,)),
    GVC_SHOW_VA(GVC_ELONG(7,8)),
    GVC_SHOW_VA(GVC_ELONG(7, 8)),
    GVC_SHOW_VA(GVC_STD_SP(7,8)),
    GVC_SHOW_VA(GVC_STD_SP(7, 8)),
    GVC_SHOW_VA(GVC_STD_NO(7,8)),
    GVC_SHOW_VA(GVC_STD_NO(7, 8)),
    GVC_SHOW_VA(GVC_STD_SP(7,)),
    GVC_SHOW_VA(GVC_STD_SP(7)),
    GVC_SHOW_VA(GVC_STD_E_SP(7,8)),
    GVC_SHOW_VA(GVC_STD_E_SP(7, 8)),
    GVC_SHOW_VA(GVC_STD_E_NO(7,8)),
    GVC_SHOW_VA(GVC_STD_E_NO(7, 8)),
    GVC_SHOW_VA(GVC_Z1()),
    GVC_SHOW_VA(GVC_Z1( )),
    GVC_SHOW_VA(GVC_Z1(8)),
    GVC_SHOW_VA(GVC_Z1( 8)),
    GVC_SHOW_VA(GVC_Z1(GVC_BLANK)),
    GVC_SHOW_VA(GVC_Z1_NO( 8)),
    GVC_SHOW_VA(GVC_Z1_SP(8)),
    GVC_SHOW_VA(GVC_Z1(,)),
    GVC_SHOW_VA(GVC_Z1( ,)),
    GVC_SHOW_VA(GVC_ZN()),
    GVC_SHOW_VA(GVC_ZN( )),
    GVC_SHOW_VA(GVC_ZN(8)),
    GVC_SHOW_VA(GVC_ZN( 8)),
    GVC_SHOW_VA(GVC_ZN(GVC_BLANK)),
    GVC_SHOW_VA(GVC_ZN_NO( 8)),
    GVC_SHOW_VA(GVC_LEAD_COMMA()),
    GVC_SHOW_VA(GVC_LEAD_COMMA(8)),
    GVC_SHOW_VA(GVC_LEAD_COMMA( 8)),
    GVC_SHOW_VA(GVC_JUST_COMMA(7)),
    GVC_SHOW_VA(GVC_JUST_COMMA(7,)),
    GVC_SHOW_VA(GVC_JUST_COMMA(7,8)),
    GVC_SHOW_VA(GVC_JUST_COMMA(7, 8)),
    GVC_SHOW_VA(GVC_TWO(1, 2)),
    GVC_SHOW_VA(GVC_TWO(1, 2,)),
    GVC_SHOW_VA(GVC_TWO(1, 2,3)),
    GVC_SHOW_VA(GVC_TWO(1, 2, 3)),
    GVC_SHOW_VA(GVC_TWO_E(1, 2)),
    GVC_SHOW_VA(GVC_TWO_E(1, 2,)),
    GVC_SHOW_VA(GVC_TWO_E(1, 2,3)),
    GVC_SHOW_VA(GVC_TWO_E(1, 2, 3)),
    GVC_SHOW_VA(GVC_BEFORE_SP(7)),
    GVC_SHOW_VA(GVC_BEFORE_SP(7,)),
    GVC_SHOW_VA(GVC_BEFORE_SP(7,8)),
    GVC_SHOW_VA(GVC_BEFORE_SP(7, 8)),
    GVC_SHOW_VA(GVC_BEFORE_SP2(7)),
    GVC_SHOW_VA(GVC_BEFORE_SP2(7,)),
    GVC_SHOW_VA(GVC_BEFORE_SP2(7,8)),
    GVC_SHOW_VA(GVC_BEFORE_SP2(7, 8)),
    GVC_SHOW_VA(GVC_DIG(7)),
    GVC_SHOW_VA(GVC_DIG(7,)),
    GVC_SHOW_VA(GVC_DIG(7,8)),
    GVC_SHOW_VA(GVC_DIG(7, 8)),
    GVC_SHOW_VA(GVC_DIG_NO(7, 8)),
    GVC_SHOW_VA(GVC_DIG_E(7)),
    GVC_SHOW_VA(GVC_DIG_E(7,)),
    GVC_SHOW_VA(GVC_DIG_E(7,8)),
    GVC_SHOW_VA(GVC_DIG_E(7, 8)),
};
const int gvc_variants_count = (int)(sizeof(gvc_variants) / sizeof(gvc_variants[0]));

// 3. Prescan, expands-to-empty, trailing-space propagation, duplicate uses, __VA_OPT__, comments, splices, and token kinds.
const char* const gvc_prescan[] = {
    GVC_SHOW_VA(GVC_B(7, GVC_BLANK 8)),
    GVC_SHOW_VA(GVC_B(7,GVC_BLANK 8)),
    GVC_SHOW_VA(GVC_B(7,GVC_SP8)),
    GVC_SHOW_VA(GVC_B(7, GVC_SP8)),
    GVC_SHOW_VA(GVC_B(7,GVC_NOSP8)),
    GVC_SHOW_VA(GVC_B(7, GVC_NOSP8)),
    GVC_SHOW_VA(GVC_B(7,GVC_EF() 8)),
    GVC_SHOW_VA(GVC_B(7,GVC_EF()8)),
    GVC_SHOW_VA(GVC_B(7, GVC_EF()8)),
    GVC_SHOW_VA(GVC_B(7,GVC_ID(8))),
    GVC_SHOW_VA(GVC_B(7, GVC_ID(8))),
    GVC_SHOW_VA(GVC_B(7,GVC_ID(GVC_BLANK))),
    GVC_SHOW_VA(GVC_B(7, GVC_ID(GVC_BLANK))),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, )),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_BLANK GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_BLANK GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_EF())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_EF())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_FSPACE())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_FSPACE())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, 8 GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,8 GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, 8 GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,8 GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_NO_PLUS(7,GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_NO_PLUS(7, GVC_FEMPTY())),
    GVC_SHOW_VA(GVC_AFTER_SP_PLUS(7)),
    GVC_SHOW_VA(GVC_AFTER_SP_PLUS(7,)),
    GVC_SHOW_VA(GVC_AFTER_SP_PLUS(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_C_PLUS(7)),
    GVC_SHOW_VA(GVC_AFTER_C_PLUS(7,)),
    GVC_SHOW_VA(GVC_AFTER_C_PLUS(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_AFTER_C_PLUS(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_A(7)+1),
    GVC_SHOW_VA(GVC_A(7,)+1),
    GVC_SHOW_VA(GVC_A(7, GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_A(7,GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_C(7)+1),
    GVC_SHOW_VA(GVC_C(7,)+1),
    GVC_SHOW_VA(GVC_C(7, GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_C(7,GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_E(7)+1),
    GVC_SHOW_VA(GVC_E(7,)+1),
    GVC_SHOW_VA(GVC_E(7, GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_E(7,GVC_BLANK)+1),
    GVC_SHOW_VA(GVC_DUP1(7)),
    GVC_SHOW_VA(GVC_DUP1(7,)),
    GVC_SHOW_VA(GVC_DUP1(7,8)),
    GVC_SHOW_VA(GVC_DUP1(7, 8)),
    GVC_SHOW_VA(GVC_DUP1(7,GVC_START)),
    GVC_SHOW_VA(GVC_DUP1(7, GVC_START)),
    GVC_SHOW_VA(GVC_DUP2(7,8)),
    GVC_SHOW_VA(GVC_DUP2(7, 8)),
    GVC_SHOW_VA(GVC_DUP2(7,GVC_START)),
    GVC_SHOW_VA(GVC_DUP2(7, GVC_START)),
    GVC_SHOW_VA(GVC_DUP3(7,8)),
    GVC_SHOW_VA(GVC_DUP3(7, 8)),
    GVC_SHOW_VA(GVC_DUP3(7,GVC_START)),
    GVC_SHOW_VA(GVC_DUP3(7, GVC_START)),
    GVC_SHOW_VA(GVC_DUP1_B(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_DUP1_B(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_DUP2_B(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_DUP2_B(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_DUP2_NB(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_DUP2_NB(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_MULTI(7)),
    GVC_SHOW_VA(GVC_MULTI(7,)),
    GVC_SHOW_VA(GVC_MULTI(7,8)),
    GVC_SHOW_VA(GVC_MULTI(7, 8)),
    GVC_SHOW_VA(GVC_MULTI2(7)),
    GVC_SHOW_VA(GVC_MULTI2(7,)),
    GVC_SHOW_VA(GVC_REV_VO(7,GVC_START)),
    GVC_SHOW_VA(GVC_REV_VO(7, GVC_START)),
    GVC_SHOW_VA(GVC_REV_VO_P(7,GVC_BLANK)),
    GVC_SHOW_VA(GVC_REV_VO_P(7, GVC_BLANK)),
    GVC_SHOW_VA(GVC_REV_VO_P(7)),
    GVC_SHOW_VA(GVC_REV_VO_P(7,)),
    GVC_SHOW_VA(GVC_VO_GNU(7)),
    GVC_SHOW_VA(GVC_VO_GNU(7,)),
    GVC_SHOW_VA(GVC_VO_GNU(7,8)),
    GVC_SHOW_VA(GVC_VO_GNU(7, 8)),
    GVC_SHOW_VA(GVC_VO_GNU_SP(7,8)),
    GVC_SHOW_VA(GVC_VO_GNU_SP(7, 8)),
    GVC_SHOW_VA(GVC_B()),
    GVC_SHOW_VA(GVC_B(,)),
    GVC_SHOW_VA(GVC_B(,8)),
    GVC_SHOW_VA(GVC_B(, 8)),
    GVC_SHOW_VA(GVC_B(7,/**/8)),
    GVC_SHOW_VA(GVC_B(7,\
8)),
    GVC_SHOW_VA(GVC_B(7,\
 8)),
    GVC_SHOW_VA(GVC_B(7,,8)),
    GVC_SHOW_VA(GVC_B(7, , 8)),
    GVC_SHOW_VA(GVC_B(7,(8))),
    GVC_SHOW_VA(GVC_B(7, (8))),
    GVC_SHOW_VA(GVC_B(7,"hi")),
    GVC_SHOW_VA(GVC_B(7, "hi")),
    GVC_SHOW_VA(GVC_B(7,+8)),
    GVC_SHOW_VA(GVC_B(7, +8)),
    GVC_SHOW_VA(GVC_B(7,GVC_LIVE_TRAIL())),
    GVC_SHOW_VA(GVC_B(7, GVC_LIVE_TRAIL())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7,GVC_LIVE_TRAIL())),
    GVC_SHOW_VA(GVC_AFTER_PLUS(7, GVC_LIVE_TRAIL())),
    GVC_SHOW_VA(1+GVC_LIVE_TRAIL()),
    GVC_SHOW_VA(1+GVC_LIVE_TRAIL()+2),
    GVC_SHOW_VA(GVC_SELF(7, GVC_SELF(8, 9))),
    GVC_SHOW_VA(GVC_SELF(7, GVC_WRAP(GVC_SELF(8, 9)))),
    GVC_SHOW_VA(GVC_SELF_E(7, GVC_SELF_E(8, 9))),
    GVC_SHOW_VA(GVC_SELF(7,GVC_SELF(8,9))),
};
const int gvc_prescan_count = (int)(sizeof(gvc_prescan) / sizeof(gvc_prescan[0]));

// 4. Raw substitution of `, ## __VA_ARGS__` expands `__COUNTER__` on rescan, while normal `__VA_ARGS__` and
// `__VA_OPT__` prescan it once during substitution (matching GCC and Clang).
const char* const gvc_counter_dup_sp = GVC_SHOW_VA(GVC_DUP3(7, __COUNTER__));
const char* const gvc_counter_dup_no = GVC_SHOW_VA(GVC_DUP3(7,__COUNTER__));
const char* const gvc_counter_mix1 = GVC_SHOW_VA(GVC_DUP1(7, __COUNTER__));
const char* const gvc_counter_mix2 = GVC_SHOW_VA(GVC_DUP2(7, __COUNTER__));
const char* const gvc_counter_vo = GVC_SHOW_VA(GVC_REV_VO(7, __COUNTER__));
const int gvc_counter_after = __COUNTER__;

// A comma produced by __VA_OPT__ or an earlier parameter can reach
// the paste too. Check the contents as well as the number of elements.
#define GVC_OPT_COMMA(...) __VA_OPT__(,) ## __VA_ARGS__
#define GVC_DUP_RAW(...) __VA_ARGS__ ## __VA_ARGS__
#define GVC_OPT_TAIL(h, ...) h __VA_OPT__(,) ## __VA_ARGS__

static const int gvc_opt_comma[] = { 1 GVC_OPT_COMMA(2) };
static const int gvc_dup_raw[] = { GVC_DUP_RAW(7,) };
static const int gvc_opt_tail[] = { GVC_OPT_TAIL(5), GVC_OPT_TAIL(6,), GVC_OPT_TAIL(7,8) };

_Static_assert(sizeof gvc_opt_comma == 2 * sizeof(int), "lost populated argument");
_Static_assert(sizeof gvc_dup_raw == 2 * sizeof(int), "lost duplicate argument");
_Static_assert(sizeof gvc_opt_tail == 4 * sizeof(int), "lost optional tail");

int gvc_emitted_commas(void)
{
    return gvc_opt_comma[0] == 1 && gvc_opt_comma[1] == 2 && gvc_dup_raw[0] == 7 && gvc_dup_raw[1] == 7 &&
           gvc_opt_tail[0] == 5 && gvc_opt_tail[1] == 6 && gvc_opt_tail[2] == 7 && gvc_opt_tail[3] == 8;
}

unsigned long gvc_checksum(void)
{
    unsigned long h = 1469598103934665603ul;
    const char* const* const groups[3] = {
        gvc_oracle_wrapped,
        gvc_oracle_direct,
        gvc_variants,
    };
    const int counts[3] = {
        gvc_oracle_wrapped_count,
        gvc_oracle_direct_count,
        gvc_variants_count,
    };
    for (int g = 0; g < 3; g += 1)
    {
        for (int i = 0; i < counts[g]; i += 1)
        {
            const char* p = groups[g][i];
            while (*p != '\0')
            {
                h = (h ^ (unsigned char)*p) * 1099511628211ul;
                p += 1;
            }
            h ^= 0xfful;
        }
    }
    return h;
}
