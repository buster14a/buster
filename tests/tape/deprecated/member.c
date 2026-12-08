// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct S
{
    int a __attribute__((deprecated));
};

int f(struct S s)
{
    return s.a;
}
