// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU `, ## __VA_ARGS__` and named `, ## args` raw substitution, active-macro
// rescan, fast-plan execution (`BUSTER_WF_BC_VA_COMMA`), rollback, dialect
// sensitivity (`-std=gnu17` and `-std=c17`), and header re-inclusion (#6980).

int va_log_sink(int tag, ...);
int va_str_sink(const char* text, int tag, ...);
int va_rec_sink(int tag, ...);

static int va_blue_obj = 5;
#define va_blue_obj va_blue_obj

#define VA_HDR_TAG 11
#include "va_comma_raw.h"

#define VA_S1(...) #__VA_ARGS__
#define VA_S(...) VA_S1(__VA_ARGS__)
#define VA_EMPTY
#define VA_TEN 10
#define VA_PAIR 20, 30
#define VA_ID(x) x
#define VA_OUTER(x) ((x) + 1)

// Mutual recursion and mixed `#__VA_ARGS__` / `__VA_OPT__` beside `, ## __VA_ARGS__`.
#define VA_MA(a, ...) VA_MB(a, ## __VA_ARGS__)
#define VA_MB(a, ...) VA_MA(a, ## __VA_ARGS__)
#define VA_WA(a, ...) VA_WB(a, ## __VA_ARGS__)
#define VA_WB(a, ...) [a, ## __VA_ARGS__]
#define VA_HB(a, ...) #__VA_ARGS__ [a, ## __VA_ARGS__]
#define VA_HA(a, ...) [a, ## __VA_ARGS__] #__VA_ARGS__
#define VA_VOA(a, ...) [a, ## __VA_ARGS__] __VA_OPT__(<__VA_ARGS__>)
#define VA_VOB(a, ...) __VA_OPT__(<__VA_ARGS__>) [a, ## __VA_ARGS__]
#define VA_DUP(a, ...) [a, ## __VA_ARGS__] {a, ## __VA_ARGS__}
#define VA_MN1(a, ...) [__VA_ARGS__] (a, ## __VA_ARGS__)
#define VA_MN2(a, ...) (a, ## __VA_ARGS__) [__VA_ARGS__]
#define VA_MREC(a, ...) va_rec_sink(a, 1, ## __VA_ARGS__, -999)
#define va_rec_sink(a, ...) va_rec_sink(a, 1, ## __VA_ARGS__)

// Call-forming hazards when `, ## __VA_ARGS__` elides its comma.
#define VA_CALLF(x) ((x) + 100)
#define VA_LP (5)
#define VA_TAIL_F(a, ...) VA_CALLF, ## __VA_ARGS__
#define VA_TAIL_P(a, ...) a, ## __VA_ARGS__
#define VA_HAZ_B(b, ...) VA_CALLF, ## __VA_ARGS__ b
#define VA_HAZ_AB(a, b, ...) a, ## __VA_ARGS__ b
#define VA_HAZ_L(a, ...) a, ## __VA_ARGS__ (5)

// #if verification with `, ## __VA_ARGS__`.
#define VA_ADD_PAIR(a, b) ((a) + (b))
#define VA_IF_SUM(a, ...) (a + (0, ## __VA_ARGS__))
#if VA_IF_SUM(4) == 4 && VA_IF_SUM(4, 9) == 13 && VA_IF_SUM(4, VA_TEN) == 14
int va_if_ok = 1;
#else
#error VA_IF_SUM failed in #if
#endif

