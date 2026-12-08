// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4366: a designator that partly overrides a string doesn't keep the array: a brace-elided entry that reaches it
// replaces it, and clang's object is -128 0 0 0 for t.
struct B
{
    long l;
    char t[4];
};
static struct B g = { .t = "xz", .t[1] = 127, .l = 7, -128 };
long run(long x)
{
    struct B l = { .t = "xz", .t[1] = 127, .l = 7, -128 };
    return x + g.t[0] + g.t[1] * 3 + g.t[2] * 5 + g.t[3] * 9 + l.t[0] + l.t[1] * 3 + l.t[2] * 5 + l.t[3] * 9;
}
