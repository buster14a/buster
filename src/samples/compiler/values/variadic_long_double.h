// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for the variadic long-double argument conversion fixture (#5575): the caller converts
// arguments to the named parameter types of variadic functions and passes trailing long-double arguments as
// 16-byte x87 values; the callee reads both through the fixed parameter types and va_arg. Both sides are built
// by wavefront, clang and gcc; the values are chosen so every conversion is defined by C17.

#ifndef VARIADIC_LONG_DOUBLE_H
#define VARIADIC_LONG_DOUBLE_H

typedef __int128 VldS128;
typedef unsigned __int128 VldU128;

struct VldIn
{
    long long s64[10];
    unsigned long long u64[10];
    int s32[8];
    unsigned int u32[8];
    float f[6];
    double d[6];
    long double ld[20];
    VldS128 s128[4];
    VldU128 u128[4];
};

long double vld_ld_pair(long double a, long double b, ...);
long double vld_ld_many(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7,
                        long double x, int a8, ...);
long double vld_var_ld(int n, ...);
long double vld_var_big(int which, int n, ...);
long double vld_var_mixed(int n, ...);
long double vld_var_copy(int n, ...);
long double vld_fixed_int(long long a, unsigned long long b, int c, unsigned int d, ...);
long double vld_fixed_fp(float a, double b, long double c, ...);
long double vld_fixed_i128(VldS128 a, VldU128 b, long double c, ...);
void vld_report(const struct VldIn* in);

#endif
