// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct Record { int value; } record;

int first(int x)
{
    return ({ x = x; record.missing; });
}

int second(int y)
{
    return y + record.missing;
}

int discarded[record.missing];
int final(int z) { return z; }
