// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int printf(const char *, ...);
struct S { int member; } value;

int quiet(int x)
{
    for (; x; ({ volatile int v = x; v = v; printf("%d", x); value.missing; })) { x--; }
    for (; x; value.missing) { x--; }
    return x;
}
