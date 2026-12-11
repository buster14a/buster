// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef int I4 __attribute__((vector_size(16)));
static const I4 k = { 1000 };
char f(void) { const I4 *const p = &k; char c = (*p)[0]; return c; }
