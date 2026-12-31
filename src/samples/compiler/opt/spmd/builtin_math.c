// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_floor and __builtin_ceil inside _Foreach, directly and via helpers, with and without C declarations (#6126).

#if BUSTER_DECL
extern double floor(double);
extern double ceil(double);
#endif

static double helper_floor(double x)
{
    return __builtin_floor(x);
}

static double helper_ceil(double x)
{
    return __builtin_ceil(x);
}

static void direct_floor(double* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        a[i] = __builtin_floor(a[i]);
    }
}

static void direct_ceil(double* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        a[i] = __builtin_ceil(a[i]);
    }
}

static void indirect_floor(double* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        a[i] = helper_floor(a[i]);
    }
}

static void indirect_ceil(double* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        a[i] = helper_ceil(a[i]);
    }
}

int main(void)
{
    double a[4] = { 1.25, -1.25, 2.0, 0.75 };
    double b[4] = { 1.25, -1.25, 2.0, 0.75 };
    double c[4] = { 1.25, -1.25, 2.0, 0.75 };
    double d[4] = { 1.25, -1.25, 2.0, 0.75 };
    const double expect_floor[4] = { 1.0, -2.0, 2.0, 0.0 };
    const double expect_ceil[4] = { 2.0, -1.0, 2.0, 1.0 };
    int bad = 0;
    direct_floor(a, 4);
    direct_ceil(b, 4);
    indirect_floor(c, 4);
    indirect_ceil(d, 4);
    for (int i = 0; i < 4; i += 1)
    {
        bad |= (a[i] != expect_floor[i]) | (c[i] != expect_floor[i]) | (b[i] != expect_ceil[i]) | (d[i] != expect_ceil[i]);
    }
    return bad;
}
