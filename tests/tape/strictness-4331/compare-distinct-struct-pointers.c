// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct A { int a; };
struct B { int b; };

long run(long x)
{
    struct A *a = 0;
    struct B *b = 0;
    return a == b + x;
}
