// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The binary128 spellings clang does not accept (#5600): the _Float128 keyword and the TS 18661-3 f128/F128 literal
// suffix, beside __float128 and q/Q, in declarations, typedefs, struct members, casts, sizeof, _Generic and macros
// (pasted and stringized), and conversions between __float128 and the complex types, through their real part.
// The values suite builds this program with wavefront and with gcc and compares their output.

#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define F128_STR(x) #x
#define F128_XSTR(x) F128_STR(x)
#define F128_PASTE(a, b) a##b
#define F128_HALF 0.5q

typedef _Float128 F128T;

struct F128Gnu
{
    char c;
    _Float128 v;
    __float128 w;
};

_Float128 f128_gnu_a = 0.1f128;
_Float128 f128_gnu_b = 1.0F128 / 3;
F128T f128_gnu_c = 0x1.8p-2f128;
struct F128Gnu f128_gnu_s = { 'x', 2.5f128, 1e-4000F128 };
const char* f128_gnu_spelled = F128_XSTR(F128_HALF) " " F128_STR(0.1f128) " " F128_STR(_Float128);
const int f128_gnu_rel_c = isgreater(0.2f128, 0.1f128) | (islessgreater(0.1f128, 0.2f128) << 1) |
                           (islessgreater(NAN, 1.0f128) << 2) | (isunordered(NAN, 1.0f128) << 3);

static void f128_gnu_print(const char* name, _Float128 v)
{
    unsigned long long w[2];
    memcpy(w, &v, 16u);
    printf("%s %016llx%016llx\n", name, w[1], w[0]);
}

static F128_PASTE(_Float, 128) f128_gnu_twice(F128T x)
{
    return x + x;
}

static int f128_gnu_clear_checked(int* setup_fail)
{
    const int clr = feclearexcept(FE_ALL_EXCEPT);
    const int pre = fetestexcept(FE_INVALID);
    *setup_fail += (clr != 0) + (pre != 0);
    return clr == 0 && pre == 0;
}

// Verifies all six unordered-aware comparison builtins and <math.h> macros on binary128 keep FE_INVALID == 0
// on quiet NaNs (direct, reversed, both-NaN) and ordered operands (direct, reversed, signed zero, infinities),
// checking that feclearexcept succeeds before every call (#6742).
static void f128_gnu_rel_fenv(const char* tag, _Float128 a, _Float128 b, int* setup_fail, int* inv_fail)
{
    volatile _Float128 va = a;
    volatile _Float128 vb = b;
    int rb = 0;
    int rm = 0;
    int inv = 0;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_isgreater(va, vb); inv |= (fetestexcept(FE_INVALID) != 0) << 0;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_isgreaterequal(va, vb) << 1; inv |= (fetestexcept(FE_INVALID) != 0) << 1;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_isless(va, vb) << 2; inv |= (fetestexcept(FE_INVALID) != 0) << 2;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_islessequal(va, vb) << 3; inv |= (fetestexcept(FE_INVALID) != 0) << 3;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_islessgreater(va, vb) << 4; inv |= (fetestexcept(FE_INVALID) != 0) << 4;
    (void)f128_gnu_clear_checked(setup_fail); rb |= __builtin_isunordered(va, vb) << 5; inv |= (fetestexcept(FE_INVALID) != 0) << 5;
    (void)f128_gnu_clear_checked(setup_fail); rm |= isgreater(va, vb); inv |= (fetestexcept(FE_INVALID) != 0) << 6;
    (void)f128_gnu_clear_checked(setup_fail); rm |= isgreaterequal(va, vb) << 1; inv |= (fetestexcept(FE_INVALID) != 0) << 7;
    (void)f128_gnu_clear_checked(setup_fail); rm |= isless(va, vb) << 2; inv |= (fetestexcept(FE_INVALID) != 0) << 8;
    (void)f128_gnu_clear_checked(setup_fail); rm |= islessequal(va, vb) << 3; inv |= (fetestexcept(FE_INVALID) != 0) << 9;
    (void)f128_gnu_clear_checked(setup_fail); rm |= islessgreater(va, vb) << 4; inv |= (fetestexcept(FE_INVALID) != 0) << 10;
    (void)f128_gnu_clear_checked(setup_fail); rm |= isunordered(va, vb) << 5; inv |= (fetestexcept(FE_INVALID) != 0) << 11;
    *inv_fail += inv != 0;
    printf("f128_fenv %s %d %d %d\n", tag, rb, rm, inv);
}

