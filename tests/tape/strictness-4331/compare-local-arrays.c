// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long run(long x)
{
    int a[2] = { 0 };
    int b[2] = { 0 };
    return (a != b) + x * 0;
}
