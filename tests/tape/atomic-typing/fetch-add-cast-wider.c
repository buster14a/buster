// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int x;

long f(void)
{
    return __atomic_fetch_add((long*)&x, 1, 0);
}
