// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the classifications of every floating type, as c_builtin_float_lower_test.c's oracles call them: each x87
// encoding (zero, denormal, pseudo-denormal, normal, unnormal, infinity, pseudo-infinity, signaling, quiet and pseudo
// NaNs, each sign) through isnan, isinf, isfinite, signbit, signbitl, isnormal, issubnormal, iszero, issignaling,
// isinf_sign, fpclassify and isfpclass of masks that clang's compares test and of masks its integer tests do; plain,
// under FENV_ACCESS and under strict exceptions (strictfp code); floats and doubles of each class; constants; a long
// double through a pointer while every register holds a value; canonicalize of each type. run's value is clang -O0's.

typedef unsigned long long u64;

typedef union X87 X87;
union X87
{
    long double value;
    struct
    {
        u64 significand;
        unsigned short top;
    } fields;
};

static long double x87_make(u64 significand, unsigned top)
{
    X87 u;
    u.value = 0;
    u.fields.significand = significand;
    u.fields.top = (unsigned short)top;
    return u.value;
}

static long x87_bits(long double value)
{
    X87 u;
    u.value = value;
    return (long)(u.fields.significand ^ ((u64)u.fields.top << 47));
}

#define CLASSES(v)                                                       \
    case 0: return __builtin_isnan(v);                                   \
    case 1: return __builtin_isinf(v);                                   \
    case 2: return __builtin_isfinite(v);                                \
    case 3: return __builtin_signbit(v) != 0;                            \
    case 4: return __builtin_isnormal(v);                                \
    case 5: return __builtin_issubnormal(v);                             \
    case 6: return __builtin_iszero(v);                                  \
    case 7: return __builtin_issignaling(v);                             \
    case 8: return __builtin_isinf_sign(v);                              \
    case 9: return __builtin_fpclassify(0, 1, 2, 3, 4, v);               \
    case 10: return __builtin_fpclassify(-9, 300, -70000, 5, 1 << 20, v); \
    case 11: return __builtin_isfpclass(v, 0x000);                       \
    case 12: return __builtin_isfpclass(v, 0x3ff);                       \
    case 13: return __builtin_isfpclass(v, 0x003);                       \
    case 14: return __builtin_isfpclass(v, 0x063);                       \
    case 15: return __builtin_isfpclass(v, 0x203);                       \
    case 16: return __builtin_isfpclass(v, 0x007);                       \
    case 17: return __builtin_isfpclass(v, 0x0f3);                       \
    case 18: return __builtin_isfpclass(v, 0x3fc);                       \
    case 19: return __builtin_isfpclass(v, 0x39c);                       \
    case 20: return __builtin_isfpclass(v, 0x1fc);                       \
    case 21: return __builtin_isfpclass(v, 0x3f8);                       \
    case 22: return __builtin_isfpclass(v, 0x30c);                       \
    case 23: return __builtin_isfpclass(v, 0x001);                       \
    case 24: return __builtin_isfpclass(v, 0x002);                       \
    case 25: return __builtin_isfpclass(v, 0x204);                       \
    case 26: return __builtin_isfpclass(v, 0x1f8);                       \
    case 27: return __builtin_isfpclass(v, 0x0f0);                       \
    case 28: return __builtin_isfpclass(v, 0x155);                       \
    case 29: return __builtin_isfpclass(v, 0x2aa);                       \
    case 30: return __builtin_isfpclass(v, 0x18c);                       \
    case 31: return __builtin_isfpclass(v, 0x23f);                       \
    case 32: return __builtin_isfpclass(v, 0x207);                       \
    case 33: return __builtin_isfpclass(v, 0x0fc);                       \
    case 34: return __builtin_isfpclass(v, 0x00c);                       \
    case 35: return __builtin_isfpclass(v, 0x3c0)

#define CLASS_COUNT 36

static __attribute__((noinline)) long x87_plain(long double v, unsigned which)
{
    switch (which)
    {
        CLASSES(v);
        case 36: return __builtin_signbitl(v) != 0;
        default: return 0;
    }
}

static __attribute__((noinline)) long x87_environment(long double v, unsigned which)
{
#pragma STDC FENV_ACCESS ON
    switch (which)
    {
        CLASSES(v);
        case 36: return __builtin_signbitl(v) != 0;
        default: return 0;
    }
}

static __attribute__((noinline)) long x87_strict(long double v, unsigned which)
{
#pragma clang fp exceptions(strict)
    switch (which)
    {
        CLASSES(v);
        case 36: return __builtin_signbitl(v) != 0;
        default: return 0;
    }
}

static __attribute__((noinline)) long double_classes(double v, unsigned which)
{
    switch (which)
    {
        CLASSES(v);
        default: return 0;
    }
}

static __attribute__((noinline)) long float_classes(float v, unsigned which)
{
    switch (which)
    {
        CLASSES(v);
        default: return 0;
    }
}

