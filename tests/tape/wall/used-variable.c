// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Locals named by sizeof, an address and a call are used (#4250): the -Wall variant writes the unit.
void used_sink(void*);
int used_variable(int x) { int a; long b = x; char c[4]; used_sink(&a); used_sink(c); return (int)sizeof b; }