// Stringized -E checks covering #6980's reproducers and every axis.
const char* const va_raw_strings[] = {
    // Issue #6980 exact cases.
    VA_S(VA_F(x, VA_F(y))),
    VA_S(VA_G(z, VA_G(1, 2))),
    VA_S(VA_FN(x, VA_FN(y))),
    VA_S(VA_GN(z, VA_GN(1, 2))),
    // Omitted, explicitly empty, expands-to-empty, one, several.
    VA_S(VA_F(x)),
    VA_S(VA_F(x,)),
    VA_S(VA_F(x, VA_EMPTY)),
    VA_S(VA_F(x, 2)),
    VA_S(VA_F(x, 2, 3)),
    VA_S(VA_F(x, VA_TEN)),
    VA_S(VA_F(x, VA_PAIR)),
    VA_S(VA_F(VA_F(x), VA_F(y))),
    VA_S(VA_F(VA_F(x), VA_F(y, VA_F(z)))),
    VA_S(VA_F()),
    VA_S(VA_F(,)),
    VA_S(VA_G(x)),
    VA_S(VA_G(x,)),
    VA_S(VA_G(x, VA_EMPTY)),
    VA_S(VA_G(x, VA_G(y))),
    VA_S(VA_G(VA_G(a, b), VA_G(c, d))),
    // Named variadic mirrors.
    VA_S(VA_FN(x)),
    VA_S(VA_FN(x,)),
    VA_S(VA_FN(x, VA_EMPTY)),
    VA_S(VA_FN(x, 2, 3)),
    VA_S(VA_GN(x)),
    VA_S(VA_GN(x,)),
    VA_S(VA_GN(x, VA_GN(y))),
    // Zero-fixed variadic (differs between -std=gnu17 and -std=c17 on VA_Z0()).
    VA_S(VA_Z0()),
    VA_S(VA_Z0(,)),
    VA_S(VA_Z0(VA_EMPTY)),
    VA_S(VA_Z0(1)),
    VA_S(VA_Z0(1, 2)),
    VA_S(VA_Z0(VA_Z0(1))),
    VA_S(VA_Z0N()),
    VA_S(VA_Z0N(1)),
    VA_S(VA_Z0N(VA_Z0N(1))),
    // Two-fixed variadic.
    VA_S(VA_F2(a, b)),
    VA_S(VA_F2(a, b,)),
    VA_S(VA_F2(a, b, VA_EMPTY)),
    VA_S(VA_F2(a, b, VA_F2(c, d))),
    VA_S(VA_F2(,)),
    VA_S(VA_F2(,,)),
    // Mutual recursion and wrappers.
    VA_S(VA_MA(x)),
    VA_S(VA_MA(x, VA_MA(y))),
    VA_S(VA_MA(x, VA_MB(y))),
    VA_S(VA_WA(x, VA_WA(y))),
    VA_S(VA_WA(x, VA_WB(y))),
    // #__VA_ARGS__ and __VA_OPT__ beside `, ## __VA_ARGS__`.
    VA_S(VA_HB(x)),
    VA_S(VA_HB(x,)),
    VA_S(VA_HB(x, VA_TEN)),
    VA_S(VA_HB(x, VA_HB(y))),
    VA_S(VA_HA(x, VA_HA(y))),
    VA_S(VA_VOA(x)),
    VA_S(VA_VOA(x,)),
    VA_S(VA_VOA(x, VA_EMPTY)),
    VA_S(VA_VOA(x, VA_TEN)),
    VA_S(VA_VOA(x, VA_VOA(y))),
    VA_S(VA_VOB(x)),
    VA_S(VA_VOB(x, VA_VOB(y))),
    // Duplicate and mixed normal + `, ## __VA_ARGS__`.
    VA_S(VA_DUP(x)),
    VA_S(VA_DUP(x,)),
    VA_S(VA_DUP(x, VA_DUP(y))),
    VA_S(VA_MN1(x)),
    VA_S(VA_MN1(x,)),
    VA_S(VA_MN1(x, VA_MN1(y))),
    VA_S(VA_MN2(x, VA_MN2(y))),
};
const int va_raw_string_count = (int)(sizeof(va_raw_strings) / sizeof(va_raw_strings[0]));

// Fast-plan logging calls (0, 1, 2, 15, 17, 65 tokens; 15/16 fixed params; blue paint; __LINE__; #__VA_ARGS__; explicit empty).
int va_fast_logs(void)
{
    int acc = 0;
    acc ^= VA_LOG(1);
    acc ^= VA_LOG(2, 10);
    acc ^= VA_LOG(3, 10, 20, 30);
    acc ^= VA_LOG(4, 1, 2, 3, 4, 5, 6, 7, 8);
    acc ^= VA_LOG(5, 1, 2, 3, 4, 5, 6, 7, 8, 9);
    acc ^= VA_LOG(6, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33);
    acc ^= VA_LOGN(7);
    acc ^= VA_LOGN(8, 11, 22);
    acc ^= VA_LOG_TAG(9);
    acc ^= VA_LOG_TAG(9, 44, 55);
    acc ^= VA_LOG_BLUE(10);
    acc ^= VA_LOG_BLUE(10, 66);
    acc ^= VA_LOG_LINE(11);
    acc ^= VA_LOG_LINE(11, 77);
    acc ^= VA_LOG_STR(12);
    acc ^= VA_LOG_STR(12, 88, 99);
    acc ^= VA_LOG_STR(12, VA_TEN);
    acc ^= VA_LOG_16(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15);
    acc ^= VA_LOG_16(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15, 100, 200);
    acc ^= VA_LOG_17(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16);
    acc ^= VA_LOG_17(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16, 300, VA_TEN);
    acc ^= VA_LOG(13, va_log_sink(1, 2, -999), (5, 6));
    // Array initializer verifying explicit empty keeps comma while omitted elides it.
#define VA_ARR(a, ...) a, ## __VA_ARGS__
    int arr1[] = { VA_ARR(3) };
    int arr2[] = { VA_ARR(3,) 4 };
    int arr3[] = { VA_ARR(3, VA_EMPTY) 5 };
    int arr4[] = { VA_ARR(3, 6, 7) };
    acc ^= arr1[0] * 3 + arr2[0] * 5 + arr2[1] * 7 + arr3[0] * 11 + arr3[1] * 13 + arr4[0] + arr4[1] + arr4[2];
    return acc;
}

