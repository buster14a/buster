// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct __attribute__((packed)) P
{
    char c;
    long v;
};

long exchange(struct P* p)
{
    return __atomic_exchange_n(&p->v, 1, 0);
}
