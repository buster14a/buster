// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int g(void)
{
    return 0;
}

long h(void)
{
    return 0;
}

long run(long x)
{
    return (g == h) + x * 0;
}
