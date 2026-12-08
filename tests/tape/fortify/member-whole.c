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

struct Pair
{
    char a[2];
    char b[6];
};

long run(long a)
{
    struct Pair p;
    memcpy(p.a, "abcd", 4);
    return p.a[1] + a;
}
