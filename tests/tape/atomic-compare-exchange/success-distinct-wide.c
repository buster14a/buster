// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The 16-byte form's success with a separate expected object: it keeps its value, the object takes the desired one (#4294).
long run(long x)
{
    unsigned __int128 v = (unsigned long)x;
    unsigned __int128 e = (unsigned long)x;
    unsigned __int128 d = 99;
    int ok = __atomic_compare_exchange_n(&v, &e, d, 0, 5, 5);
    return (long)(v * 1000 + e * 10 + ok);
}
