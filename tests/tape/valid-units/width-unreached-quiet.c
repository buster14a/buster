// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constants wider than their targets where no path reaches them, and bit patterns: clang's quiet rows (#4530).
static int g(signed char c) { return c; }
long run(long x)
{
    signed char c = 1;
    int i = 2;
    if (0) c = 300;
    if (0) i = 5000000000;
    if (0) c = 0xe2;
    c = 0 ? 300 : c;
    c = 1 ? c : 0xe2;
    if (0) g(300);
    return x + c + i + g(4);
}
