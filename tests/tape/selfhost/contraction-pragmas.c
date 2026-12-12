// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: contraction pragmas hold for their own block (tier0_x87_test.c's block-scope FP_CONTRACT OFF in
// main_unit_backend.c): a product's difference fuses where the pragma in force says ON or DEFAULT under FMA, and
// the unit's products after an OFF block fuse again. a * b - 1 differs fused and unfused for each seed.
// run's value is clang -O0's.

static double off(double x, double y)
{
#pragma STDC FP_CONTRACT OFF
    return x * y - 1;
}

static double on(double x, double y)
{
#pragma STDC FP_CONTRACT ON
    return x * y - 1;
}

static double fast(double x, double y)
{
#pragma clang fp contract(fast)
    return x * y - 1;
}

static double precise(double x, double y)
{
#pragma float_control(precise, on)
    return x * y - 1;
}

static double unit(double x, double y)
{
    double r = x * y - 1;
    {
#pragma STDC FP_CONTRACT OFF
        r += (x * y - 1) * 4;
    }
    {
#pragma STDC FP_CONTRACT DEFAULT
        r += (x * y - 1) * 16;
    }
    return r + (x * y - 1) * 64;
}

long run(long x)
{
    const double a = 1.0 + 0x1p-30 * (double)(x % 5 ? x % 5 : 1);
    const double b = 1.0 - 0x1p-30;
    union { double d; long l; } u[5] = { { off(a, b) }, { on(a, b) }, { fast(a, b) }, { precise(a, b) }, { unit(a, b) } };
    long h = 0;
    for (int i = 0; i < 5; i += 1)
    {
        h = h * 31 + u[i].l;
    }
    return h;
}
