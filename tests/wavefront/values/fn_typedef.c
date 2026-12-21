// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A function typedef names a function type (#5598): with `typedef int FtFn(int);`, `FtFn*` is `int (*)(int)`, so
// `*p` on it is a function designator that converts back to the pointer, and a parameter `FtFn f` is adjusted to that
// pointer. Covers `(*p)(x)`, adjusted parameters in prototypes, definitions and function pointer signatures, table
// elements, struct members, `(**p)(x)`, `FtFn**`, typedefs of typedefs, block-scope typedefs, a variadic function type,
// a struct-returning one, _Generic and sizeof.
#include <stdarg.h>

typedef int FtFn(int);
typedef void FtHandler(int);
typedef FtFn* FtPtr;
typedef long FtL3(long, long, long);
typedef double FtD(double);
typedef long FtVar(int, ...);
typedef struct FtPair
{
    long a;
    long b;
} FtPair;
typedef FtPair FtMake(long);
typedef int FtApply(FtFn f, int x);

static int ft_inc(int x)
{
    return x + 1;
}

static int ft_dec(int x)
{
    return x - 1;
}

static long ft_add3(long a, long b, long c)
{
    return a * 100 + b * 10 + c;
}

static double ft_half(double d)
{
    return d / 2;
}

static long ft_sum(int n, ...)
{
    va_list ap;
    long s = 0;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        s += va_arg(ap, long);
    }
    va_end(ap);
    return s;
}

static FtPair ft_make(long v)
{
    FtPair r = { v, v * 2 };
    return r;
}

static long ft_hits;

static void ft_on(int s)
{
    ft_hits += s;
}

struct FtTable
{
    FtFn* f;
    int k;
    FtHandler* h;
};

static FtFn* ft_tab[] = { ft_inc, ft_dec };
static FtHandler* ft_handlers[2] = { ft_on, ft_on };

static FtPtr ft_get(int i)
{
    return ft_tab[i];
}

static int ft_adjusted(FtFn f, int x);

static int ft_adjusted(FtFn f, int x)
{
    return (*f)(x) * 10 + f(x);
}

static int ft_both(FtFn* f, FtFn g, int x)
{
    return (*f)((*g)(x));
}

static int ft_apply(FtFn f, int x)
{
    return (*f)(x) + 1000;
}

static long ft_via3(FtL3* f)
{
    return (*f)(1, 2, 3);
}

static double ft_viad(FtD d)
{
    return (*d)(5.0);
}

static int ft_sum_tab(FtFn* const* t, int n)
{
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += (*t[i])(10);
    }
    return s;
}

int ft_checks(long* out)
{
    int n = 0;
    FtFn* p = ft_inc;
    FtFn** pp = &p;
    struct FtTable s = { ft_dec, 3, ft_on };
    FtPtr q = ft_dec;
    FtApply* ap = ft_apply;
    FtVar* var = ft_sum;
    FtMake* mk = ft_make;
    FtFn* r = (FtFn*)(void*)ft_dec;
    out[n++] = (*p)(1);
    out[n++] = p(2);
    out[n++] = (*ft_tab[0])(10);
    out[n++] = (*ft_tab[1])(10);
    out[n++] = (*s.f)(5);
    out[n++] = (**pp)(7);
    out[n++] = (***pp)(8);
    out[n++] = (**p)(9);
    out[n++] = (*q)(20);
    out[n++] = (*ft_get(0))(30);
    out[n++] = ft_adjusted(ft_inc, 4);
    out[n++] = ft_both(ft_inc, ft_dec, 40);
    out[n++] = (*ap)(ft_dec, 50);
    out[n++] = ft_via3(ft_add3);
    out[n++] = (long)(ft_viad(ft_half) * 10);
    out[n++] = ft_sum_tab(ft_tab, 2);
    out[n++] = (*var)(3, 1L, 20L, 300L);
    out[n++] = (*mk)(6).b;
    out[n++] = (*r)(100);
    (*ft_handlers[0])(2);
    (*s.h)(3);
    ft_handlers[1](4);
    out[n++] = ft_hits;
    out[n++] = (long)sizeof(FtFn*) + (long)sizeof(FtPtr) * 10 + (long)sizeof(s) * 100;
    out[n++] = _Generic(p, int (*)(int): 1, default: 0);
    out[n++] = _Generic(&ft_inc, FtFn*: 2, default: 0);
    out[n++] = _Generic(q, FtFn*: 3, default: 0);
    {
        typedef int FtLocal(int);
        FtLocal* g = ft_inc;
        FtLocal** gg = &g;
        out[n++] = (*g)(41) + (**gg)(1) * 1000;
    }
    return n;
}
