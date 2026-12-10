// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int f(int *x)
{
    if (__builtin_expect(x, 0))
    {
        return 1;
    }
    return 0;
}
