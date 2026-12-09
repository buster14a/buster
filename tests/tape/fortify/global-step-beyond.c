// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
char gbuf[4];
void clear(void) { memset(gbuf + 8, 0, 1); }
