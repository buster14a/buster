// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4366 runtime check, compared with clang's -w output: clang prints `-128 0 0 0 | -128 0 0 0`. The designator
// `.t[1] = 127` before the string-initialized array is reached by a brace-elided -128 doesn't survive.
#include <stdio.h>
struct B
{
    long l;
    char t[4];
};
static struct B g = { .t = "xz", .t[1] = 127, .l = 7, -128 };
int main(void)
{
    struct B l = { .t = "xz", .t[1] = 127, .l = 7, -128 };
    printf("%d %d %d %d |", g.t[0], g.t[1], g.t[2], g.t[3]);
    printf(" %d %d %d %d\n", l.t[0], l.t[1], l.t[2], l.t[3]);
    return 0;
}
