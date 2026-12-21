// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Complex types (#5562): float, double and long double _Complex objects, their SysV argument and return classes,
// imaginary constants, the usual arithmetic conversions with real operands, + - * / (two complex operands multiply
// and divide through libgcc's __mul?c3/__div?c3 as clang -O0 does), == and !=, unary - + ~ !, conversions to and
// from real types and _Bool, conditions, conditional operators, compound assignment, and static, automatic and
// braced initializers, ++ and --, and __builtin_complex. complex_main.c, built by clang, calls these and prints every
// part with %a.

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

cf cx_gf = 1.5f - 2.0if;
cd cx_gd = 1.0 + 2.0i;
cl cx_gl = 3.0L - 0.5iL;
cd cx_gd_real = 4;
cd cx_garr[3] = { 1.0i, 2.0, 3.0 - 1.0j };
cd cx_gbrace = { 5.0, -6.0 };
struct CxPair cx_gpair = { 'p', 0.25f, 0.5 + 0.75i, -1.0L };
cd cx_ghex = 0x1p-2i + 0x1.8p1;
cf cx_gsuffix = 2.0fi;
cd cx_gconst = (1.0 + 2.0i) * 3.0 - 1.0i / 2.0;

cf cx_add_f(cf a, cf b) { return a + b; }
cd cx_add_d(cd a, cd b) { return a + b; }
cl cx_add_l(cl a, cl b) { return a + b; }
cf cx_mul_f(cf a, cf b) { return a * b; }
cd cx_mul_d(cd a, cd b) { return a * b; }
cl cx_mul_l(cl a, cl b) { return a * b; }
cf cx_div_f(cf a, cf b) { return a / b; }
cd cx_div_d(cd a, cd b) { return a / b; }
cl cx_div_l(cl a, cl b) { return a / b; }
cd cx_sub_rd(double a, cd b) { return a - b; }
cd cx_sub_dr(cd a, double b) { return a - b; }
cd cx_mul_rd(int a, cd b) { return a * b; }
cd cx_div_rd(double a, cd b) { return a / b; }
cd cx_div_dr(cd a, float b) { return a / b; }
cd cx_mix_fd(cf a, double b) { return a + b; }
cl cx_mix_ld(cd a, long double b) { return a * b; }
cd cx_neg(cd a) { return -a; }
cd cx_plus(cd a) { return +a; }
cd cx_conj(cd a) { return ~a; }
cl cx_neg_l(cl a) { return -a; }
int cx_not(cd a) { return !a; }
int cx_eq(cd a, cd b) { return a == b; }
int cx_ne(cf a, cd b) { return a != b; }
int cx_eq_real(cd a, double b) { return a == b; }
int cx_eq_l(cl a, cl b) { return a == b; }
_Bool cx_to_bool(cd a) { return a; }
_Bool cx_to_bool_l(cl a) { return a; }
double cx_to_double(cd a) { return a; }
int cx_to_int(cd a) { return (int)a; }
unsigned cx_to_unsigned(cl a) { return a; }
float cx_to_float(cd a) { return (float)a; }
long double cx_to_ldouble(cf a) { return a; }
cd cx_from_int(int a) { return a; }
cd cx_from_double(double a) { return (cd)a; }
cf cx_narrow(cl a) { return (cf)a; }
cl cx_widen(cf a) { return a; }
cd cx_cond(cd a, cd b) { return a ? b : -b; }
cd cx_cond_mixed(int k, cd a, double b) { return k ? a : b; }
cl cx_cond_l(int k, cl a, cd b) { return k > 0 ? a : b; }
int cx_land(cd a, cd b) { return a && b; }
int cx_lor(cd a, int b) { return b || a; }
int cx_if(cl a)
{
    int r = 0;
    if (a)
    {
        r = 1;
    }
    return r;
}
int cx_while(cd a)
{
    int n = 0;
    while (a && n < 10)
    {
        a = a - 1.0;
        n += 1;
    }
    return n;
}

