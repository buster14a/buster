// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

__attribute__((deprecated)) int g(void);

int f(void)
{
    int (*p)(void) = g;
    return p != 0;
}
