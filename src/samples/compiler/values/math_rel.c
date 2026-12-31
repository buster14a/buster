// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 unordered-aware floating-point comparison builtins (#6742, #5565): __builtin_isgreater,
// __builtin_isgreaterequal, __builtin_isless, __builtin_islessequal, __builtin_islessgreater and
// __builtin_isunordered, plus <math.h> macro forms, __has_builtin feature queries, usual real
// arithmetic conversions, single evaluation, control-flow/negated forms, unevaluated contexts
// and constant static initializers. math_rel_main.c checks exact results and FE_INVALID == 0
// on quiet NaNs against clang -O0; buster-opt -O2 compiles this unit with zero fallbacks.

#include <math.h>
#include <stddef.h>

#if !__has_builtin(__builtin_isgreater) || !__has_builtin(__builtin_isgreaterequal) || \
    !__has_builtin(__builtin_isless) || !__has_builtin(__builtin_islessequal) ||       \
    !__has_builtin(__builtin_islessgreater) || !__has_builtin(__builtin_isunordered)
#error __has_builtin missing C17 relational comparison builtin
#endif

#if __has_builtin(__builtin_isgreater_unknown) || __has_builtin(__builtin_isunordered_extra)
#error __has_builtin returned true for unknown builtin
#endif

typedef __int128 MrS128;
typedef unsigned __int128 MrU128;

enum MrEnum
{
    MR_E_NEG = -3,
    MR_E_ZERO = 0,
    MR_E_FIVE = 5,
};

struct MrBits
{
    int s5 : 5;
    unsigned u3 : 3;
    unsigned u32 : 32;
    long long s40 : 40;
};

struct MrOff
{
    int pad[4];
    int tail;
};

int mr_repro_lg(double a, double b)
{
    return __builtin_islessgreater(a, b);
}

int mr_has_builtins(void)
{
    int m = 0;
#if __has_builtin(__builtin_isgreater)
    m |= 1;
#endif
#if __has_builtin(__builtin_isgreaterequal)
    m |= 2;
#endif
#if __has_builtin(__builtin_isless)
    m |= 4;
#endif
#if __has_builtin(__builtin_islessequal)
    m |= 8;
#endif
#if __has_builtin(__builtin_islessgreater)
    m |= 16;
#endif
#if __has_builtin(__builtin_isunordered)
    m |= 32;
#endif
#if __has_builtin(__builtin_islessgreater_nope)
    m |= 64;
#endif
    return m;
}

int mr_f_builtin(float a, float b)
{
    return __builtin_isgreater(a, b) | (__builtin_isgreaterequal(a, b) << 1) | (__builtin_isless(a, b) << 2) |
           (__builtin_islessequal(a, b) << 3) | (__builtin_islessgreater(a, b) << 4) | (__builtin_isunordered(a, b) << 5);
}

int mr_f_macro(float a, float b)
{
    return isgreater(a, b) | (isgreaterequal(a, b) << 1) | (isless(a, b) << 2) |
           (islessequal(a, b) << 3) | (islessgreater(a, b) << 4) | (isunordered(a, b) << 5);
}

int mr_d_builtin(double a, double b)
{
    return __builtin_isgreater(a, b) | (__builtin_isgreaterequal(a, b) << 1) | (__builtin_isless(a, b) << 2) |
           (__builtin_islessequal(a, b) << 3) | (__builtin_islessgreater(a, b) << 4) | (__builtin_isunordered(a, b) << 5);
}

int mr_d_macro(double a, double b)
{
    return isgreater(a, b) | (isgreaterequal(a, b) << 1) | (isless(a, b) << 2) |
           (islessequal(a, b) << 3) | (islessgreater(a, b) << 4) | (isunordered(a, b) << 5);
}

int mr_ld_builtin(long double a, long double b)
{
    return __builtin_isgreater(a, b) | (__builtin_isgreaterequal(a, b) << 1) | (__builtin_isless(a, b) << 2) |
           (__builtin_islessequal(a, b) << 3) | (__builtin_islessgreater(a, b) << 4) | (__builtin_isunordered(a, b) << 5);
}

int mr_ld_macro(long double a, long double b)
{
    return isgreater(a, b) | (isgreaterequal(a, b) << 1) | (isless(a, b) << 2) |
           (islessequal(a, b) << 3) | (islessgreater(a, b) << 4) | (isunordered(a, b) << 5);
}

