// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A block's reduced-alignment typedef for an unaligned read, as xxHash's XXH_read64 has, in a unit whose atomics are
// in another function: the typedef can reach none of them, so the path keeps the unit.
static unsigned long long read64(const void* p)
{
    typedef __attribute__((aligned(1))) unsigned long long unaligned64;
    return *(const unaligned64*)p;
}

static long counter;

long run(long x)
{
    unsigned char bytes[9] = { 0, 1, 0, 0, 0, 0, 0, 0, 0 };
    __atomic_store_n(&counter, x + (long)read64(bytes + 1), 5);
    return __atomic_load_n(&counter, 5);
}
