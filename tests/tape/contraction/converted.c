// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Products clang doesn't fuse though the target has FMA (#4451): one converted before the sum (to double, to long, to
// a wider sum's type), one stored first, a product of a product, and sums after an earlier element's or a comma's
// product. The tape path writes the unit; run's result is clang 23.1's with -march=znver5.
typedef struct
{
    float x;
    float y;
} Pair;

long run(long x)
{
    float f = (float)x + 0.25f;
    double d = 3.0;
    double wide = (double)(f * f) + d;
    long whole = (long)(d * 2.5) + x;
    double p = d * d;
    double q = p + 1.0;
    double chain = d * d * d;
    Pair pair = { f * 2.0f, f + 1.0f };
    float comma = ((void)(f * 3.0f), f + 2.0f);
    long double extended = (long double)(d * d) + 1.0L;
    return (long)(wide * 16.0) + whole + (long)q + (long)chain + (long)(pair.x + pair.y) + (long)comma + (long)extended;
}
