// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef int T;
int f(int c)
{
    for (; c; c -= 1)
        T x;
    return 0;
}
