// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int* p;

int* f(void)
{
    long* q = 0;
    return __atomic_exchange_n(&p, q, 0);
}
