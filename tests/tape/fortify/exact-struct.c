// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *to, int value, unsigned long count)
{
    unsigned char *out = to;
    for (unsigned long i = 0; i < count; i += 1)
    {
        out[i] = (unsigned char)value;
    }
    return to;
}
struct Outer
{
    int x;
    char arr[8];
};
long run(long a)
{
    struct Outer o;
    memset(&o, 0, sizeof o);
    return o.arr[7] + a;
}
