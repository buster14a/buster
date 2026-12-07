// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strncpy(char *to, const char *from, unsigned long count)
{
    unsigned long i = 0;
    for (; i < count && from[i] != 0; i += 1)
    {
        to[i] = from[i];
    }
    for (; i < count; i += 1)
    {
        to[i] = 0;
    }
    return to;
}

long run(long a)
{
    char d[4];
    strncpy(d, "abc", 4);
    return d[0] + a;
}
