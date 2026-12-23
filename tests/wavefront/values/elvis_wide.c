// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU `a ?: b` with an `a` that has no register of its own: __int128, long double, __float128 and complex (#6111). `a` is
// read once, a nonzero one (NaN is, -0.0 isn't, either half or part is enough) is the result, and both arms take their
// common type. elvis_wide_main.c prints the values.
typedef __int128 S;
typedef unsigned __int128 U;
typedef long double L;
typedef __float128 Q;
typedef _Complex float CF;
typedef _Complex double CD;
typedef _Complex long double CL;

// The result in its own type R, from parameters, from memory, and from a call that must run once; and as a condition.
#define VALUES(NAME, A, B, R) \
    A NAME##_next(int* calls); \
    void NAME##_value(R* out, A a, B b) { *out = a ?: b; } \
    void NAME##_memory(R* out, const A* a, const B* b, long i) { out[i] = a[i] ?: b[i]; } \
    void NAME##_volatile(R* out, volatile A* a, B b) { *out = *a ?: b; } \
    void NAME##_once(R* out, int* calls, B b) { *out = NAME##_next(calls) ?: b; } \
    void NAME##_step(R* out, const A** a, B b) { *out = *(*a)++ ?: b; } \
    void NAME##_chain(R* out, A a, A second, B b) { *out = a ?: second ?: b; } \
    int NAME##_test(A a, B b) { return (a ?: b) ? 3 : 4; }

#define PAIR(NAME, A, B, R) \
    VALUES(NAME, A, B, R) \
    int NAME##_type(A a, B b) { return _Generic(a ?: b, R: 1, default: 2) + 10 * (int)sizeof(a ?: b); }

// sizeof and _Generic of these take a wrong type (#6165).
#define MIXED(NAME, A, B, R) \
    VALUES(NAME, A, B, R) \
    int NAME##_type(A a, B b) { return 0; }

PAIR(s_s, S, S, S)
PAIR(s_u, S, U, U)
PAIR(u_s, U, S, U)
PAIR(s_int, S, int, S)
PAIR(u_int, U, int, U)
PAIR(s_ulong, S, unsigned long, S)
PAIR(s_bool, S, _Bool, S)
PAIR(s_float, S, float, float)
PAIR(u_double, U, double, double)
PAIR(s_ldouble, S, L, L)
PAIR(s_quad, S, Q, Q)
PAIR(s_cdouble, S, CD, CD)
PAIR(l_l, L, L, L)
PAIR(l_int, L, int, L)
PAIR(l_double, L, double, L)
PAIR(l_s, L, S, L)
PAIR(l_quad, L, Q, Q)
MIXED(l_cfloat, L, CF, CL)
PAIR(q_q, Q, Q, Q)
PAIR(q_int, Q, int, Q)
PAIR(q_double, Q, double, Q)
PAIR(q_s, Q, S, Q)
PAIR(q_ldouble, Q, L, Q)
PAIR(cf_cf, CF, CF, CF)
PAIR(cf_int, CF, int, CF)
MIXED(cf_double, CF, double, CD)
MIXED(cf_ldouble, CF, L, CL)
PAIR(cd_cd, CD, CD, CD)
PAIR(cd_float, CD, float, CD)
PAIR(cd_s, CD, S, CD)
MIXED(cd_cl, CD, CL, CL)
PAIR(cl_cl, CL, CL, CL)
PAIR(cl_int, CL, int, CL)
PAIR(cl_cf, CL, CF, CL)
PAIR(int_s, int, S, S)
PAIR(double_l, double, L, L)
PAIR(float_q, float, Q, Q)
MIXED(double_cf, double, CF, CD)

// Values wait in registers and in the frame while the conditional tests and converts, which may call libgcc.
#define WAITING(NAME, A, B) \
    long NAME##_waiting(long a, long b, A x, B y) \
    { \
        return (a + 1) ^ ((b ^ 3) + ((a - b) * ((a | 5) + ((b & 9) - ((a ^ b) + ((a & 12) ^ ((b | 1) + (long)(x ?: y)))))))); \
    } \
    long NAME##_left(long a, long b, A x, B y) { return ((long)(x ?: y) + a) * (b - (long)(x ?: 3)) + (a ^ (long)(x ?: y)); }

WAITING(s_double, S, double)
WAITING(l_int, L, int)
WAITING(q_long, Q, long)
WAITING(u_ldouble, U, L)

double wide_mix(int tag, L l, S s, double d);
double arguments(S s, L l, Q q, double d)
{
    const double first = wide_mix(3, l ?: d, s ?: (S)5 << 66, (double)(q ?: l));
    const double second = wide_mix(4, s ?: l, l ?: 1, d ?: 2);
    return first + second;
}

// Constant conditions, and one in a loop, whose slot is written again each time.
S constant(int x) { return ((S)0 ?: x) + ((S)5 << 70 ?: x) * 3 + (S)(0.0L ?: 7) + (S)(2.5L ?: x) + (x ?: (S)1 << 90); }
L loop(int n, L step, S s)
{
    L sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += (step * (i % 3)) ?: (L)i / 8;
        sum += (L)((s * (i & 1)) ?: i);
    }
    return sum;
}

struct Pair
{
    int tag;
    S s;
    CD c;
    L l;
};
L members(const struct Pair* p, struct Pair q) { return (L)(p->s ?: q.s) + __real__(p->c ?: q.c) * 2 + __imag__(q.c ?: p->l) + (p->l ?: q.l); }

// a statement expression, a comma and an assignment as the first operand
S assigned(S* p, S v, int x)
{
    const S stored = (*p = v) ?: x;
    const S comma = ((void)x, *p) ?: 9;
    const S statement = ({ S t = *p - v; t; }) ?: x;
    return stored + comma + statement;
}