cd cx_compound(cd a, cd b)
{
    cd r = a;
    r += b;
    r -= 0.5;
    r *= b;
    r /= a;
    r *= 2;
    return r;
}

double cx_compound_real(double x, cd b)
{
    x += b;
    x *= b;
    return x;
}

cd cx_locals(double x, int k)
{
    cd a = x;
    cd b = { x, (double)k };
    cf c = k + 1.0i;
    cl d = a * c;
    cd e = d;
    cd arr[3] = { a, b, 7 };
    struct CxPair p = { 'q', c, b, d };
    return e + arr[1] + arr[2] - (cd)p.l + p.f;
}

cd cx_struct(struct CxPair p) { return p.d * p.l + p.f; }
struct CxPair cx_make_pair(cd z)
{
    struct CxPair p;
    p.tag = 'm';
    p.f = (cf)z;
    p.d = z * z;
    p.l = -z;
    return p;
}

// More arguments than registers: complex values spill to the stack in their classes' order.
cd cx_many(cd a, cd b, cd c, cd d, cd e, double f, cf g, cl h, int i, cd j)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f + g + h * i - j;
}

cd cx_array_sum(const cd* p, int n)
{
    cd s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i] * (i + 1.0i);
    }
    return s;
}

// Values live in registers while complex operations, conversions and library calls run between them.
int cx_live(int a, int b, cd z, cd w)
{
    return a * 3 + (int)(z * w) + b * (int)(z / w * 10.0) + (int)((cl)z * a);
}

cd cx_global_ops(void)
{
    cx_garr[1] *= cx_gd;
    return cx_garr[1] + cx_gpair.d - cx_gl;
}

double cx_parts_sum(const cd* z)
{
    const double* p = (const double*)z;
    return p[0] * 10.0 + p[1];
}

cd cx_incdec(cd* p, cl* q)
{
    cd old = (*p)++;
    ++*p;
    --*q;
    (*q)--;
    return old + p[0];
}

cd cx_builtin(double re, double im)
{
    return __builtin_complex(re, im) * __builtin_complex(2.0, -0.0);
}

cf cx_builtin_f(float re) { return __builtin_complex(re, (float)-re); }

// Small aggregates holding complex members take register classes (#5562): float _Complex beside an int is SSE then
// INTEGER, after it the straddling part makes INTEGER then SSE, and a lone double _Complex is SSE twice. The cx_cb_*
// callbacks come from complex_main.c, built by clang, so both directions cross compilers.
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
struct CxFI cx_cb_fi(struct CxFI a, struct CxIF b, struct CxD c);
struct CxD cx_cb_d(struct CxD a, double x, struct CxFI b);
struct CxFI cx_small_fi(struct CxFI a, struct CxIF b, struct CxD c)
{
    struct CxFI r;
    r.f = a.f * b.f + (cf)c.d;
    r.k = a.k + b.k;
    return r;
}
struct CxIF cx_small_if(struct CxIF a, int bias)
{
    struct CxIF r = { a.k + bias, ~a.f };
    return r;
}
struct CxD cx_small_d(struct CxD a, struct CxD b, float s)
{
    struct CxD r = { a.d * s - b.d };
    return r;
}
cd cx_small_calls(cd z)
{
    struct CxFI fi = { (cf)z, 3 };
    struct CxIF in = { -4, (cf)(z * 2.0) };
    struct CxD d = { z + 1.0i };
    const struct CxFI r1 = cx_cb_fi(fi, in, d);
    const struct CxD r2 = cx_cb_d(d, 0.5, r1);
    return r2.d + r1.f + r1.k;
}

int cx_sizes(void)
{
    return (int)(sizeof(cf) + sizeof(cd) * 100 + sizeof(cl) * 10000 + _Alignof(cl) * 1000000 +
                 sizeof(cx_gd + 1.0f) * 100000000 + sizeof(1.0fi) * 10);
}
