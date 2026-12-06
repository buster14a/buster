// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A unit with #pragma pack records and atomics on naturally aligned objects, as the RAD Debugger's unity builds
// have: the atomics reach no packed member, so clang neither warns nor calls a libcall, and the path keeps the unit.
#pragma pack(push, 1)
struct Header
{
    char tag;
    long size;
};
#pragma pack(pop)

struct Counter
{
    int pad;
    long value;
};

static struct Counter counter;

long run(long x)
{
    struct Header h = { 1, x };
    const long size = h.size;
    __atomic_store_n(&counter.value, size, 5);
    long* p = &counter.value;
    return __atomic_add_fetch(p, 3, 5) + __atomic_load_n(&counter.value, 0) + h.tag;
}
