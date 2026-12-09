// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Equalities of a & or a | that can give the constant, and a call's arguments (#4250): written.
int bit_call(int, int);
int bitwise_fine(int x) { return ((x & 12) == 4) + ((x | 4) == 6) + (bit_call(x, 2 | 4) == 0); }
