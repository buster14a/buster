// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A cast to an incomplete record type (#4720): clang says "cast to incomplete type".
struct B
{
    int a;
};
void run(struct B v)
{
    (void)(struct C)v;
}
