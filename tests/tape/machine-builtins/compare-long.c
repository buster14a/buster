// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Quiet comparisons of long doubles (#4252: c_check_builtin_float.c's checker folds): __builtin_isgreater,
// isgreaterequal, isless, islessequal, islessgreater and isunordered of long doubles, of a long double beside a double
// and a float, zeros of both signs, infinities, a denormal and quiet NaNs, as values, as conditions and with operands
// that have effects, evaluated once in order.
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
static int order;
static long double next(long double x)
{
    order = order * 3 + 1;
    return x;
}
static int all(long double x, long double y)
{
    return __builtin_isgreater(x, y) | __builtin_isgreaterequal(x, y) << 1 | __builtin_isless(x, y) << 2 | __builtin_islessequal(x, y) << 3 |
           __builtin_islessgreater(x, y) << 4 | __builtin_isunordered(x, y) << 5;
}
static int mixed(long double x, double y, float z)
{
    return __builtin_isgreater(x, y) | __builtin_isless(y, x) << 1 | __builtin_islessequal(z, x) << 2 | __builtin_isunordered(x, z) << 3 |
           __builtin_islessgreater(y, x) << 4 | __builtin_isgreaterequal(x, z) << 5;
}
long run(long n)
{
    h = 14695981039346656037UL;
    order = 0;
    const long double values[] = { 0.0L, -0.0L, 1.5L, -2.25L, 1e4000L, -1e-4940L, __builtin_infl(), -__builtin_infl(), __builtin_nanl("") };
    const int count = (int)(sizeof(values) / sizeof(values[0]));
    for (int i = 0; i < count; i += 1)
    {
        for (int j = 0; j < count; j += 1)
        {
            mix(all(values[i], values[(j + n) % count]));
            mix(mixed(values[i], (double)values[j], (float)values[(j + 1) % count]));
            if (__builtin_isunordered(values[i], values[j]))
            {
                mix(i * 100 + j);
            }
            else if (__builtin_islessequal(values[i], values[j]))
            {
                mix(j);
            }
        }
    }
    mix(__builtin_isgreater(next(2.0L), next(1.0L)) + order);
    mix(!__builtin_isless(next((long double)n), 3.0L) + order * 7);
    return (long)(h >> 1);
}
