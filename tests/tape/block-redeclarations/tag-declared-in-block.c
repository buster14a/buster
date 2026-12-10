// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int a; };
int f(void)
{
    struct S;
    struct S *p = 0;
    return p->a;
}