int mr_f_neg(float a, float b)
{
    return (!__builtin_isgreater(a, b)) | ((!__builtin_isgreaterequal(a, b)) << 1) | ((!__builtin_isless(a, b)) << 2) |
           ((!__builtin_islessequal(a, b)) << 3) | ((!__builtin_islessgreater(a, b)) << 4) | ((!__builtin_isunordered(a, b)) << 5);
}

int mr_d_neg(double a, double b)
{
    return (!__builtin_isgreater(a, b)) | ((!__builtin_isgreaterequal(a, b)) << 1) | ((!__builtin_isless(a, b)) << 2) |
           ((!__builtin_islessequal(a, b)) << 3) | ((!__builtin_islessgreater(a, b)) << 4) | ((!__builtin_isunordered(a, b)) << 5);
}

int mr_ld_neg(long double a, long double b)
{
    return (!__builtin_isgreater(a, b)) | ((!__builtin_isgreaterequal(a, b)) << 1) | ((!__builtin_isless(a, b)) << 2) |
           ((!__builtin_islessequal(a, b)) << 3) | ((!__builtin_islessgreater(a, b)) << 4) | ((!__builtin_isunordered(a, b)) << 5);
}

int mr_f_branch(float a, float b)
{
    int r = 0;
    if (__builtin_isgreater(a, b))
    {
        r |= 1;
    }
    if (__builtin_isgreaterequal(a, b))
    {
        r |= 2;
    }
    if (__builtin_isless(a, b))
    {
        r |= 4;
    }
    if (__builtin_islessequal(a, b))
    {
        r |= 8;
    }
    if (__builtin_islessgreater(a, b))
    {
        r |= 16;
    }
    if (__builtin_isunordered(a, b))
    {
        r |= 32;
    }
    if (!__builtin_isgreater(a, b))
    {
        r |= 64;
    }
    if (!__builtin_isgreaterequal(a, b))
    {
        r |= 128;
    }
    if (!__builtin_isless(a, b))
    {
        r |= 256;
    }
    if (!__builtin_islessequal(a, b))
    {
        r |= 512;
    }
    if (!__builtin_islessgreater(a, b))
    {
        r |= 1024;
    }
    if (!__builtin_isunordered(a, b))
    {
        r |= 2048;
    }
    return r;
}

int mr_d_branch(double a, double b)
{
    int r = 0;
    if (__builtin_isgreater(a, b))
    {
        r |= 1;
    }
    if (__builtin_isgreaterequal(a, b))
    {
        r |= 2;
    }
    if (__builtin_isless(a, b))
    {
        r |= 4;
    }
    if (__builtin_islessequal(a, b))
    {
        r |= 8;
    }
    if (__builtin_islessgreater(a, b))
    {
        r |= 16;
    }
    if (__builtin_isunordered(a, b))
    {
        r |= 32;
    }
    if (!__builtin_isgreater(a, b))
    {
        r |= 64;
    }
    if (!__builtin_isgreaterequal(a, b))
    {
        r |= 128;
    }
    if (!__builtin_isless(a, b))
    {
        r |= 256;
    }
    if (!__builtin_islessequal(a, b))
    {
        r |= 512;
    }
    if (!__builtin_islessgreater(a, b))
    {
        r |= 1024;
    }
    if (!__builtin_isunordered(a, b))
    {
        r |= 2048;
    }
    return r;
}

int mr_ld_branch(long double a, long double b)
{
    int r = 0;
    if (__builtin_isgreater(a, b))
    {
        r |= 1;
    }
    if (__builtin_isgreaterequal(a, b))
    {
        r |= 2;
    }
    if (__builtin_isless(a, b))
    {
        r |= 4;
    }
    if (__builtin_islessequal(a, b))
    {
        r |= 8;
    }
    if (__builtin_islessgreater(a, b))
    {
        r |= 16;
    }
    if (__builtin_isunordered(a, b))
    {
        r |= 32;
    }
    if (!__builtin_isgreater(a, b))
    {
        r |= 64;
    }
    if (!__builtin_isgreaterequal(a, b))
    {
        r |= 128;
    }
    if (!__builtin_isless(a, b))
    {
        r |= 256;
    }
    if (!__builtin_islessequal(a, b))
    {
        r |= 512;
    }
    if (!__builtin_islessgreater(a, b))
    {
        r |= 1024;
    }
    if (!__builtin_isunordered(a, b))
    {
        r |= 2048;
    }
    return r;
}

