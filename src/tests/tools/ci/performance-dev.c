// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Exercise src/buster/tools/dev/performance/dev.c's run_tee recording and failure handling.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#define main dev_program_main
#include "../../../buster/tools/dev/performance/dev.c"
#undef main

static unsigned performance_dev_checks;
static unsigned performance_dev_failures;

static void check(bool condition, const char* message)
{
    performance_dev_checks += 1;
    if (!condition)
    {
        performance_dev_failures += 1;
        fprintf(stderr, "performance-dev fixture: FAIL: %s\n", message);
    }
}

static bool log_equals(const char* path, const char* expected)
{
    char* text = read_text(path);
    bool equal = text != NULL && strcmp(text, expected) == 0;
    free(text);
    return equal;
}

static bool log_contains(const char* path, const char* first, const char* second)
{
    char* text = read_text(path);
    bool found = text != NULL && strstr(text, first) != NULL && strstr(text, second) != NULL;
    free(text);
    return found;
}

int main(void)
{
    int result = 1;
    char work[] = "/tmp/performance-dev-XXXXXX";
    char* root = mkdtemp(work);
    if (root != NULL)
    {
        char log_path[PATH_MAX];
        char marker[PATH_MAX];
        format_text(log_path, sizeof(log_path), "%s/output.log", work);
        format_text(marker, sizeof(marker), "%s/ran", work);

        char* success_arguments[] = { "sh", "-c", "printf 'hello\\n'", NULL };
        int status = run_tee(success_arguments, log_path, false);
        check(status == 0, "a successful child returns zero");
        check(log_equals(log_path, "hello\n"), "stdout is recorded in the log");

        char* merged_arguments[] = { "sh", "-c", "printf 'out\\n'; printf 'err\\n' >&2", NULL };
        status = run_tee(merged_arguments, log_path, true);
        check(status == 0, "a merged-output child returns zero");
        check(log_contains(log_path, "out\n", "err\n"), "merged stderr is recorded in the log");

        char* failing_arguments[] = { "sh", "-c", "printf 'failed\\n'; exit 7", NULL };
        status = run_tee(failing_arguments, log_path, false);
        check(status == 7, "a failing child returns its status");
        check(log_equals(log_path, "failed\n"), "a failing child's output is still recorded");

        char command[PATH_MAX * 2];
        format_text(command, sizeof(command), "printf 'unwritten\\n'; printf ran > '%s'", marker);
        char* full_arguments[] = { "sh", "-c", command, NULL };
        status = run_tee(full_arguments, "/dev/full", false);
        check(status != 0, "a log write failure fails the run");
        check(access(marker, F_OK) == 0, "the child runs before the recording failure is reported");
        int raw = 0;
        pid_t leftover = waitpid(-1, &raw, WNOHANG);
        check(leftover == -1 && errno == ECHILD, "the child is reaped after a recording failure");

        unlink(log_path);
        unlink(marker);
        rmdir(work);
        if (performance_dev_failures == 0)
        {
            printf("performance-dev fixture: %u checks passed\n", performance_dev_checks);
        }
        else
        {
            fprintf(stderr, "performance-dev fixture: %u failures\n", performance_dev_failures);
        }
        result = performance_dev_failures == 0 ? 0 : 1;
    }
    return result;
}
