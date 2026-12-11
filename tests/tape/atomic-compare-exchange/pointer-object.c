// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A pointer object's compare-exchange (#4252, c_check_wide.c's region: a static record's pointer member): the exchange
// made where the object holds the expected pointer; where it doesn't, the object kept and its value written back to the
// expected object. A local's too, with a const pointee.
struct region
{
    char* base;
    long used;
};
static struct region shared;
static char cells[8];

long run(long x)
{
    shared.base = 0;
    char* expected = 0;
    char* const first = cells + (x & 3);
    const int made = __atomic_compare_exchange_n(&shared.base, &expected, first, 0, 4, 2);
    char* again = 0;
    const int failed = __atomic_compare_exchange_n(&shared.base, &again, cells + 7, 0, 4, 2);
    const char* local = cells + 5;
    const char* seen = cells + 5;
    const int local_made = __atomic_compare_exchange_n(&local, &seen, (const char*)cells + 6, 1, 5, 5);
    return made * 100000 + failed * 10000 + (shared.base - cells) * 1000 + (again - cells) * 100 + local_made * 10 + (local - cells);
}
