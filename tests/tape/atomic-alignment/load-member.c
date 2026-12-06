// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct P
{
    char c;
    long v __attribute__((packed));
};

long load(struct P* p)
{
    return __atomic_load_n(&p->v, 0);
}
