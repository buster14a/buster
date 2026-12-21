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

// GNU __real__/__imag__ (#5562): folded constants and integer constant expressions.
double cx_greal = __real__ (1.5 - 2.25i);
double cx_gimag = __imag__ (1.5 - 2.25i);
float cx_gimag_f = __imag__ (1.5f + 2.75iF);
long double cx_greal_l = __real__ (1.5L - 2.75iL);
long double cx_gimag_l = __imag__ (1.5L - 2.75iL);
double cx_gimag_real = __imag__ 3.5;
double cx_greal_real = __real__ -3.5;
int cx_gimag_int = __imag__ 7;
int cx_greal_int = __real__ 7;
double cx_gfold = __real__ (1.0 + 2.0i) * 4.0 - __imag__ (1.0 + 2.0i);
double cx_gshort = __real (3.0 + 4.0i) + __imag (3.0 + 4.0i);
cd cx_gparts = 1.0 + 2.0i;
cd cx_gbraced_parts = { __real__ (4.0 + 5.0i), __imag__ (4.0 + 5.0i) };
cd cx_gaddr = 1.5 - 2.5i;
double *cx_gpart_real = &__real__ cx_gaddr;
double *cx_gpart_imag = &__imag__ cx_gaddr;
_Static_assert(__real__ 9 == 9, "real part of an integer constant");
_Static_assert(__imag__ 9 == 0, "imaginary part of an integer constant");
enum
{
    CX_E_REAL = __real__ 7,
    CX_E_IMAG = __imag__ 7,
};
int cx_garr_dim[__real__ 3];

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

// GNU __real__/__imag__: parts of complex rvalues and lvalues, whole real operands and zero imaginary parts, lvalue
// writes and addresses, nested operators, casts through the operators and their use in constant expressions.
double cx_real(cd z) { return __real__ z; }
double cx_imag(cd z) { return __imag__ z; }
float cx_real_f(cf z) { return __real__ z; }
float cx_imag_f(cf z) { return __imag__ z; }
long double cx_real_l(cl z) { return __real__ z; }
long double cx_imag_l(cl z) { return __imag__ z; }
double cx_real_real(double x) { return __real__ x; }
double cx_imag_real(double x) { return __imag__ x; }
double cx_imag_side_effect(double x)
{
    double y = x;
    const double old = __imag__ y++;
    const double assigned = __imag__ (y += 2.5);
    return old * 100.0 + assigned * 10.0 + y;
}
float cx_imag_float(float x) { return __imag__ x; }
long double cx_imag_ldouble(long double x) { return __imag__ x; }
long cx_imag_long(long x) { return __imag__ x; }
int cx_real_int(int x) { return __real__ x; }
int cx_imag_bool(_Bool b) { return __imag__ b; }
double cx_real_lv(double x)
{
    __real__ x = 2.5;
    return x;
}
double cx_real_addr(double x)
{
    double *p = &__real__ x;
    *p = 3.5;
    return x;
}
cd cx_set_parts(cd z, double re, double im)
{
    __real__ z = re;
    __imag__ z = im;
    return z;
}
cf cx_set_parts_f(cf z, float re, float im)
{
    __real__ z = re;
    __imag__ z = im;
    return z;
}
cl cx_set_parts_l(cl z, long double re, long double im)
{
    __real__ z = re;
    __imag__ z = im;
    return z;
}
cd cx_compound_parts(cd z, double a)
{
    __real__ z += a;
    __imag__ z *= a;
    __real__ z /= 2.0;
    return z;
}
cd cx_inc_parts(cd z)
{
    cd old = __real__ z++;
    --__imag__ z;
    __real__ z--;
    return old + z;
}
double cx_part_addr(cd z)
{
    double *p = &__real__ z;
    double *q = &__imag__ z;
    *p = 1.5;
    *q = -3.5;
    return __real__ z * 10.0 + __imag__ z;
}
cd cx_part_addr_member(struct CxPair* p)
{
    double *q = &__imag__ p->d;
    *q = 4.5;
    return p->d;
}
double cx_nested(cd z) { return __real__ __imag__ z + __imag__ __real__ z; }
double cx_short_spellings(cd z) { return __real z * 10.0 + __imag z; }
int cx_part_cond(cd z) { return __real__ z && __imag__ z; }
double cx_rvalue_parts(cd a, cd b) { return __real__ (a * b) + __imag__ (a / b) + __real__ (a + b) - __imag__ (a - b); }
double cx_precedence(cd z) { return __imag__ z * 3.0 + __real__ z / 2.0; }
double cx_real_builtin(double re, double im) { return __real__ __builtin_complex(re, im); }
double cx_imag_builtin(double re, double im) { return __imag__ __builtin_complex(re, im); }
int cx_generic_parts(cd z, cf f)
{
    return _Generic(__real__ z, double: 1, default: 0) + _Generic(__imag__ z, double: 2, default: 0) * 10 +
           _Generic(__real__ f, float: 1, default: 0) + _Generic(__imag__ f, float: 2, default: 0) * 10 +
           _Generic(__real__ 1.0, double: 1, default: 0) + _Generic(__imag__ 1.0, double: 2, default: 0) * 10;
}
long cx_part_sizes(void)
{
    return (long)sizeof(__real__ cx_gd) + (long)sizeof(__imag__ cx_gd) * 10 + (long)sizeof(__real__ cx_gf) * 100 +
           (long)sizeof(__imag__ cx_gf) * 1000;
}
int cx_part_align(void)
{
    return (int)(_Alignof(__real__ cx_gd) + _Alignof(__imag__ cx_gl) * 10 + CX_E_REAL * 100 + CX_E_IMAG * 1000 +
                 (int)(sizeof(cx_garr_dim) / sizeof(cx_garr_dim[0])) * 10000);
}
double cx_global_set(cd z)
{
    __real__ cx_gparts = __real__ z;
    __imag__ cx_gparts = __imag__ z;
    return __real__ cx_gparts + __imag__ cx_gparts;
}
cd cx_local_static(void)
{
    static double sre = __real__ (4.0 + 5.0i);
    static double sim = __imag__ (4.0 + 5.0i);
    static double srealimag = __imag__ 9.0;
    static int si = __imag__ 9;
    return sre + sim * 10.0 + srealimag * 100.0 + si;
}
double cx_member_parts(const struct CxPair* p, cd* arr)
{
    const double a = __real__ p->d;
    const double b = __imag__ p->f;
    __real__ arr[1] = 5.5;
    __imag__ arr[1] = -6.5;
    return a + b * 10.0 + __real__ arr[1] * 100.0 + __imag__ arr[1] * 1000.0;
}

int cx_sizes(void)
{
    return (int)(sizeof(cf) + sizeof(cd) * 100 + sizeof(cl) * 10000 + _Alignof(cl) * 1000000 +
                 sizeof(cx_gd + 1.0f) * 100000000 + sizeof(1.0fi) * 10);
}
