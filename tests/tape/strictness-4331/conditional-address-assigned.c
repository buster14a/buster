// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long run(long x)
{
    long y = x;
    long *p = 0;
    long *q = x ? &y : p;
    return *q;
}
