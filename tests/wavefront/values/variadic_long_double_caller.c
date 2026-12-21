// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Caller side of the variadic long-double argument conversion fixture (#5575). Every argument conversion is
// defined: integers, float, double and __int128 convert implicitly to the named long-double or integer/float
// parameter types of the variadic callees, and trailing long-double arguments are already long double when
// passed through `...`. variadic_long_double_main.c supplies the input struct and prints nothing itself.

#include <stdio.h>
#include "variadic_long_double.h"

typedef long double (*VldPairFn)(long double, long double, ...);
typedef long double (*VldVarFn)(int, ...);
typedef long double (*VldBigFn)(int, int, ...);

void vld_report(const struct VldIn* in)
{
    VldPairFn const pair = vld_ld_pair;
    VldPairFn const pairs[2] = { vld_ld_pair, &vld_ld_pair };
    VldVarFn const var = vld_var_ld;
    VldBigFn const big = vld_var_big;

    // Fixed long-double parameters receive every scalar source type by assignment conversion.
    printf("ld_s64 %La\n", vld_ld_pair(in->s64[0], in->s64[1], in->ld[0]));
    printf("ld_u64 %La\n", vld_ld_pair(in->u64[0], in->u64[1], in->ld[1]));
    printf("ld_s32 %La\n", vld_ld_pair(in->s32[0], in->s32[1], in->ld[2]));
    printf("ld_u32 %La\n", vld_ld_pair(in->u32[0], in->u32[1], in->ld[6]));
    printf("ld_f %La\n", vld_ld_pair(in->f[0], in->f[1], in->ld[0]));
    printf("ld_d %La\n", vld_ld_pair(in->d[0], in->d[1], in->ld[11]));
    printf("ld_ld %La\n", vld_ld_pair(in->ld[2], in->ld[3], in->ld[12]));
    printf("ld_s128 %La\n", vld_ld_pair(in->s128[0], in->s128[1], in->ld[0]));
    printf("ld_u128 %La\n", vld_ld_pair(in->u128[0], in->u128[1], in->ld[1]));
    // Extended signature table: eight integer and two long-double fixed parameters before the ellipsis.
    printf("ld_many %La\n", vld_ld_many(1, -2, 3, -4, 5, -6, 7, in->s32[2], in->u64[2], 9, in->ld[2]));

    // Trailing long-double arguments through `...`, including stack spill and exact literals.
    printf("var_ld %La\n", vld_var_ld(4, in->ld[0], in->ld[1], in->ld[11], in->ld[13]));
    printf("var_ld_expr %La\n", vld_var_ld(6, in->ld[4] * 0.5L, in->ld[0] + in->ld[1],
                                            (long double)in->s64[0], (long double)in->u64[0],
                                            in->ld[2] - 1.0L, in->ld[6] + 1.0L));
    printf("var_ld_lit %La\n", vld_var_ld(4, 1.5L, 0.1L, 0x1.8p+3L, -2.25L));
    printf("var_big0 %La\n", vld_var_big(0, 4, in->ld[16], in->ld[5], in->ld[4], in->ld[17]));
    printf("var_big1 %La\n", vld_var_big(1, 4, in->ld[5], in->ld[16], in->ld[17], in->ld[4]));
    printf("var_big_lit %La\n", vld_var_big(1, 3, 1e4000L, 0x1p-16445L, 1.5L));

    // Mixed fixed registers and stack arguments with long doubles between them.
    printf("var_mixed %La\n",
           vld_var_mixed(3,
                         in->d[0], in->ld[0], in->s64[0], in->u64[0],
                         in->d[2] * 0.5, in->ld[10], in->s64[2], in->u64[2],
                         0.1, (long double)in->s128[0], -1234567890123LL, in->u64[1]));
    printf("var_copy %La\n", vld_var_copy(2, in->ld[1], in->ld[11]));

    // Long-double to named integer, floating and __int128 parameters, and back through varargs.
    printf("int_fixed %La\n", vld_fixed_int(in->ld[2], in->ld[3], in->ld[12], in->ld[13], in->ld[0]));
    printf("int_fixed_neg %La\n", vld_fixed_int(in->ld[6], in->ld[3], in->ld[9], in->ld[10], in->ld[11]));
    printf("fp_fixed %La\n", vld_fixed_fp(in->ld[1], in->ld[0], in->s64[0], in->ld[2]));
    printf("fp_fixed_ext %La\n", vld_fixed_fp(in->ld[12], in->ld[3], in->u64[1], in->ld[5]));
    printf("i128_fixed %La\n",
           vld_fixed_i128(in->ld[14], in->ld[14], in->s128[0], in->ld[0]));
    printf("i128_fixed_neg %La\n",
           vld_fixed_i128(in->ld[15], in->ld[0], in->u128[1], in->ld[11]));
    printf("i128_var_ld %La\n", vld_var_ld(3, (long double)in->s128[2], (long double)in->u128[1],
                                           (long double)in->s128[0]));

    // Function pointers: the pointed-to variadic types convert both fixed and trailing arguments.
    printf("ptr_ld %La\n", pair(in->s64[0], in->u64[0], in->ld[0]));
    printf("ptr_ld_arr %La\n", pairs[1](in->ld[1], in->f[0], in->ld[2]));
    printf("ptr_var %La\n", var(2, in->ld[0], in->ld[1]));
    printf("ptr_var_big %La\n", big(1, 2, in->ld[16], in->ld[3]));
}
