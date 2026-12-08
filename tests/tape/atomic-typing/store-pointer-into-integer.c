// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int x;

void f(void)
{
    __atomic_store_n(&x, (void*)0, 0);
}
