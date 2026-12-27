// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Signed exponents without a '.' in a unit with no macro use and no fraction literal (#4961): intern leaves the
// joined pieces as holes, and nothing else in the tile triggers their compaction.

double h0(double x) { return x * 0x1p-120f + 60; }
double h1(double x) { return x * 1e-3f + 6e+1; }
double h2(double x) { return 6e+1 + x * 0x1p-120f; }
float h3(float x) { return x * 1e-3f - 1e+3f; }
double h4(double x, int c) { return c ? x * 1e-3 : 1e+3; }
double h5(double x) { return (x + 12e-3f) * (x - 0x1p-1f); }
double h6(double x) { double a = 1e-5; double b = x * 2e+2; return a + b; }
