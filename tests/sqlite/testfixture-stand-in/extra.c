// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #3743: the stand-in testfixture's file that its Makefile compiles to an object first (configure, beside it), with
// the same -DNAME=x.c.

struct Name
{
    char c[4];
};

extern struct Name x;

int g(int value)
{
    return value + (NAME[0] == 'x' ? 3 : 0);
}
