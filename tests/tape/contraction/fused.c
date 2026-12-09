// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Sums and differences of floating products (#4451): on a target with FMA and contraction on (clang's default for C),
// clang fuses each into one FMA, which rounds once. The tape path leaves the unit there to the full pipeline, which
// fuses as clang does (#1239); without FMA, or with -ffp-contract=off, nothing fuses and the path writes it. run's
// result is clang 23.1's without FMA (and with -ffp-contract=off on znver5).
static double scale = 1.0 - 0x1p-53;

long run(long x)
{
    double a = 1.0 + 0x1p-52;
    double r = a * scale + -1.0;
    double s = -1.0 - a * scale;
    double t = 2.0;
    t += a * scale;
    float f = (float)x;
    float g = -(f * 0.5f) + 1.0f;
    return (long)(r * 0x1p60) + (long)(s * 16.0) + (long)(t * 1024.0) + (long)(g * 8.0f);
}
