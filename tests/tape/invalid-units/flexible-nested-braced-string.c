// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int n; char d[]; }; struct T { int k; struct S s; }; static struct T t = {1, {2, {"ab"}}}; void *p = &t;
