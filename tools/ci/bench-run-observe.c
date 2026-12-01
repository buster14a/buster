// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Keep the existing allcore stray detector's threshold and /proc accounting around a requested time-runs cohort.
// Wait for the command before taking the second snapshot. Remaining CPU users make the requested cohort incomplete,
// including any candidate descendants left running. No observed stray is not proof of isolation:
// these snapshots cannot see other work that starts and exits entirely between them.

#define main bench_allcore_cli
#include "../allcore/allcore.c"
#undef main

#include <limits.h>

static int bench_observe_test(void)
{
    char path[] = "/tmp/buster-bench-strays.XXXXXXXX";
    int file = mkstemp(path);
    int result = 2;
    if (file >= 0)
    {
        close(file);
        const uint64_t hertz = (uint64_t)sysconf(_SC_CLK_TCK);
        ProcessTicks early = {
            .pid = INT_MAX,
            .start = 7,
            .ticks = hertz,
            .cpu = 3,
            .name = "fixture",
        };
        ProcessTicks late = early;
        Snapshot before = {
            .items = &early,
            .count = 1,
            .when_ns = 1000000000,
        };
        Snapshot after = {
            .items = &late,
            .count = 1,
            .when_ns = 2000000000,
        };
        unsigned failed = 0;
        // Exactly the existing threshold does not count; strictly more does. Use its constant, never a new cutoff.
        late.ticks = early.ticks + (uint64_t)((double)hertz * BUSTER_ALLCORE_STRAY_SHARE);
        failed += allcore_strays_write(&before, &after, path) != 0;
        late.ticks += 1;
        failed += allcore_strays_write(&before, &after, path) != 1;
        early.pid = late.pid = getpid();
        failed += allcore_strays_write(&before, &after, path) != 0;
        early.pid = late.pid = getppid();
        failed += allcore_strays_write(&before, &after, path) != 0;
        unlink(path);
        fprintf(stderr, "bench-run-observe: 4 checks, %u failed\n", failed);
        result = failed == 0 ? 0 : 1;
    }
    return result;
}

static int bench_observe_command(const char* path, char** command)
{
    Snapshot before = allcore_strays_take();
    int result = 2;
    if (before.count == 0)
    {
        fputs("bench-run: cannot observe process activity\n", stderr);
    }
    else
    {
        const pid_t child = fork();
        if (child == 0)
        {
            execvp(command[0], command);
            _exit(127);
        }
        int status = 0;
        pid_t waited = -1;
        if (child > 0)
        {
            do
            {
                waited = waitpid(child, &status, 0);
            } while (waited < 0 && errno == EINTR);
        }
        Snapshot after = allcore_strays_take();
        const int strays = allcore_strays_write(&before, &after, path);
        const bool observed = after.count != 0;
        free(after.items);
        if (strays != 0)
        {
            // This line shares timing.txt with time-runs and invalidates a numerically complete but contaminated cohort.
            fprintf(stderr, "bench-run: observed-strays: %d; cohort is incomplete\n", strays);
            result = 75;
        }
        else if (!observed || waited != child || child <= 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            fputs("bench-run: cohort or process observation failed\n", stderr);
            result = waited == child && WIFEXITED(status) && WEXITSTATUS(status) != 0 ? WEXITSTATUS(status) : 1;
        }
        else
        {
            result = 0;
        }
    }
    free(before.items);
    return result;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = bench_observe_test();
    }
    else if (argc < 4 || strcmp(argv[2], "--") != 0)
    {
        fputs("usage: bench-run-observe STRAYS_FILE -- COMMAND...\n", stderr);
    }
    else
    {
        result = bench_observe_command(argv[1], argv + 3);
    }
    return result;
}
