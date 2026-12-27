// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hosted-only campaign policy, evidence and subprocess fixtures. No compiler, benchmark host or network is used.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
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

static int run(char **argv)
{
    pid_t child = fork();
    int status = 0;
    if (child == 0)
    {
        execvp(argv[0], argv);
        _exit(127);
    }
    if (child < 0)
    {
        return 127;
    }
    do
    {
        if (waitpid(child, &status, 0) == child)
        {
            return WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
        }
    } while (errno == EINTR);
    return 1;
}

static int compile(const char *compiler, const char *output, bool sanitize, bool threads, const char *source)
{
    char *argv[20];
    int count = 0;
    argv[count++] = (char *)compiler;
    argv[count++] = "-std=c17";
    argv[count++] = sanitize ? "-O1" : "-O2";
    argv[count++] = "-Wall";
    argv[count++] = "-Wextra";
    argv[count++] = "-Werror";
    argv[count++] = "-fno-strict-aliasing";
    argv[count++] = "-Isrc";
    if (sanitize)
    {
        argv[count++] = "-g";
        argv[count++] = "-fsanitize=address,undefined";
        argv[count++] = "-fno-sanitize-recover=all";
    }
    if (threads)
    {
        argv[count++] = "-pthread";
    }
    argv[count++] = (char *)source;
    if (strcmp(source, "src/buster/tools/ci/campaign.c") == 0)
    {
        argv[count++] = "-lm";
    }
    argv[count++] = "-o";
    argv[count++] = (char *)output;
    argv[count] = NULL;
    return run(argv);
}

int main(void)
{
    char work[] = "/tmp/buster-campaign-run-XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    const char *compiler = getenv("CC");
    if (compiler == NULL || compiler[0] == 0)
    {
        compiler = "clang";
    }
    int result = 0;
    for (int variant = 0; variant < 2 && result == 0; variant += 1)
    {
        const bool sanitize = variant == 1;
        char tool[256];
        char cli[256];
        char process[256];
        snprintf(tool, sizeof(tool), "%s/campaign", work);
        snprintf(cli, sizeof(cli), "%s/cli", work);
        snprintf(process, sizeof(process), "%s/process", work);
        result = compile(compiler, tool, sanitize, true, "src/buster/tools/ci/campaign.c") ||
                 compile(compiler, cli, sanitize, false, "src/tests/tools/ci/campaign.c") ||
                 compile(compiler, process, sanitize, true, "src/tests/tools/ci/campaign-process.c");
        if (result != 0)
        {
            break;
        }
        setenv("ASAN_OPTIONS", getenv("ASAN_OPTIONS") != NULL ? getenv("ASAN_OPTIONS") : "detect_leaks=1:abort_on_error=1", 1);
        setenv("UBSAN_OPTIONS", getenv("UBSAN_OPTIONS") != NULL ? getenv("UBSAN_OPTIONS") : "halt_on_error=1", 1);
        char *p_args[] = { "timeout", "--kill-after=5s", "60s", process, NULL };
        result = run(p_args);
        if (result == 0)
        {
            char *c_args[] = { "timeout", "--kill-after=5s", "60s", cli, tool, NULL };
            result = run(c_args);
        }
    }
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    return result == 0 ? 0 : 1;
}
