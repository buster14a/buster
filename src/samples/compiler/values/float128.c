// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// IEEE binary128 (__float128) values (#5600): storage, `q`/`Q` literals, arithmetic, negation, comparisons with NaN,
// truth in conditions, conversions to and from every integer width, __int128, float, double and long double,
// compound assignment, ++/--, conditionals, file-scope, static and local initializers (scalars, arrays, struct
// members, constant expressions folded in binary128), _Generic, pointers and arrays, calls with binary128 arguments
// and results in XMM registers and on the stack, struct { __float128 } by value, and variadic arguments read with
// va_arg. float128_main.c prints every value's bits; the values suite compares them with clang -O0.

#include <stdarg.h>

#ifndef __SIZEOF_FLOAT128__
#error __SIZEOF_FLOAT128__ is not defined
#endif

typedef __float128 Q;
typedef __int128 F128S128;
typedef unsigned __int128 F128U128;

struct F128Pair
{
    int tag;
    Q value;
    double d;
};

struct F128One
{
    Q v;
};

Q f128_g_int = 6;
Q f128_g_neg = -2;
Q f128_g_double = 1.5;
Q f128_g_tenth = 0.1q;
Q f128_g_third = 1.0q / 3;
Q f128_g_big = 1e4000Q;
Q f128_g_tiny = 0x1p-16480q;
Q f128_g_hex = 0x1.123456789abcdef0123456789abcp+1q;
Q f128_g_fold = (2.5q * 4 - 1) / 7 + (long double)1 / 3;
Q f128_g_arr[4] = { 1, 2.5, 0.1q, -3 };
struct F128Pair f128_g_pair = { 7, 0.3q, 2.25 };
double f128_g_to_double = 0.1q;
float f128_g_to_float = 1.0q / 3;
long double f128_g_to_ld = 1.0q / 3;
int f128_g_to_int = 7.9q;
int f128_g_cmp = 0.1q < 0.2q;

Q f128_add(Q a, Q b) { return a + b; }
Q f128_sub(Q a, Q b) { return a - b; }
Q f128_mul(Q a, Q b) { return a * b; }
Q f128_div(Q a, Q b) { return a / b; }
Q f128_neg(Q a) { return -a; }
Q f128_pos(Q a) { return +a; }
int f128_eq(Q a, Q b) { return a == b; }
int f128_ne(Q a, Q b) { return a != b; }
int f128_lt(Q a, Q b) { return a < b; }
int f128_le(Q a, Q b) { return a <= b; }
int f128_gt(Q a, Q b) { return a > b; }
int f128_ge(Q a, Q b) { return a >= b; }
int f128_not(Q a) { return !a; }
int f128_and(Q a, Q b) { return a && b; }
int f128_or(Q a, Q b) { return a || b; }
int f128_if(Q a)
{
    int r = 0;
    if (a)
    {
        r = 1;
    }
    for (int k = 0; k < 8 && a > 4; k++)
    {
        a /= 2;
        r += 10;
    }
    return r;
}
_Bool f128_to_bool(Q a) { return a; }
Q f128_cond(int c, Q a, double b) { return c ? a : b; }

Q f128_from_s8(signed char x) { return x; }
Q f128_from_u8(unsigned char x) { return x; }
Q f128_from_s16(short x) { return x; }
Q f128_from_u16(unsigned short x) { return x; }
Q f128_from_s32(int x) { return x; }
Q f128_from_u32(unsigned int x) { return x; }
Q f128_from_s64(long long x) { return x; }
Q f128_from_u64(unsigned long long x) { return x; }
Q f128_from_s128(F128S128 x) { return x; }
Q f128_from_u128(F128U128 x) { return x; }
Q f128_from_f(float x) { return x; }
Q f128_from_d(double x) { return x; }
Q f128_from_ld(long double x) { return x; }
Q f128_from_bool(_Bool x) { return x; }

