// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4366: under -w, a brace-elided entry that reaches a string-initialized array replaces the whole array, so the
// string's other bytes become zero, as clang's object has them. The path leaves for it; the full pipeline writes these.
struct A
{
    char c;
    char str[6];
};
static struct A g = { .str = "aaa", .c = 1, 'X' };
long run(long x)
{
    struct A l = { .str = "aaa", .c = 1, 'X' };
    long sum = x;
    for (int i = 0; i < 6; i++)
    {
        sum = sum * 131 + g.str[i] + 7 * l.str[i];
    }
    return sum;
}
