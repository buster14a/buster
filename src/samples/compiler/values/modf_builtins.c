// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_modf, __builtin_modff and __builtin_modfl through the shared typed library path (#6877).
// modf_builtins_main.c calls the functions and prints both returned fractional parts and written integral parts.
#if !__has_builtin(__builtin_modf) || !__has_builtin(__builtin_modff) || !__has_builtin(__builtin_modfl)
#error "modf family builtins missing from __has_builtin"
#endif

#define GIVES(type, call) _Static_assert(_Generic((call), type: 1, default: 0) && sizeof(call) == sizeof(type), #call)
GIVES(float, __builtin_modff(0.5f, (float*)0));
GIVES(double, __builtin_modf(0.5, (double*)0));
GIVES(long double, __builtin_modfl(0.5L, (long double*)0));

#ifndef __clang__
#define SAME(a, b) _Generic((__typeof__(a)*)0, __typeof__(b)*: 1, default: 0)
_Static_assert(SAME(__typeof__(__builtin_modff), float(float, float*)) && !SAME(__typeof__(__builtin_modff), float(float, double*)), "modff signature");
_Static_assert(SAME(__typeof__(__builtin_modf), double(double, double*)) && !SAME(__typeof__(__builtin_modf), double(double, long double*)), "modf signature");
_Static_assert(SAME(__typeof__(__builtin_modfl), long double(long double, long double*)) && !SAME(__typeof__(__builtin_modfl), long double(long double, double*)), "modfl signature");
#endif

float mf_float(float x, float* ip)
{
    return __builtin_modff(x, ip);
}

double mf_double(double x, double* ip)
{
    return __builtin_modf(x, ip);
}

long double mf_ldouble(long double x, long double* ip)
{
    return __builtin_modfl(x, ip);
}

double mf_volatile(volatile float xf, volatile double xd, volatile long double xl, float* ipf, double* ipd, long double* ipl)
{
    const float ff = __builtin_modff(xf, ipf);
    const double df = __builtin_modf(xd, ipd);
    const long double lf = __builtin_modfl(xl, ipl);
    return (double)ff + df + (double)lf;
}

double mf_convert(int n, double d, float f, float* ipf, double* ipd, long double* ipl)
{
    float f1 = 0.0f;
    long double l1 = 0.0L;
    const float a = __builtin_modff(n, &f1);
    const float b = __builtin_modff(d, ipf);
    const double c = __builtin_modf(n, ipd);
    const long double e = __builtin_modfl(n, &l1);
    const long double g = __builtin_modfl(f, ipl);
    return (double)(a + b + f1) + c + (double)(e + g + l1);
}

static int mf_x_count;
static int mf_p_count;

static float mf_take_fx(float v)
{
    mf_x_count += 1;
    return v;
}

static double mf_take_dx(double v)
{
    mf_x_count += 1;
    return v;
}

static long double mf_take_lx(long double v)
{
    mf_x_count += 1;
    return v;
}

static float* mf_take_fp(float* p)
{
    mf_p_count += 1;
    return p;
}

static double* mf_take_dp(double* p)
{
    mf_p_count += 1;
    return p;
}

static long double* mf_take_lp(long double* p)
{
    mf_p_count += 1;
    return p;
}

int mf_eval_once(float* fa, double* da, long double* la, float* out_f, double* out_d, long double* out_l)
{
    float* fp = fa;
    double* dp = da;
    long double* lp = la;
    mf_x_count = 0;
    mf_p_count = 0;
    *out_f = __builtin_modff(mf_take_fx(-3.75f), mf_take_fp(fp++));
    *out_d = __builtin_modf(mf_take_dx(-5.125), mf_take_dp(dp++));
    *out_l = __builtin_modfl(mf_take_lx(-6.5L), mf_take_lp(lp++));
    const int uneval = (int)(sizeof(__builtin_modff(mf_take_fx(1.0f), mf_take_fp(fa))) +
                             sizeof(__builtin_modf(mf_take_dx(1.0), mf_take_dp(da))) +
                             sizeof(__builtin_modfl(mf_take_lx(1.0L), mf_take_lp(la))));
    const int ptrs_ok = (fp == fa + 1) + (dp == da + 1) * 2 + (lp == la + 1) * 4;
    return mf_x_count * 10000 + mf_p_count * 1000 + ptrs_ok * 100 + uneval;
}

long double mf_discard_loop(int n, float* sum_f, double* sum_d)
{
    float sf = 0.0f;
    double sd = 0.0;
    long double sl = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        float fi = 0.0f;
        double di = 0.0;
        long double li = 0.0L;
        __builtin_modff((float)i + 0.25f, &fi);
        __builtin_modf((double)i + 0.5, &di);
        __builtin_modfl((long double)i + 0.75L, &li);
        sf += fi;
        sd += di;
        sl += li;
    }
    *sum_f = sf;
    *sum_d = sd;
    return sl;
}

long double mf_live_pairs(float a, float b, long double la, long double lb, float* out_f)
{
    float ia = 0.0f;
    float ib = 0.0f;
    long double ila = 0.0L;
    long double ilb = 0.0L;
    const float fa = __builtin_modff(a, &ia);
    const float fb = __builtin_modff(b, &ib);
    const long double fla = __builtin_modfl(la, &ila);
    const long double flb = __builtin_modfl(lb, &ilb);
    *out_f = fa + fb + ia + ib;
    return fla + flb + ila + ilb;
}

static inline __attribute__((always_inline)) float mf_inl_f(float x, float* ip)
{
    return __builtin_modff(x, ip);
}

static inline __attribute__((always_inline)) long double mf_inl_l(long double x, long double* ip)
{
    return __builtin_modfl(x, ip);
}

double mf_inlined(float x, long double lx, float* ipf, long double* ipl)
{
    return (double)mf_inl_f(x, ipf) + (double)mf_inl_l(lx, ipl);
}

double mf_shadow_and_decl(float x, long double lx, float* ipf, long double* ipl)
{
    static int modff = 10;
    static int modfl = 20;
    modff += 1;
    modfl += 1;
    const float ff = __builtin_modff(x, ipf);
    const long double lf = __builtin_modfl(lx, ipl);
    return (double)ff + (double)lf + (double)(modff + modfl);
}

float modff(float, float*);
long double modfl(long double, long double*);

double mf_both_names(float x, long double lx, float* ipf, long double* ipl)
{
    float f2 = 0.0f;
    long double l2 = 0.0L;
    return (double)(__builtin_modff(x, ipf) + modff(x, &f2) + f2) +
           (double)(__builtin_modfl(lx, ipl) + modfl(lx, &l2) + l2);
}
