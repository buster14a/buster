// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for complex.c (#5562): prints every part of every result with %a, so a wrong ABI class, rounding or
// signed zero shows as a difference from clang's build.
#include <math.h>
#include <stdio.h>

typedef float _Complex cf;
typedef double _Complex cd;
typedef long double _Complex cl;

struct CxPair
{
    char tag;
    cf f;
    cd d;
    cl l;
};

extern cf cx_gf;
extern cd cx_gd;
extern cl cx_gl;
extern cd cx_gd_real;
extern cd cx_garr[3];
extern cd cx_gbrace;
extern struct CxPair cx_gpair;
extern cd cx_ghex;
extern cf cx_gsuffix;
extern cd cx_gconst;

cf cx_add_f(cf, cf);
cd cx_add_d(cd, cd);
cl cx_add_l(cl, cl);
cf cx_mul_f(cf, cf);
cd cx_mul_d(cd, cd);
cl cx_mul_l(cl, cl);
cf cx_div_f(cf, cf);
cd cx_div_d(cd, cd);
cl cx_div_l(cl, cl);
cd cx_sub_rd(double, cd);
cd cx_sub_dr(cd, double);
cd cx_mul_rd(int, cd);
cd cx_div_rd(double, cd);
cd cx_div_dr(cd, float);
cd cx_mix_fd(cf, double);
cl cx_mix_ld(cd, long double);
cd cx_neg(cd);
cd cx_plus(cd);
cd cx_conj(cd);
cl cx_neg_l(cl);
int cx_not(cd);
int cx_eq(cd, cd);
int cx_ne(cf, cd);
int cx_eq_real(cd, double);
int cx_eq_l(cl, cl);
_Bool cx_to_bool(cd);
_Bool cx_to_bool_l(cl);
double cx_to_double(cd);
int cx_to_int(cd);
unsigned cx_to_unsigned(cl);
float cx_to_float(cd);
long double cx_to_ldouble(cf);
cd cx_from_int(int);
cd cx_from_double(double);
cf cx_narrow(cl);
cl cx_widen(cf);
cd cx_cond(cd, cd);
cd cx_cond_mixed(int, cd, double);
cl cx_cond_l(int, cl, cd);
int cx_land(cd, cd);
int cx_lor(cd, int);
int cx_if(cl);
int cx_while(cd);
cd cx_compound(cd, cd);
double cx_compound_real(double, cd);
cd cx_locals(double, int);
cd cx_struct(struct CxPair);
struct CxPair cx_make_pair(cd);
cd cx_many(cd, cd, cd, cd, cd, double, cf, cl, int, cd);
cd cx_array_sum(const cd*, int);
int cx_live(int, int, cd, cd);
cd cx_global_ops(void);
double cx_parts_sum(const cd*);
cd cx_incdec(cd*, cl*);
cd cx_builtin(double, double);
cf cx_builtin_f(float);
struct CxFI
{
    cf f;
    int k;
};
struct CxIF
{
    int k;
    cf f;
};
struct CxD
{
    cd d;
};
struct CxFI cx_small_fi(struct CxFI, struct CxIF, struct CxD);
struct CxIF cx_small_if(struct CxIF, int);
struct CxD cx_small_d(struct CxD, struct CxD, float);
cd cx_small_calls(cd);
int cx_sizes(void);

struct CxFI cx_cb_fi(struct CxFI a, struct CxIF b, struct CxD c)
{
    struct CxFI r = { a.f - b.f * (cf)c.d, a.k * 10 + b.k };
    return r;
}

struct CxD cx_cb_d(struct CxD a, double x, struct CxFI b)
{
    struct CxD r = { a.d * x + b.f + b.k };
    return r;
}

static cf mkf(float re, float im)
{
    union
    {
        cf z;
        float p[2];
    } u = { .p = { re, im } };
    return u.z;
}

