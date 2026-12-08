// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A failed exchange writes the object's current value back to the expected object, and leaves the object (#4294).
long run(long x)
{
    long v = x + 1;
    long e = x;
    int ok = __atomic_compare_exchange_n(&v, &e, 99, 0, 5, 5);
    return v * 1000 + e * 10 + ok;
}
