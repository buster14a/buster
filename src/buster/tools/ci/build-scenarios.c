// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The reviewed #2040 scenario bundle, version 3 (#5400). Stage it on a hosted runner or before requesting the Benchpress lock.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_BUILD_SCENARIOS_PIN "d4d0573ac678ee0a3f56cd1867aa5d2cc0d4499c"
#define BUSTER_BUILD_SCENARIOS_DIR "docs/measurements/build-scenarios-2040"

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int run(char* const argv[], int stdout_fd, int stderr_fd)
{
    pid_t child = fork();
    int status = 0;
    bool ok = child >= 0;
    if (child == 0)
    {
        bool redirect = true;
        if (stdout_fd != STDOUT_FILENO && dup2(stdout_fd, STDOUT_FILENO) < 0)
        {
            redirect = false;
        }
        if (stderr_fd != STDERR_FILENO && dup2(stderr_fd, STDERR_FILENO) < 0)
        {
            redirect = false;
        }
        if (!redirect)
        {
            _exit(125);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (ok)
    {
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        ok = waited == child;
    }
    int result = 1;
    if (ok)
    {
        result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    }
    return result;
}

static bool absolute_path(const char* input, char* output, size_t capacity)
{
    int count = 0;
    if (input[0] == '/')
    {
        count = snprintf(output, capacity, "%s", input);
    }
    else
    {
        char current[PATH_MAX];
        count = getcwd(current, sizeof(current)) != NULL ? snprintf(output, capacity, "%s/%s", current, input) : -1;
    }
    bool result = count > 0 && (size_t)count < capacity;
    return result;
}

static int compile_fetch_tool(const char* tool)
{
    char* arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        "src/buster/tools/ci/fetch-performance.c", "-o", (char*)tool, NULL
    };
    return run(arguments, STDOUT_FILENO, STDERR_FILENO);
}

int main(int argc, char** argv)
{
    const char* action = argc > 1 ? argv[1] : "";
    int result = 2;
    if (strcmp(action, "stage") == 0 && argc == 3)
    {
        char destination[PATH_MAX];
        struct stat info;
        bool valid = absolute_path(argv[2], destination, sizeof(destination)) && lstat(destination, &info) != 0 && errno == ENOENT && access("src/buster/tools/ci/fetch-performance.c", R_OK) == 0;
        if (valid)
        {
            char tool_directory[] = "/tmp/build-scenarios-fetch.XXXXXX";
            if (mkdtemp(tool_directory) != NULL)
            {
                char tool[PATH_MAX];
                int count = snprintf(tool, sizeof(tool), "%s/fetch-performance", tool_directory);
                result = count > 0 && (size_t)count < sizeof(tool) ? compile_fetch_tool(tool) : 1;
                if (result == 0)
                {
                    char* fetch_args[] = {
                        tool, BUSTER_BUILD_SCENARIOS_PIN, BUSTER_BUILD_SCENARIOS_DIR, destination, NULL
                    };
                    result = run(fetch_args, STDERR_FILENO, STDERR_FILENO);
                }
                (void)nftw(tool_directory, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
                if (result == 0)
                {
                    printf("%s/%s\n", destination, BUSTER_BUILD_SCENARIOS_DIR);
                }
            }
            else
            {
                result = 1;
            }
        }
        else
        {
            fputs("use a new scenario staging directory\n", stderr);
        }
    }
    else if (strcmp(action, "qualify") == 0 && argc == 2)
    {
        char work[] = "/tmp/build-scenarios.XXXXXX";
        if (mkdtemp(work) != NULL)
        {
            char pinned[PATH_MAX];
            char tool[PATH_MAX];
            int count = snprintf(pinned, sizeof(pinned), "%s/pinned", work);
            int tool_count = snprintf(tool, sizeof(tool), "%s/fetch-performance", work);
            if (count > 0 && (size_t)count < sizeof(pinned) && tool_count > 0 && (size_t)tool_count < sizeof(tool))
            {
                result = compile_fetch_tool(tool);
                if (result == 0)
                {
                    char* fetch_args[] = {
                        tool, BUSTER_BUILD_SCENARIOS_PIN, BUSTER_BUILD_SCENARIOS_DIR, pinned, NULL
                    };
                    result = run(fetch_args, STDOUT_FILENO, STDERR_FILENO);
                }
                if (result == 0)
                {
                    char script[PATH_MAX];
                    count = snprintf(script, sizeof(script), "%s/%s/test.sh", pinned, BUSTER_BUILD_SCENARIOS_DIR);
                    if (count > 0 && (size_t)count < sizeof(script))
                    {
                        char* test_args[] = { "bash", script, NULL };
                        result = run(test_args, STDOUT_FILENO, STDERR_FILENO);
                    }
                    else
                    {
                        result = 1;
                    }
                }
            }
            (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
        }
    }
    else
    {
        fputs("usage: build-scenarios stage NEW_DIRECTORY | qualify\n", stderr);
    }
    return result;
}
