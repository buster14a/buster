// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
static long table[2] = { 3, 5 };
long run(long x)
{
    long* p = table;
    long r = 0;
    if (likely(p != 0))
    {
        r += 1;
    }
    if (unlikely(x > 100))
    {
        r += 100;
    }
    if (__builtin_expect(x == 17, 1))
    {
        r += 10;
    }
    r += __builtin_expect(x, 17) + __builtin_expect((char)x, 'a') + __builtin_expect(x > 3 && p[1] == 5, 1);
    return r;
}
