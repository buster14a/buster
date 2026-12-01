// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int valid(int x)
{
    for (int i = 0; i < 3; i += ({ int step = 1; step; }))
    {
        x += i;
    }
    return x;
}
