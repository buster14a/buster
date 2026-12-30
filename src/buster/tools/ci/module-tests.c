// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Compiles each module alone and runs its test, a program of its own (#6269, docs/modules.md, "Their tests"):
//
//   module-tests DIRECTORY [--jobs N] [--table FILE] [MODULE...] [-- FLAG...]
//   module-tests --self-test DIRECTORY
//
// The table (modules.txt beside this file) says which modules there are, in which order, and which file has the test of each. The FLAGs are the target's
// and the sanitizer's. They go to each compile and each link, behind the table's own. DIRECTORY gets the objects and programs. It has to be there.
//
//   1. In an area with tests every module that has code needs one.
//   2. Each .c file of a module, and its test, compiles alone, once with each set of flags that the table's lines `alone` have. A warning is an error, and
//      so is a function that is neither static nor declared before it.
//   3. A test is linked with the framework, its module, and the modules that this one may use. So a module that uses a later one doesn't link.
//   4. The tests run. One that ends by itself with status 0 has passed. After BUSTER_MODULE_TESTS_SECONDS it is stopped, and has failed.
//
// A test line with flags of its own is the same test, of the module as these flags make it: os.h's other form. Under a sanitizer only the lines without
// any run, since os.h picks its form there itself.
//
// CLANG in the environment names another clang than PATH's. Exit status: 0 all pass, 1 something doesn't, 2 a wrong command or table.
//
// Layout: Job (processes, some at a time); Plan (what to compile, link and run); the self-test, on small trees; main. It is CI tooling outside the
// compile path and has no vector path.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "modules_table.h"

#define BUSTER_MODULE_TESTS_SECONDS 300
#define BUSTER_MODULE_TESTS_FRAMEWORK "src/tests/test.c"

// ---------------------------------------------------------------------------
// Job
// ---------------------------------------------------------------------------

typedef struct Job Job;
struct Job
{
    const char* what; // for the reader
    char** words;     // the command, up to a null
    uint32_t count;
    uint32_t capacity;
    const char* log; // where its output goes
    pid_t process;
    struct timespec started;
    int status; // its exit status, or -1 for one that a signal ended
    bool passed;
    bool stopped; // it took too long
};

typedef struct Jobs Jobs;
struct Jobs
{
    Job* items;
    uint32_t count;
    uint32_t capacity;
};

static void job_word(Job* job, const char* word)
{
    job->words = modules_grow(job->words, &job->capacity, job->count + 2u, sizeof(char*));
    job->words[job->count] = modules_text("%s", word);
    job->count += 1u;
    job->words[job->count] = NULL;
}

static void job_words(Job* job, char* const* words)
{
    for (uint32_t i = 0u; words[i] != NULL; i += 1u)
    {
        job_word(job, words[i]);
    }
}

static Job* jobs_add(Jobs* jobs, const char* what, const char* log)
{
    jobs->items = modules_grow(jobs->items, &jobs->capacity, jobs->count + 1u, sizeof(Job));
    Job* const job = &jobs->items[jobs->count];
    *job = (Job){ .what = what, .log = log };
    jobs->count += 1u;
    return job;
}

