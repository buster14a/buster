// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

long load(void* q)
{
#pragma pack(push, 1)
    struct P
    {
        char c;
        long v;
    };
#pragma pack(pop)
    struct P* p = q;
    return __atomic_load_n(&p->v, 0);
}
