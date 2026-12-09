// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wtautological-bitwise-compare (#4250): a | of a nonzero constant as a truth.
int bitwise_or_truth(int x) { if (x | 4) return 1; return 0; }
