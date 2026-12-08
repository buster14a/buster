// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
void fill(void)
{
    char d[2];
    memset(d, 0, 4);
}
