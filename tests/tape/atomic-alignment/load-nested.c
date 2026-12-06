// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct I
{
    long v;
};

struct __attribute__((packed)) P
{
    char c;
    struct I i;
};

long load(struct P* p)
{
    return __atomic_load_n(&p->i.v, 0);
}
