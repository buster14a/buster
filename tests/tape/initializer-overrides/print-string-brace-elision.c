// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4366 runtime check, compared with clang's -w output: run under `-w` with clang, the full pipeline and the tape path.
// Clang prints ` 88 0 0 0 0 0 88 0 0 0 0 0`: the brace-elided 'X' replaces the string's array, both for the static and
// the local object.
#include <stdio.h>
struct A
{
    char c;
    char str[6];
};
static struct A g = { .str = "aaa", .c = 1, 'X' };
int main(void)
{
    struct A l = { .str = "aaa", .c = 1, 'X' };
    for (int i = 0; i < 6; i++)
    {
        printf(" %d", g.str[i]);
    }
    for (int i = 0; i < 6; i++)
    {
        printf(" %d", l.str[i]);
    }
    printf("\n");
    return 0;
}
