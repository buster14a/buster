// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long value __attribute__((aligned(1)));

void store(long v)
{
    __atomic_store_n(&value, v, 0);
}
