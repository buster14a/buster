// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
void *memset(void *, int, unsigned long);
long run(long x)
{
    _Alignas(64) char d[4];
    d[0] = 1;
    memset(d, 0, 5);
    return d[0] + x;
}
