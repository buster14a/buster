// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The runner's tests, for the test-parallel command:
//
//   build/compiler test-parallel
//
// main.c includes this file after parallel.c and calls run_parallel_tests for the command. Every report must be exactly
// the expected one, with each time and CPU time written as `*`:
//   - lists: headings, scripts, blank lines and comments before the first heading, a heading without its space, a last
//     line without a newline, `==` inside a line, and titles' `[N CPUs]` (after blanks they lose, from a title alone,
//     with leading zeros, at the largest --jobs, and not at a title's end, nor without "CPUs]" there); then each error,
//     at its line: a line before the first heading, a heading without a title, a command without a script (before
//     another heading and at the end), a title that repeats, a title ending in "CPUs]" without a count from 2 (1, 0,
//     past the largest --jobs, letters, no blank before "CPUs]", no '[' or a blank after it, and "CPUs]" alone), a NUL
//     byte, and no commands (an empty list, and one of a comment alone);
//   - order: commands that end out of order, printed in the list's order, with what each wrote to its standard output
//     and errors in the order it wrote it, output that doesn't end in a newline and none at all, an exit status and a
//     signal; then --github's groups and annotations, with a title GitHub must read escaped; and a command's
//     descriptors, without /proc: standard input reads nothing though this process's is a file with a line in it, and
//     no other descriptor than the three is open, though this process has one open without FD_CLOEXEC; a command that
//     prints its reason and exits 77 is skipped, counted apart, and doesn't fail the run;
//   - at once: three commands that each wait for the other two (files in the test's directory) pass with 3 jobs; with
//     one job, four commands write their starts and ends into a log in turn; and eight with 3 jobs are never more than
//     3 at once, by the times the runner took;
//   - CPUs: with 4 jobs, commands of 2, 2, 3, 1, 1, 8, 1 and 1 CPUs start in the list's order and never hold more than
//     4 CPUs at once, each waiting for the room it needs, and the one of 8 runs alone, holding the 4; a command that
//     doesn't fit holds back the next, which would; each command's BUSTER_PARALLEL_CPUS, once in its environment, is
//     its own CPUs (all 4 jobs for the one of 8), though the runner's environment has another value, and its
//     BUSTER_COMPILER, once, the runner's executable, though the environment names another; and the CPU time
//     of a shell's loop and of a process it waits for counts, a sleep's comes to next to none, and the summary's is
//     their sum;
//   - output: 1 MB from one command, past a pipe's 64 KB, all of it;
//   - processes: a command past its timeout killed, with the process it started; what a command left running killed
//     when its shell ends; and a shell that can't start;
//   - signals: SIGTERM from a command stops the run, sent on to the command's group, and what didn't start doesn't; a
//     run stopped while its command passes fails; SIGINT then SIGTERM, from a command that ignores both, kill it;
//     SIGHUP while ignored (as under nohup) doesn't stop it, and SIGCHLD ignored doesn't keep the runner from its
//     commands; each run leaves the signal mask and the dispositions as they were;
//   - a slow reader: a report whose pipe its reader leaves full for 1 s while a command passes its timeout, which must
//     be killed at its deadline and fail, and while a command sends SIGTERM, which must go on to it at once; SIGTERM
//     once every command has ended, which must drop the rest of the report rather than wait for the reader; and 61
//     commands with room for 32 descriptors, 60 of them ending before the first, whose output must be read and their
//     captures closed as they end (#276's review);
//   - shards: a list of six commands dealt to 2, 3 and 1 shards by costs, two of them without a line (each its CPUs
//     times 10 s) and a line for a command the list doesn't have, each shard's commands in the list's order and every
//     command in exactly one; 2 shards without costs; a shard without commands, which passes; the most shards
//     (4294967295), the first with the costliest command and the last with none, dealt without room for each shard;
//     costs that name their runner's CPUs (`#: runner-cpus N`), dealt by each shard's schedule, against the same costs
//     without them; and each error of the options (with the usage), of the costs and of the runner's CPUs (at its
//     line), and costs that can't be read;
//   - the command: build/compiler parallel's report and exit status, for lists on standard input and in a file that
//     pass and fail, a report with no reader (its failed write stops the run, and the runner ends at once), with SIGPIPE
//     at its default and ignored, a reader that leaves after the first line, which fails a run whose command passes, a
//     command that ends past its deadline while the runner is stopped (SIGSTOP), which must fail, a list's error, a list
//     that can't be read, and invalid options;
//   - the cores: --jobs' default, the cores of the CPUs this process may use, against the distinct physical and core
//     ids /proc/cpuinfo gives those CPUs.
//
// Its files go in a new directory under $TMPDIR (or /tmp), removed unless a check fails. The exit status is 1 if a
// check fails.

#include <tests/paths.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

// OS-dependent includes
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>

// The reports and lists the tests build, each in a buffer of this many bytes.
#define BUSTER_PARALLEL_TEST_TEXT_BYTES 4096
// The normalized timing and peak for a command that ran, followed by its user and system CPU times.
#define BUSTER_PARALLEL_TEST_USAGE " in * s, * s of CPU, * MiB peak\nCPU time * s user, * s system\n"
// The large output's bytes.
#define BUSTER_PARALLEL_TEST_LARGE_BYTES (1ull << 20)
// How long a process the runner killed may take to be gone (reaped by whatever inherits it), in nanoseconds.
#define BUSTER_PARALLEL_TEST_GONE_NANOSECONDS (5ull * BUSTER_PARALLEL_NANOSECONDS)

typedef struct ParallelTest ParallelTest;
struct ParallelTest
{
    Arena arena;
    uint64_t cases;
    uint64_t failures;
    // The test's own directory, for its commands' files.
    char directory[512];
};

static String8 parallel_test_string(const char* text)
{
    return (String8){ .pointer = (char*)text, .length = strlen(text) };
}

// Replace the numbers in the report's elapsed time, CPU times and peak memory with "*".
static String8 parallel_test_normalize(Arena* arena, String8 text)
{
    // A measure's text before and after its number, which is digits, then a '.' and a digit where `tenths` says so,
    // and what takes its place.
    static const char* const befores[] = { " in ", ", ", ", ", "CPU time ", ", " };
    static const char* const afters[] = { " s", " s of CPU", " MiB peak", " s user", " s system" };
    static const bool tenths[] = { true, true, false, true, true };
    static const char* const normals[] = { " in * s", ", * s of CPU", ", * MiB peak", "CPU time * s user", ", * s system" };
    char* bytes = arena_push(arena, text.length, 1);
    uint64_t length = 0;
    uint64_t i = 0;
    while (bytes != 0 && i < text.length)
    {
        // The bytes of the time at i, of the form `form`, or 0.
        uint64_t matched = 0;
        uint64_t form = 0;
        for (uint64_t f = 0; matched == 0 && f < sizeof(befores) / sizeof(befores[0]); f += 1)
        {
            const uint64_t before = strlen(befores[f]);
            const uint64_t after = strlen(afters[f]);
            uint64_t digits = i + before;
            while (digits < text.length && text.pointer[digits] >= '0' && text.pointer[digits] <= '9')
            {
                digits += 1;
            }
            const uint64_t fraction = tenths[f] ? 2 : 0;
            const bool decimal = !tenths[f] || (digits + 2 <= text.length && text.pointer[digits] == '.' && text.pointer[digits + 1] >= '0' && text.pointer[digits + 1] <= '9');
            const bool time = i + before <= text.length && memcmp(text.pointer + i, befores[f], before) == 0 && digits > i + before && digits + fraction + after <= text.length &&
                              decimal && memcmp(text.pointer + digits + fraction, afters[f], after) == 0;
            matched = time ? digits + fraction + after - i : 0;
            form = f;
        }
        if (matched != 0)
        {
            memcpy(bytes + length, normals[form], strlen(normals[form]));
            length += strlen(normals[form]);
            i += matched;
        }
        else
        {
            bytes[length] = text.pointer[i];
            length += 1;
            i += 1;
        }
    }
    return (String8){ .pointer = bytes, .length = bytes != 0 ? length : 0 };
}

// Counts a check, and prints it when it fails: `condition`, and the report when `expected` isn't null.
static bool parallel_test_check(ParallelTest* test, const char* name, bool condition, String8 report, const char* expected)
{
    const bool same = expected == 0 || parallel_equal(report, parallel_test_string(expected));
    const bool passed = condition && same;
    test->cases += 1;
    if (!passed)
    {
        test->failures += 1;
        printf("  %s: FAILED\n--- got:\n%.*s", name, (int)report.length, report.pointer != 0 ? report.pointer : "");
        if (expected != 0)
        {
            printf("--- expected:\n%s", expected);
        }
        printf("---\n");
    }
    return passed;
}

// A path in the test's directory.
static void parallel_test_path(const ParallelTest* test, char* path, uint64_t size, const char* name)
{
    snprintf(path, size, "%s/%s", test->directory, name);
}

// Reads a whole file into the arena: a null pointer if it can't.
static String8 parallel_test_read(Arena* arena, const char* path)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    const String8 result = fd >= 0 ? parallel_read(arena, fd) : (String8){ 0 };
    if (fd >= 0)
    {
        close(fd);
    }
    return result;
}

static bool parallel_test_write(const char* path, String8 text)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    uint64_t written = 0;
    bool writing = fd >= 0;
    while (writing && written < text.length)
    {
        const ssize_t count = write(fd, text.pointer + written, text.length - written);
        writing = count > 0 || (count < 0 && errno == EINTR);
        written += count > 0 ? (uint64_t)count : 0;
    }
    const bool closed = fd >= 0 && close(fd) == 0;
    return closed && written == text.length;
}

// Runs a list (which must be valid) with the options, the report into a temporary file, and returns the report with
// its times written as `*`, its commands' results in *results.
static String8 parallel_test_run(ParallelTest* test, String8 text, ParallelOptions options, ParallelSummary* summary, ParallelResult** results)
{
    const ParallelList list = parallel_list_parse(&test->arena, text);
    *results = list.error == 0 ? BUSTER_ARENA_PUSH_ARRAY(&test->arena, ParallelResult, list.count) : 0;
    FILE* file = *results != 0 ? tmpfile() : 0;
    String8 report = { 0 };
    *summary = (ParallelSummary){ 0 };
    if (file != 0)
    {
        options.output = fileno(file);
        options.shell = options.shell != 0 ? options.shell : "bash";
        *summary = parallel_run(&test->arena, &list, &options, *results);
        report = lseek(options.output, 0, SEEK_SET) == 0 ? parallel_test_normalize(&test->arena, parallel_read(&test->arena, options.output)) : (String8){ 0 };
        fclose(file);
    }
    if (list.error != 0)
    {
        printf("  the test's list is invalid at line %llu: %s\n", (unsigned long long)list.error_line, list.error);
    }
    return report;
}

// Whether the process whose pid is in the file is gone, or a zombie, within a few seconds: the runner killed it, and
// whatever inherited it reaps it.
static bool parallel_test_gone(ParallelTest* test, const char* name)
{
    char path[600];
    parallel_test_path(test, path, sizeof(path), name);
    const String8 text = parallel_test_read(&test->arena, path);
    int64_t pid = 0;
    bool valid = text.pointer != 0 && text.length != 0;
    for (uint64_t i = 0; valid && i < text.length && text.pointer[i] != '\n'; i += 1)
    {
        valid = text.pointer[i] >= '0' && text.pointer[i] <= '9';
        pid = pid * 10 + (text.pointer[i] - '0');
    }
    valid = valid && pid > 1;
    bool gone = false;
    const uint64_t deadline = parallel_clock() + BUSTER_PARALLEL_TEST_GONE_NANOSECONDS;
    while (valid && !gone && parallel_clock() < deadline)
    {
        char stat_path[64];
        snprintf(stat_path, sizeof(stat_path), "/proc/%lld/stat", (long long)pid);
        const String8 stat = parallel_test_read(&test->arena, stat_path);
        // The state is the field after the command's name, which ends at the line's last ')'.
        uint64_t close_parenthesis = stat.length;
        for (uint64_t i = 0; i < stat.length; i += 1)
        {
            close_parenthesis = stat.pointer[i] == ')' ? i : close_parenthesis;
        }
        gone = stat.pointer == 0 || (close_parenthesis + 2 < stat.length && stat.pointer[close_parenthesis + 2] == 'Z');
        if (!gone)
        {
            usleep(1000);
        }
    }
    return valid && gone;
}

