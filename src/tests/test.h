// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The smallest test framework: a test registers itself, counts its checks, and fails without any.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// 2^64 divided by the golden ratio: splitmix64's increment, and the multiplier that turns --seed N into a state.
#define BUSTER_LANE_TEST_GOLDEN_RATIO 0x9E3779B97F4A7C15ull

uint64_t lane_test_mix(uint64_t x);

uint64_t lane_test_random(uint64_t* state);
