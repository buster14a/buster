// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

static int a[2];
static int b[2];

long run(long x)
{
    return (a == b) + x * 0;
}
