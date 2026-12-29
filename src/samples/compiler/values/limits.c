// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 5.2.4.1's limits (#5607, #6202): 127 parameters and arguments, a macro with 127 parameters, 63 struct definitions inside
// one another, and 12 pointers, arrays and functions in a declarator, dimensions alone among them. Calls go to clang's code and come
// from it.
#include <stdarg.h>
#include <string.h>
#include "limits.h"

LIM_MIXED(lim_ours_mixed)
LIM_OLD(lim_ours_old)

long lim_ours_variable(int count, ...)
{
    long sum = 0;
    va_list ap;
    va_start(ap, count);
    for (int i = 1; i < count; i += 1)
    {
        sum = sum * 3 + (i % 5 == 0 ? (long)va_arg(ap, double) : va_arg(ap, int));
    }
    va_end(ap);
    return sum;
}

int lim_call_mixed(void)
{
    return lim_clang_mixed(LIM_127(LIM_VALUE, LIM_COMMA));
}

int lim_call_mixed_pointer(int (*f)(LIM_127(LIM_TYPE, LIM_COMMA)))
{
    return f(LIM_127(LIM_VALUE, LIM_COMMA));
}

int lim_call_old(void)
{
    return lim_clang_old(LIM_127(LIM_OLD_VALUE, LIM_COMMA));
}

// Every argument is a call itself, and all of them are integers: the short way for calls.
static int lim_twice(int a)
{
    return 2 * a;
}

#define LIM_INT(d, k) int p##d##k
#define LIM_TWICE(d, k) lim_twice(d##k)
#define LIM_HORNER(d, k) sum = sum * 3 + p##d##k

__attribute__((noinline)) unsigned long lim_ints(LIM_127(LIM_INT, LIM_COMMA))
{
    unsigned long sum = 0;
    LIM_127(LIM_HORNER, LIM_SEMICOLON);
    return sum;
}

unsigned long lim_call_ints(void)
{
    return lim_ints(LIM_127(LIM_TWICE, LIM_COMMA));
}

#define LIM_VARIABLE(d, k) (d##k % 5 == 0 && d##k != 0 ? 0 : d##k)
long lim_call_variable(void)
{
    return lim_clang_variable(11, 1, 2, 3, 4, 5.0, 6, 7, 8, 9, 10.0) + lim_clang_variable(1, LIM_127(LIM_VARIABLE, LIM_COMMA));
}

