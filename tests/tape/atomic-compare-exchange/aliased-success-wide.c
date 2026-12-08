// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A 16-byte object compared with itself, through cmpxchg16b: the success leaves the desired value (#4294).
long run(long x)
{
    unsigned __int128 v = (unsigned long)x;
    int ok = __atomic_compare_exchange_n(&v, &v, (unsigned __int128)x + 3, 0, 5, 5);
    return (long)v * 10 + ok;
}
