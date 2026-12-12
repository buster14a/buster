// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4245's first cut: writable non-TLS objects in sections whose names do not start with '.': a tentative
// object as zero-filled PROGBITS beside initialized ones and a pointer at another object of the same
// section, a static's beside globals, and one aligned past its section's other members.

static long seeded __attribute__((section("tape_wsec"))) = 5;
static long *seeded_place __attribute__((section("tape_wsec"))) = &seeded;
long tentative __attribute__((section("tape_wsec")));
static long local_zero __attribute__((section("tape_wsec")));
__attribute__((aligned(16))) long aligned_member __attribute__((section("tape_wsec"))) = 7;
static long *tentative_place __attribute__((section("tape_wptr"))) = &tentative;

long run(long x)
{
    tentative = x + local_zero + *seeded_place;
    local_zero = tentative + aligned_member;
    long total = tentative * 10 + local_zero;
    total = total * 10 + **&tentative_place + seeded;
    total = total * 10 + ((unsigned long)&aligned_member & 15ul);
    return total;
}
