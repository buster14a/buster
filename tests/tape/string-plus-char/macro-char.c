// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define APPEND_INDEX 'a'

long run(long x)
{
    char buf[128];
    char *s = buf;
    return x + *(s + APPEND_INDEX);
}
