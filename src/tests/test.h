// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests' framework, in its simplest form (docs/modules.md, "Their tests"):
//
//   BUSTER_TEST(name) { ... }   a test, which registers itself
//   BUSTER_CHECK(condition)     counts a check, and reports one that doesn't hold. From any thread
//   test_checks(count, failed)  the same for a test that counts by itself
//   test_seed, test_rounds      --seed and --rounds, for a test with random inputs or a loop. Without them 1 and 0, where 0 is the test's own number
//   test_random, test_mix       random numbers that are the same everywhere
//   test_main                    runs the tests that its arguments name, or all: what the program's `main` calls
//
// A test without a check fails, and so does a name that fits no test.
//
// The tests run in the order of their files, one after the other in a process of their own. A test that ends this process has failed, by a crash or by exit(0)
// alike, and those behind it run in a new one. With --here they run in the program itself, for a debugger: then one that ends it ends them all.
#pragma once

#include <buster/base.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct Test Test;
struct Test
{
    const char* name;
    void (*run)(void);
};

// Each test leaves a pointer to its entry in the section buster_tests, whose start and end the linker names.
#define BUSTER_TEST(test_name)                                                                                                    \
    static void test_##test_name(void);                                                                                           \
    static const Test test_##test_name##_entry = { .name = #test_name, .run = test_##test_name };                                 \
    static const Test* const test_##test_name##_pointer __attribute__((used, retain, section("buster_tests"))) = &test_##test_name##_entry; \
    static void test_##test_name(void)

#define BUSTER_CHECK(condition) test_check((condition), #condition, __FILE__, __LINE__)

extern uint64_t test_seed;
extern uint64_t test_rounds;

// Returns `passed`, so that a test can stop where going on makes no sense.
bool test_check(bool passed, const char* what, const char* file, uint32_t line);

void test_checks(uint64_t count, uint64_t failed);

// 2^64 divided by the golden ratio: splitmix64's increment, and the multiplier that turns a seed into a state.
#define BUSTER_TEST_GOLDEN_RATIO 0x9E3779B97F4A7C15ull

uint64_t test_mix(uint64_t x);

uint64_t test_random(uint64_t* state);

int test_main(const char* program, int argc, char** argv);
