// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of stmt_expr_return.c, which has the main, and prints what they return; the values suite builds this
// with clang.
#include "checked_call.h"

typedef struct
{
    int a;
    int b;
} P;
typedef struct
{
    long a[4];
} B;

int sr_trace;

int sr_try(int x);
int sr_try_nested(int x);
int sr_statement(int x);
int sr_always(int x);
int sr_kinds(int x);
int sr_cleanup(int x);
int sr_realigned(int x);
void sr_void(int x);
_Bool sr_bool(int x);
signed char sr_char(int x);
long sr_long(int x);
float sr_float(int x);
double sr_double(int x);
long double sr_long_double(int x);
const char* sr_pointer(int x);
P sr_pair(int x);
B sr_big(int x);

void sr_note(int* x)
{
    sr_trace = sr_trace % 1000 * 100 + *x;
}

// Called by stmt_expr_return.c's main, which it calls with other counts.
int sr_run(int (*function)(int, char**))
{
    static int (*const functions[])(int) = {sr_try, sr_try_nested, sr_statement, sr_always, sr_kinds, sr_cleanup, sr_realigned};
    for (int f = 0; f < 7; f += 1)
    {
        for (int x = -2; x < 34; x += 1)
        {
            printf("%d%s", checked_call(functions[f], x), x == 33 ? "\n" : " ");
        }
    }
    for (int x = 0; x < 3; x += 1)
    {
        sr_void(x);
        const P p = sr_pair(x);
        const B b = sr_big(x);
        printf("%d %d %d %d %ld %g %g %Lg %s %d %d %ld %ld\n", x, sr_trace, sr_bool(x * 4), sr_char(x * 60), sr_long(-x), (double)sr_float(x),
               sr_double(x), sr_long_double(x), sr_pointer(x), p.a, p.b, b.a[0], b.a[1]);
        sr_trace = 0;
        const int cleaned = sr_cleanup(x);
        printf("%d %d\n", cleaned, sr_trace);
    }
    printf("%d %d %d\n", function(200, NULL), function(60, NULL), function(50, NULL));
    return 0;
}
