// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int printf(const char *, ...);
struct Record { int value; } record;

int first(int x)
{
    if (({ printf("%d", 1.5); x = x; record.missing; }) + 1) return 1;
    return x;
}

int second(int y)
{
    if (({ y = y; record.missing; }) + 1) return 2;
    return y;
}
