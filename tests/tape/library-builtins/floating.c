// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Library builtins (#4253) of floating-point functions, the bootstrap's __builtin_fma, fmaf, trunc and truncf (#4252):
// each called as the library function this unit defines before it, with its prototype converting the arguments, an int
// to a double and a double to a float. (The bodies give the library's results for these values, which are exact: clang
// -O2 folds or inlines some of the calls.)
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
double fma(double x, double y, double z)
{
    return x * y + z;
}
float fmaf(float x, float y, float z)
{
    return x * y + z;
}
double trunc(double x)
{
    return (double)(long)x;
}
float truncf(float x)
{
    return (float)(int)x;
}
long run(long n)
{
    const double d = (double)n * 1.75;
    mix((long)__builtin_fma(d, 4, (int)n));
    mix((long)__builtin_fmaf(d, 2.5, -1));
    mix((long)__builtin_trunc(d) * 3);
    mix((long)__builtin_trunc(-d));
    mix((long)__builtin_truncf((float)d * -2.5f));
    mix((long)__builtin_truncf(n));
    long r = 0;
    for (long i = 0; i < n; i += 1)
    {
        r += (long)__builtin_trunc(d / (double)(i + 1)) + (long)__builtin_fmaf((float)i, 0.5f, 0.25f);
    }
    mix(r);
    return (long)(h >> 1);
}
