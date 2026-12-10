// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4699: objects whose flexible array members their initializers give elements, built into a shared library that a
// non-PIC executable copies them from. Each symbol's size must cover the elements (clang's: the type's size or the
// last element's end, the larger), as the copy relocation copies that many bytes.

struct Ints
{
    int n;
    int fam[];
};

struct Chars
{
    long a;
    char c;
    char fam[];
};

struct Pair
{
    short a;
    char b;
};

struct Pairs
{
    int n;
    struct Pair fam[];
};

struct Ints flexible_ints = { 3, { 11, 22, 33 } };
struct Chars flexible_chars = { 1, 2, { "abcdefgh" } };
struct Pairs flexible_pairs = { 3, { { 1, 2 }, { 3, 4 }, { 5 } } };
const struct Ints flexible_const = { 5, { 1, 2, 3, 4, 5 } };

int flexible_sum(void)
{
    int sum = 0;
    for (int i = 0; i < flexible_ints.n; i += 1)
    {
        sum += flexible_ints.fam[i];
    }
    for (int i = 0; i < flexible_pairs.n; i += 1)
    {
        sum += flexible_pairs.fam[i].a * 10 + flexible_pairs.fam[i].b;
    }
    for (int i = 0; i < flexible_const.n; i += 1)
    {
        sum += flexible_const.fam[i] * 100;
    }
    return sum + flexible_chars.fam[7];
}