static void parallel_test_lists(ParallelTest* test)
{
    typedef struct ParallelTestList ParallelTestList;
    struct ParallelTestList
    {
        const char* name;
        const char* text;
        uint64_t length;
        // Each command as "LINE CPUS TITLE\n", its script and "|\n", or "error LINE: MESSAGE\n".
        const char* expected;
    };
    static const char nul_list[] = "== a\ntr\0ue\n";
    static const ParallelTestList cases[] = {
        {
            .name = "two commands",
            .text = "== a\necho a\n== b\necho b\n",
            .expected = "1 1 a\necho a\n|\n3 1 b\necho b\n|\n",
        },
        {
            .name = "blank lines and comments first, and no last newline",
            .text = "\n# a comment\n  \t\n== spaced title  \necho one\n\n  # a comment of the script\necho two",
            .expected = "4 1 spaced title\necho one\n\n  # a comment of the script\necho two|\n",
        },
        {
            .name = "a heading without its space, and == inside a line",
            .text = "==title\nx == y\n[ 1 == 1 ]\n\n== next\ntrue\n",
            .expected = "1 1 title\nx == y\n[ 1 == 1 ]\n\n|\n5 1 next\ntrue\n|\n",
        },
        {
            .name = "CPUs",
            .text = "== builds [8 CPUs]\nmake\n== links [2 CPUs]  \nld\n==[3 CPUs]\ntrue\n== leading zeros [008 CPUs]\ntrue\n== the most [4294967295 CPUs]\ntrue\n"
                    "== [5 CPUs] first\ntrue\n== spaced [4 CPUs ]\ntrue\n== CPUs\ntrue\n",
            .expected = "1 8 builds [8 CPUs]\nmake\n|\n3 2 links [2 CPUs]\nld\n|\n5 3 [3 CPUs]\ntrue\n|\n7 8 leading zeros [008 CPUs]\ntrue\n|\n"
                        "9 4294967295 the most [4294967295 CPUs]\ntrue\n|\n11 1 [5 CPUs] first\ntrue\n|\n13 1 spaced [4 CPUs ]\ntrue\n|\n15 1 CPUs\ntrue\n|\n",
        },
        {
            .name = "one CPU declared",
            .text = "== a\ntrue\n== b [1 CPUs]\ntrue\n",
            .expected = "error 3: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "no CPUs declared",
            .text = "== b [0 CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "more CPUs than --jobs takes",
            .text = "== b [4294967296 CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "CPUs without a count",
            .text = "== b [x CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "CPUs without their blank",
            .text = "== b [8CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "CPUs without their bracket",
            .text = "== b 8 CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "CPUs with a blank in their bracket",
            .text = "== b [ 8 CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "a title of CPUs] alone",
            .text = "==CPUs]\ntrue\n",
            .expected = "error 1: a title whose CPUs aren't [N CPUs] with N from 2\n",
        },
        {
            .name = "a line before the first heading",
            .text = "\necho a\n== a\ntrue\n",
            .expected = "error 2: a line before the first heading\n",
        },
        {
            .name = "a heading without a title",
            .text = "== a\ntrue\n==  \t\ntrue\n",
            .expected = "error 3: a heading without a title\n",
        },
        {
            .name = "a command without a script",
            .text = "== a\n\n  \n== b\ntrue\n",
            .expected = "error 1: a command without a script\n",
        },
        {
            .name = "a last command without a script",
            .text = "== a\ntrue\n== b\n\n",
            .expected = "error 3: a command without a script\n",
        },
        {
            .name = "a title that repeats",
            .text = "== a\ntrue\n== b\ntrue\n==  a \ntrue\n",
            .expected = "error 5: a title that an earlier command has\n",
        },
        {
            .name = "a NUL byte",
            .text = nul_list,
            .length = sizeof(nul_list) - 1,
            .expected = "error 2: a NUL byte\n",
        },
        {
            .name = "an empty list",
            .text = "",
            .expected = "error 0: no commands\n",
        },
        {
            .name = "a comment alone",
            .text = "# nothing to run\n\n",
            .expected = "error 0: no commands\n",
        },
    };
    for (uint64_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c += 1)
    {
        const String8 text = { .pointer = (char*)cases[c].text, .length = cases[c].length != 0 ? cases[c].length : strlen(cases[c].text) };
        const ParallelList list = parallel_list_parse(&test->arena, text);
        char dump[BUSTER_PARALLEL_TEST_TEXT_BYTES];
        uint64_t length = 0;
        if (list.error != 0)
        {
            length = (uint64_t)snprintf(dump, sizeof(dump), "error %llu: %s\n", (unsigned long long)list.error_line, list.error);
        }
        for (uint64_t i = 0; list.error == 0 && i < list.count && length < sizeof(dump); i += 1)
        {
            const ParallelCommand* command = &list.commands[i];
            length += (uint64_t)snprintf(dump + length, sizeof(dump) - length, "%llu %llu %.*s\n%s|\n", (unsigned long long)command->line, (unsigned long long)command->cpus,
                                         (int)command->title.length, command->title.pointer, command->script);
        }
        char name[256];
        snprintf(name, sizeof(name), "list: %s", cases[c].name);
        parallel_test_check(test, name, length < sizeof(dump), (String8){ .pointer = dump, .length = length < sizeof(dump) ? length : 0 }, cases[c].expected);
        test->arena.length = 0;
    }
}

