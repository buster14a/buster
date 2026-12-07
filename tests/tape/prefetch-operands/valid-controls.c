// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void run(const void* p)
{
    __builtin_prefetch(p, 0, 3);
    __builtin_prefetch((void*)0, 1 + 0, (int)3 << 0);
    __builtin_prefetch(0);
    __builtin_prefetch(p, 1 ? 0 : 1, 2 & 3);
}
