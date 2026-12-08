// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strcat(char *to, const char *from)
{
    unsigned long end = 0;
    unsigned long i = 0;
    while (to[end] != 0)
    {
        end += 1;
    }
    while (from[i] != 0)
    {
        to[end + i] = from[i];
        i += 1;
    }
    to[end + i] = 0;
    return to;
}
long run(long a)
{
    char d[4];
    d[0] = 0;
    strcat(d, "x");
    return d[0] + a;
}
