// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An assignment to itself a macro's parentheses wrote (#4250): clang is quiet, written.
#define PLAIN(x) (x)
int self_assign_macro(int n) { n = PLAIN(n); return n; }
