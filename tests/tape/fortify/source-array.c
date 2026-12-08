// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strcpy(char *to, const char *from)
{
    unsigned long i = 0;
    while (from[i] != 0)
    {
        to[i] = from[i];
        i += 1;
    }
    to[i] = 0;
    return to;
}
long run(long a)
{
    char d[8];
    char e[4];
    e[0] = 'a';
    e[1] = 0;
    strcpy(d, e);
    return d[0] + a;
}
