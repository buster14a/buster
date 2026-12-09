// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
static char sbuf[4];
void clear(void) { memset(sbuf - 1, 0, 1); }
