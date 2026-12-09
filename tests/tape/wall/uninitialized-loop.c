// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wuninitialized (#4250): a for statement's step reads what its body may not write.
int uninitialized_loop(int n, int c) { int step; int r = 0; for (int i = 0; i < n; i += step) { if (c) step = 1; r += i; } return r; }
