// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef long U __attribute__((aligned(1)));

long load(U* p)
{
    return __atomic_load_n(p, 0);
}
