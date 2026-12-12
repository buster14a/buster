// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A pragma that sets contraction where the command turned it off (#4451): with FMA, clang fuses the difference in its
// scope and the tape path does too (#4252); without FMA nothing fuses. a * b - 1 differs fused and unfused for run(5).
#pragma STDC FP_CONTRACT ON

long run(long x)
{
    const double a = 1.0 + 0x1p-30 * (double)x;
    const double b = 1.0 - 0x1p-30;
    union { double d; long l; } u = { a * b - 1.0 };
    return u.l;
}
