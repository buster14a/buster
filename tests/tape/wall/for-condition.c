// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wfor-loop-analysis (#4250): no part of the loop changes the condition's variables.
int for_condition(int i, int n) { int r = 0; for (; i < n; ) { r++; } return r; }
