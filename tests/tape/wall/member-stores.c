// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4745: `p->f = y;` of integer members of each width, the fast statement's shape: the -Wall variant writes the plain
// unit's bytes, the value in r10 as its general path loads it. run's values are clang -O0's.
struct record
{
    long wide;
    int word;
    unsigned char byte;
    short half;
};

static void fill(struct record* out, long wide, int word)
{
    unsigned char byte = (unsigned char)(word * 3);
    short half = (short)(wide - word);
    out->wide = wide;
    out->word = word;
    out->byte = byte;
    out->half = half;
}

long run(long x)
{
    struct record records[4];
    long sum = 0;
    for (int i = 0; i < 4; i += 1)
    {
        fill(&records[i], x * 1000003 + i, (int)x - i);
        struct record* const r = &records[i];
        long wide = r->wide + 1;
        r->wide = wide;
        sum = sum * 31 + r->wide + r->word + r->byte + r->half;
    }
    return sum;
}
