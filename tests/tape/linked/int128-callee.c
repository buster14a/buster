// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: 128-bit parameters in register pairs and on the stack (the registers left then staying for the arguments after
// one), results in rax:rdx, va_arg, calls through a pointer, and the operations libgcc's helpers make: division,
// remainder and the conversions with the floating types, around values held in registers; shifts by counts known at
// run time, ++ and -- through pointers, conditionals with 128-bit arms.

#include "int128.h"

static int fold(u128 v)
{
    return (int)(unsigned)(v ^ (v >> 29) ^ (v >> 64) ^ (v >> 101));
}

i128 pair(i128 a, long b, u128 c)
{
    return a * 3 + b - (i128)c;
}

u128 late(long a, long b, long c, long d, long e, u128 x, long f)
{
    return x * 5 + (u128)(a + 2 * b + 3 * c + 4 * d + 5 * e) + (u128)f * 1000;
}

u128 spilled(long a, long b, long c, long d, u128 x, u128 y, i128 z, long e)
{
    return x - y + (u128)z + (u128)(a + b + c + d) * (u128)e;
}

u128 odd(long a, long b, long c, long d, long e, long f, long g, u128 x, long h)
{
    return x * (u128)(a + b + c + d + e + f) - (u128)g + (u128)h * 3;
}

u128 sum(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    u128 r = 0;
    for (int i = 0; i < n; i++)
    {
        r = r * 3 + __builtin_va_arg(ap, u128);
        r += __builtin_va_arg(ap, int);
    }
    __builtin_va_end(ap);
    return r;
}

u128 apply(Late f, u128 x)
{
    return f(1, 2, 3, 4, 5, x, 6);
}

struct S
{
    int tag;
    i128 x;
    u128 y;
};

static u128 table[3] = { 1, (u128)1 << 100, ~(u128)0 };

int operate(int n)
{
    // Division, remainder and shifts.
    i128 a = (i128)((u128)(n + 3) << 70) | 0x123456789;
    u128 b = ~(u128)0 / (u128)(n * n + 3);
    i128 q = a / -(i128)(n | 1);
    i128 m = a % (i128)(n + 7);
    u128 uq = b / ((u128)n + 11);
    u128 um = b % ((u128)n << 66 | 5);
    int s = (n * 13) & 127;
    u128 l = b << s;
    u128 r = b >> s;
    i128 sr = -a >> (s & 63 | 64);
    i128 sl = (i128)((u128)a << (unsigned char)(s & 31));
    int result = fold((u128)q) ^ fold((u128)m) ^ fold(uq) ^ fold(um) ^ fold(l) ^ fold(r) ^ fold((u128)sr) ^ fold((u128)sl);
    // Objects reached through pointers and members, and conditionals.
    struct S st = { n, (i128)((u128)-(i128)n << 80), (u128)n * 77 };
    struct S* p = &st;
    u128* t = &table[(unsigned)n % 3u];
    u128 old = (*t)++;
    i128 before = p->x--;
    ++p->y;
    --*t;
    *t *= 3;
    p->x /= 7;
    p->y %= (u128)n * 2 + 7;
    *t >>= n & 15;
    p->x = (i128)((u128)p->x << ((n & 7) + 60));
    i128 c1 = n > 3 ? p->x : (i128)old;
    u128 c2 = n & 1 ? p->y : before;
    i128 c3 = n > 5 ? -(i128)n : (i128)*t;
    result ^= fold(old) ^ fold((u128)before) ^ fold(*t) ^ fold((u128)c1) ^ fold(c2) ^ fold((u128)c3);
    // The floating types, with values live in registers across the helpers' calls.
    u128 ua = ((u128)0x0123456789abcdefULL << 64) | (unsigned long long)(n + 11) * 0x9e3779b97f4a7c15ULL;
    i128 ib = -(i128)(n + 5) * ((i128)1000000007LL << 40);
    double d = (double)ua + (double)ib * n;
    float f = (float)ua - (float)ib;
    long double ld = (long double)ib * 3 + (long double)ua;
    long held = n * 3L;
    double other = n * 0.5;
    u128 w = (u128)(d * 1e-20) + (u128)(f * 1e-30f) + (u128)(i128)(-ld * 1e-10L);
    i128 back = (i128)(d / -3) - (i128)(ld * 7e-5L) + (i128)(-f * 1e-31f) + (i128)(held * other);
    long live = held * 7 + (long)(ua / (u128)(n | 1)) + held * (long)(ib % 1000);
    double kept = other * 2.0 + (double)ib + other * (double)(ua >> 3);
    return result ^ fold(w) ^ fold((u128)back) ^ (int)(float)(w >> 100) ^ (int)(d * 1e-33) ^ (int)live ^ (int)(kept * 1e-30);
}
