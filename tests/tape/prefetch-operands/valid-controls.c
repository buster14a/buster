// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
long run(long x)
{
    const void* p = &x;
    __builtin_prefetch(p, 0, 3);
    __builtin_prefetch((void*)0, 1 + 0, (int)3 << 0);
    __builtin_prefetch(0);
    __builtin_prefetch(p, 1 ? 0 : 1, 2 & 3);
    __builtin_prefetch(p, ((0) >> 2) & 1, (0) & 0x3);
    __builtin_prefetch(p, (1) * 1, (3) * 1);
    return x + 1;
}
