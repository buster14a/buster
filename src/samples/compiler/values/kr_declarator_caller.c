// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The calls of the old-style parameter declarator fixture (#5859): kr_declarator_callee.c's functions are declared
// without a prototype, so char, short and float arguments take the default promotions, and call back into this file.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct KrPair
{
    double x;
    long n;
};

int krd_fn();
int krd_fn_noproto();
int krd_fn_variadic();
int krd_row();
int krd_plane();
int krd_fn_array();
int krd_fn_array_unsized();
int krd_fn_type();
int krd_typedefs();
int krd_arrays();
int krd_list();
int krd_order();
int krd_parens();
int (*krd_pick())(int);
int krd_nested();
int krd_pointer_to_pointer();
float krd_narrow();
double krd_many();
double krd_pair();
double krd_local();
int (*krd_select_row())[3];
int (*(*krd_select_fn())(int))(int);

static int rows[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };

static int inc(int a)
{
    return a + 1;
}

static int twice(int a)
{
    return a * 2;
}

static int mix(int k, double x, int c)
{
    return (int)(k * x) + c;
}

static int append(char* out, const char* format, ...)
{
    va_list ap;
    va_start(ap, format);
    const int n = vsprintf(out + strlen(out), format, ap);
    va_end(ap);
    return n;
}

static int (*choose(int k))(int)
{
    return k ? twice : inc;
}

static int (*row_of(int k))[3]
{
    return &rows[k];
}

float krd_half(float x)
{
    return x / 2;
}

static struct KrPair bump(struct KrPair s)
{
    s.x += 0.5;
    s.n += 2;
    return s;
}

void krd_report(void)
{
    int planes[2][2][3] = { { { 1, 2, 3 }, { 4, 5, 6 } }, { { 7, 8, 9 }, { 10, 11, 12 } } };
    int (*table[4])(int) = { inc, twice, inc, 0 };
    int* pointers[2] = { rows[0], rows[1] };
    int five = 5;
    char out[64] = "";
    signed char c = -3;
    unsigned char uc = 200;
    short s = -300;
    unsigned short us = 60000;
    float x = 2.5f;
    struct KrPair pair = { 1.25, 7 };
    printf("fn %d\n", krd_fn(inc, 4));
    printf("noproto %d\n", krd_fn_noproto(mix, 3, x, c));
    const int length = krd_fn_variadic(append, out, 9, x);
    printf("variadic %d %s\n", length, out);
    printf("row %d plane %d\n", krd_row(rows), krd_plane(planes, 1));
    printf("arrays of functions %d %d\n", krd_fn_array(table, 6), krd_fn_array_unsized(3, table));
    printf("function type %d typedefs %d\n", krd_fn_type(twice, 7), krd_typedefs(inc, rows[0], rows, twice));
    printf("arrays %d\n", krd_arrays(rows[0], rows, 3, rows[1]));
    printf("list %d order %d parens %d\n", krd_list(inc, 3, &five), krd_order(c, &five, twice, 1.5), krd_parens(3, &five, "ab"));
    printf("pick %d %d\n", krd_pick(inc, twice, 0)(10), krd_pick(inc, twice, 1)(10));
    printf("nested %d %d\n", krd_nested(choose, row_of, 0), krd_nested(choose, row_of, 1));
    printf("pointers %d\n", krd_pointer_to_pointer(table + 1, &pointers, 1));
    printf("narrow %g\n", krd_narrow(c, uc, s, us, x, krd_half));
    printf("many %g\n", krd_many(1, x, 2, x + 1, 3, x + 2, 4, x + 3, 5, x + 4, 6, x + 5, 7, x + 6, 8L, x + 7, inc, x + 8, rows, 9.5, c, krd_half));
    printf("pair %g local %g\n", krd_pair(pair, bump), krd_local(rows, twice));
    printf("results %d %d\n", (*krd_select_row(rows, 1))[2], krd_select_fn(choose, 1)(1)(21));
}