signed char f128_to_s8(Q x) { return x; }
unsigned char f128_to_u8(Q x) { return x; }
short f128_to_s16(Q x) { return x; }
unsigned short f128_to_u16(Q x) { return x; }
int f128_to_s32(Q x) { return x; }
unsigned int f128_to_u32(Q x) { return x; }
long long f128_to_s64(Q x) { return x; }
unsigned long long f128_to_u64(Q x) { return x; }
F128S128 f128_to_s128(Q x) { return x; }
F128U128 f128_to_u128(Q x) { return x; }
float f128_to_f(Q x) { return x; }
double f128_to_d(Q x) { return x; }
long double f128_to_ld(Q x) { return x; }

Q f128_mix_ld(Q a, long double b) { return a + b; }
Q f128_mix_int(Q a, int b) { return b - a * b; }
Q f128_mix_double(double a, Q b) { return a / b; }
int f128_mix_cmp(Q a, double b) { return (a < b) + 2 * (b < a) + 4 * (a == b); }

Q f128_compound(Q a, int n)
{
    Q r = a;
    r += 1;
    r -= 0.25;
    r *= n;
    r /= 3;
    double d = 2;
    d += r;
    int i = 5;
    i *= r;
    return r + d + i;
}

Q f128_incdec(Q a)
{
    Q b = a++;
    Q c = ++a;
    Q d = a--;
    --a;
    return a + b * 10 + c * 100 + d * 1000;
}

Q f128_locals(int k)
{
    struct F128Pair s = { 1, 6, 2 };
    Q arr[3] = { 1, 2.5q, k };
    static Q st = 4.25q;
    struct F128Pair t = { .value = 9 };
    Q x = 3;
    Q y = x;
    st += 1;
    return s.value + arr[0] + arr[1] + arr[2] + st + t.value + y;
}

Q f128_globals(int i)
{
    Q r = 0;
    switch (i)
    {
        case 0: r = f128_g_int; break;
        case 1: r = f128_g_neg; break;
        case 2: r = f128_g_double; break;
        case 3: r = f128_g_tenth; break;
        case 4: r = f128_g_third; break;
        case 5: r = f128_g_big; break;
        case 6: r = f128_g_tiny; break;
        case 7: r = f128_g_hex; break;
        case 8: r = f128_g_fold; break;
        case 9: r = f128_g_arr[0] + f128_g_arr[1] + f128_g_arr[2] + f128_g_arr[3]; break;
        case 10: r = f128_g_pair.value + f128_g_pair.tag + f128_g_pair.d; break;
        case 11: r = f128_g_to_double + f128_g_to_float + f128_g_to_ld + f128_g_to_int + f128_g_cmp; break;
        default: r = 0.7q; break;
    }
    return r;
}

int f128_sizeof_macro(void) { return __SIZEOF_FLOAT128__; }

int f128_generic(Q a, long double b)
{
    return _Generic(a, Q: 1, long double: 2, default: 3) + 10 * _Generic(a + b, Q: 1, long double: 2, default: 3) +
           100 * _Generic(a + 1.0, Q: 1, default: 3) + 1000 * _Generic(b + 1.0, long double: 2, default: 3) +
           10000 * (int)sizeof(a) + 100000 * (int)_Alignof(Q);
}

Q f128_ptr(Q* p, int n)
{
    Q s = 0;
    for (int i = 0; i < n; i++)
    {
        s += p[i] * (i + 1);
        p[i] = -p[i];
    }
    Q* q = p + 1;
    *q += 0.5q;
    return s + *q;
}

Q f128_many(Q a0, Q a1, Q a2, Q a3, Q a4, Q a5, Q a6, Q a7, Q a8, Q a9)
{
    return a0 - a1 + a2 - a3 + a4 - a5 + a6 - a7 + a8 - a9 * 3;
}

Q f128_mixed_args(int a, Q b, double c, Q d, long e, float f, Q g)
{
    return b * a + d * c + e + f + g;
}

