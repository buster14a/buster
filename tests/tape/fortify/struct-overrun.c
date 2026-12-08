// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
struct Outer
{
    int x;
    char arr[8];
};
void fill(void)
{
    struct Outer o;
    memset(&o, 0, sizeof o + 1);
}
