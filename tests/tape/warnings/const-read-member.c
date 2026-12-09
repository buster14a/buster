// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int a; }; char f(void) { const struct S s = { 1000 }; char c = s.a; return c; }