double f128_stack_mix(double d0, double d1, double d2, double d3, double d4, double d5, double d6, Q q7, Q q8, double d9)
{
    return d0 + d1 + d2 + d3 + d4 + d5 + d6 + (double)(q7 * 3) + (double)q8 + d9;
}

Q f128_sum_va(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    Q s = 0;
    for (int i = 0; i < n; i++)
    {
        if ((i % 3) == 1)
        {
            s += va_arg(ap, double);
        }
        else if ((i % 3) == 2)
        {
            s += va_arg(ap, int);
        }
        else
        {
            s += va_arg(ap, Q);
        }
    }
    va_end(ap);
    return s;
}

struct F128One f128_one(struct F128One s)
{
    s.v = -s.v * 2;
    return s;
}

struct F128Pair f128_pair(struct F128Pair p)
{
    p.value += p.tag;
    p.tag += 1;
    return p;
}

// Defined by the clang-compiled harness: calls across compilers in both directions.
Q f128_h_mixed(int a, Q b, double c, Q d, long e, float f, Q g);
Q f128_h_many(Q a0, Q a1, Q a2, Q a3, Q a4, Q a5, Q a6, Q a7, Q a8, Q a9);
Q f128_h_sum_va(int n, ...);
struct F128One f128_h_one(struct F128One s);

Q f128_callers_ext(int k)
{
    Q r = f128_h_mixed(3, 1.5q, 2.5, 0.125q, 7, 0.5f, k);
    r += f128_h_many(1, 2, 3, 4, 5, 6, 7, 8, 9, 0.1q);
    r += f128_h_sum_va(7, (Q)1, 2.0, 3, 0.1q, 5.0, 6, (Q)k);
    r += f128_h_sum_va(13, 1.0q, 1.0, 1, 2.0q, 2.0, 2, 3.0q, 3.0, 3, 4.0q, 4.0, 4, 5.0q);
    struct F128One s = { 6 };
    r += f128_h_one(s).v;
    return r;
}

Q f128_callers(int k)
{
    Q r = f128_mixed_args(3, 1.5q, 2.5, 0.125q, 7, 0.5f, k);
    r += f128_many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    r += f128_sum_va(7, (Q)1, 2.0, 3, 0.1q, 5.0, 6, (Q)k);
    r += f128_sum_va(13, 1.0q, 1.0, 1, 2.0q, 2.0, 2, 3.0q, 3.0, 3, 4.0q, 4.0, 4, 5.0q);
    struct F128One s = { 6 };
    r += f128_one(s).v;
    struct F128Pair p = { 2, 0.5q, 1 };
    r += f128_pair(p).value;
    r += f128_stack_mix(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    Q (*fp)(Q, Q) = f128_div;
    r += fp(r, 7);
    return r;
}

static Q f128_rel_step(int* cnt, Q v)
{
    *cnt += 1;
    return v;
}

int f128_rel(Q a, Q b)
{
    return __builtin_isgreater(a, b) | (__builtin_isgreaterequal(a, b) << 1) | (__builtin_isless(a, b) << 2) |
           (__builtin_islessequal(a, b) << 3) | (__builtin_islessgreater(a, b) << 4) | (__builtin_isunordered(a, b) << 5);
}

int f128_rel_mix(Q a, double d, long double ld, int i, F128S128 s128, int* ca, int* cb)
{
    int r = 0;
    r |= __builtin_isgreater(f128_rel_step(ca, a), d);
    r |= __builtin_isless(d, f128_rel_step(cb, a)) << 1;
    r |= __builtin_islessgreater(f128_rel_step(ca, a), ld) << 2;
    r |= __builtin_isgreaterequal(f128_rel_step(ca, a), i) << 3;
    r |= __builtin_islessequal(s128, f128_rel_step(cb, a)) << 4;
    r |= __builtin_isunordered(f128_rel_step(ca, a), f128_rel_step(cb, a)) << 5;
    return r;
}