static cd mkd(double re, double im)
{
    union
    {
        cd z;
        double p[2];
    } u = { .p = { re, im } };
    return u.z;
}

static cl mkl(long double re, long double im)
{
    union
    {
        cl z;
        long double p[2];
    } u = { .p = { re, im } };
    return u.z;
}

static void pf(const char* s, cf z)
{
    union
    {
        cf z;
        float p[2];
    } u = { z };
    printf("%s %a %a\n", s, (double)u.p[0], (double)u.p[1]);
}

static void pd(const char* s, cd z)
{
    union
    {
        cd z;
        double p[2];
    } u = { z };
    printf("%s %a %a\n", s, u.p[0], u.p[1]);
}

static void pl(const char* s, cl z)
{
    union
    {
        cl z;
        long double p[2];
    } u = { z };
    printf("%s %La %La\n", s, u.p[0], u.p[1]);
}

int main(void)
{
    const cf f1 = mkf(1.5f, -2.25f);
    const cf f2 = mkf(0.5f, 3.0f);
    const cd d1 = mkd(1.0, 2.0);
    const cd d2 = mkd(3.0, -4.0);
    const cd dz = mkd(-0.0, 0.0);
    const cd dinf = mkd(INFINITY, INFINITY);
    const cd dnan = mkd(NAN, 1.0);
    const cl l1 = mkl(1.0L, 2.0L);
    const cl l2 = mkl(0.5L, -3.0L);
    pf("gf", cx_gf);
    pd("gd", cx_gd);
    pl("gl", cx_gl);
    pd("gd_real", cx_gd_real);
    pd("garr0", cx_garr[0]);
    pd("garr1", cx_garr[1]);
    pd("garr2", cx_garr[2]);
    pd("gbrace", cx_gbrace);
    printf("gpair %c\n", cx_gpair.tag);
    pf("gpair.f", cx_gpair.f);
    pd("gpair.d", cx_gpair.d);
    pl("gpair.l", cx_gpair.l);
    pd("ghex", cx_ghex);
    pf("gsuffix", cx_gsuffix);
    pd("gconst", cx_gconst);
    pf("add_f", cx_add_f(f1, f2));
    pd("add_d", cx_add_d(d1, d2));
    pl("add_l", cx_add_l(l1, l2));
    pf("mul_f", cx_mul_f(f1, f2));
    pd("mul_d", cx_mul_d(d1, d2));
    pd("mul_inf", cx_mul_d(dinf, mkd(0.0, 1.0)));
    pd("mul_nan", cx_mul_d(dnan, d1));
    pl("mul_l", cx_mul_l(l1, l2));
    pf("div_f", cx_div_f(f1, f2));
    pd("div_d", cx_div_d(d1, d2));
    pd("div_zero", cx_div_d(d1, dz));
    pl("div_l", cx_div_l(l1, l2));
    pd("sub_rd", cx_sub_rd(2.0, dz));
    pd("sub_dr", cx_sub_dr(dz, 0.0));
    pd("mul_rd", cx_mul_rd(-3, d1));
    pd("div_rd", cx_div_rd(2.0, d2));
    pd("div_dr", cx_div_dr(d2, 4.0f));
    pd("mix_fd", cx_mix_fd(f1, 0.1));
    pl("mix_ld", cx_mix_ld(d1, 0.1L));
    pd("neg", cx_neg(d1));
    pd("neg_zero", cx_neg(dz));
    pd("plus", cx_plus(d2));
    pd("conj", cx_conj(d1));
    pl("neg_l", cx_neg_l(l2));
    printf("not %d %d %d\n", cx_not(d1), cx_not(dz), cx_not(dnan));
    printf("eq %d %d %d %d\n", cx_eq(d1, d1), cx_eq(d1, d2), cx_eq(dnan, dnan), cx_eq(dz, mkd(0.0, -0.0)));
    printf("ne %d %d\n", cx_ne(mkf(1.0f, 2.0f), d1), cx_ne(f1, d2));
    printf("eq_real %d %d\n", cx_eq_real(mkd(2.0, 0.0), 2.0), cx_eq_real(mkd(2.0, 1.0), 2.0));
    printf("eq_l %d %d\n", cx_eq_l(l1, l1), cx_eq_l(l1, l2));
    printf("to_bool %d %d %d %d\n", cx_to_bool(d1), cx_to_bool(dz), cx_to_bool(mkd(0.0, 1.0)), cx_to_bool(dnan));
    printf("to_bool_l %d %d\n", cx_to_bool_l(l1), cx_to_bool_l(mkl(0.0L, 0.0L)));
    printf("to_double %a to_int %d to_unsigned %u to_float %a to_ldouble %La\n", cx_to_double(d2), cx_to_int(d2),
           cx_to_unsigned(mkl(7.9L, 1.0L)), (double)cx_to_float(mkd(0.1, 5.0)), cx_to_ldouble(f1));
    pd("from_int", cx_from_int(-7));
    pd("from_double", cx_from_double(-0.0));
    pf("narrow", cx_narrow(mkl(0.1L, 1e-50L)));
    pl("widen", cx_widen(f2));
    pd("cond", cx_cond(d1, d2));
    pd("cond0", cx_cond(dz, d2));
    pd("cond_mixed1", cx_cond_mixed(1, d1, 9.0));
    pd("cond_mixed0", cx_cond_mixed(0, d1, 9.0));
    pl("cond_l1", cx_cond_l(1, l1, d2));
    pl("cond_l0", cx_cond_l(0, l1, d2));
    printf("land %d %d lor %d %d\n", cx_land(d1, d2), cx_land(d1, dz), cx_lor(dz, 0), cx_lor(d1, 0));
    printf("if %d %d while %d\n", cx_if(l1), cx_if(mkl(0.0L, -0.0L)), cx_while(mkd(3.0, 0.0)));
    pd("compound", cx_compound(d1, d2));
    printf("compound_real %a\n", cx_compound_real(1.5, d2));
    pd("locals", cx_locals(1.25, 3));
    const struct CxPair p = { 's', f2, d2, l2 };
    pd("struct", cx_struct(p));
    const struct CxPair q = cx_make_pair(d1);
    printf("pair %c\n", q.tag);
    pf("pair.f", q.f);
    pd("pair.d", q.d);
    pl("pair.l", q.l);
    pd("many", cx_many(d1, d2, d1, d2, d1, 0.5, f1, l1, 3, d2));
    const cd arr[4] = { d1, d2, dz, mkd(0.5, 0.25) };
    pd("array_sum", cx_array_sum(arr, 4));
    printf("live %d\n", cx_live(5, 7, d1, d2));
    pd("global_ops", cx_global_ops());
    printf("parts_sum %a\n", cx_parts_sum(&cx_gd));
    cd inc = d2;
    cl dec = l1;
    pd("incdec", cx_incdec(&inc, &dec));
    pd("inc", inc);
    pl("dec", dec);
    pd("builtin", cx_builtin(1.5, -2.5));
    pf("builtin_f", cx_builtin_f(0.75f));
    const struct CxFI sfi = { f1, 7 };
    const struct CxIF sif = { -3, f2 };
    const struct CxD sd = { d2 };
    const struct CxFI rfi = cx_small_fi(sfi, sif, sd);
    pf("small_fi.f", rfi.f);
    printf("small_fi.k %d\n", rfi.k);
    const struct CxIF rif = cx_small_if(sif, 11);
    printf("small_if.k %d\n", rif.k);
    pf("small_if.f", rif.f);
    pd("small_d", cx_small_d(sd, (struct CxD){ d1 }, 1.5f).d);
    pd("small_calls", cx_small_calls(d1));
    printf("sizes %d\n", cx_sizes());
    return 0;
}
