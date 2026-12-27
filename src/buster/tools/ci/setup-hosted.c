// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Per-VM hosted setup: verify the handed-off release inputs, install the offline apt closure and pinned tools,
// publish their PATH and environment, and apply the runner's perf policy.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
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
#include <time.h>
#include <unistd.h>

static char root[PATH_MAX];
static char hosted_release_tool[PATH_MAX];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("setup-hosted: path or command too long\n", stderr);
        exit(1);
    }
}

static const char* require_env(const char* name, const char* message)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        fprintf(stderr, "setup-hosted: %s: %s\n", name, message);
        exit(1);
    }
    return value;
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_command(char** arguments, int stderr_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        if (stderr_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            if (fd >= 0)
            {
                (void)dup2(fd, STDERR_FILENO);
                close(fd);
            }
        }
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
            result = status_code(raw);
        }
    }
    return result;
}

static void run_or_exit(char** arguments)
{
    int status = run_command(arguments, -1);
    if (status != 0)
    {
        exit(status);
    }
}

static char* capture_command(char** arguments, int* status_out)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    char* data = NULL;
    size_t length = 0;
    int status = 1;
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 1024;
        data = malloc(capacity);
        ok = data != NULL;
        bool reading = ok;
        while (reading)
        {
            if (length + 1 >= capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
                reading = ok;
            }
            if (reading)
            {
                ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
                if (got > 0)
                {
                    length += (size_t)got;
                }
                else if (got == 0)
                {
                    reading = false;
                }
                else if (errno != EINTR)
                {
                    ok = false;
                    reading = false;
                }
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        status = waited == child ? status_code(raw) : 1;
        if (!ok)
        {
            free(data);
            data = NULL;
            status = 1;
        }
        else
        {
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                data[--length] = 0;
            }
            data[length] = 0;
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    *status_out = status;
    return data;
}

static bool source_file(const char* candidate)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/src/buster/tools/ci/setup-hosted.c", candidate);
    struct stat info;
    return length > 0 && (size_t)length < sizeof(path) && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool resolve_root(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    if (configured != NULL && configured[0] != 0 && source_file(configured))
    {
        format_text(root, sizeof(root), "%s", configured);
        found = true;
    }
    char current[PATH_MAX];
    if (!found && getcwd(current, sizeof(current)) != NULL && source_file(current))
    {
        format_text(root, sizeof(root), "%s", current);
        found = true;
    }
    if (!found)
    {
        char executable[PATH_MAX];
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                if (source_file(executable))
                {
                    format_text(root, sizeof(root), "%s", executable);
                    found = true;
                }
                else
                {
                    slash = strrchr(executable, '/');
                }
            }
        }
    }
    return found;
}

static bool os_is_supported(void)
{
    FILE* file = fopen("/etc/os-release", "r");
    char* line = NULL;
    size_t capacity = 0;
    bool supported = false;
    if (file != NULL)
    {
        ssize_t length = 0;
        while (!supported && (length = getline(&line, &capacity, file)) >= 0)
        {
            if (length > 11 && strncmp(line, "VERSION_ID=", 11) == 0)
            {
                char* value = line + 11;
                char* end = value + strlen(value);
                while (end > value && (end[-1] == '\n' || end[-1] == '\r'))
                {
                    end -= 1;
                }
                *end = 0;
                if ((value[0] == '"' && end > value + 1 && end[-1] == '"') ||
                    (value[0] == '\'' && end > value + 1 && end[-1] == '\''))
                {
                    value += 1;
                    end[-1] = 0;
                }
                supported = strcmp(value, "26.04") == 0;
            }
        }
        free(line);
        fclose(file);
    }
    return supported;
}

static void append_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL && fputs(text, file) >= 0;
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    if (!ok)
    {
        fputs("setup-hosted: cannot append the runner environment\n", stderr);
        exit(1);
    }
}

static void append_line(const char* path, const char* line)
{
    append_text(path, line);
    append_text(path, "\n");
}

static void cleanup_hosted_release(void)
{
    if (hosted_release_tool[0] != 0)
    {
        (void)unlink(hosted_release_tool);
    }
}

static bool compile_hosted_release(void)
{
    char template[PATH_MAX];
    char source[PATH_MAX];
    format_text(template, sizeof(template), "/tmp/setup-hosted-release.XXXXXX");
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/hosted-release.c", root);
    int descriptor = mkstemp(template);
    bool ok = descriptor >= 0;
    if (ok)
    {
        close(descriptor);
        (void)unlink(template);
        char* arguments[] = {
            "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            source, "-o", template, NULL
        };
        ok = run_command(arguments, -1) == 0;
        if (ok)
        {
            format_text(hosted_release_tool, sizeof(hosted_release_tool), "%s", template);
            atexit(cleanup_hosted_release);
        }
        else
        {
            (void)unlink(template);
        }
    }
    return ok;
}

