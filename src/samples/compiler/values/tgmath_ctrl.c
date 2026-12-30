// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hosted <tgmath.h> dispatch controls (#6927): all 16 real and complex C99 dispatch controls, argument promotion
// ranks, excluded parameters, fixed integer return types, single argument evaluation, and unevaluated sizeof.

#include <stddef.h>
#include <tgmath.h>

static int tg_c1 = 0;
static int tg_c2 = 0;
static int tg_c3 = 0;

static float tg_bumpf(int* p, float v)
{
    *p += 1;
    return v;
}

static double tg_bumpd(int* p, double v)
{
    *p += 1;
    return v;
}

int tg_ctrl_real_single(void)
{
    float f = -3.5f;
    double d = -4.25;
    long double ld = -5.75L;
    int i = -6;
    signed char sc = -1;
    unsigned char uc = 2;
    short sh = -3;
    unsigned short ush = 4;
    unsigned int ui = 5u;
    long l = -6L;
    unsigned long ul = 7UL;
    long long ll = -8LL;
    unsigned long long ull = 9ULL;
    int ok = 1;
    ok &= sizeof(fabs(f)) == sizeof(float) && fabs(f) == 3.5f;
    ok &= sizeof(fabs(d)) == sizeof(double) && fabs(d) == 4.25;
    ok &= sizeof(fabs(ld)) == sizeof(long double) && fabs(ld) == 5.75L;
    ok &= sizeof(fabs(i)) == sizeof(double) && fabs(i) == 6.0;
    ok &= sizeof(fabs(sc)) == sizeof(double) && fabs(sc) == 1.0;
    ok &= sizeof(fabs(uc)) == sizeof(double) && fabs(uc) == 2.0;
    ok &= sizeof(fabs(sh)) == sizeof(double) && fabs(sh) == 3.0;
    ok &= sizeof(fabs(ush)) == sizeof(double) && fabs(ush) == 4.0;
    ok &= sizeof(fabs(ui)) == sizeof(double) && fabs(ui) == 5.0;
    ok &= sizeof(fabs(l)) == sizeof(double) && fabs(l) == 6.0;
    ok &= sizeof(fabs(ul)) == sizeof(double) && fabs(ul) == 7.0;
    ok &= sizeof(fabs(ll)) == sizeof(double) && fabs(ll) == 8.0;
    ok &= sizeof(fabs(ull)) == sizeof(double) && fabs(ull) == 9.0;
    return ok;
}

int tg_ctrl_multi_arg(void)
{
    float f = 2.0f;
    double d = 3.0;
    long double ld = 4.0L;
    int ok = 1;
    ok &= sizeof(pow(f, 3.0f)) == sizeof(float) && pow(f, 3.0f) == 8.0f;
    ok &= sizeof(pow(f, d)) == sizeof(double) && pow(f, d) == 8.0;
    ok &= sizeof(pow(d, f)) == sizeof(double) && pow(d, f) == 9.0;
    ok &= sizeof(pow(f, 3)) == sizeof(double) && pow(f, 3) == 8.0;
    ok &= sizeof(pow(2, 3.0f)) == sizeof(double) && pow(2, 3.0f) == 8.0;
    ok &= sizeof(pow(d, ld)) == sizeof(long double) && pow(d, ld) == 81.0L;
    ok &= sizeof(pow(ld, f)) == sizeof(long double) && pow(ld, f) == 16.0L;
    ok &= sizeof(fma(f, 3.0f, 1.0f)) == sizeof(float) && fma(f, 3.0f, 1.0f) == 7.0f;
    ok &= sizeof(fma(f, d, 1.0f)) == sizeof(double) && fma(f, d, 1.0f) == 7.0;
    ok &= sizeof(fma(f, 3.0f, 1)) == sizeof(double) && fma(f, 3.0f, 1) == 7.0;
    ok &= sizeof(fma(f, d, ld)) == sizeof(long double) && fma(f, d, ld) == 10.0L;
    return ok;
}

int tg_ctrl_excluded_and_fixed(void)
{
    float f = 6.0f;
    double d = 16.0;
    long double ld = 32.0L;
    int e = 0;
    int q = 0;
    int ok = 1;
    ok &= sizeof(scalbn(1.5f, 3)) == sizeof(float) && scalbn(1.5f, 3) == 12.0f;
    ok &= sizeof(ldexp(1.5f, 2)) == sizeof(float) && ldexp(1.5f, 2) == 6.0f;
    ok &= sizeof(scalbln(1.5f, 3L)) == sizeof(float) && scalbln(1.5f, 3L) == 12.0f;
    ok &= sizeof(frexp(f, &e)) == sizeof(float) && frexp(f, &e) == 0.75f && e == 3;
    ok &= sizeof(remquo(7.0f, 2.0f, &q)) == sizeof(float) && remquo(7.0f, 2.0f, &q) == -1.0f && (q & 7) == 4;
    ok &= sizeof(nexttoward(1.0f, 2.0L)) == sizeof(float) && nexttoward(1.0f, 2.0L) > 1.0f;
    ok &= sizeof(ilogb(8.0f)) == sizeof(int) && ilogb(8.0f) == 3;
    ok &= sizeof(ilogb(d)) == sizeof(int) && ilogb(d) == 4;
    ok &= sizeof(ilogb(ld)) == sizeof(int) && ilogb(ld) == 5;
    ok &= sizeof(lround(8.0f)) == sizeof(long) && lround(8.0f) == 8L;
    ok &= sizeof(llround(d)) == sizeof(long long) && llround(d) == 16LL;
    ok &= sizeof(lrint(8.0f)) == sizeof(long) && lrint(8.0f) == 8L;
    ok &= sizeof(llrint(ld)) == sizeof(long long) && llrint(ld) == 32LL;
    return ok;
}

