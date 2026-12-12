// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: records of long doubles alone (16 bytes), which the System V convention returns on the x87 stack and passes
// in memory, as tier0_x87_test.c's Tier0TestX87Struct: returned from a value, a parameter, a call's result and a
// global, of a struct of one, of a struct of an array of one, of a nested one and of a union of two, called directly
// and through a pointer. run's value is clang -O0's.

typedef struct One
{
    long double x;
} One;

typedef struct Array
{
    long double values[1];
} Array;

typedef struct Nested
{
    One inner;
} Nested;

typedef union Both
{
    long double f;
    long double g[1];
} Both;

One global_one = { 2.5L };

static __attribute__((noinline)) Both both_of(long double a)
{
    Both u;
    u.g[0] = a - 0.25L;
    return u;
}

static __attribute__((noinline)) One third(long double a)
{
    return (One){ .x = a / 3 };
}

static __attribute__((noinline)) One doubled(One o)
{
    o.x = o.x * 2;
    return o;
}

static __attribute__((noinline)) One again(long double a)
{
    return doubled(third(a));
}

static __attribute__((noinline)) Array array_of(long double a)
{
    Array r;
    r.values[0] = a - 1;
    return r;
}

static __attribute__((noinline)) Nested nested_of(long double a)
{
    Nested n = { { a * a } };
    return n;
}

__attribute__((noinline)) One global_copy(void)
{
    return global_one;
}

long run(long x)
{
    One (*volatile through)(long double) = third;
    const One a = third((long double)x);
    const One b = again((long double)x + 0.5L);
    const One c = through((long double)x * 4);
    const Array d = array_of((long double)x);
    const Nested e = nested_of((long double)x / 8);
    const One f = global_copy();
    const long double sum = a.x * 3 + b.x * 7 + c.x * 11 + d.values[0] * 13 + e.inner.x * 17 + f.x * 19 + doubled(a).x + both_of((long double)x).f * 23;
    return (long)(sum * 1000);
}
