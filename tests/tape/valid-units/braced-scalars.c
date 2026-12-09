// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Scalars in braces of their own (#4531): clang's -Wbraced-scalar-init, under -w the path's.
struct S { int a, b; signed char c; int *p; };
static struct S s = { {1}, {2}, {200}, {0} };
static int t[3] = { {3}, 4, {5,} };
long run(long x)
{
    struct S l = { {(int)x}, {6}, {100}, {0} };
    int u[2] = { {(int)x + 1}, {7} };
    return s.a + s.b + s.c + (s.p == 0) + t[0] + t[1] + t[2] + l.a + l.b + l.c + (l.p == 0) + u[0] + u[1];
}
