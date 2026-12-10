// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Beside #4722's refusals: an ordinary vector's elements and a volatile vector read whole stay on the tape path.
typedef int V4 __attribute__((vector_size(16)));
static V4 plain = { 1, 2, 3, 4 };
static volatile V4 whole = { 10, 20, 30, 40 };
long run(long x)
{
    V4 copy = whole;
    plain[1] = (int)x;
    return plain[0] + plain[1] + plain[(int)x & 3] + copy[3];
}
