// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int n; char d[]; }; static struct S a[] = {{1, "ab"}}; int f(void){ return a[0].n; }
