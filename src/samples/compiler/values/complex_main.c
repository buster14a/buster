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
extern double cx_greal;
extern double cx_gimag;
extern float cx_gimag_f;
extern long double cx_greal_l;
extern long double cx_gimag_l;
extern double cx_gimag_real;
extern double cx_greal_real;
extern int cx_gimag_int;
extern int cx_greal_int;
extern double cx_gfold;
extern double cx_gshort;
extern cd cx_gparts;
extern cd cx_gbraced_parts;
extern cd cx_gaddr;
extern double *cx_gpart_real;
extern double *cx_gpart_imag;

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
double cx_real(cd);
double cx_imag(cd);
float cx_real_f(cf);
float cx_imag_f(cf);
long double cx_real_l(cl);
long double cx_imag_l(cl);
double cx_real_real(double);
double cx_imag_real(double);
double cx_imag_side_effect(double);
float cx_imag_float(float);
long double cx_imag_ldouble(long double);
long cx_imag_long(long);
int cx_real_int(int);
int cx_imag_bool(_Bool);
double cx_real_lv(double);
double cx_real_addr(double);
cd cx_set_parts(cd, double, double);
cf cx_set_parts_f(cf, float, float);
cl cx_set_parts_l(cl, long double, long double);
cd cx_compound_parts(cd, double);
cd cx_inc_parts(cd);
double cx_part_addr(cd);
cd cx_part_addr_member(struct CxPair*);
double cx_nested(cd);
double cx_short_spellings(cd);
int cx_part_cond(cd);
double cx_rvalue_parts(cd, cd);
double cx_precedence(cd);
double cx_real_builtin(double, double);
double cx_imag_builtin(double, double);
int cx_generic_parts(cd, cf);
long cx_part_sizes(void);
int cx_part_align(void);
double cx_global_set(cd);
cd cx_local_static(void);
double cx_member_parts(const struct CxPair*, cd*);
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
    pd("greal", mkd(cx_greal, cx_gimag));
    pf("gimag_f", mkf(cx_gimag_f, 0.0f));
    pl("gpart_l", mkl(cx_greal_l, cx_gimag_l));
    pd("gimag_real", mkd(cx_gimag_real, cx_greal_real));
    printf("gints %d %d %a %a %d %d\n", cx_gimag_int, cx_greal_int, cx_gfold, cx_gshort, cx_part_cond(d1), cx_part_cond(dz));
    pd("gbraced_parts", cx_gbraced_parts);
    *cx_gpart_real = 7.25;
    *cx_gpart_imag = -8.5;
    pd("gpart_addr", cx_gaddr);
    printf("short %a\n", cx_short_spellings(d2));
    printf("parts_r %a %a %a %a %La %La\n", cx_real(d1), cx_imag(d1), (double)cx_real_f(f1), (double)cx_imag_f(f1),
           cx_real_l(l1), cx_imag_l(l1));
    printf("real_ops %a %a %a %La %ld %d %d\n", cx_real_real(2.5), cx_imag_real(2.5), (double)cx_imag_float(2.5f),
           cx_imag_ldouble(2.5L), cx_imag_long(7L), cx_real_int(7), cx_imag_bool(1));
    printf("real_side %a\n", cx_imag_side_effect(1.25));
    printf("real_lv %a %a\n", cx_real_lv(1.0), cx_real_addr(1.0));
    pd("set_parts", cx_set_parts(d1, 8.5, -9.25));
    pf("set_parts_f", cx_set_parts_f(f1, -2.5f, 3.75f));
    pl("set_parts_l", cx_set_parts_l(l1, 6.25L, -7.5L));
    pd("compound_parts", cx_compound_parts(d1, 3.0));
    pd("inc_parts", cx_inc_parts(d2));
    printf("part_addr %a\n", cx_part_addr(d2));
    struct CxPair mp = p;
    pd("part_addr_member", cx_part_addr_member(&mp));
    printf("nested %a rvalue %a precedence %a builtin %a %a\n", cx_nested(d2), cx_rvalue_parts(d1, d2), cx_precedence(d2),
           cx_real_builtin(1.5, -2.5), cx_imag_builtin(1.5, -2.5));
    printf("generic_parts %d sizes %ld align %d\n", cx_generic_parts(d1, f1), cx_part_sizes(), cx_part_align());
    printf("global_set %a\n", cx_global_set(d2));
    pd("gparts", cx_gparts);
    pd("local_static", cx_local_static());
    cd parr[2] = { d1, d2 };
    printf("member_parts %a\n", cx_member_parts(&p, parr));
    pd("parr1", parr[1]);
    printf("sizes %d\n", cx_sizes());
    return 0;
}
