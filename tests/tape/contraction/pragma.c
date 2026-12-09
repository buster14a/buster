// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A pragma that sets contraction where the command turned it off (#4451): with FMA, clang fuses the sum in its scope,
// so the tape path leaves the unit; without the pragma, -ffp-contract=off makes nothing fuse.
#pragma STDC FP_CONTRACT ON

long run(long x)
{
    double a = (double)x;
    return (long)(a * a + 1.0);
}