// A long double through a pointer and an index, while the sum's left operands hold the registers.
static __attribute__((noinline)) long x87_pressed(const long double* p, long i, long x)
{
    return (x ^ 1) + ((x ^ 2) + ((x ^ 3) + ((x ^ 4) + ((x ^ 5) + ((x ^ 6) + ((x ^ 7) + ((x ^ 8) + ((x ^ 9) + ((x ^ 10) + ((x ^ 11) + ((x ^ 12) +
           ((x ^ 13) + ((x ^ 14) + ((x ^ 15) + __builtin_fpclassify(11, 22, 33, 44, 55, p[i]) * 3 + __builtin_isfpclass(p[i + 1], 0x090) +
           __builtin_isinf_sign(p[i]) * 7 + __builtin_isnan(p[i + 1]) * 5))))))))))))));
}

static long canonical(long double v, double d, float f)
{
    const long double a = __builtin_canonicalizel(v);
    const double b = __builtin_canonicalize(d);
    const float c = __builtin_canonicalizef(f);
    union
    {
        double value;
        u64 bits;
    } db;
    union
    {
        float value;
        unsigned bits;
    } fb;
    db.value = b;
    fb.value = c;
    return x87_bits(a) * 7 + (long)db.bits * 3 + (long)fb.bits;
}

long run(long x)
{
    long h = 0;
    long double encodings[64];
    unsigned count = 0;
    const u64 low = 1 + (((u64)x * 0x9e3779b97f4a7c15ull) & 0x3fffffffffffffffull) % 0x3ffffffffffffffeull;
    for (unsigned index = 0; index < 64; index += 1)
    {
        const unsigned z = index & 1;
        const unsigned m = (index >> 1) & 1;
        const unsigned i = (index >> 2) & 1;
        const unsigned f = (index >> 3) & 1;
        const unsigned q = (index >> 4) & 1;
        const unsigned s = (index >> 5) & 1;
        if ((z && m) || (f && q))
        {
            continue;
        }
        const unsigned exponent = z ? 0 : m ? 0x7fff : 1 + (unsigned)(((u64)(x + 7) * 2654435761u) % 0x7ffd);
        const u64 fraction = f ? 0 : (q ? (1ull << 62) | (low & ((1ull << 62) - 1)) : low & ((1ull << 62) - 1));
        const u64 significand = ((u64)i << 63) | fraction | (f || q ? 0 : 1);
        encodings[count] = x87_make(significand, exponent | (s << 15));
        count += 1;
    }
    for (unsigned k = 0; k < count; k += 1)
    {
        for (unsigned which = 0; which < CLASS_COUNT + 1; which += 1)
        {
            h = h * 31 + x87_plain(encodings[k], which);
            h = h * 31 + x87_environment(encodings[k], which) * 3;
            h = h * 31 + x87_strict(encodings[k], which) * 5;
        }
        h = h * 31 + canonical(encodings[k], 0, 0);
    }
    for (unsigned k = 0; k + 1 < count; k += 1)
    {
        h = h * 31 + x87_pressed(encodings, k, x);
    }
    // Doubles and floats of each class: zeros, subnormals, normals, infinities, signaling and quiet NaNs.
    const u64 doubles[6] = { 0, 1 + ((u64)x & 0xffff), 0x3ff0000000000000ull + ((u64)x & 0xfff), 0x7ff0000000000000ull, 0x7ff0000000000001ull + ((u64)x & 0xff), 0x7ff8000000000000ull };
    const unsigned floats[6] = { 0, 1 + ((unsigned)x & 0xff), 0x3f800000u + ((unsigned)x & 0xff), 0x7f800000u, 0x7f800001u + ((unsigned)x & 0xf), 0x7fc00000u };
    for (unsigned k = 0; k < 12; k += 1)
    {
        union
        {
            double value;
            u64 bits;
        } d;
        union
        {
            float value;
            unsigned bits;
        } g;
        d.bits = doubles[k % 6] | ((u64)(k >= 6) << 63);
        g.bits = floats[k % 6] | ((unsigned)(k >= 6) << 31);
        for (unsigned which = 0; which < CLASS_COUNT; which += 1)
        {
            h = h * 31 + double_classes(d.value, which);
            h = h * 31 + float_classes(g.value, which) * 3;
        }
        h = h * 31 + canonical(1.0L, d.value, g.value);
    }
    // Constants, which the path folds.
    h = h * 31 + __builtin_isinf(__builtin_infl()) + __builtin_signbit(-0.0L) * 2 + __builtin_fpclassify(0, 1, 2, 3, 4, 1e-4940L) * 4 +
        __builtin_isfpclass(-__builtin_infl(), 0x004) * 32 + __builtin_isinf_sign(-__builtin_infl()) * 64 + __builtin_isnormal(1.0L) * 256 +
        __builtin_issignaling(__builtin_nanl("")) * 512 + __builtin_iszero(-0.0L) * 1024 + __builtin_fpclassify(7, 8, 9, 10, 11, __builtin_nanl("")) * 2048;
    return h;
}
