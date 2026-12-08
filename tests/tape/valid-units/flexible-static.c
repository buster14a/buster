// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int n; int d[]; };
static struct S s = {1, {2, 3}};
long run(long x)
{
    struct S e = {4, {}};
    return x + s.n + s.d[0] + s.d[1] + e.n;
}