static void job_start(Job* job)
{
    fflush(NULL);
    clock_gettime(CLOCK_MONOTONIC, &job->started);
    job->process = fork();
    if (job->process == 0)
    {
        const int log = open(job->log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        const int nothing = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const bool ready = setpgid(0, 0) == 0 && log >= 0 && nothing >= 0 && dup2(nothing, STDIN_FILENO) >= 0 && dup2(log, STDOUT_FILENO) >= 0 && dup2(log, STDERR_FILENO) >= 0;
        if (ready)
        {
            execvp(job->words[0], job->words);
            fprintf(stderr, "can't start %s: %s\n", job->words[0], strerror(errno));
        }
        _exit(127);
    }
    if (job->process < 0)
    {
        modules_die("can't start %s: %s", job->what, strerror(errno));
    }
}

// Runs the jobs, WIDTH at a time. A process that ends leaves its place to the next one. Returns how many failed.
static uint32_t jobs_run(Jobs* jobs, uint32_t width, int64_t seconds)
{
    uint32_t next = 0u;
    uint32_t running = 0u;
    uint32_t failed = 0u;
    while (next < jobs->count || running != 0u)
    {
        while (next < jobs->count && running < width)
        {
            job_start(&jobs->items[next]);
            next += 1u;
            running += 1u;
        }
        int status = 0;
        const pid_t ended = waitpid(-1, &status, WNOHANG);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        for (uint32_t i = 0u; i < next; i += 1u)
        {
            Job* const job = &jobs->items[i];
            if (job->process > 0 && ended == job->process)
            {
                // What the test has left behind goes with it.
                kill(-job->process, SIGKILL);
                job->process = 0;
                job->status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
                job->passed = job->status == 0 && !job->stopped;
                failed += job->passed ? 0u : 1u;
                running -= 1u;
            }
            else if (job->process > 0 && !job->stopped && now.tv_sec - job->started.tv_sec > seconds)
            {
                job->stopped = true;
                kill(-job->process, SIGKILL);
            }
        }
        if (ended <= 0)
        {
            nanosleep(&(struct timespec){ .tv_nsec = 2000000 }, NULL);
        }
    }
    return failed;
}

// Says which jobs failed, with their commands and all that they wrote.
static void jobs_report(const Jobs* jobs)
{
    for (uint32_t i = 0u; i < jobs->count; i += 1u)
    {
        const Job* const job = &jobs->items[i];
        if (!job->passed)
        {
            char* const said = modules_read(job->log);
            printf("module-tests: FAIL: %s%s\n ", job->what, job->stopped ? ", which didn't end in time" : "");
            for (uint32_t w = 0u; w < job->count; w += 1u)
            {
                printf(" %s", job->words[w]);
            }
            printf("\n%s", said != NULL ? said : "");
            free(said);
        }
    }
    fflush(stdout);
}

// ---------------------------------------------------------------------------
// Plan
// ---------------------------------------------------------------------------

typedef struct Plan Plan;
struct Plan
{
    const ModulesTable* table;
    const char* directory;
    const char* clang;
    char* const* flags; // the command's
    uint32_t width;
    int64_t seconds;
    bool* asked; // for each module: whether its test runs
    Jobs compiles;
    Jobs links;
    Jobs runs;
};

static bool ends_in(const char* path, const char* end)
{
    const size_t length = strlen(path);
    return length >= strlen(end) && strcmp(path + length - strlen(end), end) == 0;
}

// The place of a file's object: its path without the slashes, for one set of flags and one form.
static char* plan_object(const Plan* plan, uint32_t set, uint32_t form, const char* file)
{
    char* const name = modules_text("%s/%s.%u.%s", plan->directory, plan->table->alone[set][0], form, file);
    for (char* c = name + strlen(plan->directory) + 1u; *c != '\0'; c += 1)
    {
        *c = *c == '/' ? '-' : *c;
    }
    return modules_text("%s.o", name);
}

static void plan_compile(Plan* plan, uint32_t set, uint32_t form, const char* file, char* const* more)
{
    char* const object = plan_object(plan, set, form, file);
    Job* const job = jobs_add(&plan->compiles, modules_text("%s alone, with the flags of %s", file, plan->table->alone[set][0]), modules_text("%s.log", object));
    job_words(job, (char*[]){ (char*)(uintptr_t)plan->clang, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-command-line-argument", "-Wmissing-prototypes", "-Isrc", NULL });
    job_words(job, plan->table->alone[set] + 1);
    job_words(job, more);
    job_words(job, plan->flags);
    job_words(job, (char*[]){ "-c", (char*)(uintptr_t)file, "-o", object, NULL });
}

// Compiles the files of a module.
static void plan_module(Plan* plan, uint32_t set, uint32_t form, uint32_t module, char* const* more)
{
    for (uint32_t f = 0u; f < plan->table->file_count; f += 1u)
    {
        const ModulesFile* const file = &plan->table->files[f];
        if (file->module == module && ends_in(file->path, ".c"))
        {
            plan_compile(plan, set, form, file->path, more);
        }
    }
}

// One test with one set of flags: its own files, its program, and the run. Form 0 is the module as every other test has it.
static void plan_test(Plan* plan, uint32_t set, uint32_t form, const ModulesTest* test)
{
    const ModulesTable* const table = plan->table;
    const char* const module = table->modules[test->module].name;
    char* const name = modules_text("%s%s%s, with the flags of %s", module, form != 0u ? " with " : "", form != 0u ? test->flags[0] : "", table->alone[set][0]);
    char* const program = modules_text("%s/%s.%u.%s", plan->directory, table->alone[set][0], form, module);
    plan_compile(plan, set, form, test->file, test->flags);
    if (form != 0u)
    {
        plan_module(plan, set, form, test->module, test->flags);
    }
    Job* const link = jobs_add(&plan->links, modules_text("linking the test of %s", name), modules_text("%s.link", program));
    job_words(link, (char*[]){ (char*)(uintptr_t)plan->clang, plan_object(plan, set, form, test->file), plan_object(plan, set, 0u, BUSTER_MODULE_TESTS_FRAMEWORK), NULL });
    for (uint32_t f = 0u; f < table->file_count; f += 1u)
    {
        const ModulesFile* const file = &table->files[f];
        if (file->module != BUSTER_MODULES_NONE && ends_in(file->path, ".c") && modules_ordered(table, test->module, file->module))
        {
            job_word(link, plan_object(plan, set, file->module == test->module ? form : 0u, file->path));
        }
    }
    job_words(link, plan->flags);
    job_words(link, (char*[]){ "-o", program, NULL });
    job_word(jobs_add(&plan->runs, modules_text("the test of %s", name), modules_text("%s.out", program)), program);
}

// Whether every module with code has a test, in each area that has one. The others are named.
static bool plan_complete(const ModulesTable* table)
{
    uint32_t missing = 0u;
    for (uint32_t m = 0u; m < table->module_count; m += 1u)
    {
        bool area = false;
        bool tested = false;
        bool code = false;
        for (uint32_t t = 0u; t < table->test_count; t += 1u)
        {
            area = area || table->modules[table->tests[t].module].area == table->modules[m].area;
            tested = tested || (table->tests[t].module == m && table->tests[t].flags[0] == NULL);
        }
        for (uint32_t f = 0u; f < table->file_count; f += 1u)
        {
            code = code || (table->files[f].module == m && ends_in(table->files[f].path, ".c"));
        }
        if (area && code && !tested)
        {
            printf("module-tests: FAIL: %s has code and no test in %s\n", table->modules[m].name, table->path);
            missing += 1u;
        }
    }
    return missing == 0u;
}

// Runs the plan's steps. A step that fails ends it, since the next one needs its files.
static bool plan_run(Plan* plan)
{
    const ModulesTable* const table = plan->table;
    bool sanitized = false;
    for (uint32_t i = 0u; plan->flags[i] != NULL; i += 1u)
    {
        sanitized = sanitized || strncmp(plan->flags[i], "-fsanitize=", 11u) == 0;
    }
    // What a test that is asked for is linked with.
    bool* const needed = calloc(table->module_count, sizeof(bool));
    for (uint32_t m = 0u; needed != NULL && m < table->module_count; m += 1u)
    {
        for (uint32_t n = 0u; n < table->module_count; n += 1u)
        {
            needed[n] = needed[n] || (plan->asked[m] && modules_ordered(table, m, n));
        }
    }
    if (needed == NULL)
    {
        modules_die("out of memory");
    }
    char* none[1] = { NULL };
    uint32_t skipped = 0u;
    for (uint32_t set = 0u; set < table->alone_count; set += 1u)
    {
        plan_compile(plan, set, 0u, BUSTER_MODULE_TESTS_FRAMEWORK, (char*[]){ "-DBUSTER_TEST_PROGRAM", NULL });
        for (uint32_t m = 0u; m < table->module_count; m += 1u)
        {
            if (needed[m])
            {
                plan_module(plan, set, 0u, m, none);
            }
        }
        for (uint32_t t = 0u; t < table->test_count; t += 1u)
        {
            const ModulesTest* const test = &table->tests[t];
            const bool form = test->flags[0] != NULL;
            if (plan->asked[test->module] && !(form && sanitized))
            {
                plan_test(plan, set, form ? t + 1u : 0u, test);
            }
            skipped += plan->asked[test->module] && form && sanitized ? 1u : 0u;
        }
    }
    free(needed);
    Jobs* const steps[] = { &plan->compiles, &plan->links, &plan->runs };
    bool passed = true;
    for (uint32_t i = 0u; passed && i < 3u; i += 1u)
    {
        passed = jobs_run(steps[i], plan->width, plan->seconds) == 0u;
        jobs_report(steps[i]);
    }
    for (uint32_t i = 0u; passed && i < plan->runs.count; i += 1u)
    {
        // A test's last line has its numbers.
        char* const said = modules_read(plan->runs.items[i].log);
        const size_t length = said != NULL ? strlen(said) : 0u;
        const char* const last = length > 1u ? memrchr(said, '\n', length - 1u) : NULL;
        printf("%s: %s", plan->runs.items[i].what, last != NULL ? last + 1 : length != 0u ? said : "\n");
        free(said);
    }
    printf("module-tests: %u files compiled alone, %u tests%s: %s\n", plan->compiles.count, plan->runs.count, skipped != 0u ? ", without os.h's other form, which no sanitizer build has" : "",
           passed ? "all pass" : "FAIL");
    return passed;
}

// Reads the command's words and runs it. The exit status.
static int module_tests(int argc, char** argv, int64_t seconds)
{
    static char* no_flags[1] = { NULL };
    const char* table_path = "src/buster/tools/ci/modules.txt";
    const char* directory = NULL;
    const char* jobs = NULL;
    char* const* flags = no_flags;
    const char** const names = calloc((size_t)argc + 1u, sizeof(char*));
    uint32_t name_count = 0u;
    bool good = names != NULL;
    for (int i = 1; good && i < argc && flags == no_flags; i += 1)
    {
        const char* const value = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(argv[i], "--") == 0)
        {
            flags = argv + i + 1;
        }
        else if (strcmp(argv[i], "--jobs") == 0 || strcmp(argv[i], "--table") == 0)
        {
            good = value != NULL;
            *(argv[i][2] == 'j' ? &jobs : &table_path) = value;
            i += 1;
        }
        else if (argv[i][0] == '-')
        {
            good = false;
        }
        else if (directory == NULL)
        {
            directory = argv[i];
        }
        else
        {
            names[name_count] = argv[i];
            name_count += 1u;
        }
    }
    char* end = NULL;
    const long width = jobs != NULL ? strtol(jobs, &end, 10) : sysconf(_SC_NPROCESSORS_ONLN);
    good = good && directory != NULL && width > 0 && width < 4096 && (end == NULL || *end == '\0');
    int result = 2;
    if (!good)
    {
        fputs("usage: module-tests DIRECTORY [--jobs N] [--table FILE] [MODULE...] [-- FLAG...]\n"
              "       module-tests --self-test DIRECTORY\n",
              stderr);
    }
    else
    {
        const ModulesTable table = modules_table(table_path);
        if (table.test_count == 0u || table.alone_count == 0u)
        {
            modules_die("%s has no line `%s`, so there is nothing to run", table_path, table.test_count == 0u ? "test" : "alone");
        }
        Plan plan = {
            .table = &table,
            .directory = directory,
            .clang = getenv("CLANG") != NULL ? getenv("CLANG") : "clang",
            .flags = flags,
            .width = (uint32_t)width,
            .seconds = seconds,
            .asked = calloc(table.module_count, sizeof(bool)),
        };
        if (plan.asked == NULL)
        {
            modules_die("out of memory");
        }
        for (uint32_t t = 0u; name_count == 0u && t < table.test_count; t += 1u)
        {
            plan.asked[table.tests[t].module] = true;
        }
        for (uint32_t n = 0u; n < name_count; n += 1u)
        {
            uint32_t module = BUSTER_MODULES_NONE;
            for (uint32_t t = 0u; t < table.test_count; t += 1u)
            {
                module = strcmp(table.modules[table.tests[t].module].name, names[n]) == 0 ? table.tests[t].module : module;
            }
            if (module == BUSTER_MODULES_NONE)
            {
                modules_die("%s has no test of a module %s", table_path, names[n]);
            }
            plan.asked[module] = true;
        }
        const bool complete = plan_complete(&table);
        result = plan_run(&plan) && complete ? 0 : 1;
        free(plan.asked);
    }
    free(names);
    return result;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// A small tree: `low` and `high`, of which the second may use the first, and their tests. Each case changes one of its texts.
typedef struct Text Text;
struct Text
{
    const char* path;
    const char* text;
};

#define BUSTER_MODULE_TESTS_TABLE                                             \
    "program none none.c\n"                                                   \
    "alone signed -fsigned-char\nalone unsigned -funsigned-char\n"            \
    "area base\nmodule head head.h\nmodule low low.h low.c\nmodule high high.h high_part.c high.c\n" \
    "area later\nmodule rest rest.c\n"                                        \
    "test low low_test.c\ntest low low_test.c -DLOW_FORM=2\ntest high high_test.c\n"

static const Text tree[] = {
    { "table.txt", BUSTER_MODULE_TESTS_TABLE },
    { "head.h", "#pragma once\n" },
    { "low.h", "#pragma once\n#ifndef LOW_FORM\n#define LOW_FORM 1\n#endif\nint low(void);\n" },
    { "low.c", "#include \"low.h\"\nint low(void)\n{\n    return LOW_FORM;\n}\n" },
    { "high.h", "#pragma once\nint high(void);\nint high_part(void);\n" },
    { "high_part.c", "#include \"high.h\"\n#include \"low.h\"\nint high_part(void)\n{\n    return low();\n}\n" },
    { "high.c", "#include \"high.h\"\nint high(void)\n{\n    return high_part() + 1;\n}\n" },
    { "low_test.c", "#include <tests/test.h>\n#include \"low.h\"\nBUSTER_TEST(low_form)\n{\n    // here\n    BUSTER_CHECK(low() == LOW_FORM);\n}\n" },
    { "high_test.c", "#include <tests/test.h>\n#include \"high.h\"\nBUSTER_TEST(high_sum)\n{\n    // here\n    BUSTER_CHECK(high() == 2);\n}\n" },
};

typedef struct Case Case;
struct Case
{
    const char* what;
    const char* file;
    const char* from;
    const char* to;
    const char* words[6]; // of the command, behind the directory and the table
    int status;
    const char* says;
};

static const Case cases[] = {
    { "the tree as it is", NULL, NULL, NULL, { NULL }, 0, "module-tests: 16 files compiled alone, 6 tests: all pass\n" },
    { "one module", NULL, NULL, NULL, { "low" }, 0, "module-tests: 10 files compiled alone, 4 tests: all pass\n" },
    { "the numbers of each test", NULL, NULL, NULL, { NULL }, 0, "the test of low with -DLOW_FORM=2, with the flags of unsigned: unsigned.2.low: 1 tests, 1 checks, 0 tests failed\n" },
    { "a sanitizer", NULL, NULL, NULL, { "--", "-fsanitize=undefined" }, 0, " 4 tests, without os.h's other form, which no sanitizer build has: all pass\n" },
    { "flags that reach the compile", "low.c", "return LOW_FORM;", "return LOW_FORM + LOW_MORE;", { "--", "-DLOW_MORE=0" }, 0, "all pass\n" },
    { "a use of a later module", "low.c", "return LOW_FORM;", "extern int high(void);\n    return LOW_FORM + 0 * high();", { NULL }, 1, "undefined" },
    { "a function that no header has", "low.c", "int low(void)\n{", "int other(void)\n{\n    return 1;\n}\nint low(void)\n{", { NULL }, 1, "no previous prototype for function 'other'" },
    { "a header that isn't complete", "low.h", "int low(void);", "int low(Thing* thing);", { NULL }, 1, "unknown type name 'Thing'" },
    { "a warning", "high.c", "return high_part() + 1;", "int unused;\n    return high_part() + 1;", { NULL }, 1, "unused variable 'unused'" },
    { "a sign of char that a module counts on", "low_test.c", "// here", "BUSTER_CHECK((char)-1 < 0);", { NULL }, 1, "module-tests: FAIL: the test of low, with the flags of unsigned\n" },
    { "one form alone that is wrong", "low.c", "return LOW_FORM;", "return 1;", { NULL }, 1, "module-tests: FAIL: the test of low with -DLOW_FORM=2, with the flags of signed\n" },
    { "a check that doesn't hold", "high_test.c", "high() == 2", "high() == 3", { NULL }, 1, "high_test.c:6: this doesn't hold: high() == 3\n" },
    { "a test without a check", "high_test.c", "BUSTER_CHECK(high() == 2);", "(void)high();", { NULL }, 1, "high_sum: 0 checks, 0 failed: a test without a check fails\n" },
    { "a file without a test", "high_test.c", "BUSTER_TEST(high_sum)", "void nothing(void);\nvoid nothing(void)", { NULL }, 1, "module-tests: FAIL: linking the test of high, with the flags of signed\n" },
    { "a crash", "high_test.c", "// here", "__builtin_trap();", { NULL }, 1, "module-tests: FAIL: the test of high, with the flags of signed\n" },
    { "a crash, which costs one test", "high_test.c", "BUSTER_TEST(high_sum)", "BUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    __builtin_trap();\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "ends: ended by signal 4\nhigh_sum: 1 checks, 0 failed\nsigned.0.high: 2 tests, 1 checks, 1 tests failed\n" },
    { "a test that aborts", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdlib.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    abort();\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "ends: ended by signal 6\nhigh_sum: 1 checks, 0 failed\n" },
    { "a test that ends the process with status 0", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdlib.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    exit(0);\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "ends: it ended the process, with status 0\nhigh_sum: 1 checks, 0 failed\nsigned.0.high: 2 tests, 1 checks, 1 tests failed\n" },
    { "one that does so at once", "high_test.c", "BUSTER_TEST(high_sum)", "#include <unistd.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    _exit(0);\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "ends: it ended the process, with status 0\nhigh_sum: 1 checks, 0 failed\n" },
    { "what a test has printed before it crashes", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdio.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    printf(\"so far\");\n    printf(\" and on\\n\");\n    __builtin_trap();\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "so far and on\nends: ended by signal 4\n" },
    { "something that is wrong when the process ends", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdlib.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    atexit(abort);\n}\nBUSTER_TEST(high_sum)", { NULL }, 1, "ends: 1 checks, 0 failed\nhigh_sum: 1 checks, 0 failed\nafter the last test: ended by signal 6\nsigned.0.high: 2 tests, 2 checks, 1 tests failed\n" },
    { "a crash with --here, which ends the program itself", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdio.h>\n#include <stdlib.h>\n#include <unistd.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    if (getenv(\"HERE\") != NULL)\n    {\n        abort();\n    }\n    char own[4096] = { 0 };\n    char command[5000];\n    BUSTER_CHECK(readlink(\"/proc/self/exe\", own, sizeof(own) - 1) > 0);\n    snprintf(command, sizeof(command), \"HERE=1 exec '%s' --here ends\", own);\n    BUSTER_CHECK((system(command) & 127) == 6);\n}\nBUSTER_TEST(high_sum)", { NULL }, 0, "unsigned.0.high: 2 tests, 4 checks, 0 tests failed\n" },
    { "a leak", "high_test.c", "BUSTER_TEST(high_sum)", "#include <stdlib.h>\nBUSTER_TEST(ends)\n{\n    BUSTER_CHECK(high() == 2);\n    void* volatile lost = malloc(8);\n    BUSTER_CHECK(lost != NULL);\n    lost = NULL;\n}\nBUSTER_TEST(high_sum)", { "--", "-fsanitize=address" }, 1, "LeakSanitizer" },
    { "a test that ends the program", "high_test.c", "// here", "extern void _exit(int) __attribute__((noreturn));\n    if (high() == 2)\n    {\n        _exit(3);\n    }", { NULL }, 1, "module-tests: FAIL: the test of high, with the flags of signed\n" },
    { "a test that never ends", "high_test.c", "// here", "for (volatile int more = 1; more != 0;)\n    {\n    }", { NULL }, 1, "the test of high, with the flags of signed, which didn't end in time\n" },
    { "a module without a test", "table.txt", "test high high_test.c\n", "", { NULL }, 1, "module-tests: FAIL: high has code and no test in " },
    { "a module whose only test is of another form", "table.txt", "test low low_test.c\ntest low", "test low", { NULL }, 1, "module-tests: FAIL: low has code and no test in " },
    { "a table without tests", "table.txt", "test low low_test.c\ntest low low_test.c -DLOW_FORM=2\ntest high high_test.c\n", "", { NULL }, 2, "has no line `test`, so there is nothing to run\n" },
    { "a table without flags", "table.txt", "alone signed -fsigned-char\nalone unsigned -funsigned-char\n", "", { NULL }, 2, "has no line `alone`, so there is nothing to run\n" },
    { "a module that isn't there", NULL, NULL, NULL, { "hihg" }, 2, "has no test of a module hihg\n" },
    { "a module without a test by its name", NULL, NULL, NULL, { "head" }, 2, "has no test of a module head\n" },
    { "an option that isn't there", NULL, NULL, NULL, { "--job", "2" }, 2, "usage: " },
    { "no number of jobs", NULL, NULL, NULL, { "--jobs", "0" }, 2, "usage: " },
};

static void case_write(const char* directory, const Case* test)
{
    for (uint32_t i = 0u; i < sizeof(tree) / sizeof(tree[0]); i += 1u)
    {
        const char* text = tree[i].text;
        if (test->file != NULL && strcmp(test->file, tree[i].path) == 0)
        {
            const char* const at = strstr(text, test->from);
            if (at == NULL || strstr(at + 1, test->from) != NULL)
            {
                modules_die("the self-test can't find one `%s` in %s", test->from, test->file);
            }
            text = modules_text("%.*s%s%s", (int)(at - text), text, test->to, at + strlen(test->from));
        }
        FILE* const file = fopen(modules_text("%s/%s", directory, tree[i].path), "w");
        if (file == NULL || fputs(text, file) == EOF || fclose(file) != 0)
        {
            modules_die("can't write %s in %s: %s", tree[i].path, directory, strerror(errno));
        }
    }
}

// Each case in a process and a directory of its own, WIDTH at a time. The framework is the real one, by a link to src.
static int self_test(const char* directory)
{
    char* const source = realpath("src", NULL);
    char* const self = realpath("/proc/self/exe", NULL);
    char* const place = realpath(directory, NULL);
    if (source == NULL || self == NULL || place == NULL)
    {
        modules_die("this needs the repository's root as the working directory, and %s", directory);
    }
    Jobs jobs = { 0 };
    const uint32_t count = sizeof(cases) / sizeof(cases[0]);
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        char* const at = modules_text("%s/case%u", place, c);
        if ((mkdir(at, 0755) != 0 && errno != EEXIST) || (mkdir(modules_text("%s/out", at), 0755) != 0 && errno != EEXIST) || (symlink(source, modules_text("%s/src", at)) != 0 && errno != EEXIST))
        {
            modules_die("can't make %s: %s", at, strerror(errno));
        }
        case_write(at, &cases[c]);
        Job* const job = jobs_add(&jobs, cases[c].what, modules_text("%s/said", at));
        job_words(job, (char*[]){ "env", "-C", at, self, "--seconds", "3", "out", "--table", "table.txt", "--jobs", "2", NULL });
        for (uint32_t w = 0u; w < 6u && cases[c].words[w] != NULL; w += 1u)
        {
            job_word(job, cases[c].words[w]);
        }
    }
    (void)jobs_run(&jobs, (uint32_t)sysconf(_SC_NPROCESSORS_ONLN), 120);
    uint32_t failures = 0u;
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        char* const said = modules_read(jobs.items[c].log);
        const bool good = said != NULL && strstr(said, cases[c].says) != NULL && jobs.items[c].status == cases[c].status;
        if (!good)
        {
            failures += 1u;
            printf("module-tests --self-test: FAIL: %s: status %d for %d, and should say \"%s\":\n%s", cases[c].what, jobs.items[c].status, cases[c].status, cases[c].says, said != NULL ? said : "");
        }
        free(said);
    }
    printf("module-tests --self-test: %u cases, %u failures\n", count, failures);
    return failures == 0u ? 0 : 1;
}

int main(int argc, char** argv)
{
    modules_tool = "module-tests";
    int result = 1;
    if (argc == 3 && strcmp(argv[1], "--self-test") == 0)
    {
        result = self_test(argv[2]);
    }
    else if (argc >= 3 && strcmp(argv[1], "--seconds") == 0)
    {
        // For the self-test: how long a test may take.
        result = module_tests(argc - 2, argv + 2, atoi(argv[2]));
    }
    else
    {
        result = module_tests(argc, argv, BUSTER_MODULE_TESTS_SECONDS);
    }
    return result;
}
