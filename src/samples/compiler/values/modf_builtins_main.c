// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls modf_builtins.c's functions and prints returned fractional parts and written integral parts.
#include <math.h>
#include <stdio.h>

float mf_float(float x, float* ip);
double mf_double(double x, double* ip);
long double mf_ldouble(long double x, long double* ip);
double mf_volatile(volatile float xf, volatile double xd, volatile long double xl, float* ipf, double* ipd, long double* ipl);
double mf_convert(int n, double d, float f, float* ipf, double* ipd, long double* ipl);
int mf_eval_once(float* fa, double* da, long double* la, float* out_f, double* out_d, long double* out_l);
long double mf_discard_loop(int n, float* sum_f, double* sum_d);
long double mf_live_pairs(float a, float b, long double la, long double lb, float* out_f);
double mf_inlined(float x, long double lx, float* ipf, long double* ipl);
double mf_shadow_and_decl(float x, long double lx, float* ipf, long double* ipl);
double mf_both_names(float x, long double lx, float* ipf, long double* ipl);

int main(void)
{
    const float fvals[] = { 1.5f, 0.75f, -3.25f, -4.75f, 0.0f, -0.0f, -3.0f, INFINITY, -INFINITY };
    for (unsigned i = 0u; i < sizeof(fvals) / sizeof(fvals[0]); i += 1u)
    {
        float ip = 99.0f;
        const float frac = mf_float(fvals[i], &ip);
        printf("f %a %a %d %d\n", (double)frac, (double)ip, signbit(frac) != 0, signbit(ip) != 0);
    }
    {
        float ip = 0.0f;
        const float frac = mf_float(NAN, &ip);
        printf("fnan %d %d\n", isnan(frac) != 0, isnan(ip) != 0);
    }

    const double dvals[] = { 7.375, 0.625, -5.125, -0.5, 0.0, -0.0, -2.0, INFINITY, -INFINITY };
    for (unsigned i = 0u; i < sizeof(dvals) / sizeof(dvals[0]); i += 1u)
    {
        double ip = 99.0;
        const double frac = mf_double(dvals[i], &ip);
        printf("d %a %a %d %d\n", frac, ip, signbit(frac) != 0, signbit(ip) != 0);
    }
    {
        double ip = 0.0;
        const double frac = mf_double(NAN, &ip);
        printf("dnan %d %d\n", isnan(frac) != 0, isnan(ip) != 0);
    }

    const long double lvals[] = { 3.25L, 0.125L, -3.25L, -6.5L, 0.0L, -0.0L, -2.0L, 1.0L + 0x1.0p-60L, (long double)INFINITY, -(long double)INFINITY };
    for (unsigned i = 0u; i < sizeof(lvals) / sizeof(lvals[0]); i += 1u)
    {
        long double ip = 99.0L;
        const long double frac = mf_ldouble(lvals[i], &ip);
        printf("l %La %La %d %d\n", frac, ip, signbit(frac) != 0, signbit(ip) != 0);
    }
    {
        long double ip = 0.0L;
        const long double frac = mf_ldouble((long double)NAN, &ip);
        printf("lnan %d %d\n", isnan(frac) != 0, isnan(ip) != 0);
    }

    float ipf = 0.0f;
    double ipd = 0.0;
    long double ipl = 0.0L;
    printf("vol %a %a %a %La\n", mf_volatile(1.25f, -5.125, -6.5L, &ipf, &ipd, &ipl), (double)ipf, ipd, ipl);
    printf("conv %a %a %a %La\n", mf_convert(-7, 2.75, 4.25f, &ipf, &ipd, &ipl), (double)ipf, ipd, ipl);

    float fa[2] = { 9.0f, 9.0f };
    double da[2] = { 9.0, 9.0 };
    long double la[2] = { 9.0L, 9.0L };
    float out_f = 0.0f;
    double out_d = 0.0;
    long double out_l = 0.0L;
    const int eval = mf_eval_once(fa, da, la, &out_f, &out_d, &out_l);
    printf("eval %d %a %a %a %a %a %a %La %La %La\n", eval, (double)out_f, (double)fa[0], (double)fa[1], out_d, da[0], da[1], out_l, la[0], la[1]);

    float sf = 0.0f;
    double sd = 0.0;
    const long double sl = mf_discard_loop(16, &sf, &sd);
    printf("loop %a %a %La\n", (double)sf, sd, sl);

    float live_f = 0.0f;
    const long double live_l = mf_live_pairs(-3.25f, 4.75f, -5.5L, 2.0L + 0x1.0p-60L, &live_f);
    printf("live %a %La\n", (double)live_f, live_l);

    printf("inl %a %a %La\n", mf_inlined(-4.25f, -7.75L, &ipf, &ipl), (double)ipf, ipl);
    printf("shadow %a %a %La\n", mf_shadow_and_decl(-2.5f, -8.25L, &ipf, &ipl), (double)ipf, ipl);
    printf("both %a %a %La\n", mf_both_names(3.5f, 9.125L, &ipf, &ipl), (double)ipf, ipl);
    return 0;
}
