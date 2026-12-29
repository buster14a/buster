// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU __builtin_sincosf, __builtin_sincos and __builtin_sincosl through the shared typed library path (#6878).
// sincos_builtins_main.c calls the functions and prints both written sine and cosine outputs.
#if !__has_builtin(__builtin_sincos) || !__has_builtin(__builtin_sincosf) || !__has_builtin(__builtin_sincosl)
#error "sincos family builtins missing from __has_builtin"
#endif

#define SAME(a, b) _Generic((__typeof__(a)*)0, __typeof__(b)*: 1, default: 0)
_Static_assert(_Generic(__builtin_sincosf(0.5f, (float*)0, (float*)0), int: 0, float: 0, double: 0, default: 1), "sincosf void");
_Static_assert(_Generic(__builtin_sincos(0.5, (double*)0, (double*)0), int: 0, float: 0, double: 0, default: 1), "sincos void");
_Static_assert(_Generic(__builtin_sincosl(0.5L, (long double*)0, (long double*)0), int: 0, float: 0, double: 0, long double: 0, default: 1), "sincosl void");
_Static_assert(SAME(__typeof__(__builtin_sincosf(0.5f, (float*)0, (float*)0)), void), "sincosf result void");
_Static_assert(SAME(__typeof__(__builtin_sincos(0.5, (double*)0, (double*)0)), void), "sincos result void");
_Static_assert(SAME(__typeof__(__builtin_sincosl(0.5L, (long double*)0, (long double*)0)), void), "sincosl result void");

#ifndef __clang__
_Static_assert(SAME(__typeof__(__builtin_sincosf), void(float, float*, float*)) &&
                   !SAME(__typeof__(__builtin_sincosf), void(float, double*, float*)) &&
                   !SAME(__typeof__(__builtin_sincosf), void(float, float*, double*)),
               "sincosf signature");
_Static_assert(SAME(__typeof__(__builtin_sincos), void(double, double*, double*)) &&
                   !SAME(__typeof__(__builtin_sincos), void(double, long double*, double*)) &&
                   !SAME(__typeof__(__builtin_sincos), void(double, double*, long double*)),
               "sincos signature");
_Static_assert(SAME(__typeof__(__builtin_sincosl), void(long double, long double*, long double*)) &&
                   !SAME(__typeof__(__builtin_sincosl), void(long double, double*, long double*)) &&
                   !SAME(__typeof__(__builtin_sincosl), void(long double, long double*, double*)),
               "sincosl signature");
#endif

void sc_float(float x, float* sp, float* cp)
{
    __builtin_sincosf(x, sp, cp);
}

void sc_double(double x, double* sp, double* cp)
{
    __builtin_sincos(x, sp, cp);
}

void sc_ldouble(long double x, long double* sp, long double* cp)
{
    __builtin_sincosl(x, sp, cp);
}

void sc_volatile(volatile float xf, volatile double xd, volatile long double xl,
                 float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    __builtin_sincosf(xf, sf, cf);
    __builtin_sincos(xd, sd, cd);
    __builtin_sincosl(xl, sl, cl);
}

void sc_convert(int n, float f, double d,
                float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    float sf1 = 0.0f;
    float cf1 = 0.0f;
    double sd1 = 0.0;
    double cd1 = 0.0;
    long double sl1 = 0.0L;
    long double cl1 = 0.0L;
    __builtin_sincosf(n, &sf1, &cf1);
    __builtin_sincosf(d, sf, cf);
    *sf += sf1;
    *cf += cf1;
    __builtin_sincos(n, &sd1, &cd1);
    __builtin_sincos(f, sd, cd);
    *sd += sd1;
    *cd += cd1;
    __builtin_sincosl(n, &sl1, &cl1);
    __builtin_sincosl(f, sl, cl);
    *sl += sl1;
    *cl += cl1;
}

static int sc_x_count;
static int sc_s_count;
static int sc_c_count;

static float sc_take_fx(float v)
{
    sc_x_count += 1;
    return v;
}

static double sc_take_dx(double v)
{
    sc_x_count += 1;
    return v;
}

static long double sc_take_lx(long double v)
{
    sc_x_count += 1;
    return v;
}

static float* sc_take_fsp(float* p)
{
    sc_s_count += 1;
    return p;
}

static float* sc_take_fcp(float* p)
{
    sc_c_count += 1;
    return p;
}

static double* sc_take_dsp(double* p)
{
    sc_s_count += 1;
    return p;
}

static double* sc_take_dcp(double* p)
{
    sc_c_count += 1;
    return p;
}

static long double* sc_take_lsp(long double* p)
{
    sc_s_count += 1;
    return p;
}

static long double* sc_take_lcp(long double* p)
{
    sc_c_count += 1;
    return p;
}

