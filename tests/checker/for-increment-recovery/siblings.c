// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct S { int member; } value;

int siblings(int x, int y)
{
    for (; x; ({ x = x; value.missing; }) + ({ y = y; value.other; })) { x--; }
    for (; x; value.other + ({ x = x; value.missing; })) { x--; }
    for (; x; ({ x = x; value.missing; }) + value.other) { x--; }
    return x + y;
}