static void parallel_test_order(ParallelTest* test)
{
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions options = { .jobs = 5 };
    String8 report = parallel_test_run(test,
                                       parallel_test_string("== slow\n"
                                                            "sleep 0.3\n"
                                                            "echo slow\n"
                                                            "== mixed\n"
                                                            "echo out\n"
                                                            "echo err >&2\n"
                                                            "echo out again\n"
                                                            "printf 'no newline'\n"
                                                            "== silent\n"
                                                            "true\n"
                                                            "== three\n"
                                                            "echo three\n"
                                                            "exit 3\n"
                                                            "== killed\n"
                                                            "kill -KILL $$\n"),
                                       options, &summary, &results);
    parallel_test_check(test, "order", !summary.succeeded && summary.passed == 3 && summary.failed == 2 && summary.peak == 5, report,
                        "parallel: 5 commands, at most 5 CPUs at once\n"
                        "== slow: passed" BUSTER_PARALLEL_TEST_USAGE
                        "slow\n"
                        "== mixed: passed" BUSTER_PARALLEL_TEST_USAGE
                        "out\n"
                        "err\n"
                        "out again\n"
                        "no newline\n"
                        "== silent: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== three: failed (exit status 3)" BUSTER_PARALLEL_TEST_USAGE
                        "three\n"
                        "== killed: failed (killed by signal 9: Killed)" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 5 commands in * s, * s of CPU, at most 5 CPUs at once: 3 passed, 2 failed, 0 skipped, 0 not started\n"
                        "parallel: three failed (exit status 3) in * s, * s of CPU, * MiB peak\n"
                        "parallel: killed failed (killed by signal 9: Killed) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    const ParallelOptions github = { .jobs = 2, .github = true };
    report = parallel_test_run(test,
                               parallel_test_string("== ok\n"
                                                    "echo fine\n"
                                                    "== 50% done, step: 1\n"
                                                    "echo 100%\n"
                                                    "false\n"),
                               github, &summary, &results);
    parallel_test_check(test, "order with --github", !summary.succeeded && summary.passed == 1 && summary.failed == 1, report,
                        "parallel: 2 commands, at most 2 CPUs at once\n"
                        "::group::ok: passed" BUSTER_PARALLEL_TEST_USAGE
                        "fine\n"
                        "::endgroup::\n"
                        "::group::50%25 done, step: 1: failed (exit status 1)" BUSTER_PARALLEL_TEST_USAGE
                        "100%\n"
                        "::endgroup::\n"
                        "parallel: 2 commands in * s, * s of CPU, at most 2 CPUs at once: 1 passed, 1 failed, 0 skipped, 0 not started\n"
                        "::error title=50%25 done%2C step%3A 1::failed (exit status 1) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // A command's standard input is /dev/null (it reads nothing, though this process's is a file with a line in it for
    // the run), and its shell has no other descriptor than the three, though this process has the report's open
    // without FD_CLOEXEC (tmpfile's): an external true, redirected to each descriptor from 3 to 63 in turn, starts only
    // if the shell has it. Neither needs /proc, whose PID namespace may not be the shell's.
    char input_path[600];
    parallel_test_path(test, input_path, sizeof(input_path), "input");
    const int saved_input = dup(STDIN_FILENO);
    const bool input_ready = saved_input >= 0 && parallel_test_write(input_path, parallel_test_string("input\n"));
    const int input = input_ready ? open(input_path, O_RDONLY | O_CLOEXEC) : -1;
    const bool redirected = input >= 0 && dup2(input, STDIN_FILENO) == STDIN_FILENO;
    report = parallel_test_run(test,
                               parallel_test_string("== descriptors\n"
                                                    "if IFS= read -r line; then echo \"standard input: $line\"; fi\n"
                                                    "t=\"$(type -P true)\"\n"
                                                    "for ((fd = 3; fd < 64; fd++)); do if \"$t\" 2>/dev/null >&\"$fd\"; then echo \"descriptor $fd\"; fi; done\n"
                                                    "echo checked\n"),
                               options, &summary, &results);
    const bool restored = saved_input >= 0 && dup2(saved_input, STDIN_FILENO) == STDIN_FILENO;
    if (input >= 0)
    {
        close(input);
    }
    if (saved_input >= 0)
    {
        close(saved_input);
    }
    unlink(input_path);
    parallel_test_check(test, "descriptors", redirected && restored && summary.succeeded, report,
                        "parallel: 1 commands, at most 5 CPUs at once\n"
                        "== descriptors: passed" BUSTER_PARALLEL_TEST_USAGE
                        "checked\n"
                        "parallel: 1 commands in * s, * s of CPU, at most 5 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;
}

static void parallel_test_skips(ParallelTest* test)
{
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions options = { .jobs = 2 };
    String8 report = parallel_test_run(test,
                                       parallel_test_string("== skipped\n"
                                                            "echo 'SKIP: left to another stage'\n"
                                                            "exit 77\n"
                                                            "== passed\n"
                                                            "true\n"),
                                       options, &summary, &results);
    parallel_test_check(test, "skip status", summary.succeeded && summary.passed == 1 && summary.skipped == 1 && summary.failed == 0, report,
                        "parallel: 2 commands, at most 2 CPUs at once\n"
                        "== skipped: skipped" BUSTER_PARALLEL_TEST_USAGE
                        "SKIP: left to another stage\n"
                        "== passed: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 2 commands in * s, * s of CPU, at most 2 CPUs at once: 1 passed, 0 failed, 1 skipped, 0 not started\n");
    test->arena.length = 0;
}

static void parallel_test_at_once(ParallelTest* test)
{
    // Three commands that each wait for the other two's files: they all end only if all three run at once. A runner
    // that ran fewer would leave them to their timeout.
    char text[BUSTER_PARALLEL_TEST_TEXT_BYTES];
    uint64_t length = 0;
    for (uint64_t i = 1; i <= 3; i += 1)
    {
        length += (uint64_t)snprintf(text + length, sizeof(text) - length, "== waits %llu\ntouch '%s/barrier%llu'\nwhile [ ! -e '%s/barrier1' ] || [ ! -e '%s/barrier2' ] || [ ! -e '%s/barrier3' ]; do sleep 0.01; done\n",
                                     (unsigned long long)i, test->directory, (unsigned long long)i, test->directory, test->directory, test->directory);
    }
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions barrier = { .jobs = 3, .timeout = 20 * BUSTER_PARALLEL_NANOSECONDS };
    String8 report = parallel_test_run(test, (String8){ .pointer = text, .length = length }, barrier, &summary, &results);
    parallel_test_check(test, "three at once", summary.succeeded && summary.peak == 3, report,
                        "parallel: 3 commands, at most 3 CPUs at once\n"
                        "== waits 1: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== waits 2: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== waits 3: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 3 commands in * s, * s of CPU, at most 3 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    // One job: each command's start and end in the log, in turn.
    char log[600];
    parallel_test_path(test, log, sizeof(log), "log");
    length = 0;
    for (uint64_t i = 1; i <= 4; i += 1)
    {
        length += (uint64_t)snprintf(text + length, sizeof(text) - length, "== logs %llu\necho start %llu >> '%s'\nsleep 0.02\necho end %llu >> '%s'\n", (unsigned long long)i,
                                     (unsigned long long)i, log, (unsigned long long)i, log);
    }
    const ParallelOptions one = { .jobs = 1 };
    parallel_test_run(test, (String8){ .pointer = text, .length = length }, one, &summary, &results);
    const String8 logged = parallel_test_read(&test->arena, log);
    parallel_test_check(test, "one at a time", summary.succeeded && summary.peak == 1, logged, "start 1\nend 1\nstart 2\nend 2\nstart 3\nend 3\nstart 4\nend 4\n");
    test->arena.length = 0;

    // Eight with 3 jobs: at no command's start were more than 3 between their starts and ends, which hold their
    // processes' lives.
    length = 0;
    for (uint64_t i = 1; i <= 8; i += 1)
    {
        length += (uint64_t)snprintf(text + length, sizeof(text) - length, "== sleeps %llu\nsleep 0.05\n", (unsigned long long)i);
    }
    const ParallelOptions three = { .jobs = 3 };
    report = parallel_test_run(test, (String8){ .pointer = text, .length = length }, three, &summary, &results);
    uint64_t most = 0;
    for (uint64_t i = 0; results != 0 && i < 8; i += 1)
    {
        uint64_t at_once = 0;
        for (uint64_t j = 0; j < 8; j += 1)
        {
            at_once += results[j].start <= results[i].start && results[i].start < results[j].end;
        }
        most = at_once > most ? at_once : most;
    }
    parallel_test_check(test, "at most 3 at once", results != 0 && summary.succeeded && summary.peak == 3 && most == 3, report, 0);
    test->arena.length = 0;
}

// The most CPUs the commands held at once, by the runner's times: at each command's start, the CPUs of those between
// their starts and ends, which hold their processes' lives.
static uint64_t parallel_test_most_cpus(const ParallelResult* results, uint64_t count)
{
    uint64_t most = 0;
    for (uint64_t i = 0; i < count; i += 1)
    {
        uint64_t held = 0;
        for (uint64_t j = 0; j < count; j += 1)
        {
            held += results[j].start <= results[i].start && results[i].start < results[j].end ? results[j].cpus : 0;
        }
        most = held > most ? held : most;
    }
    return most;
}

static void parallel_test_cpus(ParallelTest* test)
{
    // Commands of 2, 2, 3, 1, 1, 8 (all four of the jobs), 1 and 1 CPUs with 4 jobs: never more than 4 CPUs at once, the
    // 3-CPU command only once both 2-CPU ones have ended, the 1-CPU one after it beside it, the next after one of them,
    // and the 8-CPU one alone, with all 4.
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions four = { .jobs = 4 };
    String8 report = parallel_test_run(test,
                                       parallel_test_string("== a [2 CPUs]\n"
                                                            "sleep 0.2\n"
                                                            "== b [2 CPUs]\n"
                                                            "sleep 0.1\n"
                                                            "== c [3 CPUs]\n"
                                                            "sleep 0.2\n"
                                                            "== d\n"
                                                            "sleep 0.1\n"
                                                            "== e\n"
                                                            "sleep 0.05\n"
                                                            "== f [8 CPUs]\n"
                                                            "sleep 0.05\n"
                                                            "== g\n"
                                                            "sleep 0.05\n"
                                                            "== h\n"
                                                            "sleep 0.05\n"),
                                       four, &summary, &results);
    bool ordered = results != 0;
    for (uint64_t i = 1; ordered && i < 8; i += 1)
    {
        ordered = results[i - 1].start <= results[i].start;
    }
    const bool fitted = results != 0 && results[0].cpus == 2 && results[1].cpus == 2 && results[2].cpus == 3 && results[3].cpus == 1 && results[5].cpus == 4 &&
                        results[2].start >= results[0].end && results[2].start >= results[1].end && results[3].start < results[2].end &&
                        results[4].start >= (results[2].end < results[3].end ? results[2].end : results[3].end) && results[5].start >= results[2].end &&
                        results[5].start >= results[4].end && results[6].start >= results[5].end;
    parallel_test_check(test, "CPUs: at most 4 at once", ordered && fitted && summary.succeeded && parallel_test_most_cpus(results, 8) == 4, report,
                        "parallel: 8 commands, at most 4 CPUs at once\n"
                        "== a [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== b [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== c [3 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== d: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== e: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== f [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== g: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== h: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 8 commands in * s, * s of CPU, at most 4 CPUs at once: 8 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    // A command that doesn't fit beside the one running holds back the next, which would: the 1-CPU command starts only
    // once the 2-CPU one has, which waits for the 3-CPU one to end.
    report = parallel_test_run(test, parallel_test_string("== long [3 CPUs]\nsleep 0.2\n== wide [2 CPUs]\nsleep 0.05\n== small\nsleep 0.05\n"), four, &summary, &results);
    parallel_test_check(test, "CPUs: a command that doesn't fit holds back the next",
                        results != 0 && summary.succeeded && results[1].start >= results[0].end && results[2].start >= results[1].start && summary.peak == 2, report, 0);
    test->arena.length = 0;

    // Each command's BUSTER_PARALLEL_CPUS, once in its environment, is its CPUs, all of the jobs for one of more, though
    // the runner's environment has another.
    const char* saved = getenv("BUSTER_PARALLEL_CPUS");
    char kept[64];
    snprintf(kept, sizeof(kept), "%s", saved != 0 ? saved : "");
    setenv("BUSTER_PARALLEL_CPUS", "7", 1);
    report = parallel_test_run(test,
                               parallel_test_string("== plain\necho \"$BUSTER_PARALLEL_CPUS $(env | grep -c '^BUSTER_PARALLEL_CPUS=')\"\n"
                                                    "== two [2 CPUs]\necho \"$BUSTER_PARALLEL_CPUS $(env | grep -c '^BUSTER_PARALLEL_CPUS=')\"\n"
                                                    "== eight [8 CPUs]\necho \"$BUSTER_PARALLEL_CPUS $(env | grep -c '^BUSTER_PARALLEL_CPUS=')\"\n"),
                               four, &summary, &results);
    if (saved != 0)
    {
        setenv("BUSTER_PARALLEL_CPUS", kept, 1);
    }
    else
    {
        unsetenv("BUSTER_PARALLEL_CPUS");
    }
    parallel_test_check(test, "CPUs: each command's BUSTER_PARALLEL_CPUS", summary.succeeded, report,
                        "parallel: 3 commands, at most 4 CPUs at once\n"
                        "== plain: passed" BUSTER_PARALLEL_TEST_USAGE
                        "1 1\n"
                        "== two [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "2 1\n"
                        "== eight [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE
                        "4 1\n"
                        "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    // Each command's BUSTER_COMPILER, once in its environment, is the runner's executable, its parent's, though the
    // runner's environment names another.
    const char* compiler = getenv("BUSTER_COMPILER");
    char compiler_kept[4096];
    snprintf(compiler_kept, sizeof(compiler_kept), "%s", compiler != 0 ? compiler : "");
    setenv("BUSTER_COMPILER", "/nonexistent/compiler", 1);
    report = parallel_test_run(test,
                               parallel_test_string("== compiler\n"
                                                    "test \"$BUSTER_COMPILER\" -ef \"/proc/$PPID/exe\" && echo \"runner's $(env | grep -c '^BUSTER_COMPILER=')\"\n"),
                               four, &summary, &results);
    if (compiler != 0)
    {
        setenv("BUSTER_COMPILER", compiler_kept, 1);
    }
    else
    {
        unsetenv("BUSTER_COMPILER");
    }
    parallel_test_check(test, "CPUs: each command's BUSTER_COMPILER", summary.succeeded, report,
                        "parallel: 1 commands, at most 4 CPUs at once\n"
                        "== compiler: passed" BUSTER_PARALLEL_TEST_USAGE
                        "runner's 1\n"
                        "parallel: 1 commands in * s, * s of CPU, at most 4 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    // CPU time: a shell's own and a process's it waits for come to their work, a sleep's to next to none, and the
    // summary's to their sum. The child's command isn't its script's last, which bash would run in place of itself.
    report = parallel_test_run(test,
                               parallel_test_string("== busy\nfor ((i = 0; i < 400000; i++)); do :; done\n"
                                                    "== child\nbash -c 'for ((i = 0; i < 400000; i++)); do :; done'\ntrue\n"
                                                    "== sleeps\nsleep 0.3\n"),
                               four, &summary, &results);
    const uint64_t tenth = BUSTER_PARALLEL_NANOSECONDS / 10;
    const bool timed = results != 0 && results[0].cpu >= tenth / 2 && results[1].cpu >= tenth / 2 && results[2].cpu < tenth &&
                       results[2].end - results[2].start >= 3 * tenth && summary.cpu == results[0].cpu + results[1].cpu + results[2].cpu;
    parallel_test_check(test, "CPUs: the commands' CPU time", summary.succeeded && timed, report, 0);
    test->arena.length = 0;

    // Give the two clocks distinct values so swapped labels or lost microseconds fail without relying on host load.
    const struct rusage usage = {
        .ru_utime = { .tv_sec = 2, .tv_usec = 300000 },
        .ru_stime = { .tv_usec = 700000 },
    };
    const ParallelCommand command = { .title = parallel_test_string("busy") };
    ParallelResult timeout = {
        .end = 4 * BUSTER_PARALLEL_NANOSECONDS,
        .capture = -1,
        .cpu = 3 * BUSTER_PARALLEL_NANOSECONDS,
        .state = PARALLEL_STATE_ENDED,
        .timed_out = true,
    };
    const bool rendered = parallel_render(&test->arena, &command, &four, &timeout, &usage);
    parallel_test_check(test, "CPUs: user and system time on timeout", rendered, timeout.report,
                        "== busy: failed (timed out) in 4.0 s, 3.0 s of CPU, 0 MiB peak\n"
                        "CPU time 2.3 s user, 0.7 s system\n");
    test->arena.length = 0;
}

// Whether a command's part of the report gives its peak memory as the runner measured it, in whole MiB rounded up.
static bool parallel_test_memory_reported(const ParallelResult* result)
{
    char text[64];
    const int length = snprintf(text, sizeof(text), ", %llu MiB peak\n", (unsigned long long)(result->memory / 1024 + (result->memory % 1024 != 0)));
    return length > 0 && result->report.pointer != 0 && memmem(result->report.pointer, result->report.length, text, (size_t)length) != 0;
}

static void parallel_test_memory(ParallelTest* test)
{
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions options = { .jobs = 4 };
    // Peak memory (#2031). A command's shell starts in the runner's memory (posix_spawn), whose peak its exec records,
    // so every command's peak is at least the runner's own: 10 MiB for a Develop build, 32 MiB for an ASan one. Each
    // command here holds 32 MiB past the runner's peak so far, so that only its own memory reaches it: a shell's own and
    // a process's it waits for count, a shell that holds nothing comes to the runner's peak and bash's few MiB, and each
    // command's report gives its own. The child's command isn't its script's last, which bash would run in place of
    // itself.
    struct rusage before;
    memset(&before, 0, sizeof(before));
    getrusage(RUSAGE_SELF, &before);
    const uint64_t held = (before.ru_maxrss > 0 ? (uint64_t)before.ru_maxrss : 0) + 32 * 1024;
    char list[512];
    snprintf(list, sizeof(list),
             "== shell\nv=$(head -c %llu /dev/zero | tr '\\0' x)\ntest ${#v} -eq %llu\n"
             "== child\nbash -c 'v=$(head -c %llu /dev/zero | tr \"\\0\" x); test ${#v} -eq %llu'\ntrue\n"
             "== small\ntrue\n",
             (unsigned long long)held * 1024, (unsigned long long)held * 1024, (unsigned long long)held * 1024, (unsigned long long)held * 1024);
    const String8 report = parallel_test_run(test, parallel_test_string(list), options, &summary, &results);
    struct rusage after;
    memset(&after, 0, sizeof(after));
    getrusage(RUSAGE_SELF, &after);
    const uint64_t runner = after.ru_maxrss > 0 ? (uint64_t)after.ru_maxrss : 0;
    const bool measured = results != 0 && results[0].memory >= held && results[1].memory >= held && results[2].memory != 0 && results[2].memory < runner + 16 * 1024;
    const bool reported = results != 0 && parallel_test_memory_reported(&results[0]) && parallel_test_memory_reported(&results[1]) && parallel_test_memory_reported(&results[2]);
    if (results != 0 && !measured)
    {
        printf("  peak memory: %llu, %llu and %llu KiB, holding %llu KiB, the runner's %llu KiB\n", (unsigned long long)results[0].memory, (unsigned long long)results[1].memory,
               (unsigned long long)results[2].memory, (unsigned long long)held, (unsigned long long)runner);
    }
    parallel_test_check(test, "memory: the commands' peak memory", summary.succeeded && measured && reported, report, 0);
    test->arena.length = 0;
}

// The summary's warnings for commands that kept more CPUs busy than they hold (#2031), from results made up here rather
// than run, whose CPU times a loaded machine would blur: 1.9 of 1 and 1.6 of 1 are flagged; 2.9 of 2 isn't past 1.5
// times its CPUs, and 1.9 of 1 for a second isn't past them by a second of CPU.
static void parallel_test_overcommitted(ParallelTest* test)
{
    const uint64_t second = BUSTER_PARALLEL_NANOSECONDS;
    const ParallelList list = parallel_list_parse(&test->arena, parallel_test_string("== a, wide: at once\ntrue\n== b [2 CPUs]\ntrue\n== c\ntrue\n== d\ntrue\n"));
    ParallelResult results[4] = {
        { .end = 10 * second, .cpus = 1, .cpu = 19 * second, .state = PARALLEL_STATE_ENDED, .passed = true },
        { .end = 10 * second, .cpus = 2, .cpu = 29 * second, .state = PARALLEL_STATE_ENDED, .passed = true },
        { .end = second, .cpus = 1, .cpu = 19 * second / 10, .state = PARALLEL_STATE_ENDED, .passed = true },
        { .end = 2 * second, .cpus = 1, .cpu = 32 * second / 10, .state = PARALLEL_STATE_ENDED, .passed = true },
    };
    const ParallelSummary summary = { .passed = 4, .elapsed = 10 * second, .cpu = 531 * second / 10 };
    static const char* const expected[] = {
        "parallel: 4 commands in 10.0 s, 53.1 s of CPU, at most 4 CPUs at once: 4 passed, 0 failed, 0 skipped, 0 not started\n"
        "parallel: a, wide: at once kept 1.9 CPUs busy, more than the 1 it holds\n"
        "parallel: d kept 1.6 CPUs busy, more than the 1 it holds\n",
        "parallel: 4 commands in 10.0 s, 53.1 s of CPU, at most 4 CPUs at once: 4 passed, 0 failed, 0 skipped, 0 not started\n"
        "::warning title=a%2C wide%3A at once::kept 1.9 CPUs busy, more than the 1 it holds\n"
        "::warning title=d::kept 1.6 CPUs busy, more than the 1 it holds\n",
    };
    for (uint64_t github = 0; github < 2 && list.error == 0 && list.count == 4; github += 1)
    {
        const ParallelOptions options = { .jobs = 4, .github = github != 0 };
        bool full = false;
        const String8 text = parallel_render_summary(&test->arena, &list, &options, results, &summary, 4, 0, &full);
        parallel_test_check(test, github != 0 ? "CPUs: the summary's warnings, with --github" : "CPUs: the summary's warnings", !full, text, expected[github]);
    }
    if (list.error != 0 || list.count != 4)
    {
        printf("  CPUs: the warnings' list didn't parse\n");
        test->failures += 1;
    }
    test->arena.length = 0;
}

static void parallel_test_output(ParallelTest* test)
{
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions options = { .jobs = 1 };
    const String8 report = parallel_test_run(test, parallel_test_string("== large\nhead -c 1048576 /dev/zero | tr '\\0' x\necho\n"), options, &summary, &results);
    static const char head[] = "parallel: 1 commands, at most 1 CPUs at once\n== large: passed" BUSTER_PARALLEL_TEST_USAGE;
    static const char tail[] = "\nparallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n";
    const uint64_t head_length = sizeof(head) - 1;
    const uint64_t tail_length = sizeof(tail) - 1;
    bool same = report.length == head_length + BUSTER_PARALLEL_TEST_LARGE_BYTES + tail_length && memcmp(report.pointer, head, head_length) == 0 &&
                memcmp(report.pointer + head_length + BUSTER_PARALLEL_TEST_LARGE_BYTES, tail, tail_length) == 0;
    for (uint64_t i = 0; same && i < BUSTER_PARALLEL_TEST_LARGE_BYTES; i += 1)
    {
        same = report.pointer[head_length + i] == 'x';
    }
    parallel_test_check(test, "1 MB of output", summary.succeeded && same, report, 0);
    test->arena.length = 0;
}

static void parallel_test_processes(ParallelTest* test)
{
    // A command past its timeout, and the process it started, killed with its group.
    char text[BUSTER_PARALLEL_TEST_TEXT_BYTES];
    uint64_t length = (uint64_t)snprintf(text, sizeof(text), "== stuck\n( exec sleep 30 ) &\necho $! > '%s/stuck'\nwait\n", test->directory);
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions timeout = { .jobs = 1, .timeout = BUSTER_PARALLEL_NANOSECONDS };
    String8 report = parallel_test_run(test, (String8){ .pointer = text, .length = length }, timeout, &summary, &results);
    const bool timed = results != 0 && results[0].timed_out && results[0].end - results[0].start >= BUSTER_PARALLEL_NANOSECONDS &&
                       results[0].end - results[0].start < 10 * BUSTER_PARALLEL_NANOSECONDS;
    parallel_test_check(test, "a timeout", timed && !summary.succeeded && parallel_test_gone(test, "stuck"), report,
                        "parallel: 1 commands, at most 1 CPUs at once\n"
                        "== stuck: failed (timed out)" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 1 failed, 0 skipped, 0 not started\n"
                        "parallel: stuck failed (timed out) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // What a command leaves running is killed when its shell ends.
    length = (uint64_t)snprintf(text, sizeof(text), "== leaves\n( exec sleep 30 ) &\necho $! > '%s/left'\necho left\n", test->directory);
    const ParallelOptions one = { .jobs = 1 };
    report = parallel_test_run(test, (String8){ .pointer = text, .length = length }, one, &summary, &results);
    parallel_test_check(test, "what a command leaves", summary.succeeded && summary.elapsed < 10 * BUSTER_PARALLEL_NANOSECONDS && parallel_test_gone(test, "left"), report,
                        "parallel: 1 commands, at most 1 CPUs at once\n"
                        "== leaves: passed" BUSTER_PARALLEL_TEST_USAGE
                        "left\n"
                        "parallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    const ParallelOptions missing = { .jobs = 1, .shell = "/nonexistent/bash" };
    report = parallel_test_run(test, parallel_test_string("== a\ntrue\n== b\ntrue\n"), missing, &summary, &results);
    parallel_test_check(test, "a shell that can't start", !summary.succeeded && summary.failed == 2, report,
                        "parallel: 2 commands, at most 1 CPUs at once\n"
                        "== a: failed (can't start /nonexistent/bash: No such file or directory) in * s\n"
                        "== b: failed (can't start /nonexistent/bash: No such file or directory) in * s\n"
                        "parallel: 2 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 2 failed, 0 skipped, 0 not started\n"
                        "parallel: a failed (can't start /nonexistent/bash: No such file or directory) in * s\n"
                        "parallel: b failed (can't start /nonexistent/bash: No such file or directory) in * s\n");
    test->arena.length = 0;
}

// --fail-fast (#2703): the first failure stops the run. The command running beside it is killed and reported as stopped,
// apart from the failures, the one after it never starts, and only the failure gets an annotation. A skipped command
// doesn't stop the run, and a command that can't start or runs past its timeout does.
static void parallel_test_fail_fast(ParallelTest* test)
{
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions two = { .jobs = 2, .fail_fast = true, .github = true };
    String8 report = parallel_test_run(test, parallel_test_string("== fails\nsleep 0.05\necho broken\nexit 3\n== beside\nexec sleep 30\n== after\ntrue\n"), two, &summary, &results);
    parallel_test_check(test, "fail-fast: the first failure stops the run",
                        !summary.succeeded && summary.failed_fast && summary.failed == 1 && summary.stopped == 1 && summary.not_started == 1 &&
                            summary.elapsed < 10 * BUSTER_PARALLEL_NANOSECONDS && results != 0 && results[1].stopped,
                        report,
                        "parallel: 3 commands, at most 2 CPUs at once\n"
                        "::group::fails: failed (exit status 3)" BUSTER_PARALLEL_TEST_USAGE
                        "broken\n"
                        "::endgroup::\n"
                        "::group::beside: failed (stopped: another command failed)" BUSTER_PARALLEL_TEST_USAGE
                        "::endgroup::\n"
                        "::group::after: not started\n"
                        "::endgroup::\n"
                        "parallel: 3 commands in * s, * s of CPU, at most 2 CPUs at once: 0 passed, 1 failed, 0 skipped, 1 not started, stopped at the first failure (1 running "
                        "commands stopped)\n"
                        "::error title=fails::failed (exit status 3) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // Without the option the same failure runs every command to its end.
    const ParallelOptions plain = { .jobs = 2 };
    report = parallel_test_run(test, parallel_test_string("== fails\nexit 3\n== beside\nsleep 0.1\n== after\ntrue\n"), plain, &summary, &results);
    parallel_test_check(test, "fail-fast: off by default", !summary.succeeded && !summary.failed_fast && summary.failed == 1 && summary.passed == 2 && summary.stopped == 0, report,
                        "parallel: 3 commands, at most 2 CPUs at once\n"
                        "== fails: failed (exit status 3)" BUSTER_PARALLEL_TEST_USAGE
                        "== beside: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== after: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 3 commands in * s, * s of CPU, at most 2 CPUs at once: 2 passed, 1 failed, 0 skipped, 0 not started\n"
                        "parallel: fails failed (exit status 3) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // A skipped command is no failure; a command that passes beside a failure keeps its own outcome.
    const ParallelOptions one = { .jobs = 1, .fail_fast = true };
    report = parallel_test_run(test, parallel_test_string("== skipped\nexit 77\n== passes\ntrue\n== fails\nexit 5\n== after\ntrue\n"), one, &summary, &results);
    parallel_test_check(test, "fail-fast: a skip doesn't stop the run",
                        !summary.succeeded && summary.failed_fast && summary.skipped == 1 && summary.passed == 1 && summary.failed == 1 && summary.not_started == 1 &&
                            summary.stopped == 0,
                        report,
                        "parallel: 4 commands, at most 1 CPUs at once\n"
                        "== skipped: skipped" BUSTER_PARALLEL_TEST_USAGE
                        "== passes: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== fails: failed (exit status 5)" BUSTER_PARALLEL_TEST_USAGE
                        "== after: not started\n"
                        "parallel: 4 commands in * s, * s of CPU, at most 1 CPUs at once: 1 passed, 1 failed, 1 skipped, 1 not started, stopped at the first failure (0 running "
                        "commands stopped)\n"
                        "parallel: fails failed (exit status 5) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // Every command passing: the option changes nothing.
    report = parallel_test_run(test, parallel_test_string("== a\ntrue\n== b\ntrue\n"), one, &summary, &results);
    parallel_test_check(test, "fail-fast: every command passing", summary.succeeded && !summary.failed_fast && summary.passed == 2, report,
                        "parallel: 2 commands, at most 1 CPUs at once\n"
                        "== a: passed" BUSTER_PARALLEL_TEST_USAGE
                        "== b: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 2 commands in * s, * s of CPU, at most 1 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    // A command that can't start has failed: the next one doesn't start.
    const ParallelOptions missing = { .jobs = 1, .shell = "/nonexistent/bash", .fail_fast = true };
    report = parallel_test_run(test, parallel_test_string("== a\ntrue\n== b\ntrue\n"), missing, &summary, &results);
    parallel_test_check(test, "fail-fast: a shell that can't start", !summary.succeeded && summary.failed_fast && summary.failed == 1 && summary.not_started == 1, report,
                        "parallel: 2 commands, at most 1 CPUs at once\n"
                        "== a: failed (can't start /nonexistent/bash: No such file or directory) in * s\n"
                        "== b: not started\n"
                        "parallel: 2 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 1 failed, 0 skipped, 1 not started, stopped at the first failure (0 running "
                        "commands stopped)\n"
                        "parallel: a failed (can't start /nonexistent/bash: No such file or directory) in * s\n");
    test->arena.length = 0;

    // A timeout is a failure of its own command, which stops the one beside it; the timed-out one stays "timed out".
    const ParallelOptions timeout = { .jobs = 2, .timeout = BUSTER_PARALLEL_NANOSECONDS, .fail_fast = true };
    parallel_test_run(test, parallel_test_string("== stuck\nexec sleep 30\n== beside\nexec sleep 30\n"), timeout, &summary, &results);
    parallel_test_check(test, "fail-fast: a timeout",
                        !summary.succeeded && summary.failed_fast && summary.failed + summary.stopped == 2 && summary.elapsed < 10 * BUSTER_PARALLEL_NANOSECONDS && results != 0 &&
                            results[0].timed_out,
                        (String8){ 0 }, 0);
    test->arena.length = 0;
}

// Runs a list with its report into a pipe whose reader, `sh -c 'DELAY; cat > FILE'`, takes nothing while DELAY runs (a
// sleep), so that the report's writes would wait for it; returns the report as the reader got it, with its times written
// as `*`, and the run's own time in *run_time.
static String8 parallel_test_slow_run(ParallelTest* test, String8 text, ParallelOptions options, const char* delay, ParallelSummary* summary, ParallelResult** results,
                                      uint64_t* run_time)
{
    char report_path[600];
    parallel_test_path(test, report_path, sizeof(report_path), "slow");
    char script[800];
    snprintf(script, sizeof(script), "%s; cat > '%s'", delay, report_path);
    int ends[2] = {
        -1,
        -1,
    };
    bool ready = pipe(ends) == 0 && fcntl(ends[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(ends[1], F_SETFD, FD_CLOEXEC) == 0;
    pid_t reader = -1;
    posix_spawn_file_actions_t actions;
    const bool actions_ready = ready && posix_spawn_file_actions_init(&actions) == 0;
    if (actions_ready)
    {
        char* arguments[] = {
            "sh",
            "-c",
            script,
            0,
        };
        ready = posix_spawn_file_actions_adddup2(&actions, ends[0], STDIN_FILENO) == 0 && posix_spawnp(&reader, "sh", &actions, 0, arguments, environ) == 0;
        posix_spawn_file_actions_destroy(&actions);
    }
    if (ends[0] >= 0)
    {
        close(ends[0]);
    }
    const ParallelList list = parallel_list_parse(&test->arena, text);
    *results = ready && actions_ready && list.error == 0 ? BUSTER_ARENA_PUSH_ARRAY(&test->arena, ParallelResult, list.count) : 0;
    *summary = (ParallelSummary){ 0 };
    if (*results != 0)
    {
        options.output = ends[1];
        options.shell = "bash";
        const uint64_t run_start = parallel_clock();
        *summary = parallel_run(&test->arena, &list, &options, *results);
        *run_time = parallel_clock() - run_start;
    }
    if (ends[1] >= 0)
    {
        close(ends[1]);
    }
    int status = 0;
    pid_t waited = -1;
    if (reader > 0)
    {
        do
        {
            waited = waitpid(reader, &status, 0);
        } while (waited < 0 && errno == EINTR);
    }
    const String8 report = waited == reader && *results != 0 ? parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, report_path)) : (String8){ 0 };
    unlink(report_path);
    return report;
}

// Whether `report` is `head`, 1 MB of 'x' and a newline, then `tail`.
static bool parallel_test_large(String8 report, const char* head, const char* tail)
{
    const uint64_t head_length = strlen(head);
    const uint64_t tail_length = strlen(tail);
    bool same = report.length == head_length + BUSTER_PARALLEL_TEST_LARGE_BYTES + 1 + tail_length && memcmp(report.pointer, head, head_length) == 0 &&
                report.pointer[head_length + BUSTER_PARALLEL_TEST_LARGE_BYTES] == '\n' &&
                memcmp(report.pointer + head_length + BUSTER_PARALLEL_TEST_LARGE_BYTES + 1, tail, tail_length) == 0;
    for (uint64_t i = 0; same && i < BUSTER_PARALLEL_TEST_LARGE_BYTES; i += 1)
    {
        same = report.pointer[head_length + i] == 'x';
    }
    return same;
}

// #276's review: a report whose reader is slow doesn't hold up the run. Its first part, 1 MB, fills the pipe while the
// reader sleeps for 1 s; meanwhile a command past its timeout must be killed at its deadline, and fail (it would end
// after it, before the reader wakes), and SIGTERM from a command, sent once the first part has filled the pipe, must
// go on to it at once. And with a low limit of descriptors, commands that end before the report reaches them (a slow
// first one, then many quick ones) must all start: each one's output is read when it ends, and its capture closed.
static void parallel_test_slow_reader(ParallelTest* test)
{
    struct sigaction original;
    sigaction(SIGTERM, 0, &original);
    struct sigaction default_action = { .sa_handler = SIG_DFL };
    sigaction(SIGTERM, &default_action, 0);
    ParallelSummary summary;
    ParallelResult* results = 0;
    uint64_t run_time = 0;
    const ParallelOptions timeout = { .jobs = 2, .timeout = BUSTER_PARALLEL_NANOSECONDS / 5 };
    String8 report = parallel_test_slow_run(test, parallel_test_string("== large\nhead -c 1048576 /dev/zero | tr '\\0' x\necho\n== deadline\nsleep 0.8\necho finished\n"), timeout,
                                            "sleep 1", &summary, &results, &run_time);
    bool killed = results != 0 && results[1].timed_out && !results[1].passed && results[1].end - results[1].start < 7 * BUSTER_PARALLEL_NANOSECONDS / 10;
    parallel_test_check(test, "a slow reader, and a timeout", killed && summary.passed == 1 && summary.failed == 1 &&
                                                                 parallel_test_large(report, "parallel: 2 commands, at most 2 CPUs at once\n== large: passed" BUSTER_PARALLEL_TEST_USAGE,
                                                                                     "== deadline: failed (timed out)" BUSTER_PARALLEL_TEST_USAGE
                                                                                     "parallel: 2 commands in * s, * s of CPU, at most 2 CPUs at once: 1 passed, 1 failed, 0 skipped, 0 not started\n"
                                                                                     "parallel: deadline failed (timed out) in * s, * s of CPU, * MiB peak\n"),
                        report.length < 4096 ? report : (String8){ 0 }, 0);
    test->arena.length = 0;

    // The second command waits for the first to end, and 0.2 s more for its 1 MB to fill the pipe.
    char text[BUSTER_PARALLEL_TEST_TEXT_BYTES];
    uint64_t length = (uint64_t)snprintf(text, sizeof(text),
                                         "== large\nhead -c 1048576 /dev/zero | tr '\\0' x\necho\ntouch '%s/large'\n"
                                         "== stops\nwhile [ ! -e '%s/large' ]; do sleep 0.01; done\nsleep 0.2\nkill -TERM $PPID\nsleep 5\n",
                                         test->directory, test->directory);
    const ParallelOptions plain = { .jobs = 2 };
    report = parallel_test_slow_run(test, (String8){ .pointer = text, .length = length }, plain, "sleep 1", &summary, &results, &run_time);
    killed = results != 0 && results[1].interrupted && results[1].end - results[1].start < 7 * BUSTER_PARALLEL_NANOSECONDS / 10;
    parallel_test_check(test, "a slow reader, and a signal", killed && summary.signal == SIGTERM &&
                                                                parallel_test_large(report, "parallel: 2 commands, at most 2 CPUs at once\n== large: passed" BUSTER_PARALLEL_TEST_USAGE,
                                                                                    "== stops: failed (killed by signal 15: Terminated)" BUSTER_PARALLEL_TEST_USAGE
                                                                                    "parallel: 2 commands in * s, * s of CPU, at most 2 CPUs at once: 1 passed, 1 failed, 0 skipped, 0 not started, stopped by "
                                                                                    "signal 15: Terminated\n"
                                                                                    "parallel: stops failed (killed by signal 15: Terminated) in * s, * s of CPU, * MiB peak\n"),
                        report.length < 4096 ? report : (String8){ 0 }, 0);
    test->arena.length = 0;

    // Every command has ended and only the reader holds the run up, which sends SIGTERM at 0.3 s: the rest of the report
    // is dropped then, rather than when the reader wakes, though the run's one command passed.
    run_time = UINT64_MAX;
    report = parallel_test_slow_run(test, parallel_test_string("== large\nhead -c 1048576 /dev/zero | tr '\\0' x\necho\n"), plain, "sleep 0.3; kill -TERM $PPID; sleep 0.7", &summary,
                                    &results, &run_time);
    parallel_test_check(test, "a slow reader, and a signal once every command has ended", summary.report_lost && summary.signal == SIGTERM && summary.passed == 1 && !summary.succeeded &&
                                                                                             run_time < 8 * BUSTER_PARALLEL_NANOSECONDS / 10 && report.length < BUSTER_PARALLEL_TEST_LARGE_BYTES,
                        (String8){ 0 }, 0);
    sigaction(SIGTERM, &original, 0);
    test->arena.length = 0;

    // A slow command, then 60 quick ones that end before it, with room for 32 descriptors.
    length = (uint64_t)snprintf(text, sizeof(text), "== slow\nsleep 0.5\n");
    for (uint64_t i = 1; i <= 60; i += 1)
    {
        length += (uint64_t)snprintf(text + length, sizeof(text) - length, "== quick %llu\ntrue\n", (unsigned long long)i);
    }
    struct rlimit saved;
    const bool known = getrlimit(RLIMIT_NOFILE, &saved) == 0;
    struct rlimit low = {
        .rlim_cur = 32,
        .rlim_max = known ? saved.rlim_max : 32,
    };
    const bool lowered = known && saved.rlim_cur > low.rlim_cur && setrlimit(RLIMIT_NOFILE, &low) == 0;
    if (lowered)
    {
        parallel_test_run(test, (String8){ .pointer = text, .length = length }, plain, &summary, &results);
    }
    const bool restored = !lowered || setrlimit(RLIMIT_NOFILE, &saved) == 0;
    parallel_test_check(test, "many ended before the report reaches them, with 32 descriptors", lowered && restored && summary.succeeded && summary.passed == 61,
                        (String8){ 0 }, 0);
    test->arena.length = 0;
}

// Whether the signal mask and the dispositions of SIGCHLD, SIGINT, SIGTERM and SIGHUP are as they were.
static bool parallel_test_signals_kept(const sigset_t* mask, const struct sigaction* actions)
{
    static const int signals[] = {
        SIGCHLD,
        SIGINT,
        SIGTERM,
        SIGHUP,
    };
    sigset_t current;
    bool kept = sigprocmask(SIG_BLOCK, 0, &current) == 0;
    for (int s = 1; kept && s < SIGRTMIN; s += 1)
    {
        kept = sigismember(&current, s) == sigismember(mask, s);
    }
    for (uint64_t i = 0; kept && i < sizeof(signals) / sizeof(signals[0]); i += 1)
    {
        struct sigaction action;
        kept = sigaction(signals[i], 0, &action) == 0 && action.sa_handler == actions[i].sa_handler;
    }
    return kept;
}

static void parallel_test_signals(ParallelTest* test)
{
    static const int signals[] = {
        SIGCHLD,
        SIGINT,
        SIGTERM,
        SIGHUP,
    };
    // The runner takes only the signals that aren't ignored, and a shell starts a background command with SIGINT
    // ignored: these checks set SIGINT and SIGTERM to their defaults, and put back what this process had.
    struct sigaction original[4];
    for (uint64_t i = 0; i < 4; i += 1)
    {
        sigaction(signals[i], 0, &original[i]);
    }
    struct sigaction default_action = { .sa_handler = SIG_DFL };
    sigaction(SIGINT, &default_action, 0);
    sigaction(SIGTERM, &default_action, 0);
    sigset_t mask;
    struct sigaction actions[4];
    sigprocmask(SIG_BLOCK, 0, &mask);
    for (uint64_t i = 0; i < 4; i += 1)
    {
        sigaction(signals[i], 0, &actions[i]);
    }

    // SIGTERM from a command: sent on to its group, and the rest not started.
    ParallelSummary summary;
    ParallelResult* results = 0;
    const ParallelOptions one = { .jobs = 1 };
    String8 report = parallel_test_run(test, parallel_test_string("== stops\nkill -TERM $PPID\nsleep 30\n== waits\ntrue\n"), one, &summary, &results);
    parallel_test_check(test, "SIGTERM", summary.signal == SIGTERM && !summary.succeeded && summary.not_started == 1 && results != 0 && results[0].interrupted &&
                                             parallel_test_signals_kept(&mask, actions),
                        report,
                        "parallel: 2 commands, at most 1 CPUs at once\n"
                        "== stops: failed (killed by signal 15: Terminated)" BUSTER_PARALLEL_TEST_USAGE
                        "== waits: not started\n"
                        "parallel: 2 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 1 failed, 0 skipped, 1 not started, stopped by signal 15: Terminated\n"
                        "parallel: stops failed (killed by signal 15: Terminated) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // A run stopped by a signal fails, though its command, which ignores it, passes.
    report = parallel_test_run(test, parallel_test_string("== shrugs\ntrap '' TERM\nkill -TERM $PPID\nsleep 0.05\n"), one, &summary, &results);
    parallel_test_check(test, "a signal with every command passing", summary.signal == SIGTERM && !summary.succeeded && summary.passed == 1 && results != 0 && results[0].interrupted,
                        report,
                        "parallel: 1 commands, at most 1 CPUs at once\n"
                        "== shrugs: passed" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started, stopped by signal 15: Terminated\n");
    test->arena.length = 0;

    // A command that ignores SIGINT and SIGTERM: the first is sent on, and the second kills it.
    report = parallel_test_run(test, parallel_test_string("== ignores\ntrap '' INT TERM\nkill -INT $PPID\nkill -TERM $PPID\nexec sleep 30\n"), one, &summary, &results);
    parallel_test_check(test, "SIGINT, then SIGTERM", summary.signal == SIGINT && !summary.succeeded && parallel_test_signals_kept(&mask, actions), report,
                        "parallel: 1 commands, at most 1 CPUs at once\n"
                        "== ignores: failed (killed by signal 9: Killed)" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 1 failed, 0 skipped, 0 not started, stopped by signal 2: Interrupt\n"
                        "parallel: ignores failed (killed by signal 9: Killed) in * s, * s of CPU, * MiB peak\n");
    test->arena.length = 0;

    // SIGHUP ignored, as nohup leaves it, doesn't stop the run; and with SIGCHLD ignored, the runner still reaps its
    // commands. Both are put back.
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    sigaction(SIGHUP, &ignore, 0);
    sigaction(SIGCHLD, &ignore, 0);
    struct sigaction ignored[4];
    for (uint64_t i = 0; i < 4; i += 1)
    {
        sigaction(signals[i], 0, &ignored[i]);
    }
    report = parallel_test_run(test, parallel_test_string("== hangs up\nkill -HUP $PPID\necho still here\n== exits\nexit 4\n"), one, &summary, &results);
    parallel_test_check(test, "SIGHUP and SIGCHLD ignored", summary.signal == 0 && summary.passed == 1 && parallel_test_signals_kept(&mask, ignored), report,
                        "parallel: 2 commands, at most 1 CPUs at once\n"
                        "== hangs up: passed" BUSTER_PARALLEL_TEST_USAGE
                        "still here\n"
                        "== exits: failed (exit status 4)" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 2 commands in * s, * s of CPU, at most 1 CPUs at once: 1 passed, 1 failed, 0 skipped, 0 not started\n"
                        "parallel: exits failed (exit status 4) in * s, * s of CPU, * MiB peak\n");
    for (uint64_t i = 0; i < 4; i += 1)
    {
        sigaction(signals[i], &original[i], 0);
    }
    test->arena.length = 0;
}

// Runs build/compiler (this executable) with `arguments`, its standard input from `input` and its output into `output`
// (or, when it's -1, a file of the test's directory) and its errors into another. Returns its exit status, or -1.
static int parallel_test_command(ParallelTest* test, char* const* arguments, const char* input, int output)
{
    char output_path[600];
    char errors[600];
    parallel_test_path(test, output_path, sizeof(output_path), "command.out");
    parallel_test_path(test, errors, sizeof(errors), "command.err");
    int result = -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) == 0)
    {
        pid_t child = -1;
        const bool output_ready = output >= 0 ? posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO) == 0
                                              : posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, output_path, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0;
        const bool ready = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, input, O_RDONLY, 0) == 0 && output_ready &&
                           posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, errors, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0;
        if (ready && posix_spawn(&child, "/proc/self/exe", &actions, 0, arguments, environ) == 0)
        {
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(child, &status, 0);
            } while (waited < 0 && errno == EINTR);
            result = waited == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

static void parallel_test_command_line(ParallelTest* test)
{
    char passing[600];
    char failing[600];
    char invalid[600];
    char output[600];
    char errors[600];
    parallel_test_path(test, passing, sizeof(passing), "passing.list");
    parallel_test_path(test, failing, sizeof(failing), "failing.list");
    parallel_test_path(test, invalid, sizeof(invalid), "invalid.list");
    parallel_test_path(test, output, sizeof(output), "command.out");
    parallel_test_path(test, errors, sizeof(errors), "command.err");
    char stuck[600];
    char stuck_pid[600];
    char stuck_temp[600];
    parallel_test_path(test, stuck, sizeof(stuck), "stuck.list");
    parallel_test_path(test, stuck_pid, sizeof(stuck_pid), "piped");
    parallel_test_path(test, stuck_temp, sizeof(stuck_temp), "piped.tmp");
    char stuck_text[BUSTER_PARALLEL_TEST_TEXT_BYTES];
    // Publish the PID only after the complete line is written. The runner can kill the shell between opening and
    // writing a redirected file, in which case a visible but empty PID file would not name a process to check.
    snprintf(stuck_text, sizeof(stuck_text), "== stuck\necho $$ > '%s' && mv -- '%s' '%s'\nexec sleep 30\n", stuck_temp, stuck_temp, stuck_pid);
    bool ready = parallel_test_write(passing, parallel_test_string("# A list that passes.\n== first\necho one\n== second\necho two >&2\n")) &&
                 parallel_test_write(failing, parallel_test_string("== fails\nexit 2\n")) && parallel_test_write(invalid, parallel_test_string("== a\n")) &&
                 parallel_test_write(stuck, parallel_test_string(stuck_text));

    char* on_input[] = { "compiler", "parallel", "--jobs", "2", "--timeout", "60", 0 };
    int status = ready ? parallel_test_command(test, on_input, passing, -1) : -1;
    String8 report = parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output));
    parallel_test_check(test, "the command, a list on standard input", status == 0, report,
                        "parallel: 2 commands, at most 2 CPUs at once\n"
                        "== first: passed" BUSTER_PARALLEL_TEST_USAGE
                        "one\n"
                        "== second: passed" BUSTER_PARALLEL_TEST_USAGE
                        "two\n"
                        "parallel: 2 commands in * s, * s of CPU, at most 2 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n");
    test->arena.length = 0;

    char* from_file[] = { "compiler", "parallel", "--github", failing, 0 };
    status = ready ? parallel_test_command(test, from_file, "/dev/null", -1) : -1;
    report = parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output));
    // The default jobs are the cores of the CPUs this process may use, which the report then prints.
    char expected[BUSTER_PARALLEL_TEST_TEXT_BYTES];
    const unsigned long long cpus = (unsigned long long)lane_core_count();
    snprintf(expected, sizeof(expected),
             "parallel: 1 commands, at most %llu CPUs at once\n"
             "::group::fails: failed (exit status 2)" BUSTER_PARALLEL_TEST_USAGE
             "::endgroup::\n"
             "parallel: 1 commands in * s, * s of CPU, at most %llu CPUs at once: 0 passed, 1 failed, 0 skipped, 0 not started\n"
             "::error title=fails::failed (exit status 2) in * s, * s of CPU, * MiB peak\n",
             cpus, cpus);
    parallel_test_check(test, "the command, a list in a file that fails", status == 1, report, expected);
    test->arena.length = 0;

    char* invalid_list[] = { "compiler", "parallel", 0 };
    status = ready ? parallel_test_command(test, invalid_list, invalid, -1) : -1;
    parallel_test_check(test, "the command, an invalid list", status == 1, parallel_test_read(&test->arena, errors), "parallel: standard input:1: a command without a script\n");
    test->arena.length = 0;

    // A report with no reader (`parallel | head`): its first write fails, which stops the run, so that the command that
    // started is killed rather than left running, and the runner ends at once with status 1: with SIGPIPE at its
    // default, and ignored (#276's review: the runner then gets EPIPE alone), which the runner inherits.
    struct sigaction pipe_original;
    sigaction(SIGPIPE, 0, &pipe_original);
    for (uint64_t ignored = 0; ignored < 2; ignored += 1)
    {
        struct sigaction pipe_action = { .sa_handler = ignored != 0 ? SIG_IGN : SIG_DFL };
        sigaction(SIGPIPE, &pipe_action, 0);
        unlink(stuck_pid);
        unlink(stuck_temp);
        int pipe_ends[2] = {
            -1,
            -1,
        };
        const bool piped = ready && pipe(pipe_ends) == 0 && fcntl(pipe_ends[1], F_SETFD, FD_CLOEXEC) == 0;
        if (piped)
        {
            close(pipe_ends[0]);
        }
        char* into_pipe[] = { "compiler", "parallel", stuck, 0 };
        const uint64_t pipe_start = parallel_clock();
        status = piped ? parallel_test_command(test, into_pipe, "/dev/null", pipe_ends[1]) : -1;
        const uint64_t pipe_time = parallel_clock() - pipe_start;
        if (piped)
        {
            close(pipe_ends[1]);
        }
        // The command may have been killed before it wrote its pid; if it did, the process must be gone.
        struct stat pid_stat;
        const bool wrote_pid = stat(stuck_pid, &pid_stat) == 0;
        const bool gone = !wrote_pid || parallel_test_gone(test, "piped");
        char details[256];
        const int detail_length = snprintf(details, sizeof(details), "pipe=%d status=%d elapsed_ns=%llu pid_file=%d pid_bytes=%lld gone=%d\n", piped, status,
                                           (unsigned long long)pipe_time, wrote_pid, wrote_pid ? (long long)pid_stat.st_size : 0, gone);
        const String8 observed = { .pointer = details, .length = detail_length > 0 && (size_t)detail_length < sizeof(details) ? (uint64_t)detail_length : 0 };
        parallel_test_check(test, ignored != 0 ? "the command, a report with no reader, SIGPIPE ignored" : "the command, a report with no reader",
                            piped && status == 1 && pipe_time < 10 * BUSTER_PARALLEL_NANOSECONDS && gone, observed, 0);
        test->arena.length = 0;
    }
    sigaction(SIGPIPE, &pipe_original, 0);

    // A reader that leaves after the first line, before the one command passes: the report is lost, which fails the run
    // though its command passed and no signal stopped it.
    char leaving[600];
    parallel_test_path(test, leaving, sizeof(leaving), "leaving.list");
    int leave_ends[2] = {
        -1,
        -1,
    };
    bool leave_ready = ready && parallel_test_write(leaving, parallel_test_string("== passes\nsleep 0.3\n")) && pipe(leave_ends) == 0 &&
                       fcntl(leave_ends[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(leave_ends[1], F_SETFD, FD_CLOEXEC) == 0;
    pid_t first_line = -1;
    posix_spawn_file_actions_t leave_actions;
    if (leave_ready && posix_spawn_file_actions_init(&leave_actions) == 0)
    {
        char* head_arguments[] = {
            "head",
            "-n",
            "1",
            0,
        };
        leave_ready = posix_spawn_file_actions_adddup2(&leave_actions, leave_ends[0], STDIN_FILENO) == 0 &&
                      posix_spawn_file_actions_addopen(&leave_actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
                      posix_spawnp(&first_line, "head", &leave_actions, 0, head_arguments, environ) == 0;
        posix_spawn_file_actions_destroy(&leave_actions);
    }
    if (leave_ends[0] >= 0)
    {
        close(leave_ends[0]);
    }
    char* into_leaving[] = { "compiler", "parallel", leaving, 0 };
    status = leave_ready ? parallel_test_command(test, into_leaving, "/dev/null", leave_ends[1]) : -1;
    if (leave_ends[1] >= 0)
    {
        close(leave_ends[1]);
    }
    int head_status = 0;
    pid_t head_waited = -1;
    if (first_line > 0)
    {
        do
        {
            head_waited = waitpid(first_line, &head_status, 0);
        } while (head_waited < 0 && errno == EINTR);
    }
    parallel_test_check(test, "the command, a reader that leaves after the first line", leave_ready && status == 1 && head_waited == first_line, (String8){ 0 }, 0);
    unlink(leaving);
    test->arena.length = 0;

    // #276's review: a command that ends after its deadline, while the runner can't see it, fails. The runner, stopped
    // (SIGSTOP) from 0.4 s to 2 s, misses both the deadline (1 s after the command started) and the command's end (1.3 s
    // after), and when it goes on it finds the command past its deadline before it reaps it.
    char late[600];
    parallel_test_path(test, late, sizeof(late), "late.list");
    char* stopped_runner[] = { "compiler", "parallel", "--jobs", "1", "--timeout", "1", late, 0 };
    pid_t runner = -1;
    posix_spawn_file_actions_t late_actions;
    const bool late_ready = ready && parallel_test_write(late, parallel_test_string("== late\nsleep 1.3\n")) && posix_spawn_file_actions_init(&late_actions) == 0;
    if (late_ready)
    {
        const bool spawned = posix_spawn_file_actions_addopen(&late_actions, STDOUT_FILENO, output, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                             posix_spawn(&runner, "/proc/self/exe", &late_actions, 0, stopped_runner, environ) == 0;
        runner = spawned ? runner : -1;
        posix_spawn_file_actions_destroy(&late_actions);
    }
    usleep(400000);
    const bool stopped = runner > 0 && kill(runner, SIGSTOP) == 0;
    usleep(1600000);
    const bool continued = stopped && kill(runner, SIGCONT) == 0;
    int late_status = 0;
    pid_t late_waited = -1;
    if (runner > 0)
    {
        do
        {
            late_waited = waitpid(runner, &late_status, 0);
        } while (late_waited < 0 && errno == EINTR);
    }
    report = parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output));
    parallel_test_check(test, "the command, a command that ends past its deadline unseen", continued && late_waited == runner && WIFEXITED(late_status) && WEXITSTATUS(late_status) == 1,
                        report,
                        "parallel: 1 commands, at most 1 CPUs at once\n"
                        "== late: failed (timed out)" BUSTER_PARALLEL_TEST_USAGE
                        "parallel: 1 commands in * s, * s of CPU, at most 1 CPUs at once: 0 passed, 1 failed, 0 skipped, 0 not started\n"
                        "parallel: late failed (timed out) in * s, * s of CPU, * MiB peak\n");
    unlink(late);
    test->arena.length = 0;

    char* unreadable[] = { "compiler", "parallel", "/nonexistent/list", 0 };
    status = ready ? parallel_test_command(test, unreadable, "/dev/null", -1) : -1;
    parallel_test_check(test, "the command, a list that can't be read", status == 1, parallel_test_read(&test->arena, errors), "parallel: can't read /nonexistent/list\n");
    test->arena.length = 0;

    static const char usage[] = "usage: parallel [--jobs N] [--timeout SECONDS] [--github] [--fail-fast] [--shard K/N [--costs FILE]] [--memory MIB] [LIST]\n";
    char* const option_cases[][5] = {
        { "compiler", "parallel", "--jobs", "0", 0 },
        { "compiler", "parallel", "--jobs", "x", 0 },
        { "compiler", "parallel", "--timeout", "86401", 0 },
        { "compiler", "parallel", "--jobs", 0 },
        { "compiler", "parallel", "--bogus", 0 },
        { "compiler", "parallel", passing, failing, 0 },
    };
    for (uint64_t i = 0; i < sizeof(option_cases) / sizeof(option_cases[0]); i += 1)
    {
        status = ready ? parallel_test_command(test, option_cases[i], "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "the command, invalid options %llu", (unsigned long long)i);
        parallel_test_check(test, name, status == 1, parallel_test_read(&test->arena, errors), usage);
        test->arena.length = 0;
    }
    unlink(passing);
    unlink(failing);
    unlink(invalid);
    unlink(stuck);
    unlink(stuck_pid);
    unlink(stuck_temp);
    unlink(output);
    unlink(errors);
}

// --shard K/N and --costs: a list of six commands dealt to shards by costs, two of them without a line (each its CPUs
// times 10 s) and a line for a command the list doesn't have; each shard's commands, in the list's order, and every
// command in exactly one; the shards without costs; a shard without commands; the most shards; and each error of the
// options and costs.
static void parallel_test_shards(ParallelTest* test)
{
    // Stale rows make the history index worthwhile. A direct caller with repeated command titles still gives
    // both kinds of measurement to the first listed match, including when an earlier peak was zero.
    ParallelCommand commands[64];
    for (uint32_t i = 0; i < 64; i += 1)
    {
        commands[i] = (ParallelCommand){ .title = parallel_test_string("same"), .cpus = 1 };
    }
    const ParallelList repeated = { .commands = commands, .count = 64 };
    const String8 history = parallel_test_string("1 gone\n1 gone\n1 gone\n1 gone\n#: peak 0 same\n2 same\n#: peak 3 same\n");
    const ParallelCosts parsed = parallel_costs_parse(&test->arena, &repeated, history);
    bool first_only = parsed.error == 0;
    for (uint32_t i = 0; first_only && i < 64; i += 1)
    {
        first_only = parsed.milliseconds[i] == (i == 0 ? 2000 : BUSTER_PARALLEL_DEFAULT_COST_MILLISECONDS) && parsed.peaks[i] == (i == 0 ? 3 : 0);
    }
    parallel_test_check(test, "history lookup keeps the first matching title", first_only, (String8){ 0 }, 0);

    char list[600];
    char costs[600];
    char output[600];
    char errors[600];
    parallel_test_path(test, list, sizeof(list), "shards.list");
    parallel_test_path(test, costs, sizeof(costs), "shards.costs");
    parallel_test_path(test, output, sizeof(output), "command.out");
    parallel_test_path(test, errors, sizeof(errors), "command.err");
    const bool ready = parallel_test_write(list, parallel_test_string("== a\necho a\n== b\necho b\n== c [2 CPUs]\necho c\n== d\necho d\n== e\necho e\n"
                                                                      "== f [3 CPUs]\necho f\n")) &&
                       parallel_test_write(costs, parallel_test_string("# Seconds of the CPUs each held.\n30 a\n10 b\n\n20.0 c [2 CPUs]\n  5   d  \n7.5 gone\n"));
    typedef struct ParallelTestShard ParallelTestShard;
    struct ParallelTestShard
    {
        const char* shard;
        bool costs;
        const char* expected;
    };
    // By cost: a and f 30 (f's by its 3 CPUs), c 20, b and e 10 (e's by its CPU), d 5. Two shards: a, f, c to 0, 1, 0;
    // b and e to 1, the lighter; d to 0, which ties. Three: a, f, c to 0, 1, 2; b to 2; e to 0, all three tying; d to 1.
    // Without costs: f 30, c 20, then a, b, d and e 10 each, in the list's order.
    static const ParallelTestShard cases[] = {
        {
            "1/2",
            true,
            "parallel: shard 1 of 2, 3 of 6 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "== c [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "c\n"
            "== d: passed" BUSTER_PARALLEL_TEST_USAGE "d\n"
            "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            true,
            "parallel: shard 2 of 2, 3 of 6 commands, at most 4 CPUs at once\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "== e: passed" BUSTER_PARALLEL_TEST_USAGE "e\n"
            "== f [3 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "f\n"
            "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "1/3",
            true,
            "parallel: shard 1 of 3, 2 of 6 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "== e: passed" BUSTER_PARALLEL_TEST_USAGE "e\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/3",
            true,
            "parallel: shard 2 of 3, 2 of 6 commands, at most 4 CPUs at once\n"
            "== d: passed" BUSTER_PARALLEL_TEST_USAGE "d\n"
            "== f [3 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "f\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "3/3",
            true,
            "parallel: shard 3 of 3, 2 of 6 commands, at most 4 CPUs at once\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "== c [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "c\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "1/1",
            true,
            "parallel: shard 1 of 1, 6 of 6 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "== c [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "c\n"
            "== d: passed" BUSTER_PARALLEL_TEST_USAGE "d\n"
            "== e: passed" BUSTER_PARALLEL_TEST_USAGE "e\n"
            "== f [3 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "f\n"
            "parallel: 6 commands in * s, * s of CPU, at most 4 CPUs at once: 6 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "1/2",
            false,
            "parallel: shard 1 of 2, 3 of 6 commands, at most 4 CPUs at once\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "== e: passed" BUSTER_PARALLEL_TEST_USAGE "e\n"
            "== f [3 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "f\n"
            "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            false,
            "parallel: shard 2 of 2, 3 of 6 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "== c [2 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "c\n"
            "== d: passed" BUSTER_PARALLEL_TEST_USAGE "d\n"
            "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "7/7",
            false,
            "parallel: shard 7 of 7, 0 of 6 commands, at most 4 CPUs at once\n"
            "parallel: 0 commands in * s, * s of CPU, at most 4 CPUs at once: 0 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        // The most shards: each command its own shard, the costliest the first, and the deal's room only the
        // commands' (parallel_shards), not a word for each of the shards.
        {
            "1/4294967295",
            true,
            "parallel: shard 1 of 4294967295, 1 of 6 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "parallel: 1 commands in * s, * s of CPU, at most 4 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "4294967295/4294967295",
            true,
            "parallel: shard 4294967295 of 4294967295, 0 of 6 commands, at most 4 CPUs at once\n"
            "parallel: 0 commands in * s, * s of CPU, at most 4 CPUs at once: 0 passed, 0 failed, 0 skipped, 0 not started\n",
        },
    };
    for (uint64_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* with_costs[] = { "compiler", "parallel", "--jobs", "4", "--shard", (char*)cases[i].shard, "--costs", costs, list, 0 };
        char* without_costs[] = { "compiler", "parallel", "--jobs", "4", "--shard", (char*)cases[i].shard, list, 0 };
        const int status = ready ? parallel_test_command(test, cases[i].costs ? with_costs : without_costs, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, %s %s costs", cases[i].shard, cases[i].costs ? "with" : "without");
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), cases[i].expected);
        test->arena.length = 0;
    }

    // The options' errors print the usage; the costs' print the file, the line and the problem.
    static const char usage[] = "usage: parallel [--jobs N] [--timeout SECONDS] [--github] [--fail-fast] [--shard K/N [--costs FILE]] [--memory MIB] [LIST]\n";
    char* const option_cases[][7] = {
        { "compiler", "parallel", "--shard", "0/2", list, 0 },
        { "compiler", "parallel", "--shard", "3/2", list, 0 },
        { "compiler", "parallel", "--shard", "1/0", list, 0 },
        { "compiler", "parallel", "--shard", "2", list, 0 },
        { "compiler", "parallel", "--shard", "a/b", list, 0 },
        { "compiler", "parallel", "--shard", "/2", list, 0 },
        { "compiler", "parallel", "--shard", "1/2", "--shard", "2/2", 0 },
        { "compiler", "parallel", "--costs", costs, list, 0 },
        { "compiler", "parallel", "--shard", 0 },
    };
    for (uint64_t i = 0; i < sizeof(option_cases) / sizeof(option_cases[0]); i += 1)
    {
        const int status = ready ? parallel_test_command(test, option_cases[i], "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, invalid options %llu", (unsigned long long)i);
        parallel_test_check(test, name, status == 1, parallel_test_read(&test->arena, errors), usage);
        test->arena.length = 0;
    }
    typedef struct ParallelTestCosts ParallelTestCosts;
    struct ParallelTestCosts
    {
        const char* text;
        uint64_t length;
        const char* error;
    };
    // A case's text, its length (sizeof's, past any NUL in it) and its error.
#define BUSTER_PARALLEL_TEST_COST(literal, message) \
    {                                            \
        .text = literal,                         \
        .length = sizeof(literal) - 1,           \
        .error = message,                        \
    }
    static const ParallelTestCosts cost_cases[] = {
        BUSTER_PARALLEL_TEST_COST("30 a\nx b\n", "2: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("5a b\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("5\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("5 \n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("5. b\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("1.2345 b\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("-1 b\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("99999999999 b\n", "1: a cost that isn't SECONDS TITLE"),
        BUSTER_PARALLEL_TEST_COST("1 b\n\n2 b\n", "3: a title that an earlier cost has"),
        BUSTER_PARALLEL_TEST_COST("1 b\n2 \0b\n", "2: a NUL byte"),
    };
#undef BUSTER_PARALLEL_TEST_COST
    for (uint64_t i = 0; i < sizeof(cost_cases) / sizeof(cost_cases[0]); i += 1)
    {
        const bool written = ready && parallel_test_write(costs, (String8){ .pointer = (char*)cost_cases[i].text, .length = cost_cases[i].length });
        char* arguments[] = { "compiler", "parallel", "--shard", "1/2", "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char expected[1024];
        snprintf(expected, sizeof(expected), "parallel: %s:%s\n", costs, cost_cases[i].error);
        char name[128];
        snprintf(name, sizeof(name), "shards, invalid costs %llu", (unsigned long long)i);
        parallel_test_check(test, name, status == 1, parallel_test_read(&test->arena, errors), expected);
        test->arena.length = 0;
    }
    // Costs that name their runner's CPUs deal by each shard's schedule (test_deal_scheduled, #2031): three commands that
    // hold all of a 4-CPU runner for 10 s each, and one of 60 s on one CPU. By costs alone (60, 40, 40, 40), long goes
    // to shard 1, w1 and w2 to shard 2 and w3 to shard 1 again, where long starts after it, at 10 s. By schedule, long
    // keeps shard 1 to itself, ending at 60 s, and the three wide ones end at 30 s on shard 2.
    bool scheduled_ready = parallel_test_write(list, parallel_test_string("== w1 [8 CPUs]\necho w1\n== w2 [8 CPUs]\necho w2\n== w3 [8 CPUs]\necho w3\n== long\necho long\n"));
    static const ParallelTestShard scheduled_cases[] = {
        {
            "1/2",
            true,
            "parallel: shard 1 of 2, 1 of 4 commands, at most 4 CPUs at once\n"
            "== long: passed" BUSTER_PARALLEL_TEST_USAGE "long\n"
            "parallel: 1 commands in * s, * s of CPU, at most 4 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            true,
            "parallel: shard 2 of 2, 3 of 4 commands, at most 4 CPUs at once\n"
            "== w1 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w1\n"
            "== w2 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w2\n"
            "== w3 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w3\n"
            "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "1/2",
            false,
            "parallel: shard 1 of 2, 2 of 4 commands, at most 4 CPUs at once\n"
            "== w3 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w3\n"
            "== long: passed" BUSTER_PARALLEL_TEST_USAGE "long\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
    };
    for (uint64_t i = 0; i < sizeof(scheduled_cases) / sizeof(scheduled_cases[0]); i += 1)
    {
        // The same costs, with and without their runner's CPUs (blanks around the line are a line's own).
        const char* text = scheduled_cases[i].costs ? "# Seconds of the CPUs each held, on a runner of 4.\n  #: runner-cpus 4  \n40 w1 [8 CPUs]\n40 w2 [8 CPUs]\n40 w3 [8 CPUs]\n60 long\n"
                                                    : "40 w1 [8 CPUs]\n40 w2 [8 CPUs]\n40 w3 [8 CPUs]\n60 long\n";
        const bool written = scheduled_ready && parallel_test_write(costs, parallel_test_string(text));
        char* arguments[] = { "compiler", "parallel", "--jobs", "4", "--shard", (char*)scheduled_cases[i].shard, "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, %s %s the runner's CPUs", scheduled_cases[i].shard, scheduled_cases[i].costs ? "by schedule, with" : "by costs, without");
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), scheduled_cases[i].expected);
        test->arena.length = 0;
    }
    // Shard 1's once-only steps (`#: first-shard 50`) start it 50 s late: long goes to shard 2, where it would end at
    // 60 s against shard 1's 110 s; then w1 to shard 1 (60 s, against 70 s behind w1 on shard 2), w2 to shard 1 too
    // (70 s each way; shard 1's commands cost less so far) and w3 to shard 2 (70 s against 80 s).
    static const ParallelTestShard first_cases[] = {
        {
            "1/2",
            true,
            "parallel: shard 1 of 2, 2 of 4 commands, at most 4 CPUs at once\n"
            "== w1 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w1\n"
            "== w2 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w2\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            true,
            "parallel: shard 2 of 2, 2 of 4 commands, at most 4 CPUs at once\n"
            "== w3 [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "w3\n"
            "== long: passed" BUSTER_PARALLEL_TEST_USAGE "long\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
    };
    for (uint64_t i = 0; i < sizeof(first_cases) / sizeof(first_cases[0]); i += 1)
    {
        const bool written = scheduled_ready && parallel_test_write(costs, parallel_test_string("#: runner-cpus 4\n#: first-shard 50.0 \n40 w1 [8 CPUs]\n40 w2 [8 CPUs]\n40 w3 [8 CPUs]\n60 long\n"));
        char* arguments[] = { "compiler", "parallel", "--jobs", "4", "--shard", (char*)first_cases[i].shard, "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, %s by schedule, shard 1 later by its once-only steps", first_cases[i].shard);
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), first_cases[i].expected);
        test->arena.length = 0;
    }
    // The shard's order (test_deal_run_order, #2658): with costs that name their runner's CPUs, the widest command starts
    // first, then the costliest of one CPU, then the rest; equal ones keep the list's order. In the list's order, narrow
    // (60 s on one CPU) would hold three CPUs idle while wide (10 s on all four) waited behind it. Without the runner's
    // CPUs, the shard keeps the list's order.
    const bool order_ready = parallel_test_write(list, parallel_test_string("== narrow\necho narrow\n== wide [8 CPUs]\necho wide\n== short\necho short\n== other\necho other\n"));
    static const ParallelTestShard order_cases[] = {
        {
            "1/1",
            true,
            "parallel: shard 1 of 1, 4 of 4 commands, at most 4 CPUs at once\n"
            "== wide [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "wide\n"
            "== narrow: passed" BUSTER_PARALLEL_TEST_USAGE "narrow\n"
            "== short: passed" BUSTER_PARALLEL_TEST_USAGE "short\n"
            "== other: passed" BUSTER_PARALLEL_TEST_USAGE "other\n"
            "parallel: 4 commands in * s, * s of CPU, at most 4 CPUs at once: 4 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "1/1",
            false,
            "parallel: shard 1 of 1, 4 of 4 commands, at most 4 CPUs at once\n"
            "== narrow: passed" BUSTER_PARALLEL_TEST_USAGE "narrow\n"
            "== wide [8 CPUs]: passed" BUSTER_PARALLEL_TEST_USAGE "wide\n"
            "== short: passed" BUSTER_PARALLEL_TEST_USAGE "short\n"
            "== other: passed" BUSTER_PARALLEL_TEST_USAGE "other\n"
            "parallel: 4 commands in * s, * s of CPU, at most 4 CPUs at once: 4 passed, 0 failed, 0 skipped, 0 not started\n",
        },
    };
    for (uint64_t i = 0; i < sizeof(order_cases) / sizeof(order_cases[0]); i += 1)
    {
        const char* text = order_cases[i].costs ? "#: runner-cpus 4\n60 narrow\n40 wide [8 CPUs]\n10 short\n10 other\n" : "60 narrow\n40 wide [8 CPUs]\n10 short\n10 other\n";
        const bool written = order_ready && parallel_test_write(costs, parallel_test_string(text));
        char* arguments[] = { "compiler", "parallel", "--jobs", "4", "--shard", (char*)order_cases[i].shard, "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, the run order %s the runner's CPUs", order_cases[i].costs ? "with" : "without");
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), order_cases[i].expected);
        test->arena.length = 0;
    }
    // Peaks (#2031): with the runner's memory, a command waits for the running commands' peaks to leave room for its own
    // in 90% of it (test_deal_memory_fits), and the deal simulates the same. big (50 s) goes to shard 1; a (30 s, 600 MiB)
    // to shard 2. By time alone b (30 s, 600 MiB) joins a, both ending at 30 s; but of a runner of 1,000 MiB they may
    // hold 900 at once, so beside a it would wait to 60 s, and it goes beside big on shard 1 instead, ending at 50 s.
    const bool memory_ready = parallel_test_write(list, parallel_test_string("== big\necho big\n== a\necho a\n== b\necho b\n"));
    static const ParallelTestShard memory_cases[] = {
        {
            "1/2",
            true,
            "parallel: shard 1 of 2, 2 of 3 commands, at most 4 CPUs at once\n"
            "== big: passed" BUSTER_PARALLEL_TEST_USAGE "big\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            true,
            "parallel: shard 2 of 2, 1 of 3 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "parallel: 1 commands in * s, * s of CPU, at most 4 CPUs at once: 1 passed, 0 failed, 0 skipped, 0 not started\n",
        },
        {
            "2/2",
            false,
            "parallel: shard 2 of 2, 2 of 3 commands, at most 4 CPUs at once\n"
            "== a: passed" BUSTER_PARALLEL_TEST_USAGE "a\n"
            "== b: passed" BUSTER_PARALLEL_TEST_USAGE "b\n"
            "parallel: 2 commands in * s, * s of CPU, at most 4 CPUs at once: 2 passed, 0 failed, 0 skipped, 0 not started\n",
        },
    };
    for (uint64_t i = 0; i < sizeof(memory_cases) / sizeof(memory_cases[0]); i += 1)
    {
        // The same costs and peaks, with and without the runner's memory.
        const char* text = memory_cases[i].costs ? "#: runner-cpus 4\n#: runner-memory 1000\n#: peak 600 a\n#: peak 600 b\n50 big\n30 a\n30 b\n"
                                                 : "#: runner-cpus 4\n#: peak 600 a\n#: peak 600 b\n50 big\n30 a\n30 b\n";
        const bool written = memory_ready && parallel_test_write(costs, parallel_test_string(text));
        char* arguments[] = { "compiler", "parallel", "--jobs", "4", "--memory", "100000", "--shard", (char*)memory_cases[i].shard, "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "shards, %s by schedule, %s the runner's memory", memory_cases[i].shard, memory_cases[i].costs ? "with" : "without");
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), memory_cases[i].expected);
        test->arena.length = 0;
    }
    // The run itself (#2031): x and y hold 600 MiB each at their peaks. Of --memory 1000 the commands at once may hold
    // 900, so y starts once x has ended and finds x's marker gone; with --memory 100000 it starts beside x, finds the
    // marker half a second in, and says so. z, of 2,000 MiB, is past the budget: it runs alone, after y, and the summary
    // names it. y's half second is x's room to make its marker.
    char marker[600];
    parallel_test_path(test, marker, sizeof(marker), "x-running");
    char script[2048];
    snprintf(script, sizeof(script),
             "== x\ntouch '%s'\nsleep 1\nrm '%s'\n"
             "== y\nsleep 0.5\nif test -e '%s'; then echo beside x; else echo alone; fi\n"
             "== z\necho z\n",
             marker, marker, marker);
    const bool run_ready = parallel_test_write(list, parallel_test_string(script)) && parallel_test_write(costs, parallel_test_string("#: peak 600 x\n#: peak 600 y\n#: peak 2000 z\n10 x\n10 y\n10 z\n"));
    static const char* const memories[] = { "1000", "100000" };
    static const char* const run_expected[] = {
        "parallel: shard 1 of 1, 3 of 3 commands, at most 4 CPUs at once\n"
        "== x: passed" BUSTER_PARALLEL_TEST_USAGE
        "== y: passed" BUSTER_PARALLEL_TEST_USAGE "alone\n"
        "== z: passed" BUSTER_PARALLEL_TEST_USAGE "z\n"
        "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n"
        "parallel: z needs 2000 MiB at its peak, past the 900 MiB the commands at once may hold, so it ran alone\n",
        "parallel: shard 1 of 1, 3 of 3 commands, at most 4 CPUs at once\n"
        "== x: passed" BUSTER_PARALLEL_TEST_USAGE
        "== y: passed" BUSTER_PARALLEL_TEST_USAGE "beside x\n"
        "== z: passed" BUSTER_PARALLEL_TEST_USAGE "z\n"
        "parallel: 3 commands in * s, * s of CPU, at most 4 CPUs at once: 3 passed, 0 failed, 0 skipped, 0 not started\n",
    };
    for (uint64_t i = 0; i < sizeof(memories) / sizeof(memories[0]); i += 1)
    {
        char* arguments[] = { "compiler", "parallel", "--jobs", "4", "--memory", (char*)memories[i], "--shard", "1/1", "--costs", costs, list, 0 };
        const int status = run_ready ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char name[128];
        snprintf(name, sizeof(name), "memory: the run's peaks within --memory %s", memories[i]);
        parallel_test_check(test, name, status == 0, parallel_test_normalize(&test->arena, parallel_test_read(&test->arena, output)), run_expected[i]);
        test->arena.length = 0;
    }
    unlink(marker);
    // Rewritten: the invalid costs below are read against the wide commands' list.
    scheduled_ready = parallel_test_write(list, parallel_test_string("== w1 [8 CPUs]\necho w1\n== w2 [8 CPUs]\necho w2\n== w3 [8 CPUs]\necho w3\n== long\necho long\n"));
#define BUSTER_PARALLEL_TEST_COST(literal, message) \
    {                                            \
        .text = literal,                         \
        .length = sizeof(literal) - 1,           \
        .error = message,                        \
    }
    static const ParallelTestCosts runner_cases[] = {
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus 0\n", "1: a runner's CPUs that aren't a count from 1 to 1024"),
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus 1025\n", "1: a runner's CPUs that aren't a count from 1 to 1024"),
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus 99999999999999999999\n", "1: a runner's CPUs that aren't a count from 1 to 1024"),
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus 4x\n", "1: a runner's CPUs that aren't a count from 1 to 1024"),
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus \n", "1: a runner's CPUs that aren't a count from 1 to 1024"),
        BUSTER_PARALLEL_TEST_COST("#: runner-cpus 4\n\n#: runner-cpus 4\n", "3: a runner's CPUs that an earlier line gives"),
        BUSTER_PARALLEL_TEST_COST("#: first-shard \n", "1: a first shard's time that isn't SECONDS"),
        BUSTER_PARALLEL_TEST_COST("#: first-shard 1.5s\n", "1: a first shard's time that isn't SECONDS"),
        BUSTER_PARALLEL_TEST_COST("#: first-shard -1\n", "1: a first shard's time that isn't SECONDS"),
        BUSTER_PARALLEL_TEST_COST("#: first-shard 99999999999999999999\n", "1: a first shard's time that isn't SECONDS"),
        BUSTER_PARALLEL_TEST_COST("#: first-shard 1\n#: first-shard 1\n", "2: a first shard's time that an earlier line gives"),
        BUSTER_PARALLEL_TEST_COST("#: runner-memory 0\n", "1: a runner's memory that isn't MIB"),
        BUSTER_PARALLEL_TEST_COST("#: runner-memory 16 GiB\n", "1: a runner's memory that isn't MIB"),
        BUSTER_PARALLEL_TEST_COST("#: runner-memory 99999999999999999999\n", "1: a runner's memory that isn't MIB"),
        BUSTER_PARALLEL_TEST_COST("#: runner-memory 1000\n#: runner-memory 1000\n", "2: a runner's memory that an earlier line gives"),
        BUSTER_PARALLEL_TEST_COST("#: peak long\n", "1: a peak that isn't MIB TITLE"),
        BUSTER_PARALLEL_TEST_COST("#: peak 600\n", "1: a peak that isn't MIB TITLE"),
        BUSTER_PARALLEL_TEST_COST("#: peak 600long\n", "1: a peak that isn't MIB TITLE"),
        BUSTER_PARALLEL_TEST_COST("#: peak 600 long\n#: peak 700 long\n", "2: a title that an earlier peak has"),
    };
#undef BUSTER_PARALLEL_TEST_COST
    for (uint64_t i = 0; i < sizeof(runner_cases) / sizeof(runner_cases[0]); i += 1)
    {
        const bool written = scheduled_ready && parallel_test_write(costs, (String8){ .pointer = (char*)runner_cases[i].text, .length = runner_cases[i].length });
        char* arguments[] = { "compiler", "parallel", "--shard", "1/2", "--costs", costs, list, 0 };
        const int status = written ? parallel_test_command(test, arguments, "/dev/null", -1) : -1;
        char expected[1024];
        snprintf(expected, sizeof(expected), "parallel: %s:%s\n", costs, runner_cases[i].error);
        char name[128];
        snprintf(name, sizeof(name), "shards, invalid runner's CPUs %llu", (unsigned long long)i);
        parallel_test_check(test, name, status == 1, parallel_test_read(&test->arena, errors), expected);
        test->arena.length = 0;
    }
    char* unreadable[] = { "compiler", "parallel", "--shard", "1/2", "--costs", "/nonexistent/costs", list, 0 };
    const int status = ready ? parallel_test_command(test, unreadable, "/dev/null", -1) : -1;
    parallel_test_check(test, "shards, costs that can't be read", status == 1, parallel_test_read(&test->arena, errors), "parallel: can't read /nonexistent/costs\n");
    test->arena.length = 0;
    unlink(list);
    unlink(costs);
    unlink(output);
    unlink(errors);
}

// --jobs' default (lane_core_count) against /proc/cpuinfo's cores: the distinct physical and core ids of the CPUs this
// process may use (lane_test_cpuinfo), each of which it must list.
static void parallel_test_cores(ParallelTest* test)
{
    uint64_t mask[BUSTER_LANE_CPU_MASK_WORDS] = { 0 };
    uint64_t* ids = BUSTER_ARENA_PUSH_ARRAY(&test->arena, uint64_t, BUSTER_LANE_CPU_MASK_WORDS * 64);
    const bool known = ids != 0 && syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) > 0;
    const uint32_t processors = known ? lane_test_cpuinfo(ids) : 0;
    uint32_t unlisted = 0;
    const uint32_t pairs = known ? lane_test_cpuinfo_cores(ids, mask, &unlisted) : 0;
    uint64_t allowed_count = 0;
    for (uint64_t i = 0; i < BUSTER_LANE_CPU_MASK_WORDS; i += 1)
    {
        allowed_count += (uint64_t)__builtin_popcountll(mask[i]);
    }
    const uint64_t cores = lane_core_count();
    char report[256];
    const int length = snprintf(report, sizeof(report), "%llu cores, /proc/cpuinfo's %u of %llu CPUs (%u processors with ids, %u unlisted)\n",
                                (unsigned long long)cores, pairs, (unsigned long long)allowed_count, processors, unlisted);
    parallel_test_check(test, "the cores", known && unlisted == 0 && cores == pairs && cores <= allowed_count, (String8){ .pointer = report, .length = (uint64_t)length },
                        0);
    test->arena.length = 0;
}

static int run_parallel_tests(int argc, char** argv)
{
    BUSTER_UNUSED(argv);
    int result = 1;
    if (argc != 0)
    {
        fprintf(stderr, "usage: test-parallel\n");
    }
    else
    {
        ParallelTest test = { .arena = arena_reserve(BUSTER_PARALLEL_ARENA_CAPACITY) };
        const char* temporary = oracle_temporary_directory();
        snprintf(test.directory, sizeof(test.directory), "%s/buster-test-parallel-XXXXXX", temporary);
        printf("test-parallel:\n");
        if (mkdtemp(test.directory) == 0)
        {
            printf("  can't make %s\n", test.directory);
            test.failures += 1;
        }
        else
        {
            parallel_test_lists(&test);
            parallel_test_order(&test);
            parallel_test_skips(&test);
            parallel_test_at_once(&test);
            parallel_test_cpus(&test);
            parallel_test_memory(&test);
            parallel_test_overcommitted(&test);
            parallel_test_output(&test);
            parallel_test_processes(&test);
            parallel_test_fail_fast(&test);
            parallel_test_slow_reader(&test);
            parallel_test_signals(&test);
            parallel_test_command_line(&test);
            parallel_test_shards(&test);
            parallel_test_cores(&test);
            if (test.failures == 0)
            {
                static const char* const names[] = {
                    "slow",
                    "large",
                    "barrier1",
                    "barrier2",
                    "barrier3",
                    "log",
                    "stuck",
                    "left",
                };
                for (uint64_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
                {
                    char path[600];
                    parallel_test_path(&test, path, sizeof(path), names[i]);
                    unlink(path);
                }
                rmdir(test.directory);
            }
            else
            {
                printf("  the files are in %s\n", test.directory);
            }
        }
        printf("test-parallel: %llu checks, %llu failed\n", (unsigned long long)test.cases, (unsigned long long)test.failures);
        result = test.failures == 0 ? 0 : 1;
        arena_release(&test.arena);
    }
    return result;
}
