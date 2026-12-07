// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A one-byte object compared with itself: the store that a success must not make is one byte wide (#4294).
long run(long x)
{
    unsigned char c = (unsigned char)x;
    int ok = __atomic_compare_exchange_n(&c, &c, (unsigned char)(x + 3), 0, 5, 5);
    return c * 10 + ok;
}
