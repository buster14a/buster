// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static char *address(long x)
{
    char s[] = "abc";
    (void)x;
    return s;
}

long run(long x)
{
    return *address(x);
}
