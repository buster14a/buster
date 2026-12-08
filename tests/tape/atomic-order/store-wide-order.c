// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// clang converts the order 0x100000005 to int 5, __ATOMIC_SEQ_CST: the store must be followed by a fence (#4295).
long run(long x)
{
    __atomic_store_n(&x, 1, 0x100000005L);
    return x;
}
