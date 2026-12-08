// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The c-testsuite harness (#145), for the test-c-testsuite command:
//
//   build/compiler test-c-testsuite [--subset FILE] [--jobs N] [--timeout SECONDS] [--compiler PATH] [--clang PATH]
//                                   [--id-order N] [--tier1 [--tier1-sweeps]] [--cross-check] [--code-size] [--check-code-size] [--keep] DIR
//   build/compiler test-c-testsuite --self-test
//
// DIR is a checkout of c-testsuite (https://github.com/c-testsuite/c-testsuite) or its tests/single-exec directory. Each
// NAME.c there is a program that must exit with status 0 having written NAME.c.expected's bytes to its standard output
// and errors. The harness compiles and links each with this executable (or --compiler's), `compiler --verify NAME.c -o
// NAME` (the direct path, its vector paths, every function's records checked by x86_validate), and again with --scalar
// (the scalar twins) and its identifiers' ids in another order (#153's --id-order, the Nth test's from --id-order N on,
// 153 by default): the two executables must be the same bytes, or the two failures the same diagnostics. Then it runs
// the program in a directory of its own (some tests write files), with standard input from /dev/null and a timeout.
//
// A test passes when its status and output are the expected ones. One that the compiler refuses with a diagnostic that
// names a feature it doesn't support yet ("unsupported: ...") is unsupported, with that feature, when both paths exit as
// the compiler does for a unit with errors (status 1). Anything else fails: another compile error, a crash or a timeout
// of the compiler (even after it named a feature) or of the program, a wrong status or output, the two paths
// disagreeing. With --cross-check (which needs readelf and clang), each test is also compiled with -c, its object
// listed by readelf, linked by clang with -lm and run, and that program must give the expected output too, whatever the
// direct path did: wrong code in a test the direct path can't link still fails. -c may refuse a test as unsupported,
// exiting as a refusal does, only where the direct path refused it too. Then the object must define the functions and
// objects that clang -O0 -c's (--clang's) defines, no more and no fewer (#129's selection, c_lowering_symbols.c).
//
// --tier1 compiles every test with the driver's --tier1 (c_check_tier1.c: each function Tier 1's pipeline takes by
// Tier 1, the others by Tier 0, both tiers' frames with unwind tables, #177), whose vector and scalar
// paths assign registers by different algorithms (#140's interval coloring and its linear-scan twin), so that their
// executables differ: the scalar path's is compiled a third time, with the ids in source order, and must be the same bytes
// as with them in another order, and both paths' programs must run as expected. The report adds how many of the tests'
// functions Tier 1 compiled (the vector path's --tier1-report).
//
// --tier1-sweeps (#4410) requires --tier1 and adds --tier1-sweeps=back to its compiles, which are then without --verify,
// since the sweeps leave a function that asks for its code's certificate to the CFG consumer. The report adds how many
// functions the sweeps took and how many they failed on (the vector path's `tier1-sweeps` line); a failure, which the
// compile survives by the CFG consumer's code, fails the suite, as does a run where they took none.
//
// --code-size requires --tier1 and implies --cross-check. After a successful cross-check, the test is compiled to an
// object once more with --tier1-no-inline and the explicit per-body size report, kept apart from readelf's and the
// linker's logs (#2646): each function is measured against clang -O0's same function, as measure-tier1-programs measures
// SQLite and Lua, which the cross-check's object, inlined, can't give. That object must link and run as the cross-check's
// does, and its report is read against it and clang -O0's object. The report compares the corpus's sum of all emitted
// Tier 1 function bytes with the matching clang -O0 functions' sum. An unpaired Tier 1 body stays in our sum and adds no reference bytes;
// its bytes are reported as a subset of our total. Fallback bodies are separate. Missing or invalid evidence and an empty
// comparison fail in both modes; --check-code-size also requires the Tier 1 sum not to exceed the reference sum.
//
// --self-test checks the harness itself, on tests of its own and a stand-in compiler (c_testsuite_self_test).
//
// --subset FILE lists the tests that must pass (#145's declared subset, tests/c-testsuite/subset.txt): a NAME a line,
// with blank lines and comments from `#`. The exit status is 1 if a test fails, if a test of the subset doesn't pass or
// isn't in DIR, or if the harness can't run, and 0 otherwise.
//
// The tests run --jobs at a time (by default one per core of the CPUs this process may use), in worker processes that
// write their outcomes into a shared mapping; the report lists every test in name order, then the counts. This is test
// tooling outside the compile path, with no vector path.
//
// main.c includes this file after lane.c, whose lane_core_count it takes. Layout: the outcomes (CTestsuite,
// CTestsuiteResult), the processes (c_testsuite_run, c_testsuite_read, c_testsuite_same), a test (c_testsuite_feature,
// c_testsuite_compiled, c_testsuite_cross_check, c_testsuite_one), the tests' list (c_testsuite_find, c_testsuite_subset),
// cleanup (c_testsuite_remove), the run (c_testsuite_execute, c_testsuite_report), the self-test (c_testsuite_self_test)
// and the command (run_c_testsuite_tests).

#include "buster/compiler/test_paths.h"
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

// OS-dependent includes
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// The most tests a directory may have, and the longest name.
#define BUSTER_C_TESTSUITE_MAX_TESTS 4096
#define BUSTER_C_TESTSUITE_NAME_BYTES 64
#endif
// The most bytes of a file the harness compares or reads a diagnostic from.
#define BUSTER_C_TESTSUITE_FILE_BYTES (UINT64_C(64) << 20)
// A compile's time limit (CTestsuite.compile_timeout, which the self-test shortens); a program's is --timeout.
#define BUSTER_C_TESTSUITE_COMPILE_SECONDS 120
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// The compiler's exit status for a unit with errors, a refusal among them.
#define BUSTER_C_TESTSUITE_REFUSED_STATUS 1

typedef enum CTestsuiteOutcome
{
    C_TESTSUITE_NOT_RUN,
    C_TESTSUITE_PASSED,
    C_TESTSUITE_UNSUPPORTED,
    C_TESTSUITE_FAILED,
} CTestsuiteOutcome;

// A test's outcome, in the mapping the workers share: and for one that didn't pass, why (the feature, or the failure).
typedef struct CTestsuiteResult CTestsuiteResult;
struct CTestsuiteResult
{
    uint8_t outcome;
    bool subset;
    // With --tier1, the vector path's functions and those Tier 1 compiled (its --tier1-report).
    uint32_t tier1_functions;
    uint32_t tier1_compiled;
    // With --tier1-sweeps, the functions the sweeps took and those they failed on (its `tier1-sweeps` line).
    uint32_t sweeps_taken;
    uint32_t sweeps_failed;
    Tier1CodeSize code_size;
    char detail[256];
};

typedef struct CTestsuite CTestsuite;
struct CTestsuite
{
    // The tests' directory, the work directory and this executable.
    char tests[PATH_MAX];
    char work[PATH_MAX];
    char compiler[PATH_MAX];
    // --cross-check's oracle of the definitions -c emits.
    char clang[PATH_MAX];
    char (*names)[BUSTER_C_TESTSUITE_NAME_BYTES];
    uint32_t count;
    // A program's time limit and a compile's, in seconds.
    uint32_t timeout;
    uint32_t compile_timeout;
    bool cross_check;
    bool tier1;
    bool sweeps;
    bool code_size;
    bool check_code_size;
    // The scalar path's compiles' --id-order, test i's this plus i.
    uint64_t id_order;
    CTestsuiteResult* results;
};
#endif
// ---------------------------------------------------------------------------------------------------------------------
// The processes

// The self-test's switch: wait for every process as the harness does where it has no pidfd.
static bool c_testsuite_without_pidfd;

// Nanoseconds on the monotonic clock.
static uint64_t c_testsuite_now(void)
{
    struct timespec now = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec;
}

