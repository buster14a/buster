// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long run(long x)
{
    char buf[256];
    int table[256];
    for (long i = 0; i < 256; i += 1)
    {
        buf[i] = (char)(i + 1);
        table[i] = (int)(i + 1);
    }
    char *s = buf;
    int *q = table;
    int c = 'a';
    long r = x;
    r += *(s + 97);
    r += *(buf + 64);
    r += s[c];
    r += *(q + 'a');
    r += *(s + ('a'));
    r += *(s + (int)'a');
    r += *(s + +'a');
    r += *(s + ('a' - 'a'));
    s += 'a';
    r += *s;
    r += s[0];
    return r;
}
