// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A signed int or long object in memory, read through a register or an over-aligned local's slot, converted to
// float or double after something that spills registers (#4676): a call in a binary operator's right operand, a
// conditional, a later argument, a complex product's library call, eight pending operands, an over-aligned local
// returned or used directly. The path converted the operand without reloading its address and wrote out of the
// unit's symbol table. (A complex product's library call is complex-libcall.c's.) run's result is clang 23.1's at -O0 and -O2.
typedef struct
{
    long pad;
    int n;
    long l;
} Box;

typedef struct
{
    char c;
    _Alignas(64) int a;
} Wide;

static double id(double x)
{
    return x;
}

static int id_int(int x)
{
    return x;
}

static double take(double d, int i)
{
    return d * 10.0 + i;
}

static float take_float(float f, int i)
{
    return f * 2.0f + (float)i;
}

static double product(double d, int* n)
{
    return *n * id(d);
}

static double member(Box* s, int c)
{
    return s->n * id(2.0) + s->l / (c ? id(4.0) : 1.0) + (s->n < id(9.0));
}

static double element(int* a, long* l, int i)
{
    return a[i] - id(0.5) + (l[i] + (double)id_int(3)) + (a[i] + (0.5 + id_int(1)));
}

static double pending(int* p, long* q, double d)
{
    return *p + (*q + (*p + (*q + (*p + (*q + (*p + (*q + d)))))));
}

static double arguments(int* p, Box* s)
{
    return take(*p, id_int(3)) + take_float(s->n, id_int(4)) + take(s->l, s->n ? 1 : 2);
}

static double overaligned(int x)
{
    _Alignas(32) int a = x;
    _Alignas(64) long b = x * 3;
    Wide w = { 1, x * 5 };
    double d = 0.25;
    d += a;
    d += b + 0.5;
    d += w.a < 1.5;
    return a + b + w.a + d + (a < 1.5) + take(a, 1);
}

static float overaligned_float(int x)
{
    _Alignas(32) int a = x;
    return a;
}

long run(long x)
{
    int n = (int)x;
    long l = x * 7;
    int ints[3] = { (int)x, (int)x + 1, (int)x + 2 };
    long longs[3] = { x, x * 2, x * 3 };
    Box box = { 0, (int)x, x * 11 };
    double total = product(1.5, &n);
    total += member(&box, 1);
    total += element(ints, longs, 1);
    total += pending(&n, &l, 0.125);
    total += arguments(&n, &box);
    total += overaligned((int)x) + overaligned_float((int)x);
    return (long)(total * 8.0);
}
