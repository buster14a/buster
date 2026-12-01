// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int printf(const char *, ...);
struct S { int member; } value;
#define INCREMENT(variable) ({ printf("%d", (double)(variable)); value.missing; })

int macros(int x)
{
    for (; x; INCREMENT(x)) { x--; }
    return x;
}
