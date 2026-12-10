// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static char buf[128];
static char *p = buf + 'a';

long run(long x)
{
    return x + *p;
}
