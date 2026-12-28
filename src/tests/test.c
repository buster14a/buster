// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <tests/paths.h>
#include <tests/test.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// More failed checks of a test than these are counted, but not written.
#define BUSTER_TEST_REPORTED 20

// The linker's names for the start and the end of the section.
extern const Test* const __start_buster_tests[];
extern const Test* const __stop_buster_tests[];

uint64_t test_seed = 1;
uint64_t test_rounds;

static uint64_t test_count;
static uint64_t test_failures;

#if !defined(BUSTER_UNIT)
// paths.h's, which main.c's unit defines in build/compiler.
_Thread_local char oracle_temporary_buffer[BUSTER_TEST_TEMPORARY_BYTES];
#endif

bool test_check(bool passed, const char* what, const char* file, uint32_t line)
{
    __atomic_add_fetch(&test_count, 1, __ATOMIC_RELAXED);
    if (!passed && __atomic_add_fetch(&test_failures, 1, __ATOMIC_RELAXED) <= BUSTER_TEST_REPORTED)
    {
        fprintf(stderr, "%s:%u: this doesn't hold: %s\n", file, line, what);
    }
    return passed;
}

void test_checks(uint64_t count, uint64_t failed)
{
    __atomic_add_fetch(&test_count, count, __ATOMIC_RELAXED);
    __atomic_add_fetch(&test_failures, failed, __ATOMIC_RELAXED);
}

// splitmix64's finalizer, which also turns a record's key into its hash.
uint64_t test_mix(uint64_t x)
{
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// splitmix64.
uint64_t test_random(uint64_t* state)
{
    *state += BUSTER_TEST_GOLDEN_RATIO;
    return test_mix(*state);
}

static const Test* test_find(const char* name)
{
    const Test* found = NULL;
    for (const Test* const* test = __start_buster_tests; test < __stop_buster_tests; test += 1)
    {
        found = strcmp((*test)->name, name) == 0 ? *test : found;
    }
    return found;
}

static bool test_number(const char* text, uint64_t* value)
{
    char* end = NULL;
    const bool digits = text[0] >= '0' && text[0] <= '9';
    *value = digits ? strtoull(text, &end, 10) : 0;
    return digits && *end == 0;
}

// Whether the test runs: every one does where the arguments name none.
static bool test_chosen(const Test* test, int argc, char** argv)
{
    bool named = false;
    bool chosen = false;
    for (int i = 0; i < argc; i += 1)
    {
        const bool option = argv[i][0] == '-';
        named = named || !option;
        chosen = chosen || (!option && strcmp(argv[i], test->name) == 0);
        i += option ? 1 : 0;
    }
    return chosen || !named;
}

int test_main(const char* program, int argc, char** argv)
{
    bool valid = true;
    bool lists = false;
    for (int i = 0; i < argc && valid; i += 1)
    {
        const bool seed = strcmp(argv[i], "--seed") == 0;
        const bool rounds = strcmp(argv[i], "--rounds") == 0;
        if (strcmp(argv[i], "--list") == 0)
        {
            lists = argc == 1;
            valid = lists;
        }
        else if (seed || rounds)
        {
            valid = i + 1 < argc && test_number(argv[i + 1], seed ? &test_seed : &test_rounds);
            i += 1;
        }
        else if (test_find(argv[i]) == NULL)
        {
            fprintf(stderr, "%s: no test has the name %s\n", program, argv[i]);
            valid = false;
        }
    }
    uint64_t ran = 0;
    uint64_t checks = 0;
    uint64_t failed = 0;
    for (const Test* const* test = __start_buster_tests; valid && test < __stop_buster_tests; test += 1)
    {
        if (lists)
        {
            printf("%s\n", (*test)->name);
        }
        else if (test_chosen(*test, argc, argv))
        {
            test_count = 0;
            test_failures = 0;
            (*test)->run();
            const bool passed = test_failures == 0 && test_count != 0;
            printf("%s: %llu checks, %llu failed%s\n", (*test)->name, (unsigned long long)test_count, (unsigned long long)test_failures,
                   test_count == 0 ? ": a test without a check fails" : "");
            fflush(stdout);
            ran += 1;
            checks += test_count;
            failed += passed ? 0 : 1;
        }
    }
    if (!valid)
    {
        fprintf(stderr, "usage: %s [--list | [--seed N] [--rounds N] [TEST...]]\n", program);
    }
    else if (!lists)
    {
        printf("%s: %llu tests, %llu checks, %llu tests failed\n", program, (unsigned long long)ran, (unsigned long long)checks, (unsigned long long)failed);
    }
    return !valid ? 2 : failed != 0 || (ran == 0 && !lists) ? 1 : 0;
}

#if defined(BUSTER_TEST_PROGRAM)
// A module's test is a program of its own (module-tests). In build/compiler test-lanes runs the tests.
int main(int argc, char** argv)
{
    const char* const slash = strrchr(argv[0], '/');
    return test_main(slash != NULL ? slash + 1 : argv[0], argc - 1, argv + 1);
}
#endif
