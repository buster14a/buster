// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Writes before reads (#4250): an assignment, an address, a macro's (n) = and a step the body writes first: written.
#define set_to(n, v) ((n) = (v))
void init_sink(int*);
int initialized(int n) { int a, b, d, s; a = n; init_sink(&b); set_to(d, 2); for (int i = 0; i < n; i += s) { s = 1; } return a + b + d; }
