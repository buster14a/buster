// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C function-call conversions through function pointers (#5586): every indirect call converts arguments
// to the pointed-to function's parameter types, in variables, struct members, array elements, callback parameters,
// typedefs, dereferences and address-of expressions, including variadic, struct-returning and long double calls.
// call_conversion_main.c calls cc_report(); the values suite compares its output with clang's.

#include <stdarg.h>
#include <stdio.h>

typedef double (*CcDoubleFn)(float);
typedef long (*CcLongFn)(long, unsigned char, double);

struct CcOps
{
    float (*sub)(float, float);
    int (*mix)(char, short, float);
};

struct CcPair
{
    long a;
    double b;
};

static double cc_f(float a)
{
    return a;
}

static float cc_g(float a, float b)
{
    return a - b;
}

static int cc_h(char c, short s, float x)
{
    return c + s + (int)x;
}

static double cc_fd(double a, int b)
{
    return a + b;
}

static long cc_fl(long a, unsigned char b, double c)
{
    return a + b + (long)c;
}

static float cc_ff(float a)
{
    return a * 2.0f;
}

static long double cc_fld(long double a)
{
    return a + 1.0L;
}

static void cc_show(const char* s, double a, long b)
{
    printf("show %s %g %ld\n", s, a, b);
}

static struct CcPair cc_pair(long a, double b)
{
    struct CcPair out = { a, b };
    return out;
}

static long cc_many(long a, double b, int c, float d, long e, double f, int g, float h)
{
    return a + (long)b + c + (long)d + e + (long)f + g + (long)h;
}

static int cc_variadic(const char* fmt, ...)
{
    int a = 0;
    int b = 0;
    const char* p = fmt;
    while (*p)
    {
        if (*p == 'i')
        {
            a += 1;
        }
        else if (*p == 'd')
        {
            b += 1;
        }
        p += 1;
    }
    return a * 10 + b;
}

static void cc_callback(void (*cb)(float, float), float v)
{
    cb(v, 3.5f);
}

static void cc_show_cb(float a, float b)
{
    printf("cb %g %g\n", a, b);
}

static int cc_vsprintf(char* buf, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(char) * 64, fmt, ap);
    va_end(ap);
    return n;
}

static double cc_global_fp_target(double x)
{
    return x * 3.0;
}

static double (*cc_global_fp)(double) = cc_global_fp_target;

void cc_report(void)
{
    static double (*const table[2])(float) = { cc_f, cc_f };
    struct CcOps ops = { cc_g, cc_h };
    CcDoubleFn fp = cc_f;
    float (*gp)(float, float) = cc_g;
    double (*pd)(double, int) = cc_fd;
    CcLongFn pl = cc_fl;
    float (*pf)(float) = cc_ff;
    long double (*pld)(long double) = cc_fld;
    void (*ps)(const char*, double, long) = cc_show;
    int (*pv)(char*, const char*, ...) = cc_vsprintf;
    double (*arr[2])(float) = { cc_f, cc_f };
    struct CcPair (*pp)(long, double) = cc_pair;
    long (*pm)(long, double, int, float, long, double, int, float) = cc_many;
    int (*pvnd)(const char*, ...) = cc_variadic;
    char buf[64];
    volatile int i = 33;
    volatile double d = 2.75;
    volatile float f = 1.5f;
    volatile int neg = -2;

    printf("m1 %g %g %g %d\n", fp((float)1), gp(5.5f, 2.0f), ops.sub(1.5f, 0.25f), ops.mix(1, 2, 3.9f));
    printf("m2 %g %g %g %g %g\n", (*fp)(2.5f), (cc_f)(2.5f), (&cc_g)(9.0f, 1.0f),
           table[1](7.25f), arr[1](7.25f));
    cc_callback(cc_show_cb, 2.5f);
    printf("ic %g %g\n", cc_fd(i, d), pd(i, d));
    printf("ic %g %g\n", cc_fd(33, 11), pd(33, 11));
    printf("ic %ld %ld\n", cc_fl(neg, 300, i), pl(neg, 300, i));
    printf("ic %g %g %g\n", cc_ff(i), pf(i), pf(d));
    printf("ic %Lg %Lg\n", cc_fld(i), pld(i));
    cc_show("direct", f, neg);
    ps("indirect", f, neg);
    ps("indirect2", i, f);
    pv(buf, "%.0f", 5.0);
    printf("ic %s\n", buf);
    (*pv)(buf, "%d-%g", i, d);
    printf("ic %s\n", buf);
    printf("pv %d %d\n", pvnd("idi", 1, 2.5, 3), cc_variadic("idi", 1, 2.5, 3));
    struct CcPair pair = pp(11, 2.5);
    printf("pair %ld %g\n", pair.a, pair.b);
    printf("many %ld %ld\n", pm(1, 2.9, 3, 4.5f, 5, 6.25, 7, 8.75f),
           cc_many(1, 2.9, 3, 4.5f, 5, 6.25, 7, 8.75f));
    printf("cast %d %g\n", cc_global_fp == 0, cc_global_fp(4));
    cc_global_fp = cc_global_fp_target;
    printf("global %g\n", cc_global_fp(5));
}