// Runs `arguments` (arguments[0] a path, or a name PATH has) in `directory`, its standard input from /dev/null and its
// standard output and errors into the file `output`, in a process group of its own that is killed after `seconds`: its
// wait status, or -1 if it couldn't start or be waited for, with *timed_out set when it was killed for its time.
static int c_testsuite_run(char* const* arguments, const char* directory, const char* output, uint32_t seconds, bool* timed_out)
{
    *timed_out = false;
    int status = -1;
    const pid_t child = fork();
    if (child == 0)
    {
        setpgid(0, 0);
        const int input = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const int capture = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        const bool ready = input >= 0 && capture >= 0 && chdir(directory) == 0 && dup2(input, 0) == 0 && dup2(capture, 1) == 1 && dup2(capture, 2) == 2;
        if (ready)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    else if (child > 0)
    {
        // A pidfd becomes readable when the child ends, so that poll is the timeout. Without one (a kernel before 5.3, a
        // seccomp filter, no descriptor to spare) or a poll that fails, waitpid without blocking, every millisecond up to
        // the deadline.
        const int descriptor = c_testsuite_without_pidfd ? -1 : (int)syscall(SYS_pidfd_open, child, 0);
        bool polled = false;
        pid_t waited = 0;
        if (descriptor >= 0)
        {
            struct pollfd poller = { .fd = descriptor, .events = POLLIN };
            int ready = -1;
            do
            {
                ready = poll(&poller, 1, (int)(seconds > INT32_MAX / 1000 ? INT32_MAX : seconds * 1000));
            }
            while (ready < 0 && errno == EINTR);
            polled = ready >= 0;
            *timed_out = ready == 0;
            close(descriptor);
        }
        const uint64_t deadline = c_testsuite_now() + (uint64_t)seconds * 1000000000;
        while (!polled && waited == 0 && !*timed_out)
        {
            waited = waitpid(child, &status, WNOHANG);
            waited = waited < 0 && errno == EINTR ? 0 : waited;
            *timed_out = waited == 0 && c_testsuite_now() >= deadline;
            if (waited == 0 && !*timed_out)
            {
                const struct timespec pause = { .tv_nsec = 1000000 };
                nanosleep(&pause, 0);
            }
        }
        if (*timed_out)
        {
            kill(-child, SIGKILL);
            kill(child, SIGKILL);
        }
        while (waited == 0)
        {
            waited = waitpid(child, &status, 0);
            waited = waited < 0 && errno == EINTR ? 0 : waited;
        }
        // Whatever the child left running in its group goes with it.
        kill(-child, SIGKILL);
        status = waited == child ? status : -1;
    }
    return status;
}

// The file at `path` (at most BUSTER_C_TESTSUITE_FILE_BYTES of it, NUL-terminated) in memory that the caller frees, or
// null if it can't be read.
static char* c_testsuite_read(const char* path, uint64_t* length)
{
    *length = 0;
    char* bytes = 0;
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    struct stat stats;
    if (descriptor >= 0 && fstat(descriptor, &stats) == 0 && S_ISREG(stats.st_mode) && (uint64_t)stats.st_size <= BUSTER_C_TESTSUITE_FILE_BYTES)
    {
        bytes = malloc((uint64_t)stats.st_size + 1);
        uint64_t read_bytes = 0;
        bool reading = bytes != 0;
        while (reading && read_bytes < (uint64_t)stats.st_size)
        {
            const ssize_t got = read(descriptor, bytes + read_bytes, (uint64_t)stats.st_size - read_bytes);
            reading = got > 0 || (got < 0 && errno == EINTR);
            read_bytes += got > 0 ? (uint64_t)got : 0;
        }
        if (bytes != 0 && read_bytes == (uint64_t)stats.st_size)
        {
            bytes[read_bytes] = 0;
            *length = read_bytes;
        }
        else
        {
            free(bytes);
            bytes = 0;
        }
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    return bytes;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Whether the files at `a` and `b` can both be read and have the same bytes.
static bool c_testsuite_same(const char* a, const char* b)
{
    uint64_t a_length = 0;
    uint64_t b_length = 0;
    char* a_bytes = c_testsuite_read(a, &a_length);
    char* b_bytes = c_testsuite_read(b, &b_length);
    const bool same = a_bytes != 0 && b_bytes != 0 && a_length == b_length && memcmp(a_bytes, b_bytes, a_length) == 0;
    free(a_bytes);
    free(b_bytes);
    return same;
}

// ---------------------------------------------------------------------------------------------------------------------
// A test

// The feature an "unsupported: " diagnostic names in `log`, copied into `detail` up to its line's end: whether there
// is one.
static bool c_testsuite_feature(const char* log, char* detail, uint64_t capacity)
{
    static const char marker[] = "unsupported: ";
    const char* found = log != 0 ? strstr(log, marker) : 0;
    if (found != 0)
    {
        const char* feature = found + sizeof(marker) - 1;
        const char* end = strchr(feature, '\n');
        const int length = (int)(end != 0 ? end - feature : (int64_t)strlen(feature));
        snprintf(detail, capacity, "%.*s", length, feature);
    }
    return found != 0;
}

// Whether a compile's wait status is a refusal's: the compiler exited as it does for a unit with errors, not killed by a
// signal or for its time, whatever its log says.
static bool c_testsuite_refused(int status, bool timed_out)
{
    return !timed_out && status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == BUSTER_C_TESTSUITE_REFUSED_STATUS;
}

// What a compile's wait status and log say, for a failure: whether it compiled, and if not why, in `detail`.
static bool c_testsuite_compiled(int status, bool timed_out, const char* log_path, const char* what, char* detail, uint64_t capacity)
{
    const bool compiled = status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!compiled)
    {
        uint64_t length = 0;
        char* log = c_testsuite_read(log_path, &length);
        const char* error = log != 0 ? strstr(log, "error") : 0;
        const char* end = error != 0 ? strchr(error, '\n') : 0;
        if (timed_out)
        {
            snprintf(detail, capacity, "%s: timed out", what);
        }
        else if (status >= 0 && WIFSIGNALED(status))
        {
            snprintf(detail, capacity, "%s: killed by signal %d", what, WTERMSIG(status));
        }
        else if (error != 0)
        {
            snprintf(detail, capacity, "%s: %.*s", what, (int)(end != 0 ? end - error : (int64_t)strlen(error)), error);
        }
        else
        {
            snprintf(detail, capacity, "%s: failed without a diagnostic (status %d)", what, status);
        }
        free(log);
    }
    return compiled;
}

// Whether the program at `program` exits with status 0 having written `expected`'s bytes, run in `directory` with its
// output into `output`; if not, why, in `detail`.
// A compile's arguments into `arguments`, which has room for BUSTER_C_TESTSUITE_ARGUMENTS: the compiler, --verify (or,
// with --tier1-sweeps, the sweeps' option in its place), with --tier1 Tier 1's options, then `rest`'s `rest_count`, then a null pointer.
#define BUSTER_C_TESTSUITE_ARGUMENTS 16
static void c_testsuite_compile_arguments(char** arguments, const CTestsuite* suite, char* const* rest, uint32_t rest_count)
{
    uint32_t count = 0;
    arguments[count++] = (char*)suite->compiler;
    arguments[count++] = suite->sweeps ? "--tier1-sweeps=back" : "--verify";
    if (suite->tier1)
    {
        arguments[count++] = "--tier1";
        arguments[count++] = "--tier1-report";
    }
    for (uint32_t i = 0; i < rest_count; i += 1)
    {
        arguments[count++] = rest[i];
    }
    arguments[count] = 0;
}

// The functions of the vector path's --tier1-report in compile log `log_path`, and those Tier 1 compiled, into *functions
// and *compiled: zeros without a report.
static void c_testsuite_tier1_counts(const char* log_path, uint32_t* functions, uint32_t* compiled)
{
    uint64_t length = 0;
    char* log = c_testsuite_read(log_path, &length);
    const char* line = log != 0 ? strstr(log, "tier1\tfunctions=") : 0;
    const char* taken = line != 0 ? strstr(line, "\ttier1=") : 0;
    *functions = line != 0 ? (uint32_t)strtoul(line + strlen("tier1\tfunctions="), 0, 10) : 0;
    *compiled = taken != 0 ? (uint32_t)strtoul(taken + strlen("\ttier1="), 0, 10) : 0;
    free(log);
}

// The functions the sweeps took and those they failed on, of the `tier1-sweeps` line in compile log `log_path`: zeros
// without one.
static void c_testsuite_sweeps_counts(const char* log_path, uint32_t* taken, uint32_t* failed)
{
    uint64_t length = 0;
    char* log = c_testsuite_read(log_path, &length);
    const char* line = log != 0 ? strstr(log, "tier1-sweeps\tfunctions=") : 0;
    const char* took = line != 0 ? strstr(line, "\ttaken=") : 0;
    const char* fell = line != 0 ? strstr(line, "\tfailed=") : 0;
    *taken = took != 0 ? (uint32_t)strtoul(took + strlen("\ttaken="), 0, 10) : 0;
    *failed = fell != 0 ? (uint32_t)strtoul(fell + strlen("\tfailed="), 0, 10) : 0;
    free(log);
}

static bool c_testsuite_ran(const CTestsuite* suite, const char* program, const char* directory, const char* output, const char* expected,
                            const char* what, char* detail, uint64_t capacity)
{
    char* const arguments[] = { (char*)program, 0 };
    bool timed_out = false;
    const int status = c_testsuite_run(arguments, directory, output, suite->timeout, &timed_out);
    bool passed = false;
    if (timed_out)
    {
        snprintf(detail, capacity, "%s: timed out after %u s", what, suite->timeout);
    }
    else if (status < 0)
    {
        snprintf(detail, capacity, "%s: couldn't run", what);
    }
    else if (WIFSIGNALED(status))
    {
        snprintf(detail, capacity, "%s: killed by signal %d", what, WTERMSIG(status));
    }
    else if (WEXITSTATUS(status) != 0)
    {
        snprintf(detail, capacity, "%s: exited with status %d", what, WEXITSTATUS(status));
    }
    else if (!c_testsuite_same(output, expected))
    {
        snprintf(detail, capacity, "%s: its output isn't the expected one", what);
    }
    else
    {
        passed = true;
    }
    return passed;
}

// Whether the object at `object` defines the functions and objects that clang -O0 -c's object of `source` does (but for
// the local functions --tier1's inlining left without code, which `code_report`, the -c compile's log, counts); if not,
// why, in `detail`: the first difference.
static bool c_testsuite_symbols(const CTestsuite* suite, const char* source, const char* directory, const char* object, const char* code_report, char* detail,
                               uint64_t capacity)
{
    char oracle[PATH_MAX];
    char log[PATH_MAX];
    snprintf(oracle, sizeof(oracle), "%s/object-clang.o", directory);
    snprintf(log, sizeof(log), "%s/object-clang.txt", directory);
    char* const compile[] = { (char*)suite->clang, "-O0", "-c", "-w", (char*)source, "-o", oracle, 0 };
    // Through the oracle cache (oracle_cache.c, #542): traced, its entry has the paths clang looked at, whatever this
    // compiler writes beside them in the test's directory. Its output and errors go to the log, as c_testsuite_run
    // writes them.
    const char* files[] = { oracle };
    OracleRun run = {
        .purpose = "c-testsuite: clang -O0 -c",
        .arguments = compile,
        .directory = directory,
        .files = files,
        .file_count = 1,
        .dependencies = true,
        .timeout = suite->compile_timeout,
    };
    const bool ran = oracle_run(&run);
    FILE* written = fopen(log, "w");
    const bool logged = written != 0 && fwrite(run.output != 0 ? run.output : "", 1, run.output_length, written) == run.output_length &&
                        fwrite(run.errors != 0 ? run.errors : "", 1, run.errors_length, written) == run.errors_length;
    const bool closed = written == 0 || fclose(written) == 0;
    const int status = ran && logged && closed ? run.status : -1;
    const bool timed_out = run.killed;
    oracle_run_release(&run);
    bool valid = c_testsuite_compiled(status, timed_out, log, "cross-check: clang -O0 -c", detail, capacity);
    Arena arena = valid ? arena_reserve(UINT64_C(1) << 32) : (Arena){ 0 };
    LoweringSymbols ours = { 0 };
    LoweringSymbols theirs = { 0 };
    if (valid)
    {
        // Without the source's names every name compares whole: no program of the subset makes a local name twice.
        valid = arena.base != 0 && lowering_symbols_read_file(&ours, object, NULL, &arena) && lowering_symbols_read_file(&theirs, oracle, NULL, &arena);
        if (!valid)
        {
            snprintf(detail, capacity, "cross-check: an object for the symbols' comparison can't be read (error %u)",
                     ours.import.error != IMPORT_ERROR_NONE ? ours.import.error : theirs.import.error);
        }
    }
    if (valid)
    {
        // With --tier1, the functions the inlining left without code (#2541 step 2: the -c compile's report's `dead`)
        // may be clang's alone: every difference then a local function clang's object has, and no more than those.
        uint64_t report_length = 0;
        char* compile_report = suite->tier1 ? c_testsuite_read(code_report, &report_length) : 0;
        const char* line = compile_report != 0 ? strstr(compile_report, "tier1\tfunctions=") : 0;
        const char* field = line != 0 ? strstr(line, "\tdead=") : 0;
        const uint32_t dead = field != 0 ? (uint32_t)strtoul(field + strlen("\tdead="), 0, 10) : 0;
        free(compile_report);
        char report[192];
        LoweringDifference listed[64];
        const uint32_t differences = lowering_symbols_compare(&ours, "-c", &theirs, "clang -O0 -c", listed, BUSTER_ARRAY_LENGTH(listed), report, sizeof(report));
        uint32_t dropped = 0;
        for (uint32_t k = 0; k < differences && k < BUSTER_ARRAY_LENGTH(listed); k += 1)
        {
            dropped += !listed[k].first && listed[k].symbol->type == BUSTER_LINK_SYMBOL_FUNCTION && listed[k].symbol->binding == BUSTER_LINK_SYMBOL_LOCAL;
        }
        char* line_end = strchr(report, '\n');
        if (line_end != 0)
        {
            *line_end = 0;
        }
        valid = differences == 0 || (dropped == differences && dropped <= dead);
        if (!valid)
        {
            snprintf(detail, capacity, "cross-check: the object's symbols aren't clang -O0 -c's: %s, %u in all", report, differences);
        }
    }
    arena_release(&arena);
    return valid;
}

// --code-size's evidence (#2646): `source` compiled again with -c and --tier1-no-inline, its per-body size report beside
// it, as measure-tier1-programs compiles SQLite's and Lua's. The bound compares each function with clang -O0's same
// function, which an expansion of another function's body makes no counterpart of (#2541 step 2): the cross-check's
// object, whose callers hold their callees' bodies and whose dead callees have no code, would compare other code. This
// object must link and run as that one does, and its report is read against the clang -O0 object c_testsuite_symbols
// made in `directory`. Whether it did, with the sizes in `code_size`; if not, why, in `detail`.
static bool c_testsuite_sizes(const CTestsuite* suite, const char* source, const char* directory, const char* expected, Tier1CodeSize* code_size, char* detail, uint64_t capacity)
{
    char object[PATH_MAX];
    char oracle[PATH_MAX];
    char program[PATH_MAX];
    char log[PATH_MAX];
    char report[PATH_MAX];
    char output[PATH_MAX];
    snprintf(object, sizeof(object), "%s/object-sizes.o", directory);
    snprintf(oracle, sizeof(oracle), "%s/object-clang.o", directory);
    snprintf(program, sizeof(program), "%s/program-sizes", directory);
    snprintf(log, sizeof(log), "%s/object-sizes-link.txt", directory);
    snprintf(report, sizeof(report), "%s/object-sizes.txt", directory);
    snprintf(output, sizeof(output), "%s/output-sizes.txt", directory);
    char* compile[BUSTER_C_TESTSUITE_ARGUMENTS];
    char* const compile_rest[] = { "-c", (char*)source, "-o", object, "--tier1-function-sizes", "--tier1-no-inline" };
    c_testsuite_compile_arguments(compile, suite, compile_rest, BUSTER_ARRAY_LENGTH(compile_rest));
    char* const link[] = { (char*)suite->clang, object, "-lm", "-o", program, 0 };
    bool timed_out = false;
    int status = c_testsuite_run(compile, directory, report, suite->compile_timeout, &timed_out);
    bool valid = c_testsuite_compiled(status, timed_out, report, "code-size: -c --tier1-no-inline", detail, capacity);
    if (valid)
    {
        status = c_testsuite_run(link, directory, log, suite->compile_timeout, &timed_out);
        valid = c_testsuite_compiled(status, timed_out, log, "code-size: clang", detail, capacity);
    }
    valid = valid && c_testsuite_ran(suite, program, directory, output, expected, "code-size: clang's program", detail, capacity);
    Arena arena = valid ? arena_reserve(UINT64_C(1) << 32) : (Arena){ 0 };
    if (valid)
    {
        char size_detail[192] = { 0 };
        valid = arena.base != 0 && tier1_code_size_read(code_size, object, oracle, report, &arena, size_detail, sizeof(size_detail));
        if (!valid)
        {
            snprintf(detail, capacity, "code-size: %s", size_detail);
        }
    }
    arena_release(&arena);
    return valid;
}

// --cross-check's half of a test: its object from -c, listed by readelf, linked by clang and run, and its symbols compared
// with clang -O0 -c's. Whether it gave the expected output and the same symbols; if not, why, in `detail`. -c may refuse
// a test as unsupported only where the direct path did too: when that compiled it (`required`), -c must compile it as
// well.
static bool c_testsuite_cross_check(const CTestsuite* suite, const char* source, const char* directory, const char* expected, bool required,
                                    Tier1CodeSize* code_size, char* detail, uint64_t capacity)
{
    char object[PATH_MAX];
    char program[PATH_MAX];
    char log[PATH_MAX];
    char compile_log[PATH_MAX];
    char output[PATH_MAX];
    snprintf(object, sizeof(object), "%s/object.o", directory);
    snprintf(program, sizeof(program), "%s/program-clang", directory);
    snprintf(log, sizeof(log), "%s/object.txt", directory);
    snprintf(compile_log, sizeof(compile_log), "%s/object-compile.txt", directory);
    snprintf(output, sizeof(output), "%s/output-clang.txt", directory);
    char* compile[BUSTER_C_TESTSUITE_ARGUMENTS];
    char* const compile_rest[] = { "-c", (char*)source, "-o", object };
    c_testsuite_compile_arguments(compile, suite, compile_rest, BUSTER_ARRAY_LENGTH(compile_rest));
    char* const readelf[] = { "readelf", "-a", "-W", object, 0 };
    char* const link[] = { (char*)suite->clang, object, "-lm", "-o", program, 0 };
    bool timed_out = false;
    int status = c_testsuite_run(compile, directory, compile_log, suite->compile_timeout, &timed_out);
    // A test the compiler refuses has no object to check. A refusal is one only when -c exits as the compiler does
    // for a unit with errors: after a signal or a timeout, its log's feature is no excuse.
    bool valid = c_testsuite_compiled(status, timed_out, compile_log, "-c", detail, capacity);
    uint64_t length = 0;
    char* text = !valid && c_testsuite_refused(status, timed_out) ? c_testsuite_read(compile_log, &length) : 0;
    char feature[sizeof(((CTestsuiteResult*)0)->detail)];
    const bool unsupported = text != 0 && c_testsuite_feature(text, feature, sizeof(feature));
    free(text);
    if (unsupported && required)
    {
        snprintf(detail, capacity, "cross-check: -c refuses what the direct path compiles: %s", feature);
    }
    if (valid)
    {
        status = c_testsuite_run(readelf, directory, log, suite->compile_timeout, &timed_out);
        text = c_testsuite_read(log, &length);
        valid = status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && text != 0 && strstr(text, "Warning") == 0 && strstr(text, "Error") == 0;
        free(text);
        if (!valid)
        {
            snprintf(detail, capacity, "cross-check: readelf found the object malformed");
        }
    }
    if (valid)
    {
        status = c_testsuite_run(link, directory, log, suite->compile_timeout, &timed_out);
        valid = c_testsuite_compiled(status, timed_out, log, "cross-check: clang", detail, capacity);
    }
    if (valid)
    {
        valid = c_testsuite_ran(suite, program, directory, output, expected, "cross-check: clang's program", detail, capacity);
    }
    if (valid)
    {
        valid = c_testsuite_symbols(suite, source, directory, object, compile_log, detail, capacity);
    }
    if (valid && suite->code_size)
    {
        valid = c_testsuite_sizes(suite, source, directory, expected, code_size, detail, capacity);
    }
    return valid || (unsupported && !required);
}

// Test `index`: compiled by both paths, run, and with --cross-check linked by clang too, into its result.
static void c_testsuite_one(const CTestsuite* suite, uint32_t index)
{
    CTestsuiteResult* result = &suite->results[index];
    const char* name = suite->names[index];
    char source[PATH_MAX];
    char expected[PATH_MAX];
    char directory[PATH_MAX];
    char program[PATH_MAX];
    char scalar[PATH_MAX];
    char plain[PATH_MAX];
    char log[PATH_MAX];
    char scalar_log[PATH_MAX];
    char plain_log[PATH_MAX];
    char output[PATH_MAX];
    snprintf(source, sizeof(source), "%s/%s.c", suite->tests, name);
    snprintf(expected, sizeof(expected), "%s/%s.c.expected", suite->tests, name);
    snprintf(directory, sizeof(directory), "%s/%s", suite->work, name);
    snprintf(program, sizeof(program), "%s/program", directory);
    snprintf(scalar, sizeof(scalar), "%s/program-scalar", directory);
    snprintf(log, sizeof(log), "%s/compile.txt", directory);
    snprintf(scalar_log, sizeof(scalar_log), "%s/compile-scalar.txt", directory);
    snprintf(plain, sizeof(plain), "%s/program-scalar-plain", directory);
    snprintf(plain_log, sizeof(plain_log), "%s/compile-scalar-plain.txt", directory);
    snprintf(output, sizeof(output), "%s/output.txt", directory);
    char order[48];
    snprintf(order, sizeof(order), "--id-order=%llu", (unsigned long long)(suite->id_order + index));
    char* vector_arguments[BUSTER_C_TESTSUITE_ARGUMENTS];
    char* scalar_arguments[BUSTER_C_TESTSUITE_ARGUMENTS];
    char* plain_arguments[BUSTER_C_TESTSUITE_ARGUMENTS];
    char* const vector_rest[] = { source, "-o", program, "-lm" };
    char* const scalar_rest[] = { "--scalar", order, source, "-o", scalar, "-lm" };
    char* const plain_rest[] = { "--scalar", source, "-o", plain, "-lm" };
    c_testsuite_compile_arguments(vector_arguments, suite, vector_rest, BUSTER_ARRAY_LENGTH(vector_rest));
    c_testsuite_compile_arguments(scalar_arguments, suite, scalar_rest, BUSTER_ARRAY_LENGTH(scalar_rest));
    c_testsuite_compile_arguments(plain_arguments, suite, plain_rest, BUSTER_ARRAY_LENGTH(plain_rest));
    result->outcome = C_TESTSUITE_FAILED;
    bool valid = mkdir(directory, 0755) == 0;
    if (!valid)
    {
        snprintf(result->detail, sizeof(result->detail), "can't make its directory: %s", strerror(errno));
    }
    bool timed_out = false;
    bool scalar_timed_out = false;
    const int status = valid ? c_testsuite_run(vector_arguments, directory, log, suite->compile_timeout, &timed_out) : -1;
    const int scalar_status = valid ? c_testsuite_run(scalar_arguments, directory, scalar_log, suite->compile_timeout, &scalar_timed_out) : -1;
    const bool compiled = valid && c_testsuite_compiled(status, timed_out, log, "the compiler", result->detail, sizeof(result->detail));
    char scalar_detail[sizeof(result->detail)];
    const bool scalar_compiled = valid && c_testsuite_compiled(scalar_status, scalar_timed_out, scalar_log, "the compiler, --scalar", scalar_detail,
                                                                sizeof(scalar_detail));
    // With --tier1, the scalar path again with the ids in source order: its executable is the other's to compare with.
    bool plain_timed_out = false;
    const int plain_status = valid && suite->tier1 && scalar_compiled ? c_testsuite_run(plain_arguments, directory, plain_log, suite->compile_timeout, &plain_timed_out) : -1;
    char plain_detail[sizeof(result->detail)];
    const bool plain_compiled = suite->tier1 && scalar_compiled &&
                                c_testsuite_compiled(plain_status, plain_timed_out, plain_log, "the compiler, --scalar with the ids in source order", plain_detail,
                                                     sizeof(plain_detail));
    if (suite->tier1 && compiled)
    {
        c_testsuite_tier1_counts(log, &result->tier1_functions, &result->tier1_compiled);
    }
    if (suite->sweeps && compiled)
    {
        c_testsuite_sweeps_counts(log, &result->sweeps_taken, &result->sweeps_failed);
    }
    if (valid && compiled != scalar_compiled)
    {
        snprintf(result->detail, sizeof(result->detail), "the vector path %s and the scalar path %s", compiled ? "compiles it" : "refuses it",
                 scalar_compiled ? "compiles it" : "refuses it");
        valid = false;
    }
    else if (valid && compiled && suite->tier1 && !plain_compiled)
    {
        snprintf(result->detail, sizeof(result->detail), "%s", plain_detail);
        valid = false;
    }
    else if (valid && compiled && suite->tier1 && !c_testsuite_same(plain, scalar))
    {
        snprintf(result->detail, sizeof(result->detail), "the scalar path, with the ids in source order and in another, writes different executables");
        valid = false;
    }
    else if (valid && compiled && !suite->tier1 && !c_testsuite_same(program, scalar))
    {
        snprintf(result->detail, sizeof(result->detail), "the vector path, and the scalar path with the ids in another order, write different executables");
        valid = false;
    }
    // Only ordinary refusals promise comparable diagnostics. If either process was killed or timed out, preserve
    // that failure's detail instead of reporting different (possibly partial) logs.
    else if (valid && !compiled && c_testsuite_refused(status, timed_out) && c_testsuite_refused(scalar_status, scalar_timed_out) &&
             !c_testsuite_same(log, scalar_log))
    {
        snprintf(result->detail, sizeof(result->detail), "the vector path, and the scalar path with the ids in another order, give different diagnostics");
        valid = false;
    }
    if (valid && compiled)
    {
        valid = c_testsuite_ran(suite, program, directory, output, expected, "the program", result->detail, sizeof(result->detail));
        // With --tier1, the scalar path's program too, whose code is another.
        valid = valid && (!suite->tier1 || c_testsuite_ran(suite, scalar, directory, output, expected, "the scalar path's program", result->detail, sizeof(result->detail)));
        result->outcome = valid ? C_TESTSUITE_PASSED : C_TESTSUITE_FAILED;
    }
    else if (valid)
    {
        // A refusal that names its feature is unsupported when both paths exited as the compiler does for a unit with
        // errors. Any other is a failure, its detail as set above: the vector path's, or the scalar path's when only it
        // was killed by a signal or for its time, though it wrote the same log.
        const bool refused = c_testsuite_refused(status, timed_out);
        const bool scalar_refused = c_testsuite_refused(scalar_status, scalar_timed_out);
        uint64_t length = 0;
        char* text = refused && scalar_refused ? c_testsuite_read(log, &length) : 0;
        if (refused && !scalar_refused)
        {
            snprintf(result->detail, sizeof(result->detail), "%s", scalar_detail);
        }
        else if (text != 0 && c_testsuite_feature(text, result->detail, sizeof(result->detail)))
        {
            result->outcome = C_TESTSUITE_UNSUPPORTED;
        }
        free(text);
    }
    char cross_detail[sizeof(result->detail)];
    if (suite->cross_check && result->outcome != C_TESTSUITE_FAILED &&
        !c_testsuite_cross_check(suite, source, directory, expected, result->outcome == C_TESTSUITE_PASSED, &result->code_size, cross_detail, sizeof(cross_detail)))
    {
        result->outcome = C_TESTSUITE_FAILED;
        snprintf(result->detail, sizeof(result->detail), "%s", cross_detail);
    }
    if (result->outcome == C_TESTSUITE_PASSED)
    {
        result->detail[0] = 0;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The tests' list

static int c_testsuite_compare_names(const void* a, const void* b)
{
    return strcmp(a, b);
}

// The NAME.c files in the tests' directory with a NAME.c.expected beside them, sorted: their count, or UINT32_MAX if the
// directory can't be read or has more than the harness takes.
static uint32_t c_testsuite_find(CTestsuite* suite)
{
    uint32_t count = 0;
    bool valid = true;
    DIR* directory = opendir(suite->tests);
    struct dirent* entry = directory != 0 ? readdir(directory) : 0;
    while (entry != 0 && valid)
    {
        const uint64_t length = strlen(entry->d_name);
        char expected[PATH_MAX];
        struct stat stats;
        if (length > 2 && length - 2 < BUSTER_C_TESTSUITE_NAME_BYTES && memcmp(entry->d_name + length - 2, ".c", 2) == 0)
        {
            snprintf(expected, sizeof(expected), "%s/%s.expected", suite->tests, entry->d_name);
            if (stat(expected, &stats) == 0)
            {
                valid = count < BUSTER_C_TESTSUITE_MAX_TESTS;
                if (valid)
                {
                    snprintf(suite->names[count], BUSTER_C_TESTSUITE_NAME_BYTES, "%.*s", (int)(length - 2), entry->d_name);
                    count += 1;
                }
            }
        }
        entry = readdir(directory);
    }
    if (directory != 0)
    {
        closedir(directory);
    }
    qsort(suite->names, count, BUSTER_C_TESTSUITE_NAME_BYTES, c_testsuite_compare_names);
    return directory != 0 && valid ? count : UINT32_MAX;
}

// Marks the tests the subset file at `path` names: whether it could be read and every name it has is a test.
static bool c_testsuite_subset(CTestsuite* suite, const char* path)
{
    uint64_t length = 0;
    char* text = c_testsuite_read(path, &length);
    bool valid = text != 0;
    if (!valid)
    {
        fprintf(stderr, "test-c-testsuite: can't read the subset %s\n", path);
    }
    char* line = text;
    while (valid && line != 0 && *line != 0)
    {
        char* end = strchr(line, '\n');
        char* next = end != 0 ? end + 1 : 0;
        char* comment = strchr(line, '#');
        if (end != 0)
        {
            *end = 0;
        }
        if (comment != 0 && (end == 0 || comment < end))
        {
            *comment = 0;
        }
        const char* begin = line;
        while (*begin == ' ' || *begin == '\t' || *begin == '\r')
        {
            begin += 1;
        }
        uint64_t size = strlen(begin);
        while (size != 0 && (begin[size - 1] == ' ' || begin[size - 1] == '\t' || begin[size - 1] == '\r'))
        {
            size -= 1;
        }
        bool found = size == 0;
        for (uint32_t i = 0; !found && i < suite->count; i += 1)
        {
            found = strlen(suite->names[i]) == size && memcmp(suite->names[i], begin, size) == 0;
            suite->results[i].subset |= found;
        }
        if (!found)
        {
            fprintf(stderr, "test-c-testsuite: the subset names %.*s, which isn't a test of %s\n", (int)size, begin, suite->tests);
            valid = false;
        }
        line = next;
    }
    free(text);
    return valid;
}
#endif
// ---------------------------------------------------------------------------------------------------------------------
// Cleanup

// Removes the directory at `path` and the files in it, one level deep: whether it could.
static bool c_testsuite_remove_directory(const char* path)
{
    DIR* directory = opendir(path);
    struct dirent* entry = directory != 0 ? readdir(directory) : 0;
    while (entry != 0)
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
        {
            char file[PATH_MAX];
            snprintf(file, sizeof(file), "%s/%s", path, entry->d_name);
            unlink(file);
        }
        entry = readdir(directory);
    }
    if (directory != 0)
    {
        closedir(directory);
    }
    return rmdir(path) == 0;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Removes the work directory: each test's directory and the files in it (the tests' own among them).
static void c_testsuite_remove(const CTestsuite* suite)
{
    for (uint32_t i = 0; i < suite->count; i += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", suite->work, suite->names[i]);
        c_testsuite_remove_directory(path);
    }
    if (rmdir(suite->work) != 0)
    {
        fprintf(stderr, "test-c-testsuite: couldn't remove %s (a test left a directory in it)\n", suite->work);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The run

// Finds the tests of `root` (the checkout or its tests/single-exec, relative to the current directory or not), marks
// the subset's (from the file at `subset`, if any) and runs them on `jobs` workers (0: one per core) into
// suite->results, in a new work directory under $TMPDIR (or /tmp). A test's processes run in a directory of their own,
// so the paths they get must be absolute: the tests' directory and the work directory are made so here. Whether the
// tests could run.
static bool c_testsuite_execute(CTestsuite* suite, const char* root, const char* subset, uint64_t jobs)
{
    char nested[PATH_MAX];
    char work[PATH_MAX];
    struct stat stats;
    snprintf(nested, sizeof(nested), "%s/tests/single-exec", root);
    const char* temporary = oracle_temporary_directory();
    snprintf(work, sizeof(work), "%s/buster-c-testsuite-XXXXXX", temporary);
    memset(suite->results, 0, BUSTER_C_TESTSUITE_MAX_TESTS * sizeof(CTestsuiteResult));
    suite->count = 0;
    bool valid = realpath(stat(nested, &stats) == 0 && S_ISDIR(stats.st_mode) ? nested : root, suite->tests) != 0;
    if (valid)
    {
        suite->count = c_testsuite_find(suite);
        valid = suite->count != UINT32_MAX && suite->count != 0;
    }
    if (!valid)
    {
        fprintf(stderr, "test-c-testsuite: no tests in %s\n", root);
        suite->count = 0;
    }
    valid = valid && (subset == 0 || c_testsuite_subset(suite, subset));
    valid = valid && mkdtemp(work) != 0 && realpath(work, suite->work) != 0;
    if (valid)
    {
        // Workers take the tests in turn: worker w the tests w, w + jobs, ... The oracle cache is set up before they fork,
        // so that their counts reach its report.
        OracleCache* oracle = oracle_cache();
        const uint64_t workers = jobs != 0 ? jobs : lane_core_count();
        pid_t* children = malloc((workers != 0 ? workers : 1) * sizeof(pid_t));
        uint64_t started = 0;
        for (uint64_t w = 0; children != 0 && w < workers && w < suite->count; w += 1)
        {
            const pid_t child = fork();
            if (child == 0)
            {
                for (uint32_t i = (uint32_t)w; i < suite->count; i += (uint32_t)workers)
                {
                    c_testsuite_one(suite, i);
                }
                _exit(0);
            }
            children[started] = child;
            started += child > 0;
        }
        for (uint64_t w = 0; w < started; w += 1)
        {
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(children[w], &status, 0);
            }
            while (waited < 0 && errno == EINTR);
        }
        free(children);
        oracle_cache_report(oracle, "test-c-testsuite");
    }
    return valid;
}

// Prints each test's outcome in name order, then the counts: whether no test failed or wasn't run, and (`subset`) the
// subset's all passed.
static bool c_testsuite_report(const CTestsuite* suite, bool subset)
{
    uint32_t counts[C_TESTSUITE_FAILED + 1] = { 0 };
    uint32_t subset_count = 0;
    uint32_t subset_passed = 0;
    for (uint32_t i = 0; i < suite->count; i += 1)
    {
        const CTestsuiteResult* test = &suite->results[i];
        const char* outcome = test->outcome == C_TESTSUITE_PASSED ? "passed" : test->outcome == C_TESTSUITE_UNSUPPORTED ? "unsupported" :
                              test->outcome == C_TESTSUITE_FAILED ? "failed" : "not run";
        const bool missed = test->subset && test->outcome != C_TESTSUITE_PASSED;
        printf("%s %s%s%s%s\n", suite->names[i], outcome, test->detail[0] != 0 ? ": " : "", test->detail, missed ? " (in the subset)" : "");
        counts[test->outcome] += 1;
        subset_count += test->subset;
        subset_passed += test->subset && test->outcome == C_TESTSUITE_PASSED;
    }
    printf("test-c-testsuite: %u tests: %u passed, %u unsupported, %u failed, %u not run", suite->count, counts[C_TESTSUITE_PASSED],
           counts[C_TESTSUITE_UNSUPPORTED], counts[C_TESTSUITE_FAILED], counts[C_TESTSUITE_NOT_RUN]);
    uint64_t tier1_functions = 0;
    uint64_t tier1_compiled = 0;
    uint64_t sweeps_taken = 0;
    uint64_t sweeps_failed = 0;
    for (uint32_t i = 0; suite->tier1 && i < suite->count; i += 1)
    {
        tier1_functions += suite->results[i].tier1_functions;
        tier1_compiled += suite->results[i].tier1_compiled;
        sweeps_taken += suite->results[i].sweeps_taken;
        sweeps_failed += suite->results[i].sweeps_failed;
    }
    if (suite->tier1)
    {
        printf("; Tier 1 compiled %" PRIu64 " of the compiled tests' %" PRIu64 " functions", tier1_compiled, tier1_functions);
    }
    if (suite->sweeps)
    {
        printf("; the sweeps took %" PRIu64 " and failed on %" PRIu64, sweeps_taken, sweeps_failed);
    }
    const bool swept = !suite->sweeps || (sweeps_taken != 0 && sweeps_failed == 0);
    if (subset)
    {
        printf("; the subset's %u: %u passed", subset_count, subset_passed);
    }
    printf("\n");
    bool size_passed = true;
    if (suite->code_size)
    {
        Tier1CodeSize total = { 0 };
        for (uint32_t i = 0; i < suite->count; i += 1)
        {
            tier1_code_size_add(&total, &suite->results[i].code_size);
        }
        size_passed = tier1_code_size_report(&total, "c-testsuite", suite->check_code_size);
    }
    return counts[C_TESTSUITE_FAILED] == 0 && counts[C_TESTSUITE_NOT_RUN] == 0 && subset_passed == subset_count && size_passed && swept;
}

// ---------------------------------------------------------------------------------------------------------------------
// The harness's own test (--self-test)

// The self-test's stand-in for the compiler, a shell script: it "compiles" a test into a script, after checking that the
// source it was given exists from the test's directory, where it runs. 00001's program prints its expected line, 00002
// is unsupported, and 00003's program doesn't end. With C_TESTSUITE_REFUSE_OBJECTS set, -c refuses every test as
// unsupported, and set to `kill`, it is then killed by a signal. With C_TESTSUITE_EXTRA_SYMBOL set, -c of 00001 writes a
// real object (the stand-in's) of a program that prints the expected line, with a function more than 00001 has. With C_TESTSUITE_ABNORMAL set, every compile refuses
// its test, naming a feature, and then ends otherwise than a refusal does but in 00001's vector path: 00001's scalar path
// and both of 00002's are killed by a signal, and both of 00003's sleep past the compile's time limit. A --tier1 -c
// compile of 00001 makes a real object that links, runs and matches the oracle's symbols; one that asks for the size
// report (c_testsuite_sizes's) omits it. Any compile that asks for that report without --tier1-no-inline, or for that
// without the report, fails.
static const char c_testsuite_stand_in[] =
    "#!/bin/sh\n"
    "object=0 scalar=0 tier1=0 sizes=0 whole=0 source= output=\n"
    "while [ $# -gt 0 ]; do\n"
    "    case \"$1\" in -c) object=1;; --scalar) scalar=1;; --tier1) tier1=1;; --tier1-function-sizes) sizes=1;; --tier1-no-inline) whole=1;;\n"
    "        -o) output=$2; shift;; -*) ;; *) source=$1;; esac; shift\n"
    "done\n"
    "[ $sizes = $whole ] || { echo \"error: a size report needs --tier1-no-inline, and only it\" >&2; exit 2; }\n"
    "[ -f \"$source\" ] || { echo \"error: no such file: $source\" >&2; exit 1; }\n"
    "refuse() { echo \"error: unsupported: $1\" >&2; case \"$2\" in kill) kill -KILL $$;; sleep) exec sleep 30;; esac; exit 1; }\n"
    "if [ -n \"$C_TESTSUITE_ABNORMAL\" ]; then\n"
    "    case \"$source\" in\n"
    "        *00001.c) [ $scalar = 1 ] && refuse 'a stand-in feature' kill; refuse 'a stand-in feature';;\n"
    "        *00002.c) refuse 'a stand-in feature' kill;;\n"
    "        *00003.c) refuse 'a stand-in feature' sleep;;\n"
    "    esac\n"
    "fi\n"
    "if [ $object = 1 ] && [ -n \"$C_TESTSUITE_REFUSE_OBJECTS\" ]; then refuse 'a stand-in object' \"$C_TESTSUITE_REFUSE_OBJECTS\"; fi\n"
    "if [ $object = 1 ] && [ -n \"$C_TESTSUITE_EXTRA_SYMBOL\" ]; then case \"$source\" in *00001.c)\n"
    "    printf '#include <stdio.h>\\nint extra_symbol(void) { return 1; }\\nint main(void) { puts(\"passed\"); return 0; }\\n' > \"$output.c\"\n"
    "    exec clang -c \"$output.c\" -o \"$output\";; esac; fi\n"
    "if [ $object = 1 ] && [ $tier1 = 1 ]; then case \"$source\" in *00001.c)\n"
    "    printf '#include <stdio.h>\\nint main(void) { puts(\"passed\"); return 0; }\\n' > \"$output.c\"\n"
    "    exec clang -c \"$output.c\" -o \"$output\";; esac; fi\n"
    "case \"$source\" in *00002.c) refuse 'a stand-in feature';; esac\n"
    "case \"$source\" in *00003.c) body='exec sleep 30';; *) body='echo passed';; esac\n"
    "printf '#!/bin/sh\\n%s\\n' \"$body\" > \"$output\" && chmod +x \"$output\"\n";

// A self-test's expectation of a test: its outcome and part of its detail.
typedef struct CTestsuiteExpectation CTestsuiteExpectation;
struct CTestsuiteExpectation
{
    uint8_t outcome;
    const char* detail;
};

// Writes `text` to a new file at `path` with `mode`: whether it could.
static bool c_testsuite_write(const char* path, const char* text, mode_t mode)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    const uint64_t length = strlen(text);
    const bool written = descriptor >= 0 && write(descriptor, text, length) == (ssize_t)length;
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    return written;
}

// Whether the self-test's three tests came out as `expected`, printing each that didn't.
static bool c_testsuite_expect(const CTestsuite* suite, const char* scenario, const CTestsuiteExpectation* expected)
{
    bool same = suite->count == 3;
    for (uint32_t i = 0; i < suite->count && i < 3; i += 1)
    {
        const CTestsuiteResult* result = &suite->results[i];
        const bool matches = result->outcome == expected[i].outcome && strstr(result->detail, expected[i].detail) != 0;
        if (!matches)
        {
            fprintf(stderr, "test-c-testsuite: self-test, %s: %s came out %u (%s), not %u (%s)\n", scenario, suite->names[i], result->outcome,
                    result->detail, expected[i].outcome, expected[i].detail);
        }
        same &= matches;
    }
    return same;
}

// Waits for a self-test scenario's `child` to end, through interruptions: its pid, with its status in `status`, or -1 for
// a failed wait or a child that never started (-1). Only a wait that was made and interrupted is made again: errno is
// read after waitpid alone, so a stale EINTR from an earlier call can't keep a child that never started waiting.
static pid_t c_testsuite_wait_scenario(pid_t child, int* status)
{
    pid_t waited = -1;
    bool waiting = child > 0;
    while (waiting)
    {
        waited = waitpid(child, status, 0);
        waiting = waited < 0 && errno == EINTR;
    }
    return waited;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DRIVER
// Corpus size is an aggregate gate: a larger function may be offset by another's smaller body. A one-byte aggregate
// excess fails with enforcement and is reported without failing in report-only mode; invalid or empty evidence fails
// either mode. An unpaired body's bytes stay in the total with no reference credit, and every compiled body must be
// counted as matched or unmatched. Invalid flag combinations go through the actual command's parser and must refuse
// before running a corpus or recursively entering its self-test.
static bool c_testsuite_code_size_self_test(const char* directory)
{
    char names[2][BUSTER_C_TESTSUITE_NAME_BYTES] = { "larger", "smaller" };
    CTestsuiteResult results[2] = { 0 };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(results); i += 1)
    {
        results[i].outcome = C_TESTSUITE_PASSED;
        results[i].subset = true;
        results[i].tier1_functions = 1;
        results[i].tier1_compiled = 1;
        results[i].code_size = (Tier1CodeSize){
            .units = 1,
            .compiled = 1,
            .matched = 1,
            .tier1_bytes = i == 0 ? 15 : 5,
            .clang_bytes = 10,
        };
    }
    CTestsuite suite = {
        .names = names,
        .count = BUSTER_ARRAY_LENGTH(results),
        .tier1 = true,
        .code_size = true,
        .check_code_size = true,
        .results = results,
    };
    // These deliberately failing synthetic reports must not look like measured corpus rows to CI's log readers.
    fflush(stdout);
    FILE* capture = tmpfile();
    const int saved_output = capture != NULL ? dup(STDOUT_FILENO) : -1;
    const bool captured = saved_output >= 0 && dup2(fileno(capture), STDOUT_FILENO) >= 0;
    uint32_t failures = !captured;
    if (captured)
    {
        failures += !c_testsuite_report(&suite, true);
        results[1].code_size.tier1_bytes += 1;
        failures += c_testsuite_report(&suite, true);
        suite.check_code_size = false;
        failures += !c_testsuite_report(&suite, true);
        results[1].code_size.invalid = true;
        failures += c_testsuite_report(&suite, true);
        results[1].code_size.invalid = false;
        suite.check_code_size = true;
        // One matched byte and four unpaired bytes keep the corpus at equality; the latter get no oracle credit.
        results[1].tier1_functions = 2;
        results[1].tier1_compiled = 2;
        results[1].code_size = (Tier1CodeSize){
            .units = 1,
            .compiled = 2,
            .matched = 1,
            .tier1_bytes = 5,
            .clang_bytes = 10,
            .unmatched = 1,
            .unmatched_bytes = 4,
        };
        failures += !c_testsuite_report(&suite, true);
        results[1].code_size.tier1_bytes += 1;
        results[1].code_size.unmatched_bytes += 1;
        failures += c_testsuite_report(&suite, true);
        results[1].code_size.tier1_bytes -= 1;
        results[1].code_size.unmatched_bytes -= 1;
        results[1].code_size.compiled -= 1;
        failures += c_testsuite_report(&suite, true);
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(results); i += 1)
        {
            results[i].code_size = (Tier1CodeSize){ 0 };
        }
        failures += c_testsuite_report(&suite, true);
        suite.check_code_size = false;
        failures += c_testsuite_report(&suite, true);
        suite.code_size = false;
        failures += !c_testsuite_report(&suite, true);
        failures += fflush(stdout) != 0;
    }
    if (saved_output >= 0)
    {
        failures += dup2(saved_output, STDOUT_FILENO) < 0;
        close(saved_output);
    }
    bool report_only_seen = false;
    if (captured && fseek(capture, 0, SEEK_SET) == 0)
    {
        char line[2048];
        while (fgets(line, sizeof(line), capture) != NULL)
        {
            report_only_seen |= strstr(line, "tier1-code-size\tcorpus=c-testsuite\t") == line &&
                                strstr(line, "\ttier1_bytes=21\tclang_bytes=20\t") != NULL &&
                                strstr(line, "\tgate=fail\tenforced=0\n") != NULL;
        }
        report_only_seen = report_only_seen && !ferror(capture);
    }
    failures += !report_only_seen;
    if (capture != NULL)
    {
        fclose(capture);
    }

    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/size-options.txt", directory);
    char* const arguments[][7] = {
        { "/proc/self/exe", "test-c-testsuite", "--check-code-size", (char*)directory, NULL },
        { "/proc/self/exe", "test-c-testsuite", "--tier1", "--check-code-size", "--self-test", NULL },
        { "/proc/self/exe", "test-c-testsuite", "--code-size", (char*)directory, NULL },
        { "/proc/self/exe", "test-c-testsuite", "--tier1", "--code-size", "--self-test", NULL },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(arguments); i += 1)
    {
        bool timed_out = false;
        const int status = c_testsuite_run(arguments[i], directory, log, 10, &timed_out);
        uint64_t length = 0;
        char* text = c_testsuite_read(log, &length);
        const bool refused = c_testsuite_refused(status, timed_out) && text != NULL && strstr(text, "usage: compiler test-c-testsuite") != NULL;
        failures += !refused;
        free(text);
    }
    unlink(log);
    printf("test-c-testsuite: code-size aggregation and options: 15 checks, %u failed\n", failures);
    return failures == 0;
}

// The harness on three tests of its own, with the stand-in compiler, in seven scenarios: from a DIR and a $TMPDIR relative
// to the current directory; waiting without a pidfd, by polling; with --cross-check where -c refuses what the direct
// path compiles, which must fail; with refusals that name their feature but are then killed by a signal or for their
// time, in one path or both, which must fail, not be unsupported (#377's review); with --cross-check where -c's
// refusals are killed, which must fail whether or not the direct path compiled the test; and with --cross-check where
// -c's object defines a function that clang -O0 -c's doesn't, which must fail though its program passes; and with
// --code-size where a successful object's size report is missing, which must fail even without threshold enforcement.
// 00003's program, and in the fourth scenario its compiles, must be killed at their five-second timeouts, long before
// they would end.
static int c_testsuite_self_test(CTestsuite* suite)
{
    // The harness's processes must run, each scenario's own: no oracle run comes from the cache (oracle_cache.c).
    oracle_cache_disable();
    static const char* const directories[] = { "checkout", "checkout/tests", "checkout/tests/single-exec", "work" };
    static const char* const files[][2] = {
        { "checkout/tests/single-exec/00001.c", "int main(void) { return 0; }\n" },
        { "checkout/tests/single-exec/00001.c.expected", "passed\n" },
        { "checkout/tests/single-exec/00002.c", "int main(void) { return 0; }\n" },
        { "checkout/tests/single-exec/00002.c.expected", "" },
        { "checkout/tests/single-exec/00003.c", "int main(void) { for (;;) { } }\n" },
        { "checkout/tests/single-exec/00003.c.expected", "" },
    };
    static const char* const scenarios[] = { "relative paths", "without a pidfd", "cross-check", "killed refusals", "killed -c refusals", "symbols", "missing size report (report-only)" };
    static const CTestsuiteExpectation expectations[][3] = {
        {
            { C_TESTSUITE_PASSED, "" },
            { C_TESTSUITE_UNSUPPORTED, "a stand-in feature" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
        {
            { C_TESTSUITE_PASSED, "" },
            { C_TESTSUITE_UNSUPPORTED, "a stand-in feature" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
        {
            { C_TESTSUITE_FAILED, "cross-check: -c refuses what the direct path compiles: a stand-in object" },
            { C_TESTSUITE_UNSUPPORTED, "a stand-in feature" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
        {
            { C_TESTSUITE_FAILED, "the compiler, --scalar: killed by signal 9" },
            { C_TESTSUITE_FAILED, "the compiler: killed by signal 9" },
            { C_TESTSUITE_FAILED, "the compiler: timed out" },
        },
        {
            { C_TESTSUITE_FAILED, "-c: killed by signal 9" },
            { C_TESTSUITE_FAILED, "-c: killed by signal 9" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
        {
            { C_TESTSUITE_FAILED, "cross-check: the object's symbols aren't clang -O0 -c's: -c only: FUNC GLOBAL extra_symbol, 1 in all" },
            { C_TESTSUITE_UNSUPPORTED, "a stand-in feature" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
        {
            { C_TESTSUITE_FAILED, "code-size: code size: missing, malformed or inconsistent Tier 1 function manifest" },
            { C_TESTSUITE_UNSUPPORTED, "a stand-in feature" },
            { C_TESTSUITE_FAILED, "the program: timed out" },
        },
    };
    const uint32_t scenario_count = sizeof(scenarios) / sizeof(scenarios[0]);
    char base[PATH_MAX];
    char path[PATH_MAX];
    const char* temporary = oracle_temporary_directory();
    snprintf(base, sizeof(base), "%s/buster-c-testsuite-self-XXXXXX", temporary);
    bool valid = mkdtemp(base) != 0 && realpath(base, path) != 0;
    if (valid)
    {
        snprintf(base, sizeof(base), "%s", path);
    }
    for (uint32_t i = 0; valid && i < sizeof(directories) / sizeof(directories[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", base, directories[i]);
        valid = mkdir(path, 0755) == 0;
    }
    for (uint32_t i = 0; valid && i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", base, files[i][0]);
        valid = c_testsuite_write(path, files[i][1], 0644);
    }
    snprintf(suite->compiler, sizeof(suite->compiler), "%s/stand-in.sh", base);
    valid = valid && c_testsuite_write(suite->compiler, c_testsuite_stand_in, 0755);
    // The stand-in program for 00003 sleeps for 30 seconds. Every run of that program must time out.
    suite->timeout = 5;
    uint32_t failures = valid ? 0 : 1;
    failures += !tier1_code_size_self_test();
    failures += valid && !c_testsuite_code_size_self_test(base);
    // The scenarios run at once, each in a child process of its own, since each changes the process's directory,
    // environment and pidfd switch: most of each one's time is its programs' and compiles' five-second timeouts, so
    // concurrency keeps the suite bounded. A child's exit status is whether its scenario came out as expected;
    // the parent waits for them in the scenarios' order.
    pid_t children[sizeof(scenarios) / sizeof(scenarios[0])];
    fflush(stdout);
    fflush(stderr);
    for (uint32_t scenario = 0; scenario < scenario_count; scenario += 1)
    {
        children[scenario] = valid ? fork() : -1;
        if (children[scenario] == 0)
        {
            // The symbols and missing-report fixtures invoke real clang, readelf and clang processes. Give them
            // the normal compile deadline even when the runner is busy. Other scenarios use only stand-ins.
            const bool uses_toolchain = scenario == 5 || scenario == 6;
            if (!uses_toolchain)
            {
                suite->compile_timeout = 5;
            }
            // The suite's results are shared with the workers that write them (a MAP_SHARED mapping), and so with the
            // other scenarios' processes: each scenario's go in a mapping of its own.
            CTestsuiteResult* results = mmap(0, BUSTER_C_TESTSUITE_MAX_TESTS * sizeof(CTestsuiteResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
            suite->results = results != MAP_FAILED ? results : 0;
            const bool relative = scenario == 0;
            c_testsuite_without_pidfd = scenario == 1;
            suite->cross_check = scenario == 2 || scenario == 4 || scenario == 5 || scenario == 6;
            suite->tier1 = scenario == 6;
            suite->code_size = scenario == 6;
            suite->check_code_size = false;
            snprintf(path, sizeof(path), "%s/checkout", base);
            bool ready = suite->results != 0 && (!relative || (chdir(base) == 0 && setenv("TMPDIR", "work", 1) == 0));
            ready = ready && (scenario != 2 || setenv("C_TESTSUITE_REFUSE_OBJECTS", "1", 1) == 0);
            ready = ready && (scenario != 3 || setenv("C_TESTSUITE_ABNORMAL", "1", 1) == 0);
            ready = ready && (scenario != 4 || setenv("C_TESTSUITE_REFUSE_OBJECTS", "kill", 1) == 0);
            ready = ready && (scenario != 5 || setenv("C_TESTSUITE_EXTRA_SYMBOL", "1", 1) == 0);
            const uint64_t start = c_testsuite_now();
            const bool ran = ready && c_testsuite_execute(suite, relative ? "checkout" : path, 0, 3);
            const uint64_t elapsed = c_testsuite_now() - start;
            // Check the stand-ins' wall time as well as their timeout diagnostics. For the toolchain scenarios,
            // the total includes several successful compiles and links, each with its own deadline.
            const bool timely = uses_toolchain || elapsed < UINT64_C(20) * 1000000000;
            const bool expected = ran && c_testsuite_expect(suite, scenarios[scenario], expectations[scenario]) && timely;
            if (ran)
            {
                c_testsuite_remove(suite);
            }
            if (!expected)
            {
                fprintf(stderr, "test-c-testsuite: self-test, %s: failed (%" PRIu64 " ms)\n", scenarios[scenario], elapsed / 1000000);
            }
            fflush(stdout);
            fflush(stderr);
            _exit(expected ? 0 : 1);
        }
    }
    // A child that never started isn't waited for, even with an interrupted call's errno left over from before.
    errno = EINTR;
    int unstarted_status = 0;
    if (c_testsuite_wait_scenario(-1, &unstarted_status) != -1)
    {
        fprintf(stderr, "test-c-testsuite: self-test: a child that never started was waited for\n");
        failures += 1;
    }
    for (uint32_t scenario = 0; scenario < scenario_count; scenario += 1)
    {
        // A scenario whose process didn't start (a failed fork) ran nothing, and fails.
        const bool started = children[scenario] > 0;
        int status = 0;
        const pid_t waited = c_testsuite_wait_scenario(children[scenario], &status);
        const bool ended = started && waited == children[scenario] && WIFEXITED(status);
        const bool expected = ended && WEXITSTATUS(status) == 0;
        if (valid && !started)
        {
            fprintf(stderr, "test-c-testsuite: self-test, %s: its process didn't start\n", scenarios[scenario]);
        }
        else if (valid && !ended)
        {
            fprintf(stderr, "test-c-testsuite: self-test, %s: its process didn't run to the end\n", scenarios[scenario]);
        }
        failures += valid && !expected;
    }
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", base, files[i][0]);
        unlink(path);
    }
    unlink(suite->compiler);
    for (uint32_t i = sizeof(directories) / sizeof(directories[0]); i-- > 0;)
    {
        snprintf(path, sizeof(path), "%s/%s", base, directories[i]);
        rmdir(path);
    }
    rmdir(base);
    printf("test-c-testsuite: self-test: %u scenarios, %u failed\n", scenario_count, failures + (valid ? 0 : 1));
    return valid && failures == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// The command

static int run_c_testsuite_tests(int argc, char** argv)
{
    // SOURCE_DATE_EPOCH fixed where it isn't set, so that the compilers' runs it compares with can be kept
    // (oracle_epoch_begin, oracle_cache.c).
    const bool epoch = oracle_epoch_begin();
    static CTestsuite suite;
    const char* subset = 0;
    const char* root = 0;
    const char* compiler = 0;
    uint64_t jobs = 0;
    bool keep = false;
    bool self_test = false;
    bool valid = true;
    suite.timeout = 10;
    suite.compile_timeout = BUSTER_C_TESTSUITE_COMPILE_SECONDS;
    suite.id_order = 153;
    snprintf(suite.clang, sizeof(suite.clang), "clang");
    for (int i = 0; valid && i < argc; i += 1)
    {
        char* end = 0;
        if (strcmp(argv[i], "--subset") == 0 && i + 1 < argc)
        {
            subset = argv[++i];
        }
        else if (strcmp(argv[i], "--jobs") == 0 && i + 1 < argc)
        {
            jobs = strtoull(argv[++i], &end, 10);
            valid = *end == 0 && jobs != 0 && jobs <= 1024;
        }
        else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc)
        {
            const uint64_t seconds = strtoull(argv[++i], &end, 10);
            valid = *end == 0 && seconds != 0 && seconds <= 3600;
            suite.timeout = (uint32_t)seconds;
        }
        else if (strcmp(argv[i], "--compiler") == 0 && i + 1 < argc)
        {
            compiler = argv[++i];
        }
        else if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            const int length = snprintf(suite.clang, sizeof(suite.clang), "%s", argv[++i]);
            valid = length > 0 && length < (int)sizeof(suite.clang);
        }
        else if (strcmp(argv[i], "--id-order") == 0 && i + 1 < argc)
        {
            suite.id_order = strtoull(argv[++i], &end, 10);
            valid = end != argv[i] && *end == 0;
        }
        else if (strcmp(argv[i], "--cross-check") == 0)
        {
            suite.cross_check = true;
        }
        else if (strcmp(argv[i], "--tier1") == 0)
        {
            suite.tier1 = true;
        }
        else if (strcmp(argv[i], "--tier1-sweeps") == 0)
        {
            suite.sweeps = true;
        }
        else if (strcmp(argv[i], "--code-size") == 0 || strcmp(argv[i], "--check-code-size") == 0)
        {
            suite.code_size = true;
            suite.check_code_size |= strcmp(argv[i], "--check-code-size") == 0;
            suite.cross_check = true;
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else if (strcmp(argv[i], "--self-test") == 0)
        {
            self_test = true;
        }
        else if (argv[i][0] != '-' && root == 0)
        {
            root = argv[i];
        }
        else
        {
            valid = false;
        }
    }
    int result = 1;
    if (!valid || (self_test ? root != 0 : root == 0) || (suite.code_size && (!suite.tier1 || self_test)) || (suite.sweeps && (!suite.tier1 || self_test)))
    {
        fprintf(stderr, "usage: compiler test-c-testsuite [--subset FILE] [--jobs N] [--timeout SECONDS] [--compiler PATH] [--clang PATH] "
                        "[--id-order N] [--tier1 [--tier1-sweeps]] [--cross-check] [--code-size] [--check-code-size] [--keep] DIR\n       compiler test-c-testsuite --self-test\n");
    }
    else
    {
        // The compiler is this executable, or --compiler's, as an absolute path: each test's processes run elsewhere.
        const ssize_t self = compiler != 0 ? 0 : readlink("/proc/self/exe", suite.compiler, sizeof(suite.compiler) - 1);
        suite.names = malloc((uint64_t)BUSTER_C_TESTSUITE_MAX_TESTS * BUSTER_C_TESTSUITE_NAME_BYTES);
        suite.results = mmap(0, BUSTER_C_TESTSUITE_MAX_TESTS * sizeof(CTestsuiteResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        valid = suite.names != 0 && suite.results != MAP_FAILED && (compiler != 0 ? realpath(compiler, suite.compiler) != 0 : self > 0);
        if (valid && compiler == 0)
        {
            suite.compiler[self] = 0;
        }
        if (valid && self_test)
        {
            result = c_testsuite_self_test(&suite);
        }
        else if (valid && c_testsuite_execute(&suite, root, subset, jobs))
        {
            const bool passed = c_testsuite_report(&suite, subset != 0);
            result = passed ? 0 : 1;
            if (keep || !passed)
            {
                printf("test-c-testsuite: the tests' files are in %s\n", suite.work);
            }
            else
            {
                c_testsuite_remove(&suite);
            }
        }
        else
        {
            fprintf(stderr, "test-c-testsuite: can't run the tests\n");
        }
    }
    oracle_epoch_end(epoch);
    return result;
}
#endif
