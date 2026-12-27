// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compile-time layout of C17 `_Atomic` types (#5570): every declaration form (`_Atomic T`, `T _Atomic`,
// `_Atomic(T)`) and type name has the same size and alignment as T, including typedefs, locals, struct members,
// arrays, pointers, function pointers and the `<stdatomic.h>` typedefs. The harness prints all computed sizes,
// offsets and values so the values suite compares them with clang's.

#include <stdatomic.h>

struct AlPair
{
    long a, b;
};

struct AlFields
{
    _Atomic long m;
    _Atomic short s;
    _Atomic(char *) p;
};

union AlUnion
{
    _Atomic short s;
    _Atomic long l;
};

enum AlEnum
{
    AL_E0,
    AL_E1
};

typedef _Atomic long AlLong1;
typedef _Atomic(long) AlLong2;
typedef _Atomic(char *) AlCharPtr;

static _Atomic char al_o1;
static _Atomic short al_o2;
static _Atomic int al_o3;
static _Atomic long al_o4;
static _Atomic double al_o5;
static long _Atomic al_o6;
static char *_Atomic al_o7;
static _Atomic(char) al_q1;
static _Atomic(short) al_q2;
static _Atomic(int) al_q3;
static _Atomic(long) al_q4;
static _Atomic(double) al_q5;
static _Atomic(char *) al_q6;
static _Atomic(struct AlPair) al_q7;
static AlLong1 al_t1;
static AlLong2 al_t2;
static _Atomic(union AlUnion) al_gu;
static _Atomic(enum AlEnum) al_ge;
static _Atomic(int) al_arr[4];
static _Atomic(int (*)(int)) al_gfn;

static _Atomic(long) al_init_long = 0x123456789abcL;
static char al_buf[8];
static _Atomic(char *) al_init_ptr = al_buf;
static struct AlFields al_init_fields = { 0x123456789abcL, 1, al_buf };
static _Atomic(int) al_init_arr[3] = { 4, 5, 6 };

unsigned al_sizes(void)
{
    _Atomic long l4;
    _Atomic(long) lq4;
    _Atomic(char *) lq6;
    unsigned h = 2166136261u;
#define AL_MIX(v) (h = h * 16777619u ^ (unsigned)(v))
    AL_MIX(sizeof al_o1);
    AL_MIX(sizeof al_o2);
    AL_MIX(sizeof al_o3);
    AL_MIX(sizeof al_o4);
    AL_MIX(sizeof al_o5);
    AL_MIX(sizeof al_o6);
    AL_MIX(sizeof al_o7);
    AL_MIX(sizeof al_q1);
    AL_MIX(sizeof al_q2);
    AL_MIX(sizeof al_q3);
    AL_MIX(sizeof al_q4);
    AL_MIX(sizeof al_q5);
    AL_MIX(sizeof al_q6);
    AL_MIX(sizeof al_q7);
    AL_MIX(sizeof al_t1);
    AL_MIX(sizeof al_t2);
    AL_MIX(sizeof al_gu);
    AL_MIX(sizeof al_ge);
    AL_MIX(sizeof al_arr);
    AL_MIX(sizeof al_gfn);
    AL_MIX(sizeof l4);
    AL_MIX(sizeof lq4);
    AL_MIX(sizeof lq6);
    AL_MIX(sizeof(_Atomic char));
    AL_MIX(sizeof(_Atomic short));
    AL_MIX(sizeof(_Atomic int));
    AL_MIX(sizeof(_Atomic long));
    AL_MIX(sizeof(_Atomic double));
    AL_MIX(sizeof(char *_Atomic));
    AL_MIX(sizeof(_Atomic(char)));
    AL_MIX(sizeof(_Atomic(short)));
    AL_MIX(sizeof(_Atomic(int)));
    AL_MIX(sizeof(_Atomic(long)));
    AL_MIX(sizeof(_Atomic(double)));
    AL_MIX(sizeof(_Atomic(char *)));
    AL_MIX(sizeof(_Atomic(struct AlPair)));
    AL_MIX(_Alignof(_Atomic long));
    AL_MIX(_Alignof(_Atomic(char *)));
    AL_MIX(_Alignof(_Atomic(struct AlPair)));
    AL_MIX(_Alignof(_Atomic(long)));
    AL_MIX(sizeof(struct AlFields));
    AL_MIX(_Alignof(struct AlFields));
    AL_MIX(sizeof(atomic_long));
    AL_MIX(sizeof(atomic_size_t));
    AL_MIX(sizeof(atomic_uintptr_t));
    AL_MIX(sizeof(atomic_bool));
    AL_MIX(sizeof(atomic_char));
    AL_MIX(sizeof(atomic_llong));
    AL_MIX(sizeof(atomic_char *));
    AL_MIX(_Alignof(atomic_long));
#undef AL_MIX
    return h;
}

int al_globals(void)
{
    return (int)(sizeof(struct AlFields) == 24u && sizeof al_q7 == 16u && sizeof al_init_long == 8u &&
                 al_init_long == 0x123456789abcL && al_init_ptr == al_buf && al_init_fields.m == 0x123456789abcL &&
                 al_init_fields.s == 1 && al_init_fields.p == al_buf && al_init_arr[0] == 4 && al_init_arr[2] == 6 &&
                 al_gu.l == 0 && al_ge == AL_E0 && (al_o7 == 0));
}

static int al_twice(int x)
{
    return x * 2;
}

int al_params(_Atomic long x, _Atomic(int) *p, int *_Atomic q, AlLong1 t)
{
    return (int)(x + *p + *q + t);
}

__attribute__((noinline)) long al_twice_long(long x)
{
    return x * 2;
}

__attribute__((noinline)) double al_half(double x)
{
    return x / 2;
}

// _Atomic(TYPE) with a type name that has parentheses, brackets or a __typeof__, in a function (#6317).
long al_named_types(long x)
{
    static int rows[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    _Atomic(long (*)(long)) f = al_twice_long;
    _Atomic(double (*)(double)) g = al_half;
    _Atomic(int (*)[3]) row = rows;
    _Atomic(__typeof__(x)) same = x;
    int (*const at)[3] = row;
    return f(x) + (long)(g(3) * 10) + at[1][2] + same / 3 + (long)sizeof same;
}

unsigned al_locals(void)
{
    _Atomic short s = 3;
    _Atomic(int) i = 4, j = 5;
    _Atomic(int) *p = &i;
    int x = 6;
    int *_Atomic q = &x;
    _Atomic(int) arr[2] = { 7, 8 };
    AlCharPtr cp = al_buf;
    AlLong2 t = 9;
    _Atomic long direct = 10;
    static _Atomic(long) sl = 0x123456789abcL;
    _Atomic(int (*)(int)) fpp = al_twice;
    unsigned h = 2166136261u;
#define AL_MIX(v) (h = h * 16777619u ^ (unsigned)(v))
    AL_MIX(s);
    AL_MIX(*p);
    AL_MIX(*q);
    AL_MIX(arr[1]);
    AL_MIX(cp == al_buf);
    AL_MIX(t);
    AL_MIX(direct);
    AL_MIX(sl == 0x123456789abcL);
    AL_MIX(fpp(9));
    AL_MIX(al_params(11, p, q, t));
    AL_MIX(sizeof(_Atomic(int)));
    AL_MIX(sizeof arr);
    for (_Atomic(int) k = 0; k < 3; k += 1)
    {
        AL_MIX(k);
    }
#undef AL_MIX
    return h;
}
