// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of elvis_wide.c's functions; the values suite builds this with clang.
#include <stdio.h>

typedef __int128 S;
typedef unsigned __int128 U;
typedef long double L;
typedef __float128 Q;
typedef _Complex float CF;
typedef _Complex double CD;
typedef _Complex long double CL;

// The bytes of a value's real and imaginary parts, without a long double's padding.
static void print_part(const void* data, unsigned long size)
{
    const unsigned char* const bytes = data;
    printf(" ");
    for (unsigned long i = size; i > 0; i -= 1)
    {
        printf("%02x", bytes[i - 1]);
    }
}

#define PRINT(P) \
    _Generic(*(P), CF: print_part(P, 8), CD: print_part(P, 16), CL: (print_part(P, 10), print_part((const char*)(P) + 16, 10)), \
             L: print_part(P, 10), default: print_part(P, sizeof(*(P))))

// Conditions, then other arms: zero and nonzero ones. An __int128's halves and a complex value's parts are nonzero alone.
#define COUNT 6
static const S s_from[COUNT] = { 0, 7, (S)5 << 70, (S)1 << 63, -1, 0 };
static const double real_from[COUNT] = { 0.0, -0.0, 2.5, 0x1p-1000, 1e30, 0.0 };
static const double imag_from[COUNT] = { 0.0, -0.0, 0.0, 1.5, -2.0, 3.0 };
static const int small_from[COUNT] = { 0, 1, 100, 77, 5, 0 };

#define MAKE(T, I) \
    _Generic((T){ 0 }, S: s_from[I], U: (U)(s_from[I] & ~((S)1 << 127)), CF: (float)real_from[I] + (float)imag_from[I] * 1.0fi, \
             CD: real_from[I] + imag_from[I] * 1.0i, CL: (L)real_from[I] + (L)imag_from[I] * 1.0Li, L: (L)real_from[I], \
             Q: (Q)real_from[I], double: real_from[I], float: (float)real_from[I], default: small_from[I])

static int next_index;

