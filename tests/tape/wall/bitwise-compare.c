// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wtautological-bitwise-compare (#4250): a & that can't give the constant.
int bitwise_compare(int x) { return (x & 4) == 3; }
