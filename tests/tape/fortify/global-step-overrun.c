// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
char *strcpy(char *, const char *);
char gbuf[4];
void copy(void) { strcpy(gbuf + 1, "abc"); }
