// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int printf(const char *, ...);
struct S { int member; } value;

int basic(int x)
{
    for (; x; ({ x = x; value.missing; })) { x--; }
    for (; x; ({ printf("%d", 1.5); value.missing; })) { x--; }
    for (; x; 1 + ({ x = x; value.missing; })) { x--; }
    return x;
}
