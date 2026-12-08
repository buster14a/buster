// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strcpy(char *, const char *);
long run(long x)
{
    _Alignas(64) char d[4];
    strcpy(d, "abcdef");
    return d[0] + x;
}
