// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memmove(void *, const void *, unsigned long);
void move(void)
{
    char d[2];
    memmove(d, "abcd", 4);
}
