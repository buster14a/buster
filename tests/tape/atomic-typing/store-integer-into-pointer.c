// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int* p;

void f(void)
{
    __atomic_store_n(&p, 5, 0);
}
