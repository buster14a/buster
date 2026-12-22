// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// va_end evaluates its argument and __builtin_expect its second one, once each, and the second argument leaves the
// first one's value alone (#5862). Only defined orders are used: no pair of arguments touches the same object.
#include <stdarg.h>

typedef long ba_long;

struct ba_holder
{
    int before;
    va_list ap;
};

struct ba_bits
{
    unsigned low : 3;
    int high : 7;
};

int ba_calls;

int ba_next(int x)
{
    ba_calls += 1;
    return x * 3;
}

va_list* ba_same(va_list* p)
{
    ba_calls += 1;
    return p;
}

// The issue's program.
int ba_va_end_postinc(int n, ...)
{
    va_list one, *p = &one;
    va_start(one, n);
    int a = va_arg(one, int);
    va_end(*p++);
    return a + 10 * (int)(p - &one);
}

int ba_va_end_index(int n, ...)
{
    va_list ap[2];
    int i = 0;
    va_start(ap[0], n);
    va_start(ap[1], n);
    int a = va_arg(ap[1], int);
    va_end(ap[i++]);
    va_end(ap[i++]);
    return a + 10 * i;
}

int ba_va_end_call(int n, ...)
{
    va_list ap;
    ba_calls = 0;
    va_start(ap, n);
    int a = va_arg(ap, int);
    va_end(*ba_same(&ap));
    va_start(ap, n);
    va_end(*(ba_same)(&ap));
    return a + 10 * ba_calls;
}

int ba_va_end_comma(int n, ...)
{
    va_list ap;
    int k = 1;
    va_start(ap, n);
    int a = va_arg(ap, int);
    (k += 4, va_end(*(k <<= 1, &ap)), k -= 3);
    return a + 10 * k;
}

int ba_va_end_plain(int n, ...)
{
    struct ba_holder h;
    struct ba_holder* p = &h;
    h.before = 7;
    va_start(p->ap, n);
    int a = va_arg(p->ap, int);
    va_end(p->ap);
    return a + h.before;
}

int ba_expect_postinc(int z)
{
    int n = 0;
    long r = __builtin_expect(z > 3, n++);
    return (int)r + 10 * n;
}

int ba_expect_condition(int z)
{
    int n = 5;
    int r = 1;
    if (__builtin_expect(z > 3, --n))
    {
        r = 2;
    }
    while (__builtin_expect(z-- > 0, n += 2))
    {
        r += 1;
    }
    return r * 100 + n;
}

int ba_expect_call(int a, int b)
{
    ba_calls = 0;
    long r = __builtin_expect(a * b + 1, ba_next(b));
    int (*f)(int) = ba_next;
    r += __builtin_expect(a - b, (*f)(a));
    return (int)r * 10 + ba_calls;
}

// The value is live beside other temporaries, up to the depth where the value stack uses rdx, rcx and rax.
int ba_expect_deep(int a, int b)
{
    int n = 0;
    int r = a + (b * (a - (b + (a * (b - (a + (int)__builtin_expect(a * b, n = a / b)))))));
    return r * 10 + n;
}

int ba_expect_nested(int a, int b)
{
    int n = 0;
    int m = 0;
    long r = __builtin_expect(__builtin_expect(a + b, n++) - b, __builtin_expect(m += a, 1));
    return (int)r * 100 + n * 10 + m;
}

// The first argument is never a constant here: clang and gcc fold such a call and drop the second one's effect.
int ba_expect_lvalues(int* p, struct ba_bits* s, signed char* c)
{
    int n = 0;
    long r = __builtin_expect(p[1], n++);
    r = r * 10 + __builtin_expect(s->high, n++);
    r = r * 10 + __builtin_expect(c[n], ba_next(n));
    return (int)r * 10 + n;
}

long ba_expect_wide(long a, long b)
{
    int n = 0;
    long r = __builtin_expect(a * b, ({ n += 3; n; }));
    return r + n;
}

// More than 64 tokens before the only side effect.
int ba_expect_long(int z)
{
    int n = 0;
    long r = __builtin_expect(z, 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9 + 10 + 11 + 12 + 13 + 14 + 15 + 16 + 17 + 18 + 19 + 20 +
                                     21 + 22 + 23 + 24 + 25 + 26 + 27 + 28 + 29 + 30 + 31 + 32 + 33 + n++);
    return (int)r * 10 + n;
}

int ba_expect_unevaluated(int z)
{
    int n = 0;
    int size = (int)sizeof(__builtin_expect(z, n++));
    long r = __builtin_expect(z, sizeof(n++) == 4);
    return (int)r * 100 + (size > 0) * 10 + n;
}

int ba_expect_plain(int z, int w)
{
    return (int)__builtin_expect(z, (long)(w)) + (int)__builtin_expect(w, (ba_long)(z)) * 10;
}

// Volatile reads (#5872's review). The harness keeps each object on an inaccessible page and counts the faults.
typedef volatile int ba_vint;

struct ba_vmember
{
    volatile int v;
    volatile int bits : 5;
};

extern volatile int ba_vol_int;
extern ba_vint ba_vol_typedef;
extern volatile long double ba_vol_ld;
extern struct ba_vmember ba_vol_member;
extern va_list* volatile ba_vol_list;

int ba_vol_name(int z)
{
    return (int)__builtin_expect(z, ba_vol_int);
}

int ba_vol_name_sum(int z)
{
    return (int)__builtin_expect(z + 1, 1 + ba_vol_typedef);
}

int ba_vol_long_double(int z)
{
    return (int)__builtin_expect(z, ba_vol_ld);
}

int ba_vol_dot(int z)
{
    return (int)__builtin_expect(z, ba_vol_member.v);
}

int ba_vol_bits(int z, struct ba_vmember* p)
{
    return (int)__builtin_expect(z, p->bits);
}

int ba_vol_deref(int z, volatile int* p)
{
    return (int)__builtin_expect(z, *p);
}

int ba_vol_subscript(int z, volatile signed char* p)
{
    return (int)__builtin_expect(z * 2, p[1]);
}

int ba_vol_va_end(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int a = va_arg(ap, int);
    va_end(*ba_vol_list);
    va_end(ap);
    return a;
}

int ba_vol_unread(int z)
{
    return (int)__builtin_expect(z, sizeof(ba_vol_int)) + (int)__builtin_expect(z, &ba_vol_int != 0);
}
