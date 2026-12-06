// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct __attribute__((aligned(16))) S
{
    long x;
    long y;
};

long run(long x)
{
    struct S s = { x, x + 3 };
    __atomic_store_n(&s.x, x, 5);
    return __atomic_load_n(&s.x, 0) + __atomic_load_n(&s.y, 2);
}
