// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <tests/paths.h>
#include <tests/test.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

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
        i += option && strcmp(argv[i], "--here") != 0 ? 1 : 0;
    }
    return chosen || !named;
}

// What the program and the process that runs its tests share.
typedef struct TestShared TestShared;
struct TestShared
{
    uint64_t ran;
    uint64_t checks;
    uint64_t failed;
    uint32_t at;   // the test that runs, by its place in the section
    uint32_t done; // the ones before this have ended
};

static uint32_t test_total(void)
{
    return (uint32_t)(__stop_buster_tests - __start_buster_tests);
}

// Runs the chosen tests that aren't done.
static void test_run(int argc, char** argv, TestShared* shared)
{
    for (uint32_t i = shared->done; i < test_total(); i += 1)
    {
        const Test* const test = __start_buster_tests[i];
        shared->at = i;
        if (test_chosen(test, argc, argv))
        {
            test_count = 0;
            test_failures = 0;
            test->run();
            const bool passed = test_failures == 0 && test_count != 0;
            printf("%s: %llu checks, %llu failed%s\n", test->name, (unsigned long long)test_count, (unsigned long long)test_failures, test_count == 0 ? ": a test without a check fails" : "");
            fflush(stdout);
            shared->ran += 1;
            shared->checks += test_count;
            shared->failed += passed ? 0 : 1;
        }
        shared->done = i + 1;
    }
}

// Runs the chosen tests in a process of their own, and those behind one that ends it in the next. Whatever ends it early is that test's failure, also with
// status 0. After the last test the process ends as a program does, so what it finds then, such as a leak, counts too.
static void test_run_apart(int argc, char** argv, TestShared* shared)
{
    bool more = true;
    while (more)
    {
        fflush(NULL);
        const pid_t parent = getpid();
        const pid_t child = fork();
        if (child == 0)
        {
            // Whoever ends the program ends its tests too. A line that a test has written isn't lost with it.
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            setvbuf(stdout, NULL, _IOLBF, 0);
            if (getppid() == parent)
            {
                test_run(argc, argv, shared);
            }
            exit(0);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        const bool all = shared->done == test_total();
        const bool good = waited && all && status == 0;
        if (!good)
        {
            const bool signaled = waited && WIFSIGNALED(status);
            printf("%s: %s %d\n", !waited ? "the tests' process" : all ? "after the last test" : __start_buster_tests[shared->at]->name, !waited ? "there is none, and it is" : signaled ? "ended by signal" : "it ended the process, with status",
                   !waited ? (int)child : signaled ? WTERMSIG(status) : WEXITSTATUS(status));
            fflush(stdout);
            shared->ran += waited && !all ? 1 : 0;
            shared->failed += 1;
            shared->done = waited && !all ? shared->at + 1 : test_total();
        }
        more = !good && shared->done < test_total();
    }
}

int test_main(const char* program, int argc, char** argv)
{
    bool valid = true;
    bool lists = false;
    bool here = false;
    for (int i = 0; i < argc && valid; i += 1)
    {
        const bool seed = strcmp(argv[i], "--seed") == 0;
        const bool rounds = strcmp(argv[i], "--rounds") == 0;
        if (strcmp(argv[i], "--list") == 0)
        {
            lists = argc == 1;
            valid = lists;
        }
        else if (strcmp(argv[i], "--here") == 0)
        {
            here = true;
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
    TestShared own = { 0 };
    TestShared* const mapped = valid && !lists && !here ? mmap(NULL, sizeof(TestShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    TestShared* const shared = mapped != MAP_FAILED ? mapped : &own;
    if (!valid)
    {
        fprintf(stderr, "usage: %s [--list | [--here] [--seed N] [--rounds N] [TEST...]]\n", program);
    }
    else if (lists)
    {
        for (uint32_t i = 0; i < test_total(); i += 1)
        {
            printf("%s\n", __start_buster_tests[i]->name);
        }
    }
    else
    {
        if (here)
        {
            test_run(argc, argv, shared);
        }
        else if (mapped != MAP_FAILED)
        {
            test_run_apart(argc, argv, shared);
        }
        printf("%s: %llu tests, %llu checks, %llu tests failed\n", program, (unsigned long long)shared->ran, (unsigned long long)shared->checks, (unsigned long long)shared->failed);
    }
    const bool passed = lists || (shared->failed == 0 && shared->ran != 0);
    if (mapped != MAP_FAILED)
    {
        munmap(mapped, sizeof(TestShared));
    }
    return !valid ? 2 : passed ? 0 : 1;
}

#if defined(BUSTER_TEST_PROGRAM)
// A module's test is a program of its own (module-tests). In build/compiler test-lanes runs the tests.
int main(int argc, char** argv)
{
    const char* const slash = strrchr(argv[0], '/');
    return test_main(slash != NULL ? slash + 1 : argv[0], argc - 1, argv + 1);
}
#endif
