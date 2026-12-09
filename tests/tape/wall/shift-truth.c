// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wint-in-bool-context (#4250): a signed << as a truth, in an operand that never runs too.
int shift_truth(int x) { return 1 || (x << 4); }
