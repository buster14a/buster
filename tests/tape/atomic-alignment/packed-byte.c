// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct __attribute__((packed)) P
{
    char c;
    unsigned char x;
};

long run(long x)
{
    struct P p = { 0, (unsigned char)x };
    __atomic_store_n(&p.x, (unsigned char)(x + 1), 0);
    return __atomic_load_n(&p.x, 0);
}
