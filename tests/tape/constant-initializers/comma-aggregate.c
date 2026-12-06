// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int x;
int z[2] = { 0, ((x, 1), 2) };

long run(long a)
{
    return z[1] + a;
}