int tg_ctrl_eval_suite_complex(void)
{
    tg_c1 = 0;
    tg_c2 = 0;
    tg_c3 = 0;
    int ok = 1;
    size_t s1 = sizeof(fabs(tg_bumpf(&tg_c1, -2.0f)));
    ok &= s1 == sizeof(float) && tg_c1 == 0;
    float r1 = fabs(tg_bumpf(&tg_c1, -2.5f));
    ok &= r1 == 2.5f && tg_c1 == 1;
    double r2 = pow(tg_bumpf(&tg_c1, 2.0f), tg_bumpd(&tg_c2, 3.0));
    ok &= r2 == 8.0 && tg_c1 == 2 && tg_c2 == 1;
    double r3 = fma(tg_bumpf(&tg_c1, 2.0f), tg_bumpd(&tg_c2, 4.0), tg_bumpf(&tg_c3, 1.0f));
    ok &= r3 == 9.0 && tg_c1 == 3 && tg_c2 == 2 && tg_c3 == 1;
    ok &= sizeof(sqrt(4.0f)) == sizeof(float) && sqrt(4.0f) == 2.0f;
    ok &= sizeof(sqrt(9.0)) == sizeof(double) && sqrt(9.0) == 3.0;
    ok &= sizeof(sqrt(16.0L)) == sizeof(long double) && sqrt(16.0L) == 4.0L;
    ok &= sizeof(ceil(1.25f)) == sizeof(float) && ceil(1.25f) == 2.0f;
    ok &= sizeof(floor(1.75)) == sizeof(double) && floor(1.75) == 1.0;
    ok &= sizeof(trunc(-2.75f)) == sizeof(float) && trunc(-2.75f) == -2.0f;
    ok &= sizeof(copysign(3.0f, -1.0f)) == sizeof(float) && copysign(3.0f, -1.0f) == -3.0f;
    ok &= sizeof(fmax(1.0f, 2.0f)) == sizeof(float) && fmax(1.0f, 2.0f) == 2.0f;
    ok &= sizeof(fmin(1.0f, 2.0)) == sizeof(double) && fmin(1.0f, 2.0) == 1.0;
    ok &= sizeof(fdim(5.0f, 2.0f)) == sizeof(float) && fdim(5.0f, 2.0f) == 3.0f;
    ok &= sizeof(fmod(7.0f, 3.0f)) == sizeof(float) && fmod(7.0f, 3.0f) == 1.0f;
    ok &= sizeof(hypot(3.0f, 4.0f)) == sizeof(float) && hypot(3.0f, 4.0f) == 5.0f;
    ok &= sizeof(cbrt(8.0f)) == sizeof(float) && fabs(cbrt(8.0f) - 2.0f) < 1e-5f;
    ok &= sizeof(exp2(3.0f)) == sizeof(float) && exp2(3.0f) == 8.0f;
    ok &= sizeof(log2(8.0f)) == sizeof(float) && log2(8.0f) == 3.0f;
    ok &= sizeof(log10(100.0)) == sizeof(double) && fabs(log10(100.0) - 2.0) < 1e-12;
    float _Complex cf = 3.0f + 4.0f * I;
    double _Complex cd = 5.0 + 12.0 * I;
    ok &= sizeof(fabs(cf)) == sizeof(float) && fabs(cf) == 5.0f;
    ok &= sizeof(fabs(cd)) == sizeof(double) && fabs(cd) == 13.0;
    ok &= sizeof(creal(cf)) == sizeof(float) && creal(cf) == 3.0f;
    ok &= sizeof(cimag(cd)) == sizeof(double) && cimag(cd) == 12.0;
    ok &= sizeof(creal(2.5f)) == sizeof(float) && creal(2.5f) == 2.5f;
    ok &= sizeof(cimag(2.5f)) == sizeof(float) && cimag(2.5f) == 0.0f;
    float _Complex zc = conj(cf);
    ok &= sizeof(conj(cf)) == sizeof(float _Complex) && creal(zc) == 3.0f && cimag(zc) == -4.0f;
    return ok;
}