static char* build_and_run_tool(const char* name, const char* argument, int stdout_mode, int* status_out)
{
    char source[PATH_MAX];
    char tool[PATH_MAX];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/%s.c", root, name);
    format_text(tool, sizeof(tool), "/tmp/setup-hosted-%s.XXXXXX", name);
    int descriptor = mkstemp(tool);
    int status = 1;
    char* output = NULL;
    if (descriptor < 0)
    {
        status = 1;
    }
    else
    {
        close(descriptor);
        (void)unlink(tool);
        char* compile_arguments[] = {
            "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", source, "-o", tool, NULL
        };
        status = run_command(compile_arguments, -1);
        if (status == 0)
        {
            char* arguments[] = { tool, (char*)argument, NULL };
            if (stdout_mode == 0)
            {
                status = run_command(arguments, -1);
            }
            else
            {
                output = capture_command(arguments, &status);
            }
        }
        (void)unlink(tool);
    }
    *status_out = status;
    return output;
}

int main(void)
{
    const char* runner_temp = require_env("RUNNER_TEMP", "A private runner temporary directory is required");
    const char* releases = require_env("BUSTER_HOSTED_RELEASES", "Run the hosted-tools handoff action before setup");
    const char* offline = require_env("BUSTER_HOSTED_OFFLINE", "Run the hosted-tools handoff action before setup: it restores the offline inputs");
    struct utsname system_info;
    bool ok = uname(&system_info) == 0 && strcmp(system_info.sysname, "Linux") == 0 &&
              strcmp(system_info.machine, "x86_64") == 0 && os_is_supported() && resolve_root();
    if (!ok)
    {
        exit(1);
    }
    (void)setenv("BUSTER_SOURCE_ROOT", root, 1);
    if (!compile_hosted_release())
    {
        exit(1);
    }
    char* verify_arguments[] = { hosted_release_tool, "verify-once", (char*)releases, NULL };
    run_or_exit(verify_arguments);
    char offline_source[PATH_MAX];
    char offline_tool[PATH_MAX] = { 0 };
    format_text(offline_source, sizeof(offline_source), "%s/src/buster/tools/ci/hosted-offline.c", root);
    format_text(offline_tool, sizeof(offline_tool), "/tmp/setup-hosted-offline.XXXXXX");
    int offline_fd = mkstemp(offline_tool);
    if (offline_fd < 0)
    {
        exit(1);
    }
    close(offline_fd);
    (void)unlink(offline_tool);
    char* compile_offline[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        offline_source, "-o", offline_tool, NULL
    };
    run_or_exit(compile_offline);
    char* apt_arguments[] = { offline_tool, "apt-install", (char*)offline, NULL };
    run_or_exit(apt_arguments);
    (void)unlink(offline_tool);
    char hosted_tools[PATH_MAX];
    format_text(hosted_tools, sizeof(hosted_tools), "%s/buster-hosted-tools", runner_temp);
    long long started = (long long)time(NULL);
    int install_status = 1;
    (void)build_and_run_tool("install-hosted-tools", hosted_tools, 0, &install_status);
    if (install_status != 0)
    {
        exit(install_status);
    }
    printf("hosted-tools: extraction-and-probes seconds=%lld\n", (long long)time(NULL) - started);
    char* version_arguments[] = { hosted_release_tool, "version", "llvm", NULL };
    int status = 1;
    char* version = capture_command(version_arguments, &status);
    if (status != 0 || version == NULL)
    {
        free(version);
        exit(status == 0 ? 1 : status);
    }
    char llvm[PATH_MAX];
    format_text(llvm, sizeof(llvm), "%s/llvm-%s", hosted_tools, version);
    free(version);
    char build_root[PATH_MAX];
    format_text(build_root, sizeof(build_root), "%s/build-tools", hosted_tools);
    status = 1;
    char* build_tools = build_and_run_tool("setup-build-tools", build_root, 1, &status);
    if (status != 0 || build_tools == NULL)
    {
        free(build_tools);
        exit(status == 0 ? 1 : status);
    }
    struct stat info;
    bool library_ok = stat("/usr/lib/x86_64-linux-gnu/libzstd.a", &info) == 0 && S_ISREG(info.st_mode);
    if (!library_ok)
    {
        free(build_tools);
        exit(1);
    }
    const char* github_path = require_env("GITHUB_PATH", "GITHUB_PATH is required");
    const char* github_env = require_env("GITHUB_ENV", "GITHUB_ENV is required");
    char line[PATH_MAX + 64];
    format_text(line, sizeof(line), "%s/bin", hosted_tools);
    append_line(github_path, line);
    format_text(line, sizeof(line), "%s/bin", llvm);
    append_line(github_path, line);
    append_line(github_path, build_tools);
    free(build_tools);
    format_text(line, sizeof(line), "BUSTER_CLANG_RESOURCE_DIR=%s/lib/clang/23", llvm);
    append_line(github_env, line);
    const char* existing_library_path = getenv("LD_LIBRARY_PATH");
    if (existing_library_path != NULL && existing_library_path[0] != 0)
    {
        format_text(line, sizeof(line), "LD_LIBRARY_PATH=%s/lib:%s", llvm, existing_library_path);
    }
    else
    {
        format_text(line, sizeof(line), "LD_LIBRARY_PATH=%s/lib", llvm);
    }
    append_line(github_env, line);
    char* perf_arguments[] = { "perf", "--version", NULL };
    run_or_exit(perf_arguments);
    char* sysctl_arguments[] = {
        "sudo", "sysctl", "-w", "kernel.perf_event_paranoid=-1", "kernel.kptr_restrict=0",
        "kernel.yama.ptrace_scope=0", NULL
    };
    run_or_exit(sysctl_arguments);
    return 0;
}
