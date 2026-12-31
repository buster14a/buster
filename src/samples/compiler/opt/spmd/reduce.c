// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// _Reduce fixtures for #6126 S2, docs/spmd.md: a _Gang(16) loop whose order is fixed at every -O. reduce_check.c checks
// these against the scalar tree. There are no calls or inner loops in the SPMD regions.
float spmd_sum_f(const float* a, int n, float init)
{
    float s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        s += a[i];
    }
    return s;
}
double spmd_sum_d(const double* a, int n, double init)
{
    double s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        s += a[i];
    }
    return s;
}
float spmd_sub_f(const float* a, int n, float init)
{
    float s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        s -= a[i];
    }
    return s;
}
double spmd_sub_d(const double* a, int n, double init)
{
    double s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        s -= a[i];
    }
    return s;
}
float spmd_prod_f(const float* a, int n, float init)
{
    float s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(* : s)
    {
        s *= a[i];
    }
    return s;
}
double spmd_prod_d(const double* a, int n, double init)
{
    double s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(* : s)
    {
        s *= a[i];
    }
    return s;
}
float spmd_cond_f(const float* a, const unsigned char* use, int n, float init)
{
    float s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        if (use[i] != 0)
        {
            s += a[i];
        }
    }
    return s;
}
double spmd_cond_d(const double* a, const unsigned char* use, int n, double init)
{
    double s = init;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        if (use[i] != 0)
        {
            s += a[i];
        }
    }
    return s;
}
