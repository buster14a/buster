// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Build the profiling and performance readers with CI's Clang flags and publish them under build/performance.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_EXTRA_LIMIT 256

static char root[PATH_MAX];
static char* extra_flags[BUSTER_EXTRA_LIMIT];
static int extra_count;

static void fail_build(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("build: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_build("formatted path or text too long");
    }
}

static bool source_root(const char* candidate)
{
    char path[PATH_MAX];
    struct stat info;
    bool result = false;
    if (candidate != NULL && candidate[0] != 0 && strlen(candidate) < PATH_MAX)
    {
        format_text(path, sizeof(path), "%s/src/buster/tools/dev/performance/main.c", candidate);
        result = stat(path, &info) == 0 && S_ISREG(info.st_mode);
    }
    return result;
}

static bool resolve_root(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    if (source_root(configured))
    {
        format_text(root, sizeof(root), "%s", configured);
        found = true;
    }
    char current[PATH_MAX];
    if (!found && getcwd(current, sizeof(current)) != NULL && source_root(current))
    {
        format_text(root, sizeof(root), "%s", current);
        found = true;
    }
    char executable[PATH_MAX];
    if (!found)
    {
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                if (source_root(executable))
                {
                    format_text(root, sizeof(root), "%s", executable);
                    found = true;
                }
                slash = strrchr(executable, '/');
            }
        }
    }
    return found;
}

static void parse_extra_flags(void)
{
    const char* configured = getenv("BUSTER_PERFORMANCE_CFLAGS");
    char* copy = configured != NULL ? strdup(configured) : NULL;
    if (configured != NULL && configured[0] != 0 && copy == NULL)
    {
        fail_build("out of memory");
    }
    if (copy != NULL)
    {
        char* save = NULL;
        char* token = strtok_r(copy, " \t\r\n", &save);
        while (token != NULL)
        {
            if (extra_count >= BUSTER_EXTRA_LIMIT)
            {
                free(copy);
                fail_build("too many BUSTER_PERFORMANCE_CFLAGS entries");
            }
            extra_flags[extra_count] = strdup(token);
            if (extra_flags[extra_count] == NULL)
            {
                free(copy);
                fail_build("out of memory");
            }
            extra_count += 1;
            token = strtok_r(NULL, " \t\r\n", &save);
        }
        free(copy);
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_command(char* const arguments[])
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_value(raw);
        }
    }
    return result;
}

static void make_directories(const char* path)
{
    char buffer[PATH_MAX];
    if (strlen(path) >= sizeof(buffer))
    {
        fail_build("path too long");
    }
    strcpy(buffer, path);
    for (char* at = buffer + 1; *at != 0; at += 1)
    {
        if (*at == '/')
        {
            *at = 0;
            if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
            {
                fail_build("cannot create %s", buffer);
            }
            *at = '/';
        }
    }
    if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
    {
        fail_build("cannot create %s", buffer);
    }
}

static int compile_tool(const char* source, const char* output, bool gnu_source, bool math)
{
    char* arguments[32 + BUSTER_EXTRA_LIMIT];
    size_t index = 0;
    arguments[index++] = "clang";
    arguments[index++] = "-std=c17";
    if (gnu_source)
    {
        arguments[index++] = "-D_GNU_SOURCE";
    }
    arguments[index++] = "-O2";
    arguments[index++] = "-g";
    arguments[index++] = "-Wall";
    arguments[index++] = "-Wextra";
    arguments[index++] = "-Werror";
    for (int i = 0; i < extra_count; i += 1)
    {
        arguments[index++] = extra_flags[i];
    }
    arguments[index++] = (char*)source;
    if (math)
    {
        arguments[index++] = "-lm";
    }
    arguments[index++] = "-o";
    arguments[index++] = (char*)output;
    arguments[index] = NULL;
    return run_command(arguments);
}

int main(void)
{
    parse_extra_flags();
    int result = 1;
    if (!resolve_root())
    {
        fputs("build: cannot find the source tree; run from the checkout or set BUSTER_SOURCE_ROOT\n", stderr);
    }
    else if (chdir(root) != 0)
    {
        fail_build("cannot enter %s", root);
    }
    else
    {
        make_directories("build/performance");
        static const struct
        {
            const char* source;
            const char* output;
            bool gnu_source;
            bool math;
        } tools[] = {
            { "src/buster/tools/dev/performance/main.c", "build/performance/bmf", true, false },
            { "src/buster/tools/dev/performance/function.c", "build/performance/function", true, false },
            { "src/buster/tools/dev/performance/paired.c", "build/performance/paired", true, true },
            { "src/buster/tools/dev/performance/build_work.c", "build/performance/build-work", true, false },
            { "src/buster/tools/dev/performance/serve.c", "build/performance/serve", false, false },
            { "src/buster/tools/dev/performance/publish.c", "build/performance/publish", true, false },
        };
        result = 0;
        for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]) && result == 0; i += 1)
        {
            result = compile_tool(tools[i].source, tools[i].output, tools[i].gnu_source, tools[i].math);
        }
        struct utsname name;
        if (result == 0 && uname(&name) == 0 && strcmp(name.sysname, "Linux") == 0)
        {
            static const struct
            {
                const char* source;
                const char* output;
            } linux_tools[] = {
                { "src/buster/tools/dev/performance/capture.c", "build/performance/capture" },
                { "src/buster/tools/dev/performance/profile.c", "build/performance/profile" },
                { "src/buster/tools/dev/performance/trace_query.c", "build/performance/trace-query" },
            };
            for (size_t i = 0; i < sizeof(linux_tools) / sizeof(linux_tools[0]) && result == 0; i += 1)
            {
                result = compile_tool(linux_tools[i].source, linux_tools[i].output, true, false);
            }
        }
    }
    for (int i = 0; i < extra_count; i += 1)
    {
        free(extra_flags[i]);
    }
    return result;
}