// Active self-recursion in compiled C calls and nested outer macro calls.
int va_rec_values(void)
{
    int v1 = va_rec_sink(5, va_rec_sink(6, -999), -999);
    int v2 = VA_OUTER(va_rec_sink(5, va_rec_sink(6, -999), -999));
    int v3 = va_rec_sink(va_rec_sink(4, -999), va_rec_sink(7, -999), -999);
    int v4 = VA_MREC(8, VA_TEN);
    return v1 ^ v2 ^ v3 ^ v4;
}

// __COUNTER__ exactness and rollback on direct, nested, and X-list calls, plus keyword macro in va_arg.
int va_counter_and_hazards(void)
{
    int c0 = __COUNTER__;
    int v1 = VA_LOG(__COUNTER__, 1, 2);
    int c1 = __COUNTER__;
    int v2 = VA_LOG(__COUNTER__, VA_TEN);
    int c2 = __COUNTER__;
    int v3 = VA_OUTER(VA_LOG(__COUNTER__, VA_TEN));
    int c3 = __COUNTER__;
    int x = 0;
#define VA_X(a, ...) x = x * 3 + VA_LOG(a, ## __VA_ARGS__);
#define VA_XL VA_X(__COUNTER__, 1) VA_X(__COUNTER__, VA_TEN) VA_X(__COUNTER__)
    VA_XL
#undef VA_XL
#undef VA_X
    int c4 = __COUNTER__;

    int kw_val = 0;
#define short 77
    kw_val = VA_LOG(20, short);
#undef short

    // Call-forming hazards after warming fast plans.
    int VA_CALLF = 10;
    int w1 = (VA_TAIL_F(1, 2));
    int w2 = (VA_TAIL_P(1, 2));
    int h1 = VA_TAIL_F(1)(5);
    int h2 = VA_TAIL_P(VA_CALLF)(6);
    int h3 = VA_HAZ_B(VA_LP);
    int h4 = VA_HAZ_B((7));
    int h5 = VA_HAZ_AB(VA_CALLF, (8));
    int h6 = VA_HAZ_L(VA_CALLF);
    return (c1 - c0) * 10000 + (c2 - c1) * 1000 + (c3 - c2) * 100 + (c4 - c3) * 10 +
           ((v1 ^ v2 ^ v3 ^ x ^ kw_val ^ w1 ^ w2 ^ h1 ^ h2 ^ h3 ^ h4 ^ h5 ^ h6) & 0xffff);
}

// A macro without other parameters keeps the comma in the strict modes when nothing is given, and an empty argument keeps it in all.
#define VA_ONLY(...) (10, ## __VA_ARGS__ - 2)
#define VA_ONE_MORE(a, ...) (a, ## __VA_ARGS__ - 3)
int va_kept_comma(void)
{
    return VA_ONLY() * 100 + VA_ONLY(7) * 10 + VA_ONE_MORE(20) * 1000 + VA_ONE_MORE(20, );
}

// Re-include va_comma_raw.h with a changed dependency macro (`VA_HDR_TAG`).
#undef VA_HDR_TAG
#define VA_HDR_TAG 29
#include "va_comma_raw.h"

int va_reinclude_logs(void)
{
    int a = VA_LOG_TAG(1);
    int b = VA_LOG_TAG(2, 3, 4);
    int c = VA_LOG_TAG(3, VA_TEN);
    return a ^ b ^ c;
}
