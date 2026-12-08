// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long run(long x)
{
    return __extension__ ({
        long y = x;
        if (y != 3)
            ;
        else
            y = 4;
        y;
    });
}
