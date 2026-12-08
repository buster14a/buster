// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
struct Pair
{
    char a[2];
    char b[6];
};
void fill(void)
{
    struct Pair p;
    memset(p.b, 0, 7);
}
