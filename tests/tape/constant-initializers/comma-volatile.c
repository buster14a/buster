// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
volatile int x;
int z = (x, 1);

long run(long a)
{
    return z + a;
}
