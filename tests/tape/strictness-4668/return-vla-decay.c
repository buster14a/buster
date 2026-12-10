// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static long *address(long x)
{
    long a[x + 1];
    a[0] = x;
    return a;
}

long run(long x)
{
    return *address(x);
}
