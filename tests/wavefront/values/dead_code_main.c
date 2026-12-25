// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of dead_code.c and prints what they note; the values suite builds this with clang.
#include "checked_call.h"
#include <stdarg.h>
#include <stdio.h>

struct Big
{
    int a[6];
    char text[8];
    double d;
};
struct Pair
{
    long a, b;
};

int dc_global = 4;
_Thread_local int dc_thread = 3;

void dc_int(long v)
{
    printf(" %ld", v);
}
void dc_double(double v)
{
    printf(" %a", v);
}
void dc_long_double(long double v)
{
    printf(" %La", v);
}
void dc_text(const char* s)
{
    printf(" '%s'", s);
}
void dc_big(struct Big b)
{
    printf(" {%d %d '%s' %a}", b.a[0], b.a[5], b.text, b.d);
}
void dc_format(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}
struct Big dc_make_big(int x)
{
    return (struct Big){ { x, 1, 2, 3, 4, x * 2 }, "made", x * 0.5 };
}
struct Pair dc_make_pair(int x)
{
    return (struct Pair){ x * 100, x };
}

#define BOTH(F) F(dc_strings) F(dc_function) F(dc_function_static) F(dc_text_table) F(dc_doubles) F(dc_long_doubles) F(dc_wide) F(dc_static) F(dc_threads) F(dc_objects) \
    F(dc_arrays) F(dc_structures) F(dc_variable_length) F(dc_cleanup) F(dc_switches) F(dc_loops) F(dc_calls) F(dc_operators) F(dc_vectors) F(dc_types) F(dc_bits) F(dc_nested)
#define ALONE(F) F(dc_labels) F(dc_pragmas) F(dc_waiting) F(dc_long_if) F(dc_long_returns) F(dc_long_waiting) F(dc_long_behind) F(dc_twins_scalars) \
    F(dc_twins_pointers)
#define DECLARE_BOTH(name) int name##_first(int x); int name##_around(int x);
#define DECLARE(name) int name(int x);
BOTH(DECLARE_BOTH)
ALONE(DECLARE)

int main(void)
{
#define RUN(name) \
    printf("%s:", #name); \
    printf(" = %d\n", checked_call(name, x));
#define RUN_BOTH(name) RUN(name##_first) RUN(name##_around)
    for (int x = 0; x < 6; x += 1)
    {
        BOTH(RUN_BOTH)
        ALONE(RUN)
    }
    return 0;
}
