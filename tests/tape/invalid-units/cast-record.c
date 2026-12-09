// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A cast from one record type to another (#4720): clang says "used type where arithmetic or pointer type is required".
struct A
{
    int a;
};
struct B
{
    int a;
};
struct A run(struct B v)
{
    return (struct A)v;
}
