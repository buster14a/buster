// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __real__ and __imag__, as c_check_complex.c's folds use them: each part of a local stored and read, of float,
// double and long double _Complex values, of sums' and differences' results (temporaries; a product's and a quotient's
// call libgcc, which the driver's loader doesn't), of a global's and of an object through a pointer, and in a record.
// run's value is clang -O0's.

double _Complex global_value;

struct Pair
{
    long tag;
    float _Complex value;
};

#define BUSTER_PARTS_OPERATION(T, out, ar, ai, br, bi) \
    do \
    { \
        T _Complex a; \
        T _Complex b; \
        T _Complex c = 0; \
        __real__ a = (T)(ar); \
        __imag__ a = (T)(ai); \
        __real__ b = (T)(br); \
        __imag__ b = (T)(bi); \
        c = a + b - (b - a) + b; \
        out = (long)(__real__ c * 1000) * 31 + (long)(__imag__ c * 1000); \
    } while (0)

static void set_parts(double _Complex* p, double re, double im)
{
    __real__ *p = re;
    __imag__ *p = im;
}

long run(long x)
{
    long r = 0;
    long part = 0;
    BUSTER_PARTS_OPERATION(float, part, x, 2, 3, x - 1);
    r = r * 7 + part;
    BUSTER_PARTS_OPERATION(double, part, x + 0.5, -2, 3.25, x);
    r = r * 7 + part;
    BUSTER_PARTS_OPERATION(long double, part, x, 0.75, -1.5, x + 2);
    r = r * 7 + part;
    set_parts(&global_value, x * 1.5, -x);
    r = r * 7 + (long)(__real__ global_value * 4) + (long)__imag__ global_value;
    struct Pair pair = { .tag = x };
    __imag__ pair.value = 2.5f;
    __real__ pair.value = (float)pair.tag;
    r = r * 7 + (long)(__real__ (pair.value + pair.value) * 10) + (long)(__imag__ pair.value * 4);
    return r;
}