static void f128_gnu_rel_mix_fenv(const char* tag, _Float128 q, double d, long double ld, int i, int* setup_fail, int* inv_fail)
{
    volatile _Float128 vq = q;
    volatile double vd = d;
    volatile long double vld = ld;
    volatile int vi = i;
    int r = 0;
    int inv = 0;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_isgreater(vq, vd); inv |= (fetestexcept(FE_INVALID) != 0) << 0;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_isless(vd, vq) << 1; inv |= (fetestexcept(FE_INVALID) != 0) << 1;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_islessgreater(vq, vld) << 2; inv |= (fetestexcept(FE_INVALID) != 0) << 2;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_islessequal(vld, vq) << 3; inv |= (fetestexcept(FE_INVALID) != 0) << 3;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_isgreaterequal(vq, vi) << 4; inv |= (fetestexcept(FE_INVALID) != 0) << 4;
    (void)f128_gnu_clear_checked(setup_fail); r |= __builtin_isunordered(vi, vq) << 5; inv |= (fetestexcept(FE_INVALID) != 0) << 5;
    *inv_fail += inv != 0;
    printf("f128_mix_fenv %s %d %d\n", tag, r, inv);
}

int main(void)
{
    F128_PASTE(__float, 128) x = f128_gnu_a + f128_gnu_b * f128_gnu_c - F128_HALF;
    f128_gnu_print("a", f128_gnu_a);
    f128_gnu_print("b", f128_gnu_b);
    f128_gnu_print("c", f128_gnu_c);
    f128_gnu_print("x", x);
    f128_gnu_print("s.v", f128_gnu_s.v);
    f128_gnu_print("s.w", f128_gnu_s.w);
    f128_gnu_print("twice", f128_gnu_twice((_Float128)f128_gnu_s.c));
    printf("%s\n", f128_gnu_spelled);
    printf("%d %d %d %d\n", (int)sizeof(_Float128), (int)_Alignof(F128T), (int)__builtin_offsetof(struct F128Gnu, w),
           _Generic(x, __float128: 1, default: 0) + _Generic(f128_gnu_a, _Float128: 2, default: 0));
    printf("%.17g %.9g %lld\n", (double)f128_gnu_b, (float)f128_gnu_s.v, (long long)(f128_gnu_b * 1e18f128));
    _Complex double z = f128_gnu_s.v;
    _Complex long double w = f128_gnu_b;
    const double* const zp = (const double*)&z;
    printf("%g %g\n", zp[0], zp[1]);
    f128_gnu_print("from complex", (_Float128)z);
    f128_gnu_print("from complex long double", (_Float128)w);
    const _Float128 qnan = 0.0f128 / 0.0f128;
    const _Float128 nqnan = -qnan;
    const _Float128 pinf = 1.0f128 / 0.0f128;
    const _Float128 ninf = -pinf;
    printf("rel %d %d %d %d %d %d %d\n", f128_gnu_rel_c, isgreater(f128_gnu_b, f128_gnu_a),
           isgreaterequal(-0.0f128, 0.0f128), isless(f128_gnu_a, f128_gnu_b), islessequal(qnan, f128_gnu_a),
           islessgreater(f128_gnu_a, f128_gnu_b) + 2 * islessgreater(qnan, f128_gnu_a), isunordered(qnan, f128_gnu_b));
    int setup_fail = 0;
    int inv_fail = 0;
    // Direct quiet-NaN, reversed quiet-NaN, both-NaN, and ordered direct/reversed/signed-zero/infinity operands.
    f128_gnu_rel_fenv("qn_one", qnan, 1.0f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("one_qn", 1.0f128, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("nqn_one", nqnan, 1.0f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("one_nqn", 1.0f128, nqnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("qn_pinf", qnan, pinf, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("pinf_qn", pinf, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("qn_ninf", qnan, ninf, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("ninf_qn", ninf, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("qn_nz", qnan, -0.0f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("nz_qn", -0.0f128, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("qn_qn", qnan, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("nqn_qn", nqnan, qnan, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("lt", -1.5f128, 2.5f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("gt", 2.5f128, -1.5f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("eq", 1.5f128, 1.5f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("nz_pz", -0.0f128, 0.0f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("pz_nz", 0.0f128, -0.0f128, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("ninf_pinf", ninf, pinf, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("pinf_ninf", pinf, ninf, &setup_fail, &inv_fail);
    f128_gnu_rel_fenv("pinf_pinf", pinf, pinf, &setup_fail, &inv_fail);
    f128_gnu_rel_mix_fenv("qn_mix", qnan, 1.0, 2.0L, 7, &setup_fail, &inv_fail);
    f128_gnu_rel_mix_fenv("ord_mix_a", 1.5f128, 2.0, 1.5L, 1, &setup_fail, &inv_fail);
    f128_gnu_rel_mix_fenv("ord_mix_b", 2.5f128, 1.5, 3.0L, 4, &setup_fail, &inv_fail);
    printf("f128_fenv_summary %d %d\n", setup_fail, inv_fail);
    return setup_fail != 0 || inv_fail != 0;
}
