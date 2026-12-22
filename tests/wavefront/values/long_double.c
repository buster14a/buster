// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Long double floating literals (#5559): an `l`/`L` suffix has type long double and parses to the 80-bit x87 value,
// in sizeof, _Generic, usual arithmetic conversions and non-variadic calls, and in global, static and automatic
// initializers. long_double_main.c prints every function's value; the values suite compares it with clang -O0.
#include <float.h>

#define LD_MACRO 0.1L
#define LD_SUM_MACRO (1.0L / 3)

struct LdRec
{
    int i;
    long double x;
    double d;
};

long double ld_g_arr[7] = {
    0.1L,
    1.0L / 3,
    1e4000L,
    3.141592653589793238462643383279502884L,
    -2.5L,
    1.0L / 7,
    3.64519953188247460253e-4951L,
};
double ld_g_d = 1.5L;
float ld_g_f = 0.1L;
static long double ld_g_s = 0.1L + 0.2L * 3;
struct LdRec ld_g_rec = {7, 0.1L, 0.1L};
int ld_g_cmp = 0.1L == 0.1;
long double ld_g_cond = 0.1L > 0.2L ? 1.5L : 2.5L;
long double ld_g_math = 1.0L / 3 + 0.1L * 30;

long double ld_lit_15(void) { return 1.5L; }
long double ld_lit_01(void) { return 0.1L; }
long double ld_lit_third(void) { return 1.0L / 3; }
long double ld_lit_pi(void) { return 3.141592653589793238462643383279502884L; }
long double ld_lit_big(void) { return 1e4000L; }
long double ld_lit_denorm(void) { return 3.64519953188247460253e-4951L; }
long double ld_lit_hex(void) { return 0x1.8p-3L; }
long double ld_lit_neg(void) { return -2.5L; }
long double ld_macro_val(void) { return LD_MACRO * 10; }
long double ld_macro_sum(void) { return LD_SUM_MACRO; }
long double ld_ldbl_max(void) { return LDBL_MAX; }
long double ld_ldbl_min(void) { return LDBL_MIN; }
long double ld_ldbl_eps(void) { return LDBL_EPSILON; }
long double ld_global_arr(int i) { return ld_g_arr[i]; }
long double ld_global_s(void) { return ld_g_s; }
double ld_global_d(void) { return ld_g_d; }
float ld_global_f(void) { return ld_g_f; }
long double ld_global_rec_x(void) { return ld_g_rec.x; }
int ld_global_cmp(void) { return ld_g_cmp; }
long double ld_global_cond(void) { return ld_g_cond; }
long double ld_global_math(void) { return ld_g_math; }
double ld_global_rec_d(void) { return ld_g_rec.d; }
int ld_global_rec_i(void) { return ld_g_rec.i; }

unsigned long ld_sizeof_lit(void) { return sizeof(1.5L); }
unsigned long ld_sizeof_sum(void) { return sizeof(1.5L + 1); }
unsigned long ld_sizeof_neg(void) { return sizeof(-1.5L); }
unsigned long ld_sizeof_f(void) { return sizeof(1.5f); }
unsigned long ld_sizeof_d(void) { return sizeof(1.5); }
int ld_generic_lit(void) { return _Generic(1.5L, long double:1, double:2, float:3); }
int ld_generic_f(void) { return _Generic(1.5f, long double:1, double:2, float:3); }
int ld_generic_d(void) { return _Generic(1.5, long double:1, double:2, float:3); }
int ld_generic_sum(void) { return _Generic(1.5L + 1, long double:1, double:2, float:3); }
int ld_generic_neg(void) { return _Generic(-1.5L, long double:1, double:2, float:3); }

long double ld_id(long double x) { return x; }
long double ld_sum(long double a, long double b) { return a + b; }
double ld_to_double(long double x) { return x; }
float ld_to_float(long double x) { return x; }
int ld_to_int(long double x) { return (int)x; }
long double ld_call_lit_id(void) { return ld_id(0.1L); }
long double ld_call_lit_sum(void) { return ld_sum(0.1L, 0.2L); }
long double ld_call_lit_pi(void) { return ld_id(3.141592653589793238462643383279502884L); }
double ld_call_lit_double(void) { return ld_to_double(0.1L); }
float ld_call_lit_float(void) { return ld_to_float(0.1L); }
int ld_call_lit_int(void) { return ld_to_int(1.5L); }

int ld_third_ne_double(void) { long double third = 1.0L / 3; double third_d = 1.0 / 3; return third == (long double)third_d; }
int ld_tenth_ne_double(void) { long double tenth = 0.1L; return tenth == 0.1; }
int ld_tenth_eq_lit(void) { long double tenth = 0.1L; return tenth == 0.1L; }
int ld_range_gt_double(void) { long double big = 1e4000L; return big > 1e308; }
long double ld_local_mix(void) { long double a = 0.1L; long double b = 0.1L * 10; long double c = 1.0L / 3; return a + b + c; }
long double ld_static_local(int i) { static long double s = 0.1L; static long double t = 1.0L / 3; return i != 0 ? t : s; }
long double ld_local_struct(void) { struct LdRec r = {3, 0.1L, 0.1L}; return r.x + r.d + r.i; }
long double ld_cond(int c) { return c ? 1.5L : 1e4000L; }
double ld_cond_double(int c) { return c ? 1.5L : 1e300; }
long double ld_compare(void) { return (1.5L == 1.5) + (1.5L > 1.0L) + (1.5L < 2.0L) + (1.0L != 1.0); }
long double ld_arith(void) { return (1.5L + 2) * 3.0L - 4.0L / 2.0L; }
