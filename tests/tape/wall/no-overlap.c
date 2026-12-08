// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Comparisons of one variable with constants that are no tautology at its own type (#4250): written.
int no_overlap(int y, unsigned u, double d) { return (y < -4713 || y > 9999) + (u >= 1 && u <= 7) + (d >= 0.0 && d <= 1.0); }
