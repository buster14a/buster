// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int printf(const char *, ...);
struct S { int member; } value;
typedef long T;

int bindings(int x, unsigned u)
{
    for (int i = 1; i; i += ({ T t = x; t = t; value.missing; })) { i--; }
    for (; x; ({ typedef short T; T t = x; ({ t = t; value.missing; }); })) { x--; }
    for (; x; ({ printf("%d", 1.5); x < u; value.missing; })) { x--; }
    return x;
}
