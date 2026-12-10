// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4699: a non-PIC executable that copies the library's objects with flexible array members (copy relocations).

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

extern struct Ints flexible_ints;
extern struct Chars flexible_chars;
extern struct Pairs flexible_pairs;
extern const struct Ints flexible_const;
int flexible_sum(void);

int main(void)
{
    int errors = 0;
    errors += (flexible_ints.n != 3) + (flexible_ints.fam[0] != 11) + (flexible_ints.fam[1] != 22) + (flexible_ints.fam[2] != 33);
    errors += (flexible_chars.a != 1) + (flexible_chars.c != 2) + (flexible_chars.fam[0] != 'a') + (flexible_chars.fam[7] != 'h') + (flexible_chars.fam[8] != 0);
    errors += (flexible_pairs.fam[0].a != 1) + (flexible_pairs.fam[1].b != 4) + (flexible_pairs.fam[2].a != 5);
    errors += (flexible_const.n != 5) + (flexible_const.fam[4] != 5);
    // The library reads the executable's copies: as long as the symbols' sizes, the elements among them.
    errors += flexible_sum() != 66 + (12 + 34 + 50) + 1500 + 'h';
    return errors != 0;
}
