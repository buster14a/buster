// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wuninitialized (#4250): what a loop's body writes, read after a loop that may run no time.
int uninitialized_after_loop(int n) { int step; for (int i = 0; i < n; i += step) { step = 1; } return step; }
