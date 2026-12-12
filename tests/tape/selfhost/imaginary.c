// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: GNU's imaginary constants, as c_checker_driver_test.c's `ar + ai * 1.0i` writes them: of each real type, with
// i, j, I or J before or after the type's suffix, hexadecimal too; added to and multiplied by real values (Annex G's
// componentwise forms, so a real part's signed zero and an infinity's NaN are clang's), negated, compared, converted to
// other complex types and to a real type, as conditions, their parts read, and sizeof and _Generic of them (no product
// of two complex values: those call libgcc, which the driver's loader doesn't). run's value is clang -O0's.

static unsigned long double_bits(double value)
{
    union
    {
        double value;
        unsigned long bits;
    } pun = { .value = value };
    return pun.bits;
}

static unsigned long float_bits(float value)
{
    union
    {
        float value;
        unsigned int bits;
    } pun = { .value = value };
    return pun.bits;
}

static unsigned long long_double_bits(long double value)
{
    union
    {
        long double value;
        unsigned long bits[2];
    } pun = { .value = value };
    return pun.bits[0] ^ (pun.bits[1] & 0xffffu) * 31u;
}

#define BUSTER_IMAGINARY_MIX(h, value) ((h) = (h) * 1000003u + (unsigned long)(value))

long run(long x)
{
    unsigned long h = 0;
    volatile double d = (double)x * 0.5;
    volatile double negative_zero = -0.0;
    volatile double big = 1e308;
    const double infinity = big * 10.0;
    volatile float f = (float)x;
    volatile long double l = (long double)x / 4;
    const double _Complex a = d + 2.5i;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ a));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ a));
    const double _Complex b = negative_zero + 1.0i;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ b));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ b));
    const double _Complex c = d * 1.0i;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ c));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ c));
    const double _Complex e = infinity * 1.0j;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ e));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ e));
    const float _Complex g = f * 1.0fi + 0.5if;
    BUSTER_IMAGINARY_MIX(h, float_bits(__real__ g));
    BUSTER_IMAGINARY_MIX(h, float_bits(__imag__ g));
    const long double _Complex m = l + 0.1Li;
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__real__ m));
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__imag__ m));
    const long double _Complex n = l * 3.0IL - 1e400Lj;
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__real__ n));
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__imag__ n));
    const double _Complex p = -1.0i;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ p));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ p));
    const double _Complex q = 0x1p3J + d;
    BUSTER_IMAGINARY_MIX(h, double_bits(__real__ q));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ q));
    const float _Complex r = 2.0i;
    BUSTER_IMAGINARY_MIX(h, float_bits(__real__ r));
    BUSTER_IMAGINARY_MIX(h, float_bits(__imag__ r));
    const long double _Complex s = 0.25fi;
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__real__ s));
    BUSTER_IMAGINARY_MIX(h, long_double_bits(__imag__ s));
    BUSTER_IMAGINARY_MIX(h, double_bits((double)(1.5i * d)));
    BUSTER_IMAGINARY_MIX(h, double_bits(__imag__ 3.5i + __real__ 3.5i));
    BUSTER_IMAGINARY_MIX(h, (0.0i ? 1 : 2) + !(0.5i) * 4 + (x > 0 && 1.0fi) * 8);
    BUSTER_IMAGINARY_MIX(h, (1.0i == 1.0i) + (d + 1.0i != d) * 2 + (2.0i == d) * 4);
    BUSTER_IMAGINARY_MIX(h, sizeof(1.0fi) * 100 + sizeof(1.0i) * 10 + sizeof(1.0Li));
    BUSTER_IMAGINARY_MIX(h, _Generic(1.0Li, long double _Complex: 3, default: 0) + _Generic(1.0if, float _Complex: 5, default: 0));
    return (long)h;
}
