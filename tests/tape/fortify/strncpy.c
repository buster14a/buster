// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strncpy(char *, const char *, unsigned long);
void copy(void)
{
    char d[2];
    strncpy(d, "abcd", 4);
}
