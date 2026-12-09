// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Steps inside their objects, and an exact fit from one, stay on the path (#4507): a global's array through its register
// address, and a local's whose neighbour starts where it ends.
void *memset(void *to, int value, unsigned long count)
{
    char *out = to;
    for (unsigned long i = 0; i < count; i += 1)
    {
        out[i] = (char)value;
    }
    return to;
}
char gbuf[8];
long run(long x)
{
    char b[8];
    char a[4];
    memset(b, 1, 8);
    memset(a, 2, 4);
    memset(a + 2, 3, 2);
    memset(gbuf + 4, 4, 4);
    memset(gbuf, 5, 2);
    return x + a[0] + a[3] + b[7] + gbuf[0] + gbuf[7];
}
