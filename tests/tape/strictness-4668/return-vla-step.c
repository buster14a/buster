// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static long *address(long x)
{
    long a[x + 2];
    a[1] = x;
    return a + 1;
}

long run(long x)
{
    return *address(x);
}