int sc_eval_once(float* fsa, float* fca, double* dsa, double* dca, long double* lsa, long double* lca)
{
    float* fsp = fsa;
    float* fcp = fca;
    double* dsp = dsa;
    double* dcp = dca;
    long double* lsp = lsa;
    long double* lcp = lca;
    sc_x_count = 0;
    sc_s_count = 0;
    sc_c_count = 0;
    __builtin_sincosf(sc_take_fx(0.25f), sc_take_fsp(fsp++), sc_take_fcp(fcp++));
    __builtin_sincos(sc_take_dx(0.25), sc_take_dsp(dsp++), sc_take_dcp(dcp++));
    __builtin_sincosl(sc_take_lx(0.25L), sc_take_lsp(lsp++), sc_take_lcp(lcp++));
    const int uneval =
        _Generic(__builtin_sincosf(sc_take_fx(1.0f), sc_take_fsp(fsa), sc_take_fcp(fca)), int: 0, default: 1) +
        _Generic(__builtin_sincos(sc_take_dx(1.0), sc_take_dsp(dsa), sc_take_dcp(dca)), int: 0, default: 2) +
        _Generic(__builtin_sincosl(sc_take_lx(1.0L), sc_take_lsp(lsa), sc_take_lcp(lca)), int: 0, default: 4);
    const int ptrs_ok = (fsp == fsa + 1) + (fcp == fca + 1) * 2 +
                        (dsp == dsa + 1) * 4 + (dcp == dca + 1) * 8 +
                        (lsp == lsa + 1) * 16 + (lcp == lca + 1) * 32;
    return sc_x_count * 100000 + sc_s_count * 10000 + sc_c_count * 1000 + ptrs_ok * 10 + uneval;
}

double sc_void_forms(int pick, float xf, double xd, long double xl,
                     float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    (void)__builtin_sincosf(xf, sf, cf);
    const double dsum = (__builtin_sincos(xd, sd, cd), *sd + *cd);
    pick ? __builtin_sincosl(xl, sl, cl) : __builtin_sincosl(-xl, sl, cl);
    return dsum + (double)(*sf + *cf) + (double)(*sl + *cl);
}

long double sc_loop(int n, float* sum_f, double* sum_d)
{
    float sf_acc = 0.0f;
    double sd_acc = 0.0;
    long double sl_acc = 0.0L;
    for (int i = 0; i < n; i += 1)
    {
        float fs = 0.0f;
        float fc = 0.0f;
        double ds = 0.0;
        double dc = 0.0;
        long double ls = 0.0L;
        long double lc = 0.0L;
        __builtin_sincosf((float)i * 0.125f, &fs, &fc);
        __builtin_sincos((double)i * 0.125, &ds, &dc);
        __builtin_sincosl((long double)i * 0.125L, &ls, &lc);
        sf_acc += fs + fc;
        sd_acc += ds + dc;
        sl_acc += ls + lc;
    }
    *sum_f = sf_acc;
    *sum_d = sd_acc;
    return sl_acc;
}

long double sc_live_pairs(float af, float bf, double ad, double bd, long double al, long double bl,
                          float* out_f, double* out_d)
{
    float fsa = 0.0f;
    float fca = 0.0f;
    float fsb = 0.0f;
    float fcb = 0.0f;
    double dsa = 0.0;
    double dca = 0.0;
    double dsb = 0.0;
    double dcb = 0.0;
    long double lsa = 0.0L;
    long double lca = 0.0L;
    long double lsb = 0.0L;
    long double lcb = 0.0L;
    __builtin_sincosf(af, &fsa, &fca);
    __builtin_sincosf(bf, &fsb, &fcb);
    __builtin_sincos(ad, &dsa, &dca);
    __builtin_sincos(bd, &dsb, &dcb);
    __builtin_sincosl(al, &lsa, &lca);
    __builtin_sincosl(bl, &lsb, &lcb);
    *out_f = fsa + fca + fsb + fcb;
    *out_d = dsa + dca + dsb + dcb;
    return lsa + lca + lsb + lcb;
}

static inline __attribute__((always_inline)) void sc_inl_f(float x, float* sp, float* cp)
{
    __builtin_sincosf(x, sp, cp);
}

static inline __attribute__((always_inline)) void sc_inl_d(double x, double* sp, double* cp)
{
    __builtin_sincos(x, sp, cp);
}

static inline __attribute__((always_inline)) void sc_inl_l(long double x, long double* sp, long double* cp)
{
    __builtin_sincosl(x, sp, cp);
}

void sc_inlined(float xf, double xd, long double xl,
                float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    sc_inl_f(xf, sf, cf);
    sc_inl_d(xd, sd, cd);
    sc_inl_l(xl, sl, cl);
}

int sc_shadow_local(float xf, double xd, long double xl,
                    float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    static int sincosf = 10;
    static int sincos = 20;
    static int sincosl = 30;
    sincosf += 1;
    sincos += 1;
    sincosl += 1;
    __builtin_sincosf(xf, sf, cf);
    __builtin_sincos(xd, sd, cd);
    __builtin_sincosl(xl, sl, cl);
    return sincosf + sincos + sincosl;
}

void sincosf(float, float*, float*);
void sincos(double, double*, double*);
void sincosl(long double, long double*, long double*);

double sc_both_names(float xf, double xd, long double xl,
                     float* sf, float* cf, double* sd, double* cd, long double* sl, long double* cl)
{
    float sf2 = 0.0f;
    float cf2 = 0.0f;
    double sd2 = 0.0;
    double cd2 = 0.0;
    long double sl2 = 0.0L;
    long double cl2 = 0.0L;
    __builtin_sincosf(xf, sf, cf);
    sincosf(xf, &sf2, &cf2);
    __builtin_sincos(xd, sd, cd);
    sincos(xd, &sd2, &cd2);
    __builtin_sincosl(xl, sl, cl);
    sincosl(xl, &sl2, &cl2);
    return (double)(sf2 + cf2) + sd2 + cd2 + (double)(sl2 + cl2);
}

// Null pointer constants are compile-time valid for pointer parameters; guarded so they are never dereferenced.
int sc_null_ok(int run, float xf, double xd, long double xl)
{
    if (run)
    {
        __builtin_sincosf(xf, 0, (void*)0);
        __builtin_sincos(xd, (double*)0, 0);
        __builtin_sincosl(xl, (void*)0, (long double*)0);
    }
    return run;
}
