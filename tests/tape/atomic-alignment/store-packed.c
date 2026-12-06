// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct __attribute__((packed)) P
{
    char c;
    long v;
};

void store(struct P* p, long v)
{
    __atomic_store_n(&p->v, v, 5);
}