int mr_d_cond_logic(double a, double b, double c)
{
    const int x = __builtin_islessgreater(a, b) ? 11 : 22;
    const int y = (__builtin_isgreater(a, b) && __builtin_islessequal(b, c)) ? 3 : 0;
    const int z = (__builtin_isunordered(a, c) || __builtin_isless(a, c)) ? 5 : 0;
    return x + y + z;
}

int mr_mix_floats(float f, double d, long double ld)
{
    int r = 0;
    r |= __builtin_isgreater(f, d);
    r |= __builtin_isless(d, f) << 1;
    r |= __builtin_islessgreater(f, d) << 2;
    r |= __builtin_isunordered(f, d) << 3;
    r |= __builtin_isgreater(f, ld) << 4;
    r |= __builtin_isless(ld, f) << 5;
    r |= __builtin_islessgreater(f, ld) << 6;
    r |= __builtin_isunordered(f, ld) << 7;
    r |= __builtin_isgreater(d, ld) << 8;
    r |= __builtin_isless(ld, d) << 9;
    r |= __builtin_islessgreater(d, ld) << 10;
    r |= __builtin_isunordered(d, ld) << 11;
    r |= isgreater(ld, d) << 12;
    r |= islessequal(d, ld) << 13;
    return r;
}

// Precision conversion boundary: 16777217 rounds to 16777216.0f in float, but stays exact in double;
// 9223372036854775809ULL rounds in double, but stays exact in 80-bit long double.
int mr_mix_precision(int i, float f, double d, unsigned long long u, long double ld)
{
    int r = 0;
    r |= __builtin_isgreater(i, f);
    r |= __builtin_isgreaterequal(i, f) << 1;
    r |= __builtin_isless(i, f) << 2;
    r |= __builtin_islessequal(i, f) << 3;
    r |= __builtin_islessgreater(i, f) << 4;
    r |= __builtin_isgreater(i, d) << 5;
    r |= __builtin_islessgreater(i, d) << 6;
    r |= __builtin_isgreater(u, d) << 7;
    r |= __builtin_islessgreater(u, d) << 8;
    r |= __builtin_isgreater(u, ld) << 9;
    r |= __builtin_islessgreater(u, ld) << 10;
    r |= isgreater(i, f) << 11;
    r |= isgreater(i, d) << 12;
    r |= isgreater(u, ld) << 13;
    r |= __builtin_isless(f, i) << 14;
    r |= __builtin_isless(d, i) << 15;
    r |= __builtin_isless(ld, u) << 16;
    return r;
}

int mr_mix_ints(signed char sc, unsigned char uc, short sh, unsigned short us, unsigned ui, long long ll, _Bool b,
                enum MrEnum e, float f, double d, long double ld)
{
    int r = 0;
    r |= __builtin_isless(sc, f);
    r |= __builtin_isgreater(uc, f) << 1;
    r |= __builtin_islessequal(sh, d) << 2;
    r |= __builtin_isgreaterequal(us, d) << 3;
    r |= __builtin_islessgreater(ui, f) << 4;
    r |= __builtin_isless(ll, d) << 5;
    r |= __builtin_isgreater(ll, ld) << 6;
    r |= __builtin_isgreaterequal(b, f) << 7;
    r |= __builtin_isless(e, d) << 8;
    r |= __builtin_isunordered(d, sc) << 9;
    r |= __builtin_isunordered(ui, ld) << 10;
    r |= __builtin_islessgreater(f, b) << 11;
    return r;
}

int mr_mix_bitfields(struct MrBits s, float f, double d, long double ld)
{
    int r = 0;
    r |= __builtin_isless(s.s5, f);
    r |= __builtin_isgreater(s.u3, f) << 1;
    r |= __builtin_isgreaterequal(s.u32, d) << 2;
    r |= __builtin_islessgreater(s.s40, d) << 3;
    r |= __builtin_isgreater(s.s40, ld) << 4;
    r |= __builtin_isunordered(f, s.s5) << 5;
    r |= __builtin_islessgreater(s.u32, ld) << 6;
    return r;
}

int mr_mix_i128(MrS128 s128, MrU128 u128, float f, double d, long double ld)
{
    int r = 0;
    r |= __builtin_isgreater(s128, f);
    r |= __builtin_isless(s128, d) << 1;
    r |= __builtin_islessgreater(s128, ld) << 2;
    r |= __builtin_isgreater(u128, d) << 3;
    r |= __builtin_isgreaterequal(u128, ld) << 4;
    r |= __builtin_isunordered(u128, d) << 5;
    r |= __builtin_isless(f, s128) << 6;
    return r;
}

