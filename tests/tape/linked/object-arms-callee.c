// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: conditionals whose result is an object (a __float128, a long double, a 128-bit integer) after a first arm of a
// narrower arithmetic type, as c_check_actions.c's `nan ? 0 : check_quad_host(...)`: the first arm is converted on its
// own path. Integer, float, double, constant and long double first arms; under register pressure; nested. Cross-linked
// with the other compiler's caller (object-arms-caller.c), which holds object_arms_run's values to clang 23's.

typedef unsigned long long u64;

typedef union
{
    __float128 value;
    u64 halves[2];
} Quad;

typedef union
{
    long double value;
    struct
    {
        u64 significand;
        unsigned short top;
    } fields;
} Extended;

static __attribute__((noinline)) __float128 quad_of(long x)
{
    return (__float128)x * 3;
}

static __attribute__((noinline)) long quad_bits(__float128 value)
{
    Quad u;
    u.value = value;
    return (long)(u.halves[0] ^ (u.halves[1] * 7));
}

static __attribute__((noinline)) long extended_bits(long double value)
{
    Extended u;
    u.value = 0;
    u.value = value;
    return (long)(u.fields.significand ^ ((u64)u.fields.top << 40));
}

static __attribute__((noinline)) long wide_bits(unsigned __int128 value)
{
    return (long)((u64)value ^ ((u64)(value >> 64) * 5));
}

static __attribute__((noinline)) long arms(long x, int i, unsigned u, float f, double d, long double e)
{
    const __float128 q = quad_of(x);
    long h = 0;
    h = h * 31 + quad_bits(x & 1 ? 0 : q);
    h = h * 31 + quad_bits(x & 2 ? i : q);
    h = h * 31 + quad_bits(x & 4 ? u : q);
    h = h * 31 + quad_bits(x & 8 ? f : q);
    h = h * 31 + quad_bits(x & 16 ? d : q);
    h = h * 31 + quad_bits(x & 32 ? -1 : quad_of(x + 1));
    h = h * 31 + extended_bits(x & 1 ? i : e);
    h = h * 31 + extended_bits(x & 2 ? f : e);
    h = h * 31 + extended_bits(x & 4 ? 7 : e * 2);
    h = h * 31 + extended_bits(x & 8 ? d : e);
    h = h * 31 + wide_bits(x & 1 ? i : (__int128)x << 70);
    h = h * 31 + wide_bits(x & 2 ? u : (unsigned __int128)x << 65);
    h = h * 31 + wide_bits(x & 4 ? -5L : (__int128)x * x);
    h = h * 31 + quad_bits(x & 64 ? (x & 128 ? 2.5f : q) : (x & 256 ? 3 : q));
    return h;
}

// Two results live at once: the first conditional's object while the second is made, in one operation.
static __attribute__((noinline)) long both(long x, int i, unsigned u, float f, double d, long double e)
{
    const __float128 q = quad_of(x);
    const __float128 r = quad_of(x + 5);
    const long double g = e * 3;
    const __int128 w = (__int128)x << 66;
    long h = 0;
    h = h * 31 + quad_bits((x & 1 ? i : q) * (x & 2 ? d : r));
    h = h * 31 + quad_bits((x & 4 ? f : q) - (x & 8 ? u : r));
    h = h * 31 + extended_bits((x & 1 ? i : e) + (x & 2 ? f : g));
    h = h * 31 + wide_bits((unsigned __int128)((x & 4 ? i : w) ^ (x & 8 ? (long)u : w + 3)));
    return h;
}

// The same with every general register holding a value of the sum around it.
static __attribute__((noinline)) long pressed(long x, int i, double d)
{
    const __float128 q = quad_of(x);
    return (x ^ 1) + ((x ^ 2) + ((x ^ 3) + ((x ^ 4) + ((x ^ 5) + ((x ^ 6) + ((x ^ 7) + ((x ^ 8) + ((x ^ 9) + ((x ^ 10) + ((x ^ 11) +
           quad_bits(x & 1 ? i : q) + quad_bits(x & 2 ? d : q) + extended_bits(x & 4 ? i : (long double)d)))))))))));
}

long object_arms_run(long x);

long object_arms_run(long x)
{
    long h = x;
    for (long k = 0; k < 512; k += 1)
    {
        h = h * 31 + arms(x * 1000 + k, (int)(x - k), (unsigned)(x * k), (float)k * 0.5f, (double)x / 3, (long double)k / 7);
        h = h * 31 + pressed(x + k, (int)k, (double)k * 1.25);
        h = h * 31 + both(x * 7 + k, (int)(k - x), (unsigned)(k * 3), (float)k * 0.25f, (double)k / 5, (long double)x / 9);
    }
    return h;
}
