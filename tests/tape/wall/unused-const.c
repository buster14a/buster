// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-const-variable (#4250): a file-scope static const object nothing names.
static const int unused_limit = 4;
int unused_const(int x) { return x; }
