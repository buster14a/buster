// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// src/buster/tools/ci/feedback.c's classification of a drawn item's suite (`run DIRECTORY full`), with a stand-in
// compiler whose runner prints each outcome's summary: passed, product failure, interruption, every command skipped, no
// summary, timeout, start error, missing executable, and an empty shard or list.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static bool write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool file_contains(const char *path, const char *needle)
{
    FILE *file = fopen(path, "rb");
    bool found = false;
    if (file != NULL)
    {
        char buffer[65536];
        size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
        buffer[got] = 0;
        found = strstr(buffer, needle) != NULL;
        fclose(file);
    }
    return found;
}

static bool same_file(const char *left, const char *right)
{
    FILE *a = fopen(left, "rb");
    FILE *b = fopen(right, "rb");
    bool same = a != NULL && b != NULL;
    while (same)
    {
        unsigned char x[4096];
        unsigned char y[4096];
        size_t nx = fread(x, 1, sizeof(x), a);
        size_t ny = fread(y, 1, sizeof(y), b);
        same = nx == ny && (nx == 0 || memcmp(x, y, nx) == 0);
        if (nx == 0)
        {
            break;
        }
    }
    if (a != NULL)
    {
        fclose(a);
    }
    if (b != NULL)
    {
        fclose(b);
    }
    return same;
}

