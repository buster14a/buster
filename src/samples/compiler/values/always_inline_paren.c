// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Parenthesised, dereferenced and address-of calls of always_inline functions: (f)(x), (*f)(x), (&f)(x) and
// nested combinations (#6151). The C17 inline definitions have no external copy, so the program links only when
// every wrapped call is expanded by both buster-cc and buster-opt. always_inline_paren_main.c prints the values.
#include <stdarg.h>

#define AI inline __attribute__((always_inline))

typedef struct { int a, b; } Pair;
typedef struct { long a[4]; } Big;
typedef int V4 __attribute__((vector_size(16)));

extern int aip_log;
extern int aip_arr[6];
extern Pair aip_pair;
int aip_mul3(int x);
int aip_mul5(int x);
void aip_note(int x);
void aip_must_not_link(void);

AI int aip_add1(int x) { return x + 1; }
AI int aip_zero(void) { aip_note(3); return 19; }
AI void aip_void(int x) { if (x == 5) return; aip_note(x * 7); }
AI long aip_sum8(int a, int b, int c, int d, int e, int f, int g, int h)
{
    return (long)a + 2L * b + 3L * c + 4L * d + 5L * e + 6L * f + 7L * g + 8L * h;
}
AI signed char aip_narrow(signed char a, unsigned short b, _Bool c)
{
    return (signed char)(a + (int)b + (c ? 1 : -1));
}
AI double aip_fp(float a, double b, int c) { return (double)a * 1.5 + b - c * 0.25; }
AI Pair aip_mk_pair(int x) { if (x > 2) return (Pair){ x, x * 3 }; return (Pair){ -x, 9 }; }
AI Big aip_mk_big(int x) { if (x > 1) return (Big){ { x, x + 1, x + 2, x + 3 } }; return (Big){ { -1, -2, -3, -4 } }; }
AI V4 aip_mk_v4(int x) { return (V4){ x, x + 1, x + 2, x + 3 }; }
AI int* aip_ptr_at(int i) { return &aip_arr[i]; }
AI Pair* aip_pair_ptr(void) { return &aip_pair; }
AI int (*aip_pick_fn(int k))(int) { return (k & 1) ? aip_mul3 : aip_mul5; }
AI _Noreturn void aip_die(void) { __builtin_trap(); }

AI int aip_loop(int n)
{
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        if (i == 3) continue;
        if (i > 7) break;
        s += i * 2 + 1;
    }
    return s;
}

AI void aip_read_va(va_list ap, int* out)
{
    *out = va_arg(ap, int) * 10 + va_arg(ap, int);
}

AI int aip_inner(int x)
{
    return (aip_add1)(x) + (*aip_add1)(x) + (&aip_add1)(x);
}

AI int aip_outer(int x)
{
    return (*&aip_inner)(x) + (&*aip_inner)(x) + (((aip_inner)))(x);
}

// Macro suppression: aip_macro(x) expands the macro, while (aip_macro)(x), (*aip_macro)(x), (&aip_macro)(x) call the function.
AI int aip_macro(int x) { return x * 11 + 2; }
#define aip_macro(x) ((x) + 1000)

// static always_inline cases: wrapped-only, address-taken, and refused by -O0 expansion (static local).
static AI int aip_static_only(int x) { return x * 4 + 5; }
static AI int aip_static_addr(int x) { return x * 6 + 1; }
static AI int aip_static_refused(int x)
{
    static int acc = 10;
    acc += x;
    return acc;
}
static AI int aip_apply(int (*fp)(int), int x) { return fp(x) + (*fp)(x); }
static int (*aip_hof(int (*fp)(int)))(int) { return fp; }
static int (*const aip_tab[3])(int) = { &aip_static_addr, aip_static_addr, *aip_static_addr };

static int aip_local_target(int x) { return x + 500; }

int aip_shadow_and_control(int x)
{
    int (*aip_add1)(int) = aip_local_target;
    int r = (aip_add1)(x) + (*aip_add1)(x) + (*(&aip_add1))(x);
    int (*fp)(int) = (aip_static_addr);
    if ((fp))
    {
        (r += 100);
    }
    return r + aip_hof((aip_static_addr))(x) + aip_hof(((&aip_static_addr)))(x);
}

static void aip_clean(int* p) { aip_note(*p * 13); }

int aip_cleanup_and_vla(int x)
{
    __attribute__((cleanup(aip_clean))) int guard = x + 2;
    int n = x < 0 ? 1 : x + 1;
    int vla[(&aip_add1)(n)];
    for (int i = 0; i < (aip_add1)(n); i += 1)
    {
        vla[i] = i * 3 + 1;
    }
    return (aip_add1)(guard) + (*aip_loop)(n + 2) + (&aip_add1)(vla[(*aip_add1)(n) - 1]);
}

// Forces B1 -> -O0 fallback in buster-opt so wrapped calls are exercised on both paths.
int aip_va_caller(int n, ...)
{
    int a = 0;
    int b = 0;
    int c = 0;
    va_list ap;
    va_start(ap, n);
    (aip_read_va)(ap, &a);
    va_end(ap);
    va_start(ap, n);
    (*aip_read_va)(ap, &b);
    va_end(ap);
    va_start(ap, n);
    (&aip_read_va)(ap, &c);
    va_end(ap);
    return a * 100 + b * 10 + c;
}

