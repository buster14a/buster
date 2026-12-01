// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #3743: the stand-in testfixture's main (configure, beside it). NAME is the command's -DNAME=x.c, an option that
// ends as a source's name does: the member c of the object x.

struct Name
{
    char c[4];
};

struct Name x = { "x.c" };

int f(int value);
int g(int value);

int main(void)
{
    return f(2) == 1 && g(2) == 5 && NAME[1] == '.' ? 0 : 1;
}
