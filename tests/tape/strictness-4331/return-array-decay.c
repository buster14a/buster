// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static int *address(long x)
{
    int a[4] = { (int)x };
    return a;
}

long run(long x)
{
    return *address(x);
}
