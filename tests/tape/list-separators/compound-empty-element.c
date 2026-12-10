// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int f(int x)
{
    return (int[]){ 1,, 2 }[0] + x;
}