#define PAIR(NAME, A, B, R) \
    void NAME##_value(R* out, A a, B b); \
    void NAME##_memory(R* out, const A* a, const B* b, long i); \
    void NAME##_volatile(R* out, volatile A* a, B b); \
    void NAME##_once(R* out, int* calls, B b); \
    void NAME##_step(R* out, const A** a, B b); \
    void NAME##_chain(R* out, A a, A second, B b); \
    int NAME##_test(A a, B b); \
    int NAME##_type(A a, B b); \
    A NAME##_next(int* calls) \
    { \
        *calls += 1; \
        return (A)MAKE(A, next_index); \
    } \
    static void run_##NAME(void) \
    { \
        A as[COUNT]; \
        B bs[COUNT]; \
        for (int i = 0; i < COUNT; i += 1) \
        { \
            as[i] = (A)MAKE(A, i); \
            bs[i] = (B)MAKE(B, i); \
        } \
        for (int i = 0; i < COUNT * COUNT; i += 1) \
        { \
            const int j = i % COUNT; \
            const int k = i / COUNT; \
            R out[COUNT] = { 0 }; \
            int calls = 0; \
            const A* step = &as[k]; \
            next_index = k; \
            printf(#NAME " %d %d:", k, j); \
            NAME##_value(&out[0], as[k], bs[j]); \
            PRINT(&out[0]); \
            NAME##_memory(out, as, bs, j); \
            PRINT(&out[j]); \
            NAME##_volatile(&out[1], &as[k], bs[j]); \
            PRINT(&out[1]); \
            NAME##_once(&out[2], &calls, bs[j]); \
            PRINT(&out[2]); \
            NAME##_step(&out[3], &step, bs[j]); \
            PRINT(&out[3]); \
            NAME##_chain(&out[4], as[k], as[j], bs[(k + j) % COUNT]); \
            PRINT(&out[4]); \
            printf(" %d %d %d %d\n", calls, (int)(step - as) - k, NAME##_test(as[k], bs[j]), NAME##_type(as[k], bs[j])); \
        } \
    }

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
PAIR(l_cfloat, L, CF, CL)
PAIR(q_q, Q, Q, Q)
PAIR(q_int, Q, int, Q)
PAIR(q_double, Q, double, Q)
PAIR(q_s, Q, S, Q)
PAIR(q_ldouble, Q, L, Q)
PAIR(cf_cf, CF, CF, CF)
PAIR(cf_int, CF, int, CF)
PAIR(cf_double, CF, double, CD)
PAIR(cf_ldouble, CF, L, CL)
PAIR(cd_cd, CD, CD, CD)
PAIR(cd_float, CD, float, CD)
PAIR(cd_s, CD, S, CD)
PAIR(cd_cl, CD, CL, CL)
PAIR(cl_cl, CL, CL, CL)
PAIR(cl_int, CL, int, CL)
PAIR(cl_cf, CL, CF, CL)
PAIR(int_s, int, S, S)
PAIR(double_l, double, L, L)
PAIR(float_q, float, Q, Q)
PAIR(double_cf, double, CF, CD)

#define WAITING(NAME, A, B) \
    long NAME##_waiting(long a, long b, A x, B y); \
    long NAME##_left(long a, long b, A x, B y);

WAITING(s_double, S, double)
WAITING(l_int, L, int)
WAITING(q_long, Q, long)
WAITING(u_ldouble, U, L)

double wide_mix(int tag, L l, S s, double d)
{
    printf("mix %d %La %lx%016lx %a\n", tag, l, (unsigned long)((U)s >> 64), (unsigned long)s, d);
    return (double)l / tag + (double)s;
}

struct Pair
{
    int tag;
    S s;
    CD c;
    L l;
};

double arguments(S s, L l, Q q, double d);
S constant(int x);
L loop(int n, L step, S s);
L members(const struct Pair* p, struct Pair q);
S assigned(S* p, S v, int x);

int main(void)
{
    run_s_s();
    run_s_u();
    run_u_s();
    run_s_int();
    run_u_int();
    run_s_ulong();
    run_s_bool();
    run_s_float();
    run_u_double();
    run_s_ldouble();
    run_s_quad();
    run_s_cdouble();
    run_l_l();
    run_l_int();
    run_l_double();
    run_l_s();
    run_l_quad();
    run_l_cfloat();
    run_q_q();
    run_q_int();
    run_q_double();
    run_q_s();
    run_q_ldouble();
    run_cf_cf();
    run_cf_int();
    run_cf_double();
    run_cf_ldouble();
    run_cd_cd();
    run_cd_float();
    run_cd_s();
    run_cd_cl();
    run_cl_cl();
    run_cl_int();
    run_cl_cf();
    run_int_s();
    run_double_l();
    run_float_q();
    run_double_cf();
    // NaN is nonzero.
    const L nan_l = __builtin_nanl("");
    const Q nan_q = __builtin_nan("");
    const CD nan_c = 0.0 * 1.0i + __builtin_nan("");
    printf("nan %d %d %d\n", l_int_test(nan_l, 0), q_int_test(nan_q, 0), cd_float_test(nan_c, 0));
    L from_nan = 0;
    l_int_value(&from_nan, nan_l, 1);
    printf("nan value %d\n", from_nan != from_nan);
    for (int i = 0; i < 4; i += 1)
    {
        const long a = 1000 - i * 77;
        const long b = i * 12345 + 6;
        const int c = i & 1;
        printf("waiting %ld %ld\n", s_double_waiting(a, b, c * 12, 5.5), s_double_left(a, b, c * 12, 5.5));
        printf("waiting %ld %ld\n", l_int_waiting(a, b, c * 1.5L, 4), l_int_left(a, b, c * 1.5L, 4));
        printf("waiting %ld %ld\n", q_long_waiting(a, b, c * 9, 40), q_long_left(a, b, c * 9, 40));
        printf("waiting %ld %ld\n", u_ldouble_waiting(a, b, (U)c * 99, 40.25L), u_ldouble_left(a, b, (U)c * 99, 40.25L));
        printf("arguments %a\n", arguments((S)c << 80, !c * 2.25L, c * 3, i >> 1));
        const S whole = constant(i);
        print_part(&whole, sizeof(whole));
        S target = 1;
        const S sum = assigned(&target, (S)c << 77, i + 3);
        print_part(&target, sizeof(target));
        print_part(&sum, sizeof(sum));
        const struct Pair p = { 1, (S)c << 50, c * 2.0i, !c * 1.5L };
        const struct Pair q = { 2, 99, (i >> 1) * 0.5 + 1.0i, 8 };
        printf("\nmembers %La loop %La\n", members(&p, q), loop(10 + i, 0.75L, 1000 + i));
    }
    return 0;
}
