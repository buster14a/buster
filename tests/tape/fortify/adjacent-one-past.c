// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
long run(void)
{
    char b[8];
    char a[4];
    a[0] = 1;
    b[0] = 2;
    memset(a + 4, 0, 5);
    return a[0] + b[0];
}
