// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long load(void* q)
{
    typedef long U __attribute__((aligned(1)));
    return __atomic_load_n((U*)q, 0);
}
