// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls sincos_builtins.c's functions and prints written sine and cosine outputs.
#include <math.h>
#include <stdio.h>

void sc_float(float x, float* sp, float* cp);
void sc_double(double x, double* sp, double* cp);
void sc_ldouble(long double x, long double* sp, long double* cp);
void sc_volatile(volatile float xf, volatile double xd, volatile long double xl,
                 float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
void sc_convert(int n, float f, double d,
                float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
int sc_eval_once(float* fsa, float* fca, double* dsa, double* dca, long double* lsa, long double* lca);
double sc_void_forms(int pick, float xf, double xd, long double xl,
                     float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
long double sc_loop(int n, float* sum_f, double* sum_d);
long double sc_live_pairs(float af, float bf, double ad, double bd, long double al, long double bl,
                          float* out_f, double* out_d);
void sc_inlined(float xf, double xd, long double xl,
                float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
int sc_shadow_local(float xf, double xd, long double xl,
                    float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
double sc_both_names(float xf, double xd, long double xl,
                     float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl);
int sc_null_ok(int run, float xf, double xd, long double xl);

int main(void)
{
    const float fvals[] = { 0.0f, -0.0f, 0.25f, -0.25f, 1.0f, -1.0f };
    for (unsigned i = 0u; i < sizeof(fvals) / sizeof(fvals[0]); i += 1u)
    {
        float s = 2.0f;
        float c = 2.0f;
        sc_float(fvals[i], &s, &c);
        printf("f %a %a %d %d\n", (double)s, (double)c, signbit(s) != 0, signbit(c) != 0);
    }
    {
        float s = 0.0f;
        float c = 0.0f;
        sc_float(INFINITY, &s, &c);
        printf("finf %d %d\n", isnan(s) != 0, isnan(c) != 0);
        sc_float(NAN, &s, &c);
        printf("fnan %d %d\n", isnan(s) != 0, isnan(c) != 0);
    }

    const double dvals[] = { 0.0, -0.0, 0.25, -0.25, 1.0, -1.0 };
    for (unsigned i = 0u; i < sizeof(dvals) / sizeof(dvals[0]); i += 1u)
    {
        double s = 2.0;
        double c = 2.0;
        sc_double(dvals[i], &s, &c);
        printf("d %a %a %d %d\n", s, c, signbit(s) != 0, signbit(c) != 0);
    }
    {
        double s = 0.0;
        double c = 0.0;
        sc_double(INFINITY, &s, &c);
        printf("dinf %d %d\n", isnan(s) != 0, isnan(c) != 0);
        sc_double(NAN, &s, &c);
        printf("dnan %d %d\n", isnan(s) != 0, isnan(c) != 0);
    }

    const long double lvals[] = { 0.0L, -0.0L, 0.25L, -0.25L, 1.0L, -1.0L, 0.25L + 0x1.0p-60L };
    for (unsigned i = 0u; i < sizeof(lvals) / sizeof(lvals[0]); i += 1u)
    {
        long double s = 2.0L;
        long double c = 2.0L;
        sc_ldouble(lvals[i], &s, &c);
        printf("l %La %La %d %d\n", s, c, signbit(s) != 0, signbit(c) != 0);
    }
    {
        long double s = 0.0L;
        long double c = 0.0L;
        sc_ldouble((long double)INFINITY, &s, &c);
        printf("linf %d %d\n", isnan(s) != 0, isnan(c) != 0);
        sc_ldouble((long double)NAN, &s, &c);
        printf("lnan %d %d\n", isnan(s) != 0, isnan(c) != 0);
    }

    float sf = 2.0f;
    float cf = 2.0f;
    double sd = 2.0;
    double cd = 2.0;
    long double sl = 2.0L;
    long double cl = 2.0L;
    sc_volatile(0.25f, -0.5, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("vol %a %a %a %a %La %La\n", (double)sf, (double)cf, sd, cd, sl, cl);

    sc_convert(1, 0.5f, 0.25, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("conv %a %a %a %a %La %La\n", (double)sf, (double)cf, sd, cd, sl, cl);

    float fsa[2] = { 9.0f, 9.0f };
    float fca[2] = { 9.0f, 9.0f };
    double dsa[2] = { 9.0, 9.0 };
    double dca[2] = { 9.0, 9.0 };
    long double lsa[2] = { 9.0L, 9.0L };
    long double lca[2] = { 9.0L, 9.0L };
    const int eval = sc_eval_once(fsa, fca, dsa, dca, lsa, lca);
    printf("eval %d %a %a %a %a %a %a %a %a %La %La %La %La\n",
           eval, (double)fsa[0], (double)fsa[1], (double)fca[0], (double)fca[1],
           dsa[0], dsa[1], dca[0], dca[1], lsa[0], lsa[1], lca[0], lca[1]);

    const double vf0 = sc_void_forms(0, 0.25f, 0.5, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("vf0 %a %a %a %a %a %La %La\n", vf0, (double)sf, (double)cf, sd, cd, sl, cl);
    const double vf1 = sc_void_forms(1, 0.25f, 0.5, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("vf1 %a %a %a %a %a %La %La\n", vf1, (double)sf, (double)cf, sd, cd, sl, cl);

    float sum_f = 0.0f;
    double sum_d = 0.0;
    const long double sum_l = sc_loop(8, &sum_f, &sum_d);
    printf("loop %a %a %La\n", (double)sum_f, sum_d, sum_l);

    float live_f = 0.0f;
    double live_d = 0.0;
    const long double live_l = sc_live_pairs(0.25f, -0.5f, 0.75, -1.0, 0.25L, 0.5L + 0x1.0p-60L, &live_f, &live_d);
    printf("live %a %a %La\n", (double)live_f, live_d, live_l);

    sc_inlined(0.5f, 0.25, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("inl %a %a %a %a %La %La\n", (double)sf, (double)cf, sd, cd, sl, cl);

    const int sh = sc_shadow_local(0.25f, 0.5, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("shadow %d %a %a %a %a %La %La\n", sh, (double)sf, (double)cf, sd, cd, sl, cl);

    const double both = sc_both_names(0.25f, 0.5, 0.75L, &sf, &cf, &sd, &cd, &sl, &cl);
    printf("both %a %a %a %a %a %La %La\n", both, (double)sf, (double)cf, sd, cd, sl, cl);

    printf("null %d\n", sc_null_ok(0, 0.25f, 0.5, 0.75L));
    return 0;
}
