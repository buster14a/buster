// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static char *address(long x)
{
    char b = (char)x;
    return (char *)&b;
}

long run(long x)
{
    return *address(x);
}
