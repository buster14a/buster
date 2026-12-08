// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static int *address(long x)
{
    return (int[2]){ (int)x, 2 };
}

long run(long x)
{
    return *address(x);
}
