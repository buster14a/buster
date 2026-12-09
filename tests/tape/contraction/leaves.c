// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Products clang fuses where the tape path doesn't yet (#4451): a negated product's sum, a compound assignment's, and
// a sum of two products, where clang fuses the left one and the path made the right one last. On a target with FMA and
// contraction on the path leaves the unit to the full pipeline, which fuses as clang does; without FMA it writes it.
long run(long x)
{
    double a = 1.0 + 0x1p-52;
    double b = 1.0 - 0x1p-53;
    double n = -(a * b) + 1.0;
    double t = -1.0;
    t += a * b;
    double p = a * b + a * -b;
    return (long)(n * 0x1p60) + (long)(t * 0x1p60) * 3 + (long)(p * 0x1p60) * 5 + x;
}