// Its last parameter is made a string, and two others are pasted.
#define LIM_SUM(                                                                                                                       \
    p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15,                                                              \
    p16, p17, p18, p19, p20, p21, p22, p23, p24, p25, p26, p27, p28, p29, p30, p31,                                                    \
    p32, p33, p34, p35, p36, p37, p38, p39, p40, p41, p42, p43, p44, p45, p46, p47,                                                    \
    p48, p49, p50, p51, p52, p53, p54, p55, p56, p57, p58, p59, p60, p61, p62, p63,                                                    \
    p64, p65, p66, p67, p68, p69, p70, p71, p72, p73, p74, p75, p76, p77, p78, p79,                                                    \
    p80, p81, p82, p83, p84, p85, p86, p87, p88, p89, p90, p91, p92, p93, p94, p95,                                                    \
    p96, p97, p98, p99, p100, p101, p102, p103, p104, p105, p106, p107, p108, p109, p110, p111,                                        \
    p112, p113, p114, p115, p116, p117, p118, p119, p120, p121, p122, p123, p124, p125, p126)                                          \
    (0L + p0 * 1 + p1 * 2 + p2 * 3 + p3 * 4 + p4 * 5 + p5 * 6 + p6 * 7 + p7 * 8 + p8 * 9 + p9 * 10                                     \
     + p10 * 11 + p11 * 12 + p12 * 13 + p13 * 14 + p14 * 15 + p15 * 16 + p16 * 17 + p17 * 18 + p18 * 19 + p19 * 20                     \
     + p20 * 21 + p21 * 22 + p22 * 23 + p23 * 24 + p24 * 25 + p25 * 26 + p26 * 27 + p27 * 28 + p28 * 29 + p29 * 30                     \
     + p30 * 31 + p31 * 32 + p32 * 33 + p33 * 34 + p34 * 35 + p35 * 36 + p36 * 37 + p37 * 38 + p38 * 39 + p39 * 40                     \
     + p40 * 41 + p41 * 42 + p42 * 43 + p43 * 44 + p44 * 45 + p45 * 46 + p46 * 47 + p47 * 48 + p48 * 49 + p49 * 50                     \
     + p50 * 51 + p51 * 52 + p52 * 53 + p53 * 54 + p54 * 55 + p55 * 56 + p56 * 57 + p57 * 58 + p58 * 59 + p59 * 60                     \
     + p60 * 61 + p61 * 62 + p62 * 63 + p63 * 64 + p64 * 65 + p65 * 66 + p66 * 67 + p67 * 68 + p68 * 69 + p69 * 70                     \
     + p70 * 71 + p71 * 72 + p72 * 73 + p73 * 74 + p74 * 75 + p75 * 76 + p76 * 77 + p77 * 78 + p78 * 79 + p79 * 80                     \
     + p80 * 81 + p81 * 82 + p82 * 83 + p83 * 84 + p84 * 85 + p85 * 86 + p86 * 87 + p87 * 88 + p88 * 89 + p89 * 90                     \
     + p90 * 91 + p91 * 92 + p92 * 93 + p93 * 94 + p94 * 95 + p95 * 96 + p96 * 97 + p97 * 98 + p98 * 99 + p99 * 100                    \
     + p100 * 101 + p101 * 102 + p102 * 103 + p103 * 104 + p104 * 105 + p105 * 106 + p106 * 107 + p107 * 108 + p108 * 109 + p109 * 110 \
     + p110 * 111 + p111 * 112 + p112 * 113 + p113 * 114 + p114 * 115 + p115 * 116 + p116 * 117 + p117 * 118 + p118 * 119 + p119 * 120 \
     + p120 * 121 + p121 * 122 + p122 * 123 + p123 * 124 + p124 * 125 + p125 * 126 + p126 * 127 + sizeof(#p126) + p100##p101)

#define LIM_NUMBER(d, k) d##k
#define LIM_APPLY(M, ...) M(__VA_ARGS__)

long lim_macro(void)
{
    return LIM_APPLY(LIM_SUM, LIM_127(LIM_NUMBER, LIM_COMMA));
}

#define LIM_9(X) X X X X X X X X X
#define LIM_63(X) LIM_9(X) LIM_9(X) LIM_9(X) LIM_9(X) LIM_9(X) LIM_9(X) LIM_9(X)

struct lim_nested
{
    int before;
    LIM_63(struct { short a;)
    long inside;
    LIM_63(char c; } m;)
    int after;
};

long lim_nested(struct lim_nested* p)
{
    static struct lim_nested s;
    s.LIM_63(m.) inside = 77;
    s.after = 5;
    *p = s;
    return (long)sizeof(s) + (long)__builtin_offsetof(struct lim_nested, m.m.m.c) * 10000 + p->LIM_63(m.) inside;
}

int lim_pointers(void)
{
    int x = 1;
    int* p1 = &x;
    int** p2 = &p1;
    int*** p3 = &p2;
    int**** p4 = &p3;
    int***** p5 = &p4;
    int****** p6 = &p5;
    int******* p7 = &p6;
    int******** p8 = &p7;
    int********* p9 = &p8;
    int********** p10 = &p9;
    int*********** p11 = &p10;
    int************ p12 = &p11;
    ************p12 += 6;
    return x * 10 + (p12[0] == p11 && **p12 == p10[0]) + (int)sizeof(***p12);
}

// Twelve in a declarator: a pointer to an array of pointers to functions, four times over.
static int lim_x = 4;
typedef int* lim_f1(void);
typedef lim_f1* lim_a1[2];
typedef lim_a1* lim_f2(void);
typedef lim_f2* lim_a2[2];
typedef lim_a2* lim_f3(void);
typedef lim_f3* lim_a3[2];
static int* lim_get1(void)
{
    return &lim_x;
}
static lim_a1 lim_row1 = { 0, lim_get1 };
static lim_a1* lim_get2(void)
{
    return &lim_row1;
}
static lim_a2 lim_row2 = { lim_get2, 0 };
static lim_a2* lim_get3(void)
{
    return &lim_row2;
}
static lim_a3 lim_row3 = { 0, lim_get3 };
static int* (*(*(*(*(*(*lim_twelve)[2])(void))[2])(void))[2])(void) = &lim_row3;

struct lim_mix
{
    char c;
    int* (*(*(*(*(*(*m)[2])(void))[2])(void))[2])(void);
};

static int lim_through(int* (*(*(*(*(*(*p)[2])(void))[2])(void))[2])(void))
{
    return ++*(*(*(*(*(*p)[1])())[0])())[1]();
}

int lim_mixed_declarators(void)
{
    struct lim_mix s = { 1, lim_twelve };
    int* (*(*(*(*(*(*local)[2])(void))[2])(void))[2])(void) = s.m;
    const int first = lim_through(local);
    const int same = _Generic(&local, int* (*(*(*(*(*(**)[2])(void))[2])(void))[2])(void): 2, default: 0);
    return first * 100 + lim_through((int* (*(*(*(*(*(*)[2])(void))[2])(void))[2])(void))(void*)lim_twelve) * 10 + same +
           (int)sizeof(*local) + (int)sizeof(*(*(*local)[1])());
}

// Twelve dimensions, in a declarator and in typedefs, whose elements say the array's alignment.
#define LIM_TWELVE [2][1][3][1][2][1][1][2][1][1][2][3]
typedef short lim_d6[1][2][1][1][2][3];
typedef lim_d6 lim_d12[2][1][3][1][2][1];

struct lim_dimensions
{
    char before;
    short spelled LIM_TWELVE;
    char between;
    lim_d12 named;
    char after;
};

static short lim_element(short a LIM_TWELVE, int i)
{
    return a[1][0][i][0][1][0][0][1][0][0][1][2];
}

long lim_dimension_values(void)
{
    static struct lim_dimensions s;
    short local LIM_TWELVE = { 0 };
    int n = 0;
    for (short* p = (short*)local; p != (short*)(&local + 1); p += 1)
    {
        n += 1;
        *p = (short)n;
    }
    memcpy(s.spelled, local, sizeof(local));
    memcpy(s.named, s.spelled, sizeof(short LIM_TWELVE));
    const int same = _Generic(&s.spelled, lim_d12*: 1, default: 0);
    return (long)sizeof(s) * 1000000 + (long)__builtin_offsetof(struct lim_dimensions, named) * 1000 + lim_element(s.named, 2) + lim_element(local, 1) + same +
           (long)_Alignof(short LIM_TWELVE) + (long)sizeof(s.spelled[0][0]);
}
