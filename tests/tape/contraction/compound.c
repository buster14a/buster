// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compound assignments of floating products the tape path fuses (#4451, #4252: tier1_sweep.c's
// `c->reads += (double)lr * s->frequency[b]`): clang's tryEmitFMulAdd takes `x += a * b` and `x -= a * b` as the sum and
// the difference of the object's value and the product, which it fuses on a target with FMA and contraction on. Of
// doubles and floats, into a float from a double product and into an integer (converted to the product's type), through
// a pointer, into a volatile object and an array element; and beside them a compound sum of a fused sum, a product's
// compound product, and a float product converted, which clang doesn't fuse. run's result is clang 23.1's for each.
static double scale = 1.0 - 0x1p-53;
static double totals[4] = { -1.0, -1.0, -1.0, -1.0 };

static void add_to(double* p, double a, double b)
{
    *p += a * b;
}

static void subtract_from(double* p, double a, double b)
{
    *p -= a * b;
}

long run(long x)
{
    double a = 1.0 + 0x1p-52;
    double t = -1.0;
    t += a * scale;
    double u = 1.0;
    u -= a * scale;
    float fa = 1.0f + 0x1p-23f;
    float fb = 1.0f - 0x1p-24f;
    float f = -1.0f;
    f += fa * fb;
    float g = -1.0f;
    g += a * scale;
    long i = x;
    i += a * scale * 8.0;
    add_to(&totals[x & 1], a, scale);
    subtract_from(&totals[2], -a, scale);
    double cells[2] = { -1.0, -1.0 };
    cells[x & 1] += a * scale;
    volatile double kept = -1.0;
    kept += a * scale;
    double s = -2.0;
    s += a * scale + -1.0;
    double m = 3.0;
    m *= a * scale;
    double c = -1.0;
    c += (double)(fa * fb);
    return (long)(t * 0x1p60) + (long)(u * 0x1p60) * 3 + (long)(f * 0x1p40f) * 5 + (long)(g * 0x1p40f) * 7 + i * 11 + (long)(totals[x & 1] * 0x1p60) * 13 +
           (long)(totals[2] * 0x1p60) * 17 + (long)(cells[x & 1] * 0x1p60) * 19 + (long)(kept * 0x1p60) * 23 + (long)(s * 0x1p56) * 29 + (long)((m - 3.0) * 0x1p56) * 31 +
           (long)(c * 0x1p40) * 37;
}
