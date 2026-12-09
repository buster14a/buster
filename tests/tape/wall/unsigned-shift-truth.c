// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An unsigned << as a truth (#4250): clang is quiet, written.
int unsigned_shift_truth(unsigned x) { return (x << 1) ? 1 : 0; }
