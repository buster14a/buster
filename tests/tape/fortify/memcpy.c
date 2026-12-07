// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memcpy(void *, const void *, unsigned long);
void copy(void)
{
    char d[2];
    memcpy(d, "abcd", 4);
}
