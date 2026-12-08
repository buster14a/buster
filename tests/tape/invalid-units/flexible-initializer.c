// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int n; int d[]; }; int f(void){ struct S s = {1, {2, 3}}; return s.n; }
