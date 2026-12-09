// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wtautological-overlap-compare (#4250): comparisons of one variable with constants that are always false.
int overlap(int x) { return x == 1 && x == 2; }