static _Atomic float mr_af = 2.5f;
static _Atomic double mr_ad = -1.25;
static _Atomic int mr_ai = 16777217;

int mr_mix_atomic(float f, double d)
{
    int r = 0;
    r |= __builtin_isgreater(mr_af, f);
    r |= __builtin_isless(mr_ad, d) << 1;
    r |= __builtin_islessgreater(mr_af, mr_ad) << 2;
    r |= __builtin_isgreater(mr_ai, f) << 3;
    r |= __builtin_isgreater(mr_ai, d) << 4;
    r |= __builtin_isunordered(mr_ad, d) << 5;
    return r;
}

static double mr_step_d(int* cnt, double v)
{
    *cnt += 1;
    return v;
}

static float mr_step_f(int* cnt, float v)
{
    *cnt += 1;
    return v;
}

static long double mr_step_ld(int* cnt, long double v)
{
    *cnt += 1;
    return v;
}

static int mr_step_i(int* cnt, int v)
{
    *cnt += 1;
    return v;
}

int mr_eval_once_builtin(double a, double b, float fa, long double la, int ia, int* ca, int* cb)
{
    int r = 0;
    r |= __builtin_isgreater(mr_step_d(ca, a), mr_step_d(cb, b));
    r |= __builtin_isgreaterequal(mr_step_d(ca, a), mr_step_d(cb, b)) << 1;
    r |= __builtin_isless(mr_step_d(ca, a), mr_step_d(cb, b)) << 2;
    r |= __builtin_islessequal(mr_step_d(ca, a), mr_step_d(cb, b)) << 3;
    r |= __builtin_islessgreater(mr_step_d(ca, a), mr_step_d(cb, b)) << 4;
    r |= __builtin_isunordered(mr_step_d(ca, a), mr_step_d(cb, b)) << 5;
    r |= __builtin_islessgreater(mr_step_f(ca, fa), mr_step_ld(cb, la)) << 6;
    r |= __builtin_isgreater(mr_step_i(ca, ia), mr_step_f(cb, fa)) << 7;
    r |= __builtin_islessgreater(mr_step_f(ca, fa), mr_step_f(cb, (float)b)) << 8;
    r |= __builtin_islessgreater(mr_step_ld(ca, la), mr_step_ld(cb, (long double)b)) << 9;
    return r;
}

int mr_eval_once_macro(double a, double b, float fa, long double la, int ia, int* ca, int* cb)
{
    int r = 0;
    r |= isgreater(mr_step_d(ca, a), mr_step_d(cb, b));
    r |= isgreaterequal(mr_step_d(ca, a), mr_step_d(cb, b)) << 1;
    r |= isless(mr_step_d(ca, a), mr_step_d(cb, b)) << 2;
    r |= islessequal(mr_step_d(ca, a), mr_step_d(cb, b)) << 3;
    r |= islessgreater(mr_step_d(ca, a), mr_step_d(cb, b)) << 4;
    r |= isunordered(mr_step_d(ca, a), mr_step_d(cb, b)) << 5;
    r |= islessgreater(mr_step_f(ca, fa), mr_step_ld(cb, la)) << 6;
    r |= isgreater(mr_step_i(ca, ia), mr_step_f(cb, fa)) << 7;
    r |= islessgreater(mr_step_f(ca, fa), mr_step_f(cb, (float)b)) << 8;
    r |= islessgreater(mr_step_ld(ca, la), mr_step_ld(cb, (long double)b)) << 9;
    return r;
}

int mr_volatile_once(volatile double* pa, volatile double* pb)
{
    return __builtin_islessgreater(*pa, *pb) + 2 * __builtin_isunordered(*pa, *pb);
}

int mr_live_outer(int k, double a, double b, long double la, long double lb)
{
    const int t0 = k + 1;
    const int t1 = k * 3 + 2;
    const int t2 = k * 5 + 3;
    const int t3 = k * 7 + 4;
    const int t4 = k * 11 + 5;
    return t0 + t1 + t2 + t3 + t4 +
           __builtin_islessgreater(a, b) * 100 +
           __builtin_isgreater(la, lb) * 1000 +
           __builtin_isunordered(a, lb) * 10000;
}

