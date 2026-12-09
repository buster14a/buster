// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wlogical-op-parentheses (#4250): && inside || without parentheses.
int logical_op(int a, int b, int c) { return a && b || c; }
