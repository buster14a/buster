// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 5.2.4.1's limits (#5607, #6202): what limits.c and limits_main.c share.
#pragma once

// M(TENS, DIGIT) for 0 to 126, with S() between two of them.
#define LIM_TEN(M, S, d) M(d, 0) S() M(d, 1) S() M(d, 2) S() M(d, 3) S() M(d, 4) S() M(d, 5) S() M(d, 6) S() M(d, 7) S() M(d, 8) S() M(d, 9)
#define LIM_COMMA() ,
#define LIM_SEMICOLON() ;
#define LIM_NOTHING()
#define LIM_127(M, S)                                                                                                                             \
    LIM_TEN(M, S, ) S() LIM_TEN(M, S, 1) S() LIM_TEN(M, S, 2) S() LIM_TEN(M, S, 3) S() LIM_TEN(M, S, 4) S() LIM_TEN(M, S, 5) S() LIM_TEN(M, S, 6) \
    S() LIM_TEN(M, S, 7) S() LIM_TEN(M, S, 8) S() LIM_TEN(M, S, 9) S() LIM_TEN(M, S, 10) S() LIM_TEN(M, S, 11) S() M(12, 0) S() M(12, 1)          \
    S() M(12, 2) S() M(12, 3) S() M(12, 4) S() M(12, 5) S() M(12, 6)

struct lim_pair
{
    long a;
    double b;
};

struct lim_big
{
    int a[6];
};

extern char lim_base[256];

// The last digit of a parameter's number says its type, the value that it gets and how it is compared.
typedef int lim_t0;
typedef double lim_t1;
typedef signed char lim_t2;
typedef struct lim_pair lim_t3;
typedef float lim_t4;
typedef char* lim_t5;
typedef long double lim_t6;
typedef struct lim_big lim_t7;
typedef _Bool lim_t8;
typedef __int128 lim_t9;
#define LIM_V0(n) (-(n))
#define LIM_V1(n) ((n) + 0.5)
#define LIM_V2(n) ((signed char)-(n))
#define LIM_V3(n) ((struct lim_pair){ (n), (n) + 0.25 })
#define LIM_V4(n) ((n) + 0.125f)
#define LIM_V5(n) (lim_base + (n))
#define LIM_V6(n) ((n) + 0.0625L)
#define LIM_V7(n) ((struct lim_big){ { (n), 1, 2, 3, 4, -(n) } })
#define LIM_V8(n) ((n) % 4 == 0)
#define LIM_V9(n) (((__int128)(n) << 70) + (n))
#define LIM_SAME(p, v) ((p) == (v))
#define LIM_C0 LIM_SAME
#define LIM_C1 LIM_SAME
#define LIM_C2 LIM_SAME
#define LIM_C3(p, v) ((p).a == (v).a && (p).b == (v).b)
#define LIM_C4 LIM_SAME
#define LIM_C5 LIM_SAME
#define LIM_C6 LIM_SAME
#define LIM_C7(p, v) ((p).a[0] == (v).a[0] && (p).a[3] == 3 && (p).a[5] == (v).a[5])
#define LIM_C8 LIM_SAME
#define LIM_C9 LIM_SAME

#define LIM_TYPE(d, k) lim_t##k
#define LIM_PARAM(d, k) lim_t##k p##d##k
#define LIM_NAME(d, k) p##d##k
#define LIM_VALUE(d, k) LIM_V##k(d##k)
#define LIM_WRONG(d, k) wrong += !LIM_C##k(p##d##k, LIM_V##k(d##k)) ? 1 + 1000 * d##k : 0

// How many parameters of 127 have another value than theirs, and 1,000 times the sum of their numbers.
#define LIM_MIXED(name)                     \
    int name(LIM_127(LIM_PARAM, LIM_COMMA)) \
    {                                       \
        int wrong = 0;                      \
        LIM_127(LIM_WRONG, LIM_SEMICOLON);  \
        return wrong;                       \
    }

// The same for an old-style definition, whose floats arrive as double and whose _Bools as int.
#define LIM_OLD_TYPE(d, k) lim_o##k p##d##k;
#define LIM_OLD_WRONG(d, k) wrong += p##d##k != (lim_o##k)(d##k % 3) ? 1 + 1000 * d##k : 0
#define LIM_OLD_VALUE(d, k) (lim_o##k)(d##k % 3)
typedef float lim_o0;
typedef _Bool lim_o1;
typedef int lim_o2;
typedef float lim_o3;
typedef _Bool lim_o4;
typedef float lim_o5;
typedef double lim_o6;
typedef _Bool lim_o7;
typedef float lim_o8;
typedef float lim_o9;
#define LIM_OLD(name)                          \
    int name(LIM_127(LIM_NAME, LIM_COMMA))     \
    LIM_127(LIM_OLD_TYPE, LIM_NOTHING)         \
    {                                          \
        int wrong = 0;                         \
        LIM_127(LIM_OLD_WRONG, LIM_SEMICOLON); \
        return wrong;                          \
    }

int lim_ours_mixed(LIM_127(LIM_TYPE, LIM_COMMA));
int lim_clang_mixed(LIM_127(LIM_TYPE, LIM_COMMA));
int lim_ours_old();
int lim_clang_old();
long lim_ours_variable(int count, ...);
long lim_clang_variable(int count, ...);
