// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The expected object is the compared object: a successful exchange leaves the desired value, not the expected one (#4294).
long run(long x)
{
    long v = x;
    int ok = __atomic_compare_exchange_n(&v, &v, x + 3, 0, 5, 5);
    return v * 10 + ok;
}
