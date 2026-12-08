// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// && inside || in parentheses (#4250): written.
int logical_op_paren(int a, int b, int c) { return (a && b) || c; }
