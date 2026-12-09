// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wfor-loop-analysis (#4250): the step's ++ repeated as the body block's last statement.
int for_step(int n) { int r = 0; for (int i = 0; i < n; i++) { r += i; i++; } return r; }
