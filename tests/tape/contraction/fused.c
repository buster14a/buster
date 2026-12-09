// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Sums and differences of floating products the tape path fuses (#4451): on a target with FMA and contraction on
// (clang's default for C), clang makes each one FMA, which rounds once (a * b + c, c + a * b, a * b - c, c - a * b, of
// doubles and floats, the other operand a constant, an object, an integer converted). The path fuses them as clang
// does; without FMA, or with -ffp-contract=off, neither fuses. run's result is clang 23.1's for each.
static double scale = 1.0 - 0x1p-53;

long run(long x)
{
    double a = 1.0 + 0x1p-52;
    double r = a * scale + -1.0;
    double s = -1.0 - a * scale;
    double u = a * scale - 1.0;
    double v = 1.0 + a * scale;
    double w = r * 0x1p60 * 3.0 + x - 5;
    float f = (float)x + 0x1p-20f;
    float g = f * f - 25.0f;
    return (long)(r * 0x1p60) + (long)(s * 0x1p60) * 3 + (long)(u * 0x1p60) * 5 + (long)((v - 2.0) * 0x1p60) * 7 + (long)w + (long)(g * 0x1p20f);
}
