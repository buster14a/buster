// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct S { int n; char d[]; };
static struct S s = {1, "ab"};
static struct S t = {2, {"cd"}};
long run(long x)
{
    return x + s.n + s.d[0] + s.d[1] + s.d[2] + t.n + t.d[1];
}
