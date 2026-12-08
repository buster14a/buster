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
    char d[4];
    strcpy(d, "abc");
    return d[2] + a;
}