int mr_unevaluated(double a, float b, long double c, int* counter)
{
    int r = 0;
    r += (int)sizeof(__builtin_isgreater(((*counter)++, a), b));
    r += (int)sizeof(__builtin_isgreaterequal(a, ((*counter)++, c))) * 10;
    r += (int)sizeof(__builtin_isless(b, c)) * 100;
    r += (int)sizeof(__builtin_islessequal(a, 1)) * 1000;
    r += (int)sizeof(__builtin_islessgreater(1, a)) * 10000;
    r += (int)sizeof(__builtin_isunordered(c, c)) * 100000;
    const int g0 = _Generic(__builtin_isgreater(a, b), int: 1, default: 0);
    const int g1 = _Generic(__builtin_isgreaterequal(a, c), int: 1, default: 0);
    const int g2 = _Generic(__builtin_isless(b, c), int: 1, default: 0);
    const int g3 = _Generic(__builtin_islessequal(a, 1), int: 1, default: 0);
    const int g4 = _Generic(__builtin_islessgreater(1, a), int: 1, default: 0);
    const int g5 = _Generic(__builtin_isunordered(c, c), int: 1, default: 0);
    __typeof__(__builtin_islessgreater(((*counter)++, a), b)) neg = -1;
    const int is_signed = neg < 0 ? 1 : 0;
    return r + g0 + (g1 << 1) + (g2 << 2) + (g3 << 3) + (g4 << 4) + (g5 << 5) + (is_signed << 6);
}

// File-scope and block-scope static constant initializers (lower_constant.c).
const int mr_const_tbl[] = {
    __builtin_isgreater(2.0, 1.0),
    __builtin_isgreater(1.0, 1.0),
    __builtin_isgreater(-0.0, 0.0),
    __builtin_isgreater(0.0 / 0.0, 1.0),
    __builtin_isgreaterequal(1.0, 1.0),
    __builtin_isgreaterequal(-0.0, 0.0),
    __builtin_isgreaterequal(0.0 / 0.0, 0.0 / 0.0),
    __builtin_isless(1.0f, 2.0f),
    __builtin_isless(2.0f, 1.0f),
    __builtin_isless(1.0f, 0.0f / 0.0f),
    __builtin_islessequal(-0.0L, 0.0L),
    __builtin_islessequal(1.0L / 0.0L, 1.0L / 0.0L),
    __builtin_islessequal(-1.0L / 0.0L, 1.0L / 0.0L),
    __builtin_islessgreater(1.0, 2.0),
    __builtin_islessgreater(2.0, 1.0),
    __builtin_islessgreater(-0.0, 0.0),
    __builtin_islessgreater(0.0 / 0.0, 1.0),
    __builtin_islessgreater(1.0, 0.0 / 0.0),
    __builtin_isunordered(0.0 / 0.0, 1.0),
    __builtin_isunordered(1.0, 0.0 / 0.0),
    __builtin_isunordered(0.0 / 0.0, 0.0 / 0.0),
    __builtin_isunordered(1.0 / 0.0, -1.0 / 0.0),
    __builtin_isgreater(16777217, 16777216.0f),
    __builtin_isgreater(16777217, 16777216.0),
    __builtin_isgreater(9223372036854775809ULL, 9223372036854775808.0),
    __builtin_isgreater(9223372036854775809ULL, 9223372036854775808.0L),
    __builtin_islessgreater(0.1q, 0.2q),
    __builtin_isgreater(1.0q / 3, (double)(1.0 / 3)),
    __builtin_isunordered(0.0q / 0.0q, 1.0q),
    __builtin_islessequal(-0.0q, 0.0q),
    (int)offsetof(struct MrOff, pad[__builtin_islessgreater(1.0, 2.0) + __builtin_isunordered(0.0 / 0.0, 0.0)]),
};

const int mr_const_count = (int)(sizeof(mr_const_tbl) / sizeof(mr_const_tbl[0]));

int mr_static_local_consts(void)
{
    static const int a = __builtin_isgreater(3.5f, 2.5f);
    static const int b = __builtin_isgreaterequal(-0.0, 0.0);
    static const int c = __builtin_isless(1.0L, 2.0L);
    static const int d = __builtin_islessequal(0.0 / 0.0, 1.0);
    static const int e = __builtin_islessgreater(1.0, 2.0);
    static const int f = __builtin_islessgreater(0.0 / 0.0, 2.0);
    static const int g = __builtin_isunordered(1.0, 0.0 / 0.0);
    static const int h = __builtin_islessgreater(5.0, 5.0);
    return a | (b << 1) | (c << 2) | (d << 3) | (e << 4) | (f << 5) | (g << 6) | (h << 7);
}