static bool nonempty(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static const char fake_compiler[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "[[ \"$1\" == parallel ]]\n"
    "cat > /dev/null\n"
    "summary() { echo \"parallel: $1 commands in 0.1 s, 0.1 s of CPU, at most 1 CPUs at once: $2\"; }\n"
    "case \"$FIXTURE_RESULT\" in\n"
    "    passed) summary 4 '4 passed, 0 failed, 0 skipped, 0 not started' ;;\n"
    "    product) echo 'feedback-case: diagnostic, seed 133'; summary 4 '0 passed, 1 failed, 0 skipped, 3 not started, stopped at the first failure (0 running commands stopped)'; exit 1 ;;\n"
    "    incomplete) summary 4 '1 passed, 0 failed, 0 skipped, 3 not started'; exit 130 ;;\n"
    "    skip) summary 4 '0 passed, 0 failed, 4 skipped, 0 not started' ;;\n"
    "    no-summary) echo 'interrupted before a summary'; exit 1 ;;\n"
    "    timeout) echo '::error title=Test the assembler::failed (timed out)'; summary 4 '0 passed, 1 failed, 0 skipped, 3 not started'; exit 1 ;;\n"
    "    start-error) echo \"::error title=Test the assembler::failed (can't start bash: unavailable)\"; exit 1 ;;\n"
    "    empty-shard) echo 'parallel: shard 1 of 4, 0 of 25 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started' ;;\n"
    "    empty-list) echo 'parallel: shard 1 of 4, 0 of 0 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started' ;;\n"
    "    empty-failed) echo 'parallel: shard 1 of 4, 0 of 25 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started'; exit 1 ;;\n"
    "esac\n";

static int run(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

int main(void)
{
    char work[] = "/tmp/feedback-fixture.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    char compiler[4096];
    char probe[4096];
    char tool[4096];
    snprintf(compiler, sizeof(compiler), "%s/compiler", work);
    snprintf(probe, sizeof(probe), "%s/probe", work);
    snprintf(tool, sizeof(tool), "%s/feedback", work);
    bool ok = run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/feedback.c -o '%s'", tool) == 0 &&
              write_file(compiler, fake_compiler) && chmod(compiler, 0755) == 0 &&
              write_file(probe, "#!/usr/bin/env bash\nprintf 'x86-64-v4\\tyes\\navx512f\\tyes\\n'\n") && chmod(probe, 0755) == 0;
    setenv("BUSTER_VECTOR_PROBE", probe, 1);
    setenv("BUSTER_HOSTED_OFFLINE", "", 1);
    setenv("BUSTER_FEEDBACK_HOSTED_TOOLS", "", 1);
    setenv("BUSTER_PRODUCT", "", 1);
    setenv("BUSTER_HOST_ARCH", "vector", 1);
    setenv("BUSTER_SANITIZER", "none", 1);
    setenv("BUSTER_SANITIZER_OPTIMIZATION", "3", 1);
    setenv("BUSTER_COMPILER", compiler, 1);
    const char *states[] = { "passed", "product", "incomplete", "skip", "no-summary", "timeout", "start-error", "empty-shard", "empty-list", "empty-failed" };
    unsigned checks = 0;
    for (size_t i = 0; ok && i < sizeof(states) / sizeof(states[0]); i += 1)
    {
        const char *state = states[i];
        setenv("FIXTURE_RESULT", state, 1);
        char directory[4096];
        char log[4096];
        snprintf(directory, sizeof(directory), "%s/%s", work, state);
        snprintf(log, sizeof(log), "%s/record.log", work);
        int status = run("'%s' run '%s' full --jobs 1 --timeout 120 --shard 1/4 > '%s' 2>&1", tool, directory, log);
        const char *expected = strcmp(state, "product") == 0 ? "product-failure" : strcmp(state, "start-error") == 0 ? "infrastructure-failure" : (strcmp(state, "passed") == 0 || strcmp(state, "empty-shard") == 0) ? "passed" : "incomplete";
        bool status_ok = (strcmp(state, "passed") == 0 || strcmp(state, "empty-shard") == 0) ? status == 0 : status != 0;
        char result[4096];
        char command[4096];
        char environment[4096];
        char reproduce[4096];
        char selected[4096];
        char cpu[4096];
        char output[4096];
        char probe_file[4096];
        snprintf(result, sizeof(result), "%s/result.tsv", directory);
        snprintf(command, sizeof(command), "%s/command.sh", directory);
        snprintf(environment, sizeof(environment), "%s/environment.sh", directory);
        snprintf(reproduce, sizeof(reproduce), "%s/reproduce.sh", directory);
        snprintf(selected, sizeof(selected), "%s/selected.tests", directory);
        snprintf(cpu, sizeof(cpu), "%s/cpu.txt", directory);
        snprintf(output, sizeof(output), "%s/output.log", directory);
        snprintf(probe_file, sizeof(probe_file), "%s/probe.txt", directory);
        char result_needle[256];
        snprintf(result_needle, sizeof(result_needle), "result\t%s", expected);
        bool case_ok = status_ok && file_contains(result, result_needle) &&
                       run("bash -n '%s' '%s' '%s'", reproduce, command, environment) == 0 &&
                       file_contains(command, "--timeout 120") && same_file("src/buster/tools/ci/correctness.tests", selected) &&
                       nonempty(cpu) && nonempty(output) && file_contains(probe_file, "status\t0");
        if (!case_ok)
        {
            fprintf(stderr, "src/tests/tools/ci/feedback.c: failed case %s (status %d)\n", state, status);
            ok = false;
        }
        checks += 1;
    }
    if (ok)
    {
        setenv("BUSTER_COMPILER", "/missing/compiler", 1);
        int status = run("'%s' run '%s/infra' full --jobs 1 > /dev/null 2>&1", tool, work);
        char result[4096];
        snprintf(result, sizeof(result), "%s/infra/result.tsv", work);
        if (status == 0 || !file_contains(result, "result\tinfrastructure-failure"))
        {
            fputs("src/tests/tools/ci/feedback.c: missing executable not infrastructure\n", stderr);
            ok = false;
        }
        checks += 1;
        setenv("BUSTER_COMPILER", compiler, 1);
        setenv("FIXTURE_RESULT", "passed", 1);
        status = run("'%s' run '%s/profile' smoke > /dev/null 2>&1", tool, work);
        if (status != 2)
        {
            fputs("src/tests/tools/ci/feedback.c: non-full profile accepted\n", stderr);
            ok = false;
        }
        checks += 1;
    }
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    if (ok)
    {
        printf("feedback fixture: %u checks passed\n", checks);
    }
    return ok ? 0 : 1;
}
