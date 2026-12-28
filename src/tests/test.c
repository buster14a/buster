// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <tests/test.h>

// ---------------------------------------------------------------------------------------------------------------------
// Inputs

// splitmix64's finalizer, which also turns a record's key into its hash.
uint64_t lane_test_mix(uint64_t x)
{
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// splitmix64.
uint64_t lane_test_random(uint64_t* state)
{
    *state += BUSTER_LANE_TEST_GOLDEN_RATIO;
    return lane_test_mix(*state);
}
