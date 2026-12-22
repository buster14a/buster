// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdarg.h>
#include <stdio.h>

struct dp_pair
{
    int a;
    short b;
};

int dp_kinds(unsigned char* out);
int dp_qualifiers(unsigned char* out);
int dp_calls(long* out);

signed char dp_trailing = -3;
struct dp_pair dp_object = { 21, 22 };
volatile int dp_flag = 23;
const char dp_text[] = "text";
int dp_table[4] = { 1, 2, 3, 24 };
static const int dp_pointed = 25;
const int* const volatile dp_pointer = &dp_pointed;
static unsigned long dp_count = 26;
unsigned long* dp_counter = &dp_count;

const int dp_q_const = 1;
int* const dp_q_fixed = 0;
const int* dp_q_target;
const int dp_q_named = 1;
int* const dp_q_named_fixed = 0;
int const dp_q_row[3];
int* const* dp_q_twice;
signed char* const dp_q_narrow = 0;
const long long* dp_q_wide;

const int* dp_q_result(void)
{
    return dp_q_target;
}

const int* dp_q_named_result(void)
{
    return dp_q_target;
}

int* const* dp_q_fixed_result(void)
{
    return dp_q_twice;
}

const signed char* dp_q_narrow_result(int a)
{
    return a != 0 ? dp_q_narrow : 0;
}

int dp_paren(int a)
{
    return a + 100;
}

int dp_narrow(char c, short s, float f, _Bool b)
{
    return c * 1000 + s + (int)(f * 2.0f) + b;
}

signed char dp_low(int a)
{
    return (signed char)a;
}

unsigned char dp_byte(int a)
{
    return (unsigned char)a;
}

double dp_half(int a)
{
    return a / 2.0;
}

double dp_twice(double a)
{
    return a * 2.0;
}

const char* const* dp_names(void)
{
    static const char* const names[2] = { "a", "b" };
    return names;
}

struct dp_pair* dp_tagged(int a)
{
    static struct dp_pair p;
    p.b = (short)(a * 2);
    return &p;
}

struct dp_pair dp_by_value(int a, short b)
{
    struct dp_pair p = { a, b };
    return p;
}

struct dp_pair* dp_same(struct dp_pair* p)
{
    return p;
}

int dp_many(int a, int b, int c, int d, int e, int f, int g, int h, char i, short j)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10;
}

unsigned long long dp_variadic(const char* format, ...)
{
    va_list ap;
    unsigned long long r = 0u;
    va_start(ap, format);
    if (format[0] != 0)
    {
        r = (unsigned long long)va_arg(ap, int) * 10u;
        r += (unsigned long long)(va_arg(ap, double) * 2.0);
    }
    va_end(ap);
    return r;
}

int dp_apply(int (*fn)(int), const int* x, unsigned long n)
{
    int r = 0;
    for (unsigned long i = 0u; i < n; i += 1u)
    {
        r += fn(x[i]);
    }
    return r;
}

int main(void)
{
    unsigned char kinds[64];
    long values[64];
    int n = dp_kinds(kinds);
    for (int i = 0; i < n; i += 1)
    {
        printf("kind %d: %d\n", i, kinds[i]);
    }
    n = dp_qualifiers(kinds);
    for (int i = 0; i < n; i += 1)
    {
        printf("qualifier %d: %d\n", i, kinds[i]);
    }
    n = dp_calls(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("call %d: %ld\n", i, values[i]);
    }
    return 0;
}