int aip_dead_and_noreturn(int c, int x)
{
    if (0)
    {
        (aip_add1)(x);
        (*aip_add1)(x);
        (&aip_add1)(x);
        aip_must_not_link();
    }
    if (c == 999)
    {
        (aip_die)();
        aip_must_not_link();
    }
    if (c == 998)
    {
        (*aip_die)();
        aip_must_not_link();
    }
    if (c == 997)
    {
        (&aip_die)();
        aip_must_not_link();
    }
    return (0 && (&aip_add1)(x)) ? 1 : (1 || (*aip_add1)(x)) ? x + 2 : 3;
}

int aip_exprs(int x)
{
    int a = x + 1;
    int b = x + 2;
    int c = x + 3;
    int d = x + 4;
    int e = x + 5;
    int f = x + 6;
    int g = x + 7;
    int s1 = a + (b + (c + (d + (e + (f + (g + (aip_add1)(x)))))));
    int s2 = a * (*aip_add1)(b) + c * (&aip_add1)(d) + e * ((**(&((*&((aip_add1)))))))(f);
    int s3 = (*aip_add1)((&aip_add1)(((__extension__ aip_add1))(x)));
    int s4 = *(aip_ptr_at)(2) + *(*aip_ptr_at)(3) + *(&aip_ptr_at)(4) + (*((aip_ptr_at)(1))) + (aip_ptr_at)(0)[5];
    int s5 = (aip_pair_ptr)()->a + (*aip_pair_ptr)()->b + (&aip_pair_ptr)()->a + (aip_mk_pair)(x).b + (*aip_mk_pair)(x + 3).a;
    int s6 = (aip_pick_fn)(x)(10) + ((aip_pick_fn)(x + 1))(10) + (*aip_pick_fn)(x)(7) + (&aip_pick_fn)(x + 1)(7);
    int s7 = aip_macro(x) + (aip_macro)(x) + (*aip_macro)(x) + (&aip_macro)(x);
    int s8 = ({ int t = (*aip_add1)(x); (&aip_loop)(t); });
    int s9 = (x > 2 ? (aip_add1)(x) : (*aip_add1)(x + 10)) + (x <= 2 ? (&aip_add1)(x) : (**aip_add1)(x + 20));
    int s10 = (int)sizeof((aip_sum8)(1, 2, 3, 4, 5, 6, 7, 8)) + (int)sizeof((*aip_sum8)(1, 2, 3, 4, 5, 6, 7, 8)) +
              (int)sizeof((&aip_sum8)(1, 2, 3, 4, 5, 6, 7, 8)) +
              _Generic((&aip_fp)(1.0f, 2.0, 3), double: 17, default: 0);
    return s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10;
}

int aip_types_and_static(int x)
{
    (void)(aip_void)(x);
    (*aip_void)(x + 1), (&aip_void)(5);
    int z = (aip_zero)() + (*aip_zero)() + (&aip_zero)();
    long l = (aip_sum8)(1, 2, 3, 4, 5, 6, 7, x) + (*aip_sum8)(x, 2, 3, 4, 5, 6, 7, 8) + (&aip_sum8)(1, x, 3, 4, 5, 6, 7, 8);
    int nar = (aip_narrow)((signed char)(x - 10), (unsigned short)(x * 300), x & 1) +
              (*aip_narrow)((signed char)(x + 120), (unsigned short)x, !(x & 1)) +
              (&aip_narrow)((signed char)(-x), (unsigned short)(x + 5), 1);
    double fp = (aip_fp)(1.5f, 2.25, x) + (*aip_fp)(2.5f, 3.5, x) + (&aip_fp)(0.5f, 1.0, x);
    Big bg1 = (aip_mk_big)(x);
    Big bg2 = (*aip_mk_big)(x + 2);
    Big bg3 = (&aip_mk_big)(x - 1);
    V4 v1 = (aip_mk_v4)(x);
    V4 v2 = (*aip_mk_v4)(x + 1);
    V4 v3 = (&aip_mk_v4)(x + 2);
    int st1 = (aip_static_only)(x) + (*aip_static_only)(x) + (&aip_static_only)(x);
    int st2 = (aip_static_addr)(x) + (*aip_static_addr)(x) + (&aip_static_addr)(x) +
              aip_hof((aip_static_addr))(x) + aip_hof(&aip_static_addr)(x) +
              aip_tab[0](x) + aip_tab[1](x) + aip_tab[2](x);
    int st3 = (aip_static_refused)(x) + (*aip_static_refused)(x) + (&aip_static_refused)(x);
    int st4 = (aip_apply)(&aip_static_addr, x) + (*aip_apply)(aip_static_addr, x) + (&aip_apply)(*aip_static_addr, x);
    int nest = (aip_outer)(x) + (*aip_outer)(x) + (&aip_outer)(x);
    return z + (int)l + nar + (int)(fp * 4.0) + (int)(bg1.a[3] + bg2.a[0] + bg3.a[2]) +
           v1[2] + v2[3] + v3[0] + st1 + st2 + st3 + st4 + nest;
}
