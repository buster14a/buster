// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct BF { int x:4; }; static const int n = 1000; void f(struct BF* bf) { bf->x = n; }
