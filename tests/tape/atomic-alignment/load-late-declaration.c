// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

extern long value;

long load(void)
{
    return __atomic_load_n(&value, 0);
}

long value __attribute__((aligned(1)));
