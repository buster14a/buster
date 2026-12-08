// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memcpy(void *to, const void *from, unsigned long count)
{
    char *out = to;
    const char *in = from;
    for (unsigned long i = 0; i < count; i += 1)
    {
        out[i] = in[i];
    }
    return to;
}

long run(long a)
{
    char d[4];
    char *p = d;
    memcpy(p, "abcd", 4);
    return p[3] + a;
}
