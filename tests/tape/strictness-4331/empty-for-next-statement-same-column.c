// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long run(long x)
{
    long y = 0;
    for (y = 0; y < x; y += 4);
    return y;
}
