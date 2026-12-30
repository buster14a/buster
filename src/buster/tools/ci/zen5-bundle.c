// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hosted preparation and fail-closed transport and installation of measurement inputs (#2035).
// This is separate from the vector correctness product. See docs/ci-builds.md.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_ZEN5_STAGING_HEADROOM (UINT64_C(64) * 1024 * 1024)
#define BUSTER_ZEN5_ARCHIVE_CHUNK (UINT64_C(24) * 1024 * 1024)
#define BUSTER_ZEN5_MEMORY_HEADROOM (UINT64_C(4) * 1024 * 1024 * 1024)

static char root[4096];
static char source_root[4096];
static char work[4096];
static char publication[4096];
static char tmpfs_staging[4096];
static char build_directory[4096];
static char helper_path[4096];
static volatile sig_atomic_t stop_signal;
static volatile sig_atomic_t active_group;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("zen5-bundle: path or command too long\n", stderr);
        exit(1);
    }
}

static void remove_tree(const char* path)
{
    if (path != NULL && path[0] != 0)
    {
        DIR* directory = opendir(path);
        if (directory == NULL)
        {
            (void)unlink(path);
        }
        else
        {
            closedir(directory);
            size_t length = strlen(path);
            char* quoted = malloc(length * 4 + 3);
            if (quoted != NULL)
            {
                size_t at = 0;
                quoted[at++] = '\'';
                for (size_t i = 0; i < length; i += 1)
                {
                    if (path[i] == '\'')
                    {
                        memcpy(quoted + at, "'\\''", 4);
                        at += 4;
                    }
                    else
                    {
                        quoted[at++] = path[i];
                    }
                }
                quoted[at++] = '\'';
                quoted[at] = 0;
                char command[8192];
                int written = snprintf(command, sizeof(command), "rm -rf -- %s", quoted);
                free(quoted);
                if (written > 0 && (size_t)written < sizeof(command))
                {
                    int status = system(command);
                    (void)status;
                }
            }
        }
    }
}

static void cleanup_paths(void)
{
    if (publication[0] != 0)
    {
        remove_tree(publication);
        publication[0] = 0;
    }
    if (tmpfs_staging[0] != 0)
    {
        remove_tree(tmpfs_staging);
        tmpfs_staging[0] = 0;
    }
    if (work[0] != 0)
    {
        remove_tree(work);
        work[0] = 0;
    }
}

static int run_status(char** argv, const char* cwd);

static bool fetch_performance_tool(char* tool, size_t capacity)
{
    bool ok = work[0] != 0;
    if (ok)
    {
        format_text(tool, capacity, "%s/fetch-performance", work);
        if (access(tool, X_OK) != 0)
        {
            char source[4096];
            format_text(source, sizeof(source), "%s/src/buster/tools/ci/fetch-performance.c", root);
            char* arguments[] = {
                "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                source, "-o", tool, NULL
            };
            ok = run_status(arguments, NULL) == 0;
        }
    }
    return ok;
}

static bool build_benchmarks_tool(char* tool, size_t capacity)
{
    bool ok = work[0] != 0;
    if (ok)
    {
        format_text(tool, capacity, "%s/build-benchmarks", work);
        if (access(tool, X_OK) != 0)
        {
            char source[4096];
            format_text(source, sizeof(source), "%s/src/buster/tools/ci/build-benchmarks.c", root);
            char* arguments[] = {
                "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                source, "-o", tool, NULL
            };
            ok = run_status(arguments, NULL) == 0;
        }
    }
    return ok;
}

static bool build_ci_tool(const char* name, char* tool, size_t capacity)
{
    bool ok = work[0] != 0;
    if (ok)
    {
        format_text(tool, capacity, "%s/%s", work, name);
        if (access(tool, X_OK) != 0)
        {
            char source[4096];
            format_text(source, sizeof(source), "%s/src/buster/tools/ci/%s.c", root, name);
            char* arguments[] = {
                "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                source, "-o", tool, NULL
            };
            ok = run_status(arguments, NULL) == 0;
        }
    }
    return ok;
}

static void finish_all(int status)
{
    int result = status;
    if (build_directory[0] != 0)
    {
        char tool[4096];
        char control_env[4096 + 64];
        bool ok = build_benchmarks_tool(tool, sizeof(tool)) &&
                  snprintf(control_env, sizeof(control_env), "BUSTER_BUILD_BENCHMARKS_CONTROL=%s", root) > 0;
        char* arguments[] = { "env", control_env, tool, "--source-root", source_root, "cleanup", build_directory, NULL };
        pid_t child = ok ? fork() : -1;
        if (child == 0)
        {
            execvp(arguments[0], arguments);
            _exit(127);
        }
        if (child > 0)
        {
            int child_status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(child, &child_status, 0);
            }
            while (waited < 0 && errno == EINTR);
            if (waited != child || !WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)
            {
                result = 1;
            }
        }
        else
        {
            result = 1;
        }
        build_directory[0] = 0;
    }
    cleanup_paths();
    exit(result == 0 ? 0 : result);
}

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("zen5-bundle: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    finish_all(1);
}

static void fail_status(int status)
{
    finish_all(status == 0 ? 1 : status);
}

static const char* require_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        fail_status(1);
    }
    return value;
}

static const char* env_or_empty(const char* name)
{
    const char* value = getenv(name);
    return value != NULL ? value : "";
}

static char* shell_quote(const char* value)
{
    size_t length = strlen(value);
    char* quoted = malloc(length * 4 + 3);
    if (quoted == NULL)
    {
        fail_status(1);
    }
    size_t at = 0;
    quoted[at++] = '\'';
    for (size_t i = 0; i < length; i += 1)
    {
        if (value[i] == '\'')
        {
            memcpy(quoted + at, "'\\''", 4);
            at += 4;
        }
        else
        {
            quoted[at++] = value[i];
        }
    }
    quoted[at++] = '\'';
    quoted[at] = 0;
    return quoted;
}

static bool valid_digits(const char* value, size_t max_length, bool nonzero)
{
    size_t length = strlen(value);
    bool valid = length >= 1 && length <= max_length && (!nonzero || value[0] != '0');
    for (size_t i = 0; valid && i < length; i += 1)
    {
        valid = value[i] >= '0' && value[i] <= '9';
    }
    return valid;
}

static bool valid_hex(const char* value, size_t length)
{
    bool valid = strlen(value) == length;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        valid = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    return valid;
}

static void trim_newlines(char* value)
{
    if (value != NULL)
    {
        size_t length = strlen(value);
        while (length > 0 && (value[length - 1] == '\n' || value[length - 1] == '\r'))
        {
            length -= 1;
        }
        value[length] = 0;
    }
}

static int run_io(char** argv, const char* cwd, const char* stdin_path, const char* stdout_path, const char* stderr_path, bool stderr_to_stdout, char** out, size_t* out_len)
{
    int result = 1;
    if (out != NULL)
    {
        *out = NULL;
    }
    if (out_len != NULL)
    {
        *out_len = 0;
    }
    int output_pipe[2] = { -1, -1 };
    bool piped = out != NULL;
    if (!piped || pipe(output_pipe) == 0)
    {
    pid_t child = fork();
    if (child == 0)
    {
        (void)setpgid(0, 0);
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(127);
        }
        if (stdin_path != NULL)
        {
            int descriptor = open(stdin_path, O_RDONLY);
            if (descriptor < 0 || dup2(descriptor, STDIN_FILENO) < 0)
            {
                _exit(127);
            }
            close(descriptor);
        }
        int output_fd = -1;
        if (piped)
        {
            close(output_pipe[0]);
            if (dup2(output_pipe[1], STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            close(output_pipe[1]);
        }
        else if (stdout_path != NULL && strcmp(stdout_path, "/dev/null") != 0)
        {
            output_fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (output_fd < 0 || dup2(output_fd, STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            if (stderr_to_stdout && dup2(output_fd, STDERR_FILENO) < 0)
            {
                _exit(127);
            }
            close(output_fd);
        }
        else if (stdout_path != NULL)
        {
            output_fd = open("/dev/null", O_WRONLY);
            if (output_fd < 0 || dup2(output_fd, STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            if (stderr_to_stdout && dup2(output_fd, STDERR_FILENO) < 0)
            {
                _exit(127);
            }
            close(output_fd);
        }
        if (stderr_path != NULL)
        {
            int error_fd = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (error_fd < 0 || dup2(error_fd, STDERR_FILENO) < 0)
            {
                _exit(127);
            }
            close(error_fd);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (child > 0)
    {
        (void)setpgid(child, child);
        active_group = (sig_atomic_t)child;
        if (piped)
        {
            close(output_pipe[1]);
        }
        char* buffer = NULL;
        size_t length = 0;
        size_t capacity = 0;
        if (piped)
        {
            bool reading = true;
            while (reading)
            {
                if (capacity - length < 4096)
                {
                    size_t next = capacity == 0 ? 8192 : capacity * 2;
                    char* grown = realloc(buffer, next);
                    if (grown == NULL)
                    {
                        reading = false;
                    }
                    else
                    {
                        buffer = grown;
                        capacity = next;
                    }
                }
                if (reading)
                {
                    ssize_t got = read(output_pipe[0], buffer + length, capacity - length - 1);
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
                        reading = false;
                    }
                }
            }
            close(output_pipe[0]);
            if (buffer == NULL)
            {
                buffer = calloc(1, 1);
            }
            else
            {
                buffer[length] = 0;
            }
        }
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR && stop_signal == 0);
        if ((waited < 0 || stop_signal != 0) && active_group > 0)
        {
            (void)kill(-((pid_t)active_group), SIGTERM);
            do
            {
                waited = waitpid(child, &status, 0);
            }
            while (waited < 0 && errno == EINTR);
        }
        active_group = 0;
        if (waited == child)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
        }
        if (piped)
        {
            *out = buffer;
            if (out_len != NULL)
            {
                *out_len = length;
            }
        }
        if (stop_signal != 0)
        {
            finish_all(128 + (int)stop_signal);
        }
    }
    else
    {
        if (piped)
        {
            close(output_pipe[0]);
            close(output_pipe[1]);
        }
    }
    }
    return result;
}

static int run_status(char** argv, const char* cwd)
{
    return run_io(argv, cwd, NULL, NULL, NULL, false, NULL, NULL);
}

static char* run_value(int* status, char** argv, const char* cwd, const char* stdin_path, const char* stderr_path)
{
    char* out = NULL;
    size_t length = 0;
    int code = run_io(argv, cwd, stdin_path, NULL, stderr_path, false, &out, &length);
    if (status != NULL)
    {
        *status = code;
    }
    if (out == NULL)
    {
        out = strdup("");
    }
    else
    {
        trim_newlines(out);
    }
    return out;
}

static int run_command_argv(char** argv, const char* cwd, const char* stdin_path, const char* stdout_path, const char* stderr_path, bool stderr_to_stdout)
{
    return run_io(argv, cwd, stdin_path, stdout_path, stderr_path, stderr_to_stdout, NULL, NULL);
}

static int bash_status(const char* command, const char* stdin_path, const char* stdout_path, const char* stderr_path)
{
    char* arguments[] = { "bash", "-c", (char*)command, NULL };
    return run_command_argv(arguments, NULL, stdin_path, stdout_path, stderr_path, false);
}

static bool exists_path(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static bool is_regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool is_executable_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) && access(path, X_OK) == 0;
}

static bool is_directory(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool mkdir_p(const char* path)
{
    char buffer[4096];
    bool ok = strlen(path) < sizeof(buffer);
    if (ok)
    {
        strcpy(buffer, path);
        size_t length = strlen(buffer);
        for (size_t i = 1; ok && i <= length; i += 1)
        {
            if (i == length || buffer[i] == '/')
            {
                char saved = buffer[i];
                buffer[i] = 0;
                if (buffer[0] != 0 && mkdir(buffer, 0755) != 0 && errno != EEXIST)
                {
                    ok = false;
                }
                else if (buffer[0] != 0 && !is_directory(buffer))
                {
                    ok = false;
                }
                buffer[i] = saved;
            }
        }
    }
    return ok;
}

static void dirname_of(const char* path, char* out, size_t capacity)
{
    format_text(out, capacity, "%s", path);
    char* slash = strrchr(out, '/');
    if (slash == NULL)
    {
        strcpy(out, ".");
    }
    else if (slash == out)
    {
        slash[1] = 0;
    }
    else
    {
        *slash = 0;
    }
}

static const char* basename_of(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool copy_file(const char* source, const char* destination)
{
    FILE* input = fopen(source, "rb");
    FILE* output = input != NULL ? fopen(destination, "wb") : NULL;
    bool ok = input != NULL && output != NULL;
    unsigned char chunk[65536];
    while (ok)
    {
        size_t got = fread(chunk, 1, sizeof(chunk), input);
        if (got != 0 && fwrite(chunk, 1, got, output) != got)
        {
            ok = false;
        }
        if (got < sizeof(chunk))
        {
            ok = ok && !ferror(input);
            break;
        }
    }
    if (input != NULL && fclose(input) != 0)
    {
        ok = false;
    }
    if (output != NULL && fclose(output) != 0)
    {
        ok = false;
    }
    return ok;
}

static bool hash_file(const char* path, char out[65])
{
    char* arguments[] = { "sha256sum", (char*)path, NULL };
    int status = 1;
    char* value = run_value(&status, arguments, NULL, NULL, NULL);
    bool ok = status == 0 && strlen(value) >= 64;
    if (ok)
    {
        memcpy(out, value, 64);
        out[64] = 0;
    }
    else
    {
        out[0] = 0;
    }
    free(value);
    return ok;
}

static bool field_value(const char* path, const char* key, char* out, size_t capacity)
{
    FILE* file = fopen(path, "r");
    bool ok = file != NULL && capacity > 0;
    size_t count = 0;
    if (ok)
    {
        char* line = NULL;
        size_t line_capacity = 0;
        ssize_t got = 0;
        while ((got = getline(&line, &line_capacity, file)) >= 0)
        {
            size_t length = (size_t)got;
            while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            {
                length -= 1;
            }
            const char* tab = memchr(line, '\t', length);
            size_t key_length = tab != NULL ? (size_t)(tab - line) : length;
            if (key_length == strlen(key) && memcmp(line, key, key_length) == 0)
            {
                count += 1;
                if (count == 1)
                {
                    const char* start = tab != NULL ? tab + 1 : line + length;
                    const char* end = start;
                    while (end < line + length && *end != '\t')
                    {
                        end += 1;
                    }
                    size_t value_length = (size_t)(end - start);
                    if (value_length >= capacity)
                    {
                        ok = false;
                    }
                    else
                    {
                        memcpy(out, start, value_length);
                        out[value_length] = 0;
                    }
                }
            }
        }
        free(line);
        fclose(file);
    }
    return ok && count == 1;
}

static void field_required(const char* path, const char* key, char* out, size_t capacity)
{
    if (!field_value(path, key, out, capacity))
    {
        die("missing or duplicate identity field %s", key);
    }
}

static void resolve_prefix(void)
{
    bool resolved = false;
    const char* override = getenv("ZEN5_BUNDLE_ROOT");
    if (override != NULL && override[0] != 0 && realpath(override, root) != NULL)
    {
        resolved = true;
    }
    if (!resolved)
    {
        char self[4096];
        ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (length > 0 && (size_t)length < sizeof(self))
        {
            self[length] = 0;
            const char* marker = "/src/buster/tools/ci/";
            char* last = NULL;
            char* scan = self;
            for (char* found = strstr(scan, marker); found != NULL; found = strstr(scan, marker))
            {
                last = found;
                scan = found + 1;
            }
            if (last != NULL && last > self)
            {
                char candidate[4096];
                size_t prefix = (size_t)(last - self);
                if (prefix < sizeof(candidate))
                {
                    memcpy(candidate, self, prefix);
                    candidate[prefix] = 0;
                    char tools[4096];
                    format_text(tools, sizeof(tools), "%s/src/buster/tools/ci", candidate);
                    if (is_directory(tools) && realpath(candidate, root) != NULL)
                    {
                        resolved = true;
                    }
                }
            }
        }
    }
    if (!resolved && getcwd(root, sizeof(root)) == NULL)
    {
        fail_status(1);
    }
    format_text(source_root, sizeof(source_root), "%s", root);
}

static void signal_handler(int number)
{
    stop_signal = number;
    if (active_group > 0)
    {
        (void)kill(-((pid_t)active_group), SIGTERM);
    }
}

static bool available_space(const char* path, uint64_t* bytes)
{
    char* arguments[] = { "df", "-B1", "--output=avail", "--", (char*)path, NULL };
    int status = 1;
    char* output = run_value(&status, arguments, NULL, NULL, NULL);
    bool ok = status == 0 && output != NULL;
    uint64_t value = 0;
    if (ok)
    {
        const char* line = output;
        int index = 0;
        bool found = false;
        while (*line != 0 && !found)
        {
            const char* newline = strchr(line, '\n');
            size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
            index += 1;
            if (index == 2)
            {
                char token[128];
                size_t at = 0;
                while (at < length && line[at] != ' ' && line[at] != '\t' && at + 1 < sizeof(token))
                {
                    token[at] = line[at];
                    at += 1;
                }
                token[at] = 0;
                found = valid_digits(token, 20, false);
                if (found)
                {
                    value = strtoull(token, NULL, 10);
                }
            }
            if (newline == NULL)
            {
                break;
            }
            line = newline + 1;
        }
        ok = found;
    }
    free(output);
    if (!ok)
    {
        die("could not read available space for %s", path);
    }
    *bytes = value;
    return ok;
}

static void check_space(const char* path, uint64_t bytes)
{
    uint64_t available = 0;
    available_space(path, &available);
    uint64_t required = bytes + BUSTER_ZEN5_STAGING_HEADROOM;
    if (available < required)
    {
        die("%s has %llu free bytes; staging needs %llu bytes including runner headroom", path, (unsigned long long)available, (unsigned long long)required);
    }
}

static void check_staging_space(const char* spool, uint64_t spool_bytes, const char* destination, uint64_t destination_bytes)
{
    struct stat spool_info;
    struct stat destination_info;
    if (stat(spool, &spool_info) != 0 || stat(destination, &destination_info) != 0)
    {
        fail_status(1);
    }
    if (spool_info.st_dev == destination_info.st_dev)
    {
        check_space(spool, spool_bytes + destination_bytes);
    }
    else
    {
        check_space(spool, spool_bytes);
        check_space(destination, destination_bytes);
    }
}

static uint64_t read_available_memory(void)
{
    char* arguments[] = {
        "awk", "/^MemAvailable:/ { printf \"%.0f\\n\", $2 * 1024 }", "/proc/meminfo", NULL
    };
    int status = 1;
    char* output = run_value(&status, arguments, NULL, NULL, NULL);
    bool ok = status == 0 && output != NULL && valid_digits(output, 20, false);
    uint64_t memory = ok ? strtoull(output, NULL, 10) : 0;
    free(output);
    if (!ok)
    {
        die("could not read memory available for runtime staging");
    }
    return memory;
}

static void stage_on_tmpfs(const char* purpose, uint64_t bytes)
{
    char* find_arguments[] = { "findmnt", "-rn", "-o", "FSTYPE,OPTIONS", "--target", "/tmp", NULL };
    int status = 1;
    char* output = run_value(&status, find_arguments, NULL, NULL, NULL);
    bool ok = status == 0 && output != NULL && output[0] != 0;
    char filesystem[256] = { 0 };
    char options[4096] = { 0 };
    if (ok)
    {
        const char* newline = strchr(output, '\n');
        size_t length = newline != NULL ? (size_t)(newline - output) : strlen(output);
        size_t position = 0;
        while (position < length && output[position] != ' ' && output[position] != '\t' && position + 1 < sizeof(filesystem))
        {
            filesystem[position] = output[position];
            position += 1;
        }
        filesystem[position] = 0;
        while (position < length && (output[position] == ' ' || output[position] == '\t'))
        {
            position += 1;
        }
        size_t at = 0;
        while (position < length && at + 1 < sizeof(options))
        {
            options[at++] = output[position++];
        }
        options[at] = 0;
        ok = strcmp(filesystem, "tmpfs") == 0;
    }
    free(output);
    if (!ok)
    {
        die("alternate bundle staging requires tmpfs at /tmp");
    }
    if (strcmp(purpose, "runtime") == 0)
    {
        char wrapped[4112];
        format_text(wrapped, sizeof(wrapped), ",%s,", options);
        if (strstr(wrapped, ",noexec,") != NULL)
        {
            die("alternate runtime staging requires an executable tmpfs at /tmp");
        }
    }
    check_space("/tmp", bytes);
    uint64_t memory = read_available_memory();
    if (memory < bytes + BUSTER_ZEN5_STAGING_HEADROOM + BUSTER_ZEN5_MEMORY_HEADROOM)
    {
        die("insufficient available memory for %s staging on /tmp", purpose);
    }
    char template[128];
    format_text(template, sizeof(template), "/tmp/buster-zen5-%s.XXXXXX", purpose);
    if (mkdtemp(template) == NULL)
    {
        fail_status(1);
    }
    format_text(tmpfs_staging, sizeof(tmpfs_staging), "%s", template);
    fprintf(stderr, "zen5-bundle: using job-owned %s staging at %s\n", purpose, tmpfs_staging);
}

static void ensure_helper(void)
{
    if (work[0] == 0)
    {
        const char* runner = getenv("RUNNER_TEMP");
        const char* base = runner != NULL && runner[0] != 0 ? runner : "/tmp";
        char template[4096];
        format_text(template, sizeof(template), "%s/zen5-bundle.XXXXXX", base);
        if (mkdtemp(template) == NULL)
        {
            fail_status(1);
        }
        format_text(work, sizeof(work), "%s", template);
    }
    format_text(helper_path, sizeof(helper_path), "%s/measurement-bundle", work);
    if (!is_executable_file(helper_path))
    {
        char source[4096];
        format_text(source, sizeof(source), "%s/src/buster/tools/ci/measurement-bundle.c", root);
        char* arguments[] = {
            "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", source, "-o", helper_path, NULL
        };
        int status = run_status(arguments, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
    }
}

static void helper_run(const char* command, const char* first, const char* second)
{
    ensure_helper();
    char* arguments[] = { helper_path, (char*)command, (char*)first, (char*)second, NULL };
    int status = run_status(arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
}

static char* helper_tree_digest(const char* path)
{
    ensure_helper();
    char* arguments[] = { helper_path, "tree-digest", (char*)path, NULL };
    int status = 1;
    char* value = run_value(&status, arguments, NULL, NULL, NULL);
    if (status != 0 || value == NULL || !valid_hex(value, 64))
    {
        free(value);
        fail_status(status == 0 ? 1 : status);
    }
    return value;
}

static void normalize(const char* source, const char* destination)
{
    char* source_quoted = shell_quote(source);
    char* destination_quoted = shell_quote(destination);
    char command[16384];
    format_text(command, sizeof(command),
        "set -euo pipefail; mkdir -p -- %s; cp -RL --preserve=mode,timestamps -- %s/. %s/; "
        "find %s -type d -exec chmod 0755 {} +; "
        "find %s -type f -perm /111 -exec chmod 0755 {} +; "
        "find %s -type f ! -perm /111 -exec chmod 0644 {} +",
        destination_quoted, source_quoted, destination_quoted,
        destination_quoted, destination_quoted, destination_quoted);
    free(source_quoted);
    free(destination_quoted);
    int status = bash_status(command, NULL, NULL, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char* find_arguments[] = { "find", (char*)destination, "!", "-type", "f", "!", "-type", "d", "-print", "-quit", NULL };
    char* special = run_value(&status, find_arguments, NULL, NULL, NULL);
    bool clean = status == 0 && special != NULL && special[0] == 0;
    free(special);
    if (!clean)
    {
        die("unsupported input file in %s", source);
    }
}

static void pack_bundle(const char* bundle, const char* identity, const char* output)
{
    if (exists_path(output))
    {
        die("output already exists: %s", output);
    }
    char parent[4096];
    dirname_of(output, parent, sizeof(parent));
    if (!mkdir_p(parent))
    {
        fail_status(1);
    }
    char template[4096];
    format_text(template, sizeof(template), "%s/.zen5-publication.XXXXXX", parent);
    if (mkdtemp(template) == NULL)
    {
        fail_status(1);
    }
    format_text(publication, sizeof(publication), "%s", template);
    helper_run("seal", bundle, identity);
    helper_run("verify", bundle, identity);
    char bundle_parent[4096];
    dirname_of(bundle, bundle_parent, sizeof(bundle_parent));
    const char* bundle_base = basename_of(bundle);
    char tar_path[4096];
    format_text(tar_path, sizeof(tar_path), "%s/bundle.tar", work);
    char* tar_arguments[] = {
        "tar", "--format=ustar", "--hard-dereference", "--sort=name", "--owner=0", "--group=0",
        "--numeric-owner", "--mtime=@0", "-C", bundle_parent, "-cf", tar_path, (char*)bundle_base, NULL
    };
    int status = run_status(tar_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    ensure_helper();
    char* archive_arguments[] = { helper_path, "archive", tar_path, NULL };
    status = run_status(archive_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char archive_path[4096];
    format_text(archive_path, sizeof(archive_path), "%s/bundle.tar.zst", publication);
    char* zstd_arguments[] = { "zstd", "-q", "-T0", "-3", tar_path, "-o", archive_path, NULL };
    status = run_status(zstd_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char identity_path[4096];
    format_text(identity_path, sizeof(identity_path), "%s/identity.tsv", publication);
    if (!copy_file(identity, identity_path))
    {
        fail_status(1);
    }
    char archive_digest[65];
    char identity_digest[65];
    if (!hash_file(archive_path, archive_digest) || !hash_file(identity_path, identity_digest))
    {
        fail_status(1);
    }
    char* move_arguments[] = { "mv", "-T", "--", publication, (char*)output, NULL };
    status = run_status(move_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    publication[0] = 0;
    char attempt[256];
    field_required(identity, "attempt", attempt, sizeof(attempt));
    const char* output_path = require_env("GITHUB_OUTPUT");
    FILE* file = fopen(output_path, "ab");
    if (file == NULL)
    {
        fail_status(1);
    }
    fprintf(file, "digest=%s\nidentity_digest=%s\nproducer_attempt=%s\n", archive_digest, identity_digest, attempt);
    if (fclose(file) != 0)
    {
        fail_status(1);
    }
}

static bool first_line_equals(const char* path, const char* expected);

static void verify_runtime(const char* builds, const char* digest)
{
    if (!valid_hex(digest, 64))
    {
        die("runtime manifest differs from the successful installation");
    }
    char manifest[4096];
    format_text(manifest, sizeof(manifest), "%s/runtime.sha256", builds);
    char actual[65];
    if (!hash_file(manifest, actual) || strcmp(actual, digest) != 0)
    {
        die("runtime manifest differs from the successful installation");
    }
    char ownership[4096];
    format_text(ownership, sizeof(ownership), "%s/provenance/ownership", builds);
    if (!first_line_equals(ownership, "passed"))
    {
        die("installed runtime has no passed unity fixture ownership provenance");
    }
    char* arguments[] = { "sha256sum", "--check", "--status", manifest, NULL };
    int status = run_status(arguments, NULL);
    if (status != 0)
    {
        die("installed runtime changed or is incomplete");
    }
}

static char* find_in_path(const char* name)
{
    const char* path = getenv("PATH");
    if (path == NULL || path[0] == 0)
    {
        path = "/usr/bin:/bin";
    }
    char* result = NULL;
    const char* start = path;
    bool finished = false;
    while (!finished && result == NULL)
    {
        const char* colon = strchr(start, ':');
        size_t length = colon != NULL ? (size_t)(colon - start) : strlen(start);
        char directory_part[4096];
        if (length == 0)
        {
            strcpy(directory_part, ".");
        }
        else if (length < sizeof(directory_part))
        {
            memcpy(directory_part, start, length);
            directory_part[length] = 0;
        }
        else
        {
            directory_part[0] = 0;
        }
        if (directory_part[0] != 0)
        {
            char candidate[4096];
            format_text(candidate, sizeof(candidate), "%s/%s", directory_part, name);
            if (access(candidate, X_OK) == 0 && !is_directory(candidate))
            {
                result = strdup(candidate);
            }
        }
        if (colon == NULL)
        {
            finished = true;
        }
        else
        {
            start = colon + 1;
        }
    }
    return result;
}

static int compare_names(const void* left, const void* right)
{
    const char* left_name = *(const char* const*)left;
    const char* right_name = *(const char* const*)right;
    return strcmp(left_name, right_name);
}

static bool has_suffix(const char* value, const char* suffix)
{
    size_t value_length = strlen(value);
    size_t suffix_length = strlen(suffix);
    return value_length >= suffix_length && strcmp(value + value_length - suffix_length, suffix) == 0;
}

static char** list_directory_names(const char* directory, const char* suffix, size_t* count)
{
    char** names = NULL;
    size_t items = 0;
    DIR* handle = opendir(directory);
    if (handle != NULL)
    {
        for (struct dirent* entry = readdir(handle); entry != NULL; entry = readdir(handle))
        {
            if (suffix == NULL || has_suffix(entry->d_name, suffix))
            {
                char** grown = realloc(names, (items + 1) * sizeof(char*));
                if (grown == NULL)
                {
                    closedir(handle);
                    *count = 0;
                    fail_status(1);
                }
                names = grown;
                names[items++] = strdup(entry->d_name);
            }
        }
        closedir(handle);
    }
    if (items > 1)
    {
        qsort(names, items, sizeof(char*), compare_names);
    }
    *count = items;
    return names;
}

static void free_names(char** names, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(names[i]);
    }
    free(names);
}

static void download_bundle(const char* name, const char* output)
{
    const char* repository = require_env("GITHUB_REPOSITORY");
    const char* repository_id = require_env("GITHUB_REPOSITORY_ID");
    const char* run = require_env("GITHUB_RUN_ID");
    const char* head = require_env("GITHUB_SHA");
    bool identity_ok = strcmp(repository, "buster14a/buster") == 0 && strcmp(repository_id, "1421805693") == 0 &&
                       valid_digits(run, 16, true) && strlen(name) > strlen("zen5-bundle-") + strlen(run) + 1 &&
                       strncmp(name, "zen5-bundle-", 12) == 0 && strncmp(name + 12, run, strlen(run)) == 0 &&
                       name[12 + strlen(run)] == '-';
    if (identity_ok)
    {
        const char* attempt_suffix = name + 12 + strlen(run) + 1;
        identity_ok = valid_digits(attempt_suffix, 19, true);
    }
    if (!identity_ok)
    {
        die("invalid transport identity");
    }
    if (exists_path(output))
    {
        die("download destination already exists");
    }
    const char* runner_temp = require_env("RUNNER_TEMP");
    char template[4096];
    format_text(template, sizeof(template), "%s/zen5-transport.XXXXXX", runner_temp);
    if (mkdtemp(template) == NULL)
    {
        fail_status(1);
    }
    format_text(work, sizeof(work), "%s", template);
    char artifacts_path[4096];
    format_text(artifacts_path, sizeof(artifacts_path), "%s/artifacts.json", work);
    char endpoint[4096];
    format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/artifacts?name=%s&per_page=2", repository, run, name);
    char* gh_arguments[] = { "gh", "api", endpoint, NULL };
    int status = run_command_argv(gh_arguments, NULL, NULL, artifacts_path, NULL, false);
    if (status != 0)
    {
        die("could not list the admitted artifact");
    }
    const char* filter =
        "[.artifacts[] | select(.name == $name and .expired == false and\n"
        " (.workflow_run.id | tostring) == $run and (.workflow_run.repository_id | tostring) == $repository and\n"
        " (.workflow_run.head_repository_id | tostring) == $repository and .workflow_run.head_sha == $sha)] |\n"
        "if length == 1 then .[0] | [.id, .size_in_bytes, .digest] | @tsv else error(\"missing unique artifact for admitted run\") end\n";
    char* jq_arguments[] = {
        "jq", "-er", "--arg", "name", (char*)name, "--arg", "sha", (char*)head, "--arg", "run", (char*)run,
        "--arg", "repository", (char*)repository_id, (char*)filter, artifacts_path, NULL
    };
    int artifact_status = 1;
    char* artifact = run_value(&artifact_status, jq_arguments, NULL, NULL, NULL);
    if (artifact_status != 0 || artifact == NULL || artifact[0] == 0)
    {
        free(artifact);
        die("admitted artifact is missing or ambiguous");
    }
    char* first_tab = strchr(artifact, '\t');
    char* second_tab = first_tab != NULL ? strchr(first_tab + 1, '\t') : NULL;
    bool fields_ok = first_tab != NULL && second_tab != NULL;
    char id[64] = { 0 };
    char size_text[64] = { 0 };
    char digest[128] = { 0 };
    if (fields_ok)
    {
        size_t id_length = (size_t)(first_tab - artifact);
        size_t size_length = (size_t)(second_tab - (first_tab + 1));
        size_t digest_length = strlen(second_tab + 1);
        fields_ok = id_length != 0 && id_length < sizeof(id) && size_length != 0 && size_length < sizeof(size_text) &&
                    digest_length < sizeof(digest);
        if (fields_ok)
        {
            memcpy(id, artifact, id_length);
            id[id_length] = 0;
            memcpy(size_text, first_tab + 1, size_length);
            size_text[size_length] = 0;
            memcpy(digest, second_tab + 1, digest_length);
            digest[digest_length] = 0;
        }
    }
    free(artifact);
    bool digest_ok = fields_ok && strncmp(digest, "sha256:", 7) == 0 && valid_hex(digest + 7, 64);
    if (!fields_ok || !valid_digits(id, 19, true) || !valid_digits(size_text, 11, true) || !digest_ok)
    {
        die("artifact lacks its ID, byte size or ZIP digest");
    }
    uint64_t size = strtoull(size_text, NULL, 10);
    if (size > UINT64_C(32) * 1024 * 1024 * 1024)
    {
        die("artifact exceeds the archive size bound");
    }
    char parent[4096];
    dirname_of(output, parent, sizeof(parent));
    if (!mkdir_p(parent))
    {
        fail_status(1);
    }
    char spool[4096];
    format_text(spool, sizeof(spool), "%s", work);
    uint64_t spool_bytes = size + BUSTER_ZEN5_ARCHIVE_CHUNK;
    uint64_t required = spool_bytes;
    struct stat spool_info;
    struct stat parent_info;
    if (stat(spool, &spool_info) != 0 || stat(parent, &parent_info) != 0)
    {
        fail_status(1);
    }
    if (spool_info.st_dev == parent_info.st_dev)
    {
        required += size;
    }
    uint64_t available = 0;
    available_space(spool, &available);
    if (available < required + BUSTER_ZEN5_STAGING_HEADROOM)
    {
        check_space(parent, size);
        fprintf(stderr, "zen5-bundle: %s has %llu free bytes; checking /tmp for transfer staging\n", spool, (unsigned long long)available);
        stage_on_tmpfs("transfer", spool_bytes);
        format_text(spool, sizeof(spool), "%s", tmpfs_staging);
    }
    check_staging_space(spool, spool_bytes, parent, size);
    char zip_path[4096];
    format_text(zip_path, sizeof(zip_path), "%s/artifact.zip", spool);
    char* bsdtar = find_in_path("bsdtar");
    char* unzip = find_in_path("unzip");
    bool use_bsdtar = bsdtar != NULL;
    if (!use_bsdtar && unzip == NULL)
    {
        free(bsdtar);
        free(unzip);
        die("bsdtar or unzip is required for the GitHub artifact ZIP");
    }
    free(bsdtar);
    free(unzip);
    char ranges_path[4096];
    format_text(ranges_path, sizeof(ranges_path), "%s/ranges", work);
    FILE* ranges = fopen(ranges_path, "wb");
    if (ranges == NULL)
    {
        fail_status(1);
    }
    uint64_t index = 0;
    for (uint64_t start = 0; start < size; start += BUSTER_ZEN5_ARCHIVE_CHUNK, index += 1)
    {
        uint64_t end = start + BUSTER_ZEN5_ARCHIVE_CHUNK - 1;
        if (end >= size)
        {
            end = size - 1;
        }
        fprintf(ranges, "%llu %llu %04llu\n", (unsigned long long)start, (unsigned long long)end, (unsigned long long)index);
    }
    if (fclose(ranges) != 0)
    {
        fail_status(1);
    }
    char artifact_endpoint[4096];
    format_text(artifact_endpoint, sizeof(artifact_endpoint), "repos/%s/actions/artifacts/%s/zip", repository, id);
    char environment_endpoint[4096];
    format_text(environment_endpoint, sizeof(environment_endpoint), "BUSTER_ARTIFACT_ENDPOINT=%s", artifact_endpoint);
    char environment_parts[4096];
    format_text(environment_parts, sizeof(environment_parts), "BUSTER_ARTIFACT_PARTS=%s", spool);
    const char* range_script =
        "start=$1\n"
        "end=$2\n"
        "path=\"$BUSTER_ARTIFACT_PARTS/$3.part\"\n"
        "expected=$((end - start + 1))\n"
        "if ! gh api -H \"Range: bytes=$start-$end\" \"$BUSTER_ARTIFACT_ENDPOINT\" 2> \"$path.error\" |\n"
        "     head -c \"$((expected + 1))\" > \"$path\" || [[ \"$(stat -c %s \"$path\")\" -ne \"$expected\" ]]; then\n"
        "    printf \"zen5-bundle: artifact range %s-%s failed or returned an incorrect size\\n\" \"$start\" \"$end\" >&2\n"
        "    exit 1\n"
        "fi\n";
    char* xargs_arguments[] = {
        "env", environment_endpoint, environment_parts, "xargs", "-P", "16", "-n", "3",
        "bash", "-euo", "pipefail", "-c", (char*)range_script, "zen5-range", NULL
    };
    status = run_command_argv(xargs_arguments, NULL, ranges_path, NULL, NULL, false);
    if (status != 0)
    {
        die("artifact ranges are incomplete");
    }
    size_t part_count = 0;
    char** parts = list_directory_names(spool, ".part", &part_count);
    FILE* assembled = fopen(zip_path, "wb");
    if (assembled == NULL)
    {
        free_names(parts, part_count);
        fail_status(1);
    }
    bool assembled_ok = true;
    for (size_t i = 0; i < part_count && assembled_ok; i += 1)
    {
        char part_path[4096];
        format_text(part_path, sizeof(part_path), "%s/%s", spool, parts[i]);
        FILE* part = fopen(part_path, "rb");
        assembled_ok = part != NULL;
        if (part != NULL)
        {
            unsigned char buffer[65536];
            while (assembled_ok)
            {
                size_t got = fread(buffer, 1, sizeof(buffer), part);
                if (got != 0 && fwrite(buffer, 1, got, assembled) != got)
                {
                    assembled_ok = false;
                }
                if (got < sizeof(buffer))
                {
                    assembled_ok = !ferror(part) && assembled_ok;
                    break;
                }
            }
            if (fclose(part) != 0)
            {
                assembled_ok = false;
            }
        }
        if (assembled_ok && unlink(part_path) != 0)
        {
            assembled_ok = false;
        }
    }
    free_names(parts, part_count);
    if (fclose(assembled) != 0)
    {
        assembled_ok = false;
    }
    if (!assembled_ok)
    {
        fail_status(1);
    }
    char assembled_digest[65];
    if (!hash_file(zip_path, assembled_digest) || strcmp(assembled_digest, digest + 7) != 0)
    {
        die("reassembled ZIP differs from GitHub artifact digest");
    }
    char listing_path[4096];
    format_text(listing_path, sizeof(listing_path), "%s/listing", work);
    if (use_bsdtar)
    {
        char* arguments[] = { "bsdtar", "-tf", zip_path, NULL };
        status = run_command_argv(arguments, NULL, NULL, listing_path, NULL, false);
    }
    else
    {
        char* arguments[] = { "unzip", "-Z", "-1", zip_path, NULL };
        status = run_command_argv(arguments, NULL, NULL, listing_path, NULL, false);
    }
    if (status != 0)
    {
        die("cannot read artifact ZIP inventory");
    }
    bool expected_files = false;
    {
        FILE* listing_file = fopen(listing_path, "r");
        char* line = NULL;
        size_t capacity = 0;
        size_t count = 0;
        char* sorted[16] = { 0 };
        if (listing_file != NULL)
        {
            ssize_t got = 0;
            while ((got = getline(&line, &capacity, listing_file)) >= 0)
            {
                while (got > 0 && (line[got - 1] == '\n' || line[got - 1] == '\r'))
                {
                    line[--got] = 0;
                }
                if (count < 16)
                {
                    sorted[count] = strdup(line);
                }
                count += 1;
            }
            free(line);
            fclose(listing_file);
        }
        expected_files = count == 2 && sorted[0] != NULL && sorted[1] != NULL;
        if (expected_files)
        {
            qsort(sorted, 2, sizeof(char*), compare_names);
            expected_files = strcmp(sorted[0], "bundle.tar.zst") == 0 && strcmp(sorted[1], "identity.tsv") == 0;
        }
        for (size_t i = 0; i < count && i < 16; i += 1)
        {
            free(sorted[i]);
        }
    }
    if (!expected_files)
    {
        die("unexpected artifact ZIP inventory");
    }
    char download_template[4096];
    format_text(download_template, sizeof(download_template), "%s/.zen5-download.XXXXXX", parent);
    if (mkdtemp(download_template) == NULL)
    {
        fail_status(1);
    }
    format_text(publication, sizeof(publication), "%s", download_template);
    const char* members[] = { "bundle.tar.zst", "identity.tsv" };
    const char* member_errors[] = { "cannot read bundle archive from ZIP", "cannot read bundle identity from ZIP" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char destination[4096];
        format_text(destination, sizeof(destination), "%s/%s", publication, members[i]);
        if (use_bsdtar)
        {
            char* arguments[] = { "bsdtar", "-xOf", zip_path, (char*)members[i], NULL };
            status = run_command_argv(arguments, NULL, NULL, destination, NULL, false);
        }
        else
        {
            char* arguments[] = { "unzip", "-p", zip_path, (char*)members[i], NULL };
            status = run_command_argv(arguments, NULL, NULL, destination, NULL, false);
        }
        if (status != 0)
        {
            die("%s", member_errors[i]);
        }
    }
    char* move_arguments[] = { "mv", "-T", "--", publication, (char*)output, NULL };
    status = run_status(move_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    publication[0] = 0;
}

static time_t start_time;

static bool first_line_equals(const char* path, const char* expected)
{
    FILE* file = fopen(path, "r");
    bool equal = false;
    if (file != NULL)
    {
        char buffer[4096];
        if (fgets(buffer, sizeof(buffer), file) != NULL)
        {
            size_t length = strlen(buffer);
            while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
            {
                length -= 1;
            }
            buffer[length] = 0;
            equal = strcmp(buffer, expected) == 0;
        }
        fclose(file);
    }
    return equal;
}

static uint64_t du_bytes(char* const* paths, size_t path_count)
{
    char* arguments[16];
    size_t count = 0;
    arguments[count++] = "du";
    arguments[count++] = "-s";
    arguments[count++] = "-B1";
    arguments[count++] = "--";
    for (size_t i = 0; i < path_count && count + 2 < 16; i += 1)
    {
        arguments[count++] = paths[i];
    }
    arguments[count] = NULL;
    int status = 1;
    char* output = run_value(&status, arguments, NULL, NULL, NULL);
    bool ok = status == 0 && output != NULL;
    uint64_t total = 0;
    if (ok)
    {
        const char* line = output;
        while (*line != 0)
        {
            const char* newline = strchr(line, '\n');
            size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
            char token[64];
            size_t at = 0;
            while (at < length && line[at] != ' ' && line[at] != '\t' && at + 1 < sizeof(token))
            {
                token[at] = line[at];
                at += 1;
            }
            token[at] = 0;
            if (!valid_digits(token, 19, false))
            {
                ok = false;
                break;
            }
            total += strtoull(token, NULL, 10);
            if (newline == NULL)
            {
                break;
            }
            line = newline + 1;
        }
    }
    free(output);
    if (!ok)
    {
        fail_status(status == 0 ? 1 : status);
    }
    return total;
}

static void copy_argument_file(const char* source, const char* destination)
{
    char* arguments[] = { "cp", "--", (char*)source, (char*)destination, NULL };
    int status = run_status(arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
}

static void copy_tree(const char* source, const char* destination)
{
    char* arguments[] = { "cp", "-a", "--", (char*)source, (char*)destination, NULL };
    int status = run_status(arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
}

static void copy_required_file(const char* source, const char* destination, bool dereference);

static void activate_verified(const char* bundle, const char* head_root, const char* builds)
{
    char base[256] = { 0 };
    char identity_base[4096];
    format_text(identity_base, sizeof(identity_base), "%s/identity.tsv", bundle);
    field_required(identity_base, "base", base, sizeof(base));
    char head_ownership[4096];
    char base_ownership[4096];
    format_text(head_ownership, sizeof(head_ownership), "%s/records/head-ownership", bundle);
    format_text(base_ownership, sizeof(base_ownership), "%s/records/base-ownership", bundle);
    if (!first_line_equals(head_ownership, "passed"))
    {
        die("head build-tree ownership did not pass");
    }
    if (strcmp(base, "none") != 0 && !first_line_equals(base_ownership, "passed"))
    {
        die("base build-tree ownership did not pass");
    }
    char identity[4096];
    format_text(identity, sizeof(identity), "%s/identity.tsv", bundle);
    char head_commit[256];
    char head_tree[256];
    field_required(identity, "head", head_commit, sizeof(head_commit));
    field_required(identity, "head_tree", head_tree, sizeof(head_tree));
    char* rev_arguments[] = { "git", "-C", (char*)head_root, "rev-parse", "HEAD", "HEAD^{tree}", NULL };
    int rev_status = 1;
    char* revisions = run_value(&rev_status, rev_arguments, NULL, NULL, NULL);
    char expected_head[8192];
    format_text(expected_head, sizeof(expected_head), "%s\n%s", head_commit, head_tree);
    bool head_ok = rev_status == 0 && revisions != NULL && strcmp(revisions, expected_head) == 0;
    free(revisions);
    if (!head_ok)
    {
        die("runtime checkout differs from the verified head");
    }
    char* diff_arguments[] = { "git", "-C", (char*)head_root, "diff", "--quiet", "HEAD", "--", NULL };
    if (run_status(diff_arguments, NULL) != 0)
    {
        die("runtime checkout is modified");
    }
    char harness_path[4096];
    format_text(harness_path, sizeof(harness_path), "%s/harness", bundle);
    char head_build[4096];
    format_text(head_build, sizeof(head_build), "%s/head/build", bundle);
    char* head_build_paths[] = { head_build };
    uint64_t head_bytes = du_bytes(head_build_paths, 1);
    char base_path[4096];
    format_text(base_path, sizeof(base_path), "%s/base", bundle);
    uint64_t runtime_bytes = 0;
    if (strcmp(base, "none") == 0)
    {
        char* resource_paths[] = { harness_path };
        runtime_bytes = du_bytes(resource_paths, 1);
    }
    else
    {
        char* resource_paths[] = { harness_path, base_path };
        runtime_bytes = du_bytes(resource_paths, 2);
    }
    char builds_parent[4096];
    dirname_of(builds, builds_parent, sizeof(builds_parent));
    check_staging_space(head_root, head_bytes, builds_parent, runtime_bytes);
    if (mkdir(builds, 0777) != 0)
    {
        fail_status(1);
    }
    if (strcmp(base, "none") != 0)
    {
        char lookup[512];
        format_text(lookup, sizeof(lookup), "%s^{commit}", base);
        char* exists_arguments[] = { "git", "-C", (char*)head_root, "cat-file", "-e", lookup, NULL };
        if (run_command_argv(exists_arguments, NULL, NULL, "/dev/null", "/dev/null", false) != 0)
        {
            char* fetch_arguments[] = {
                "git", "-C", (char*)head_root, "fetch", "--no-tags", "--no-recurse-submodules", "--depth=1",
                "origin", base, NULL
            };
            int status = run_status(fetch_arguments, NULL);
            if (status != 0)
            {
                fail_status(status);
            }
        }
        char base_checkout[4096];
        format_text(base_checkout, sizeof(base_checkout), "%s/base", builds);
        char* worktree_arguments[] = {
            "git", "-C", (char*)head_root, "worktree", "add", "--quiet", "--detach", "--no-checkout",
            base_checkout, base, NULL
        };
        int status = run_status(worktree_arguments, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
        char base_contents[4096];
        format_text(base_contents, sizeof(base_contents), "%s/.", base_path);
        char* copy_contents[] = { "cp", "-a", "--", base_contents, base_checkout, NULL };
        status = run_status(copy_contents, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
        char* reset_arguments[] = { "git", "-C", base_checkout, "reset", "--quiet", "--mixed", base, NULL };
        status = run_status(reset_arguments, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
        char base_tree[256];
        field_required(identity, "base_tree", base_tree, sizeof(base_tree));
        char* base_rev_arguments[] = { "git", "-C", base_checkout, "rev-parse", "HEAD", "HEAD^{tree}", NULL };
        char* base_revisions = run_value(&status, base_rev_arguments, NULL, NULL, NULL);
        char expected_base[8192];
        format_text(expected_base, sizeof(expected_base), "%s\n%s", base, base_tree);
        bool base_ok = status == 0 && base_revisions != NULL && strcmp(base_revisions, expected_base) == 0;
        free(base_revisions);
        if (!base_ok)
        {
            die("runtime checkout differs from the verified base");
        }
        char* base_diff_arguments[] = { "git", "-C", base_checkout, "diff", "--quiet", "HEAD", "--", NULL };
        if (run_status(base_diff_arguments, NULL) != 0)
        {
            die("runtime base resources differ from the verified checkout");
        }
    }
    char evidence[4096];
    char provenance[4096];
    format_text(evidence, sizeof(evidence), "%s/evidence", builds);
    format_text(provenance, sizeof(provenance), "%s/provenance", builds);
    if (mkdir(evidence, 0777) != 0 || mkdir(provenance, 0777) != 0)
    {
        fail_status(1);
    }
    char preparation_records[4096];
    char verification_records[4096];
    format_text(preparation_records, sizeof(preparation_records), "%s/records/preparation.tsv", bundle);
    format_text(verification_records, sizeof(verification_records), "%s.verification.tsv", bundle);
    copy_argument_file(identity, evidence);
    copy_argument_file(preparation_records, evidence);
    copy_argument_file(verification_records, evidence);
    char ownership_destination[4096];
    format_text(ownership_destination, sizeof(ownership_destination), "%s/ownership", provenance);
    copy_argument_file(head_ownership, ownership_destination);
    if (strcmp(base, "none") != 0)
    {
        char base_ownership_destination[4096];
        format_text(base_ownership_destination, sizeof(base_ownership_destination), "%s/base-ownership", evidence);
        copy_argument_file(base_ownership, base_ownership_destination);
    }
    char capabilities_source[4096];
    char capabilities_binary[4096];
    char capability_include[4096];
    format_text(capabilities_source, sizeof(capabilities_source), "%s/src/buster/tools/ci/zen5-capabilities.c", root);
    format_text(capabilities_binary, sizeof(capabilities_binary), "%s/capabilities", work);
    format_text(capability_include, sizeof(capability_include), "-I%s/src", root);
    char* capability_compile[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", capability_include,
        "-march=x86-64", "-mtune=generic", capabilities_source, "-o", capabilities_binary, NULL
    };
    int status = run_status(capability_compile, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char capabilities_evidence[4096];
    format_text(capabilities_evidence, sizeof(capabilities_evidence), "%s/capabilities.tsv", evidence);
    char* capability_run[] = { capabilities_binary, NULL };
    status = run_command_argv(capability_run, NULL, NULL, capabilities_evidence, NULL, false);
    if (status != 0)
    {
        fail_status(status);
    }
    char budget_source[4096];
    char budget_binary[4096];
    format_text(budget_source, sizeof(budget_source), "%s/src/buster/tools/ci/build-budget.c", root);
    format_text(budget_binary, sizeof(budget_binary), "%s/build-budget", work);
    char* budget_compile[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-march=x86-64", "-mtune=generic",
        budget_source, "-o", budget_binary, NULL
    };
    status = run_status(budget_compile, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    const char* sides[2] = { "head", "base" };
    size_t side_count = strcmp(base, "none") == 0 ? 1 : 2;
    for (size_t i = 0; i < side_count; i += 1)
    {
        const char* side = sides[i];
        char revision[4096];
        if (strcmp(side, "base") == 0)
        {
            format_text(revision, sizeof(revision), "%s/base", builds);
        }
        else
        {
            format_text(revision, sizeof(revision), "%s", head_root);
        }
        char build_dir[4096];
        format_text(build_dir, sizeof(build_dir), "%s/build", revision);
        if (!mkdir_p(build_dir))
        {
            fail_status(1);
        }
        char side_compiler[4096];
        format_text(side_compiler, sizeof(side_compiler), "%s/%s/build/compiler", bundle, side);
        char target[4096];
        format_text(target, sizeof(target), "%s/compiler", build_dir);
        copy_required_file(side_compiler, target, false);
        if (chmod(target, 0755) != 0)
        {
            fail_status(1);
        }
        char side_buster[4096];
        format_text(side_buster, sizeof(side_buster), "%s/%s/build/buster-ld", bundle, side);
        static const char* const side_binaries[] = {
            "buster-ld", "buster-wf", "buster-cc", "wf_gates", "wf_bench"
        };
        for (size_t b = 0; b < sizeof(side_binaries) / sizeof(side_binaries[0]); b += 1)
        {
            format_text(side_buster, sizeof(side_buster), "%s/%s/build/%s", bundle, side, side_binaries[b]);
            char target_binary[4096];
            format_text(target_binary, sizeof(target_binary), "%s/%s", build_dir, side_binaries[b]);
            copy_required_file(side_buster, target_binary, false);
            if (chmod(target_binary, 0755) != 0)
            {
                fail_status(1);
            }
        }
        char* run_arguments[] = {
            "timeout", "--kill-after=5s", "30s", budget_binary, "single", "env", "BUSTER_EXIT_HELPER=0",
            "taskset", "-c", "2", target, "--help", NULL
        };
        status = run_status(run_arguments, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
    }
    copy_tree(harness_path, builds);
    char activation_path[4096];
    format_text(activation_path, sizeof(activation_path), "%s/activation.tsv", evidence);
    FILE* activation = fopen(activation_path, "wb");
    if (activation == NULL)
    {
        fail_status(1);
    }
    fprintf(activation, "activation_seconds\t%lld\n", (long long)(time(NULL) - start_time));
    if (fclose(activation) != 0)
    {
        fail_status(1);
    }
    char* print_arguments[] = { "cat", "--", preparation_records, verification_records, activation_path, NULL };
    status = run_status(print_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char runtime_manifest[4096];
    format_text(runtime_manifest, sizeof(runtime_manifest), "%s/runtime.sha256", work);
    char* builds_quoted = shell_quote(builds);
    char* head_root_quoted = shell_quote(head_root);
    char* manifest_quoted = shell_quote(runtime_manifest);
    char manifest_command[16384];
    format_text(manifest_command, sizeof(manifest_command),
        "set -euo pipefail; { find %s -name .git -prune -o -type f -print0; "
        "for name in compiler buster-ld buster-wf buster-cc wf_gates wf_bench; do printf '%%s\\0' %s/build/\"$name\"; done; } | "
        "LC_ALL=C sort -z | xargs -0 -r sha256sum -- > %s",
        builds_quoted, head_root_quoted, manifest_quoted);
    free(builds_quoted);
    free(head_root_quoted);
    free(manifest_quoted);
    status = bash_status(manifest_command, NULL, NULL, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char runtime_path[4096];
    format_text(runtime_path, sizeof(runtime_path), "%s/runtime.sha256", builds);
    char* manifest_move[] = { "mv", "-T", "--", runtime_manifest, runtime_path, NULL };
    status = run_status(manifest_move, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char runtime_digest[65];
    if (!hash_file(runtime_path, runtime_digest))
    {
        fail_status(1);
    }
    const char* output_path = require_env("GITHUB_OUTPUT");
    FILE* output = fopen(output_path, "ab");
    if (output == NULL)
    {
        fail_status(1);
    }
    fprintf(output, "runtime=%s\nruntime_digest=%s\n", builds, runtime_digest);
    if (fclose(output) != 0)
    {
        fail_status(1);
    }
    const char* env_path = getenv("GITHUB_ENV");
    if (env_path != NULL && env_path[0] != 0)
    {
        FILE* environment = fopen(env_path, "ab");
        if (environment == NULL)
        {
            fail_status(1);
        }
        fprintf(environment, "BUSTER_COMPILER=%s/build/compiler\n", head_root);
        fprintf(environment, "BUSTER_BENCHMARK_BUILDS=%s\nBUSTER_BUNDLE_RUNTIME_DIGEST=%s\n", builds, runtime_digest);
        if (fclose(environment) != 0)
        {
            fail_status(1);
        }
    }
}

static bool parse_decompressed_size(const char* text, char* digits, size_t capacity)
{
    bool found = false;
    size_t matches = 0;
    const char* line = text;
    while (*line != 0)
    {
        const char* newline = strchr(line, '\n');
        size_t length = newline != NULL ? (size_t)(newline - line) : strlen(line);
        const char* prefix = "Decompressed Size: ";
        size_t prefix_length = strlen(prefix);
        if (length > prefix_length + 5 && memcmp(line, prefix, prefix_length) == 0 &&
            memcmp(line + length - 3, " B)", 3) == 0)
        {
            const char* open = memchr(line + prefix_length, '(', length - prefix_length);
            if (open != NULL && open > line + prefix_length && open[-1] == ' ')
            {
                const char* close = line + length - 3;
                size_t digit_length = close > open + 1 ? (size_t)(close - (open + 1)) : 0;
                if (digit_length != 0 && digit_length < capacity)
                {
                    memcpy(digits, open + 1, digit_length);
                    digits[digit_length] = 0;
                    if (valid_digits(digits, 14, true))
                    {
                        matches += 1;
                        found = true;
                    }
                    else
                    {
                        found = false;
                    }
                }
            }
        }
        if (newline == NULL)
        {
            break;
        }
        line = newline + 1;
    }
    return found && matches == 1;
}

static void install_bundle(size_t arg_count, char** arguments)
{
    if (arg_count != 4 && arg_count != 6)
    {
        fail_status(1);
    }
    const char* download = arguments[0];
    const char* digest = arguments[1];
    const char* identity_digest = arguments[2];
    char output[4096];
    format_text(output, sizeof(output), "%s", arguments[3]);
    bool runtime_mode = arg_count == 6;
    const char* head_root = runtime_mode ? arguments[4] : "";
    const char* builds = runtime_mode ? arguments[5] : "";
    if (!valid_hex(digest, 64) || !valid_hex(identity_digest, 64))
    {
        die("producer digests are required");
    }
    if (exists_path(output))
    {
        die("installation destination already exists");
    }
    char archive_file[4096];
    char identity_file[4096];
    format_text(archive_file, sizeof(archive_file), "%s/bundle.tar.zst", download);
    format_text(identity_file, sizeof(identity_file), "%s/identity.tsv", download);
    if (!is_regular_file(archive_file) || !is_regular_file(identity_file))
    {
        die("incomplete download");
    }
    char archive_digest[65];
    char actual_identity_digest[65];
    if (!hash_file(archive_file, archive_digest) || strcmp(archive_digest, digest) != 0)
    {
        die("archive digest differs from successful producer output");
    }
    if (!hash_file(identity_file, actual_identity_digest) || strcmp(actual_identity_digest, identity_digest) != 0)
    {
        die("identity digest differs from successful producer output");
    }
    const char* keys[] = { "repository", "run", "attempt", "head", "base" };
    const char* expected_values[5] = { 0 };
    expected_values[0] = require_env("GITHUB_REPOSITORY_ID");
    expected_values[1] = require_env("GITHUB_RUN_ID");
    expected_values[2] = require_env("BUSTER_BUNDLE_ATTEMPT");
    const char* bundle_head = getenv("BUSTER_BUNDLE_HEAD");
    expected_values[3] = bundle_head != NULL && bundle_head[0] != 0 ? bundle_head : require_env("GITHUB_SHA");
    expected_values[4] = require_env("BUSTER_BUNDLE_BASE");
    for (size_t i = 0; i < 5; i += 1)
    {
        char field[4096];
        if (!field_value(identity_file, keys[i], field, sizeof(field)) || strcmp(field, expected_values[i]) != 0)
        {
            die("bundle %s does not match the admitted request", keys[i]);
        }
    }
    ensure_helper();
    helper_run("verify-identity", identity_file, NULL);
    char size_log[4096];
    format_text(size_log, sizeof(size_log), "%s/zstd-size.log", work);
    char* zstd_arguments[] = { "zstd", "-lv", "--", archive_file, NULL };
    int size_status = 1;
    char* listing = run_value(&size_status, zstd_arguments, NULL, NULL, size_log);
    if (size_status != 0)
    {
        FILE* log = fopen(size_log, "r");
        if (log != NULL)
        {
            char chunk[4096];
            size_t got = 0;
            while ((got = fread(chunk, 1, sizeof(chunk), log)) != 0)
            {
                (void)fwrite(chunk, 1, got, stderr);
            }
            fclose(log);
        }
        free(listing);
        die("could not read the decompressed bundle size");
    }
    char size_text[32] = { 0 };
    bool size_parsed = listing != NULL && parse_decompressed_size(listing, size_text, sizeof(size_text));
    free(listing);
    if (!size_parsed)
    {
        die("bundle has no bounded decompressed size");
    }
    uint64_t tar_bytes = strtoull(size_text, NULL, 10);
    char parent[4096];
    dirname_of(output, parent, sizeof(parent));
    if (!mkdir_p(parent))
    {
        fail_status(1);
    }
    if (runtime_mode)
    {
        uint64_t available = 0;
        available_space(parent, &available);
        if (available < tar_bytes + BUSTER_ZEN5_STAGING_HEADROOM)
        {
            fprintf(stderr, "zen5-bundle: %s has %llu free bytes; checking /tmp for runtime staging\n", parent, (unsigned long long)available);
            stage_on_tmpfs("runtime", tar_bytes);
            format_text(parent, sizeof(parent), "%s", tmpfs_staging);
            format_text(output, sizeof(output), "%s/installed", parent);
        }
    }
    check_space(parent, tar_bytes);
    ensure_helper();
    const char* verify_script = "zstd -q -dc -- \"$1\" | \"$2\" archive - \"$3\"";
    char* verify_arguments[] = {
        "bash", "-euo", "pipefail", "-c", (char*)verify_script, "zen5-verify", archive_file, helper_path, size_text, NULL
    };
    int status = run_status(verify_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char publication_template[4096];
    format_text(publication_template, sizeof(publication_template), "%s/.zen5-installation.XXXXXX", parent);
    if (mkdtemp(publication_template) == NULL)
    {
        fail_status(1);
    }
    format_text(publication, sizeof(publication), "%s", publication_template);
    const char* extract_script = "zstd -q -dc -- \"$1\" | tar -xf - -C \"$2\" --ignore-zeros --no-same-owner --same-permissions";
    char* extract_arguments[] = {
        "bash", "-euo", "pipefail", "-c", (char*)extract_script, "zen5-extract", archive_file, publication, NULL
    };
    status = run_status(extract_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char extracted_bundle[4096];
    format_text(extracted_bundle, sizeof(extracted_bundle), "%s/bundle", publication);
    helper_run("verify", extracted_bundle, identity_file);
    char* move_arguments[] = { "mv", "-T", "--", extracted_bundle, output, NULL };
    status = run_status(move_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    remove_tree(publication);
    publication[0] = 0;
    char verification_path[4096];
    format_text(verification_path, sizeof(verification_path), "%s.verification.tsv", output);
    FILE* verification = fopen(verification_path, "wb");
    if (verification == NULL)
    {
        fail_status(1);
    }
    fprintf(verification, "verification_seconds\t%lld\narchive_sha256\t%s\n", (long long)(time(NULL) - start_time), digest);
    if (fclose(verification) != 0)
    {
        fail_status(1);
    }
    if (runtime_mode)
    {
        activate_verified(output, head_root, builds);
    }
    else
    {
        const char* output_path = require_env("GITHUB_OUTPUT");
        FILE* output_file = fopen(output_path, "ab");
        if (output_file == NULL)
        {
            fail_status(1);
        }
        fprintf(output_file, "installed=%s\n", output);
        if (fclose(output_file) != 0)
        {
            fail_status(1);
        }
    }
}

static void copy_required_file(const char* source, const char* destination, bool dereference)
{
    char* arguments[6];
    size_t count = 0;
    arguments[count++] = "cp";
    if (dereference)
    {
        arguments[count++] = "-L";
    }
    arguments[count++] = "--";
    arguments[count++] = (char*)source;
    arguments[count++] = (char*)destination;
    arguments[count] = NULL;
    int status = run_status(arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
}

static void snapshot_sysroot(const char* destination, const char* record)
{
    int status = 1;
    char* triple_arguments[] = { "gcc", "-dumpmachine", NULL };
    char* triple = run_value(&status, triple_arguments, NULL, NULL, NULL);
    if (status != 0 || triple == NULL)
    {
        free(triple);
        fail_status(status == 0 ? 1 : status);
    }
    int version_status = 1;
    char* version_arguments[] = { "gcc", "-dumpversion", NULL };
    char* version = run_value(&version_status, version_arguments, NULL, NULL, NULL);
    if (version_status != 0 || version == NULL || strcmp(triple, "x86_64-linux-gnu") != 0 || !valid_digits(version, 10, false))
    {
        die("unsupported hosted GCC sysroot: %s/%s", triple != NULL ? triple : "", version != NULL ? version : "");
    }
    char include_path[4096];
    char gcc_directory[4096];
    char gcc_destination[4096];
    char licenses[4096];
    format_text(include_path, sizeof(include_path), "%s/usr/include", destination);
    format_text(gcc_directory, sizeof(gcc_directory), "%s/usr/include", destination);
    char* mkdir_paths[] = { include_path, NULL };
    (void)mkdir_paths;
    char gcc_base[4096];
    format_text(gcc_base, sizeof(gcc_base), "%s/usr/lib/gcc/%s", destination, triple);
    if (!mkdir_p(gcc_base))
    {
        fail_status(1);
    }
    format_text(gcc_directory, sizeof(gcc_directory), "%s/usr/lib/gcc/%s", destination, triple);
    format_text(gcc_destination, sizeof(gcc_destination), "%s/%s", gcc_directory, version);
    format_text(licenses, sizeof(licenses), "%s/licenses", record);
    if (!mkdir_p(include_path) || !mkdir_p(gcc_destination) || !mkdir_p(licenses))
    {
        fail_status(1);
    }
    char gcc_source[4096];
    format_text(gcc_source, sizeof(gcc_source), "/usr/lib/gcc/%s/%s", triple, version);
    const char* library_files[] = {
        "crtbegin.o", "crtbeginS.o", "crtbeginT.o", "crtend.o", "crtendS.o", "libgcc.a", "libgcc_eh.a"
    };
    for (size_t i = 0; i < sizeof(library_files) / sizeof(library_files[0]); i += 1)
    {
        char source_file[4096];
        char destination_file[4096];
        format_text(source_file, sizeof(source_file), "%s/%s", gcc_source, library_files[i]);
        format_text(destination_file, sizeof(destination_file), "%s/%s", gcc_destination, library_files[i]);
        copy_required_file(source_file, destination_file, true);
    }
    char include_source[4096];
    char include_destination[4096];
    format_text(include_source, sizeof(include_source), "%s/include", gcc_source);
    format_text(include_destination, sizeof(include_destination), "%s/include", gcc_destination);
    normalize(include_source, include_destination);
    char fixed_source[4096];
    char fixed_destination[4096];
    format_text(fixed_source, sizeof(fixed_source), "%s/include-fixed", gcc_source);
    format_text(fixed_destination, sizeof(fixed_destination), "%s/include-fixed", gcc_destination);
    if (is_directory(fixed_source))
    {
        normalize(fixed_source, fixed_destination);
    }
    char record_path[4096];
    char gcc_package[4096];
    format_text(record_path, sizeof(record_path), "%s/sysroot-packages.tsv", record);
    format_text(gcc_package, sizeof(gcc_package), "libgcc-%s-dev", version);
    char* package_arguments[] = {
        "dpkg-query", "-W", "-f", "${Package}\t${Version}\t${Architecture}\n",
        "libc6", "libc6-dev", "linux-libc-dev", gcc_package, NULL
    };
    status = run_command_argv(package_arguments, NULL, NULL, record_path, NULL, false);
    if (status != 0)
    {
        fail_status(status);
    }
    const char* file_packages[] = { "libc6-dev", "linux-libc-dev" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char* list_arguments[] = { "dpkg-query", "-L", (char*)file_packages[i], NULL };
        int list_status = 1;
        char* files = run_value(&list_status, list_arguments, NULL, NULL, NULL);
        if (list_status != 0 || files == NULL)
        {
            free(files);
            fail_status(list_status == 0 ? 1 : list_status);
        }
        char* save = NULL;
        for (char* file = strtok_r(files, "\n", &save); file != NULL; file = strtok_r(NULL, "\n", &save))
        {
            if (file[0] == 0 || !is_regular_file(file))
            {
                continue;
            }
            const char* relative = file[0] == '/' ? file + 1 : file;
            char destination_file[4096];
            format_text(destination_file, sizeof(destination_file), "%s/%s", destination, relative);
            char directory_path[4096];
            char* slash = strrchr(destination_file, '/');
            if (slash != NULL)
            {
                *slash = 0;
                format_text(directory_path, sizeof(directory_path), "%s", destination_file);
                *slash = '/';
            }
            else
            {
                format_text(directory_path, sizeof(directory_path), "%s", destination);
            }
            if (!mkdir_p(directory_path))
            {
                free(files);
                fail_status(1);
            }
            copy_required_file(file, destination_file, true);
        }
        free(files);
    }
    char docs_base[64] = "/usr/share/doc";
    const char* doc_packages[] = { "libc6", "libc6-dev", "linux-libc-dev", gcc_package };
    for (size_t i = 0; i < 4; i += 1)
    {
        char source_doc[4096];
        char destination_doc[4096];
        format_text(source_doc, sizeof(source_doc), "%s/%s", docs_base, doc_packages[i]);
        format_text(destination_doc, sizeof(destination_doc), "%s/%s", licenses, doc_packages[i]);
        if (is_directory(source_doc))
        {
            normalize(source_doc, destination_doc);
        }
    }
    char* destination_quoted = shell_quote(destination);
    char chmod_command[8192];
    format_text(chmod_command, sizeof(chmod_command), "set -euo pipefail; find %s -type f -exec chmod 0644 {} +", destination_quoted);
    free(destination_quoted);
    status = bash_status(chmod_command, NULL, NULL, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char stdio_path[4096];
    char libc_path[4096];
    char libgcc_path[4096];
    format_text(stdio_path, sizeof(stdio_path), "%s/usr/include/stdio.h", destination);
    format_text(libc_path, sizeof(libc_path), "%s/usr/lib/%s/libc.a", destination, triple);
    format_text(libgcc_path, sizeof(libgcc_path), "%s/usr/lib/gcc/%s/%s/libgcc.a", destination, triple, version);
    bool complete = is_regular_file(stdio_path) && is_regular_file(libc_path) && is_regular_file(libgcc_path);
    free(triple);
    free(version);
    if (!complete)
    {
        fail_status(1);
    }
}

static bool write_nul_as_newline(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        for (size_t i = 0; ok && i < length; i += 1)
        {
            int value = data[i] == 0 ? '\n' : (unsigned char)data[i];
            ok = fputc(value, file) != EOF;
        }
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static void snapshot_revision(const char* source, const char* side, const char* destination)
{
    char side_root[4096];
    char side_build[4096];
    char records[4096];
    format_text(side_root, sizeof(side_root), "%s/%s", destination, side);
    format_text(side_build, sizeof(side_build), "%s/build", side_root);
    format_text(records, sizeof(records), "%s/records", destination);
    if (!mkdir_p(side_build))
    {
        fail_status(1);
    }
    char* source_quoted = shell_quote(source);
    char* side_quoted = shell_quote(side_root);
    char command[16384];
    format_text(command, sizeof(command), "set -euo pipefail; git -C %s archive --format=tar HEAD | tar -xf - -C %s", source_quoted, side_quoted);
    int status = bash_status(command, NULL, NULL, NULL);
    if (status != 0)
    {
        free(source_quoted);
        free(side_quoted);
        fail_status(status);
    }
    char* find_arguments[] = { "find", side_root, "!", "-type", "f", "!", "-type", "d", "-print", "-quit", NULL };
    int special_status = 1;
    char* special = run_value(&special_status, find_arguments, NULL, NULL, NULL);
    bool clean = special_status == 0 && special != NULL && special[0] == 0;
    free(special);
    if (!clean)
    {
        free(source_quoted);
        free(side_quoted);
        die("source archive has non-regular resources");
    }
    char* output_arguments[] = { "./build.sh", "print-output", "--config", "Release", NULL };
    int output_status = 1;
    char* binary = run_value(&output_status, output_arguments, source, NULL, NULL);
    if (output_status != 0 || binary == NULL || binary[0] == 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(output_status == 0 ? 1 : output_status);
    }
    char tree[4096];
    dirname_of(binary, tree, sizeof(tree));
    char parent[4096];
    dirname_of(tree, parent, sizeof(parent));
    format_text(tree, sizeof(tree), "%s", parent);
    char regression_source[4096];
    char ownership_binary[4096];
    char ownership_log[4096];
    // Each side's own check, since the base can have another layout than the head (#6269).
    format_text(regression_source, sizeof(regression_source), "%s/src/buster/tools/ci/build_regression.c", source);
    format_text(ownership_binary, sizeof(ownership_binary), "%s/ownership-%s", work, side);
    format_text(ownership_log, sizeof(ownership_log), "%s.log", ownership_binary);
    char* compile_arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-march=x86-64", "-mtune=generic",
        regression_source, "-o", ownership_binary, NULL
    };
    status = run_status(compile_arguments, NULL);
    if (status != 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status);
    }
    const char* ownership_script = "cd -- \"$1\" && exec \"$2\" --ownership-only \"$3\"";
    char* ownership_arguments[] = {
        "bash", "-c", (char*)ownership_script, "bash", (char*)source, ownership_binary, binary, NULL
    };
    status = run_io(ownership_arguments, NULL, NULL, ownership_log, NULL, true, NULL, NULL);
    if (status != 0)
    {
        FILE* log = fopen(ownership_log, "r");
        if (log != NULL)
        {
            char chunk[4096];
            size_t got = 0;
            while ((got = fread(chunk, 1, sizeof(chunk), log)) != 0)
            {
                (void)fwrite(chunk, 1, got, stderr);
            }
            fclose(log);
        }
        free(binary);
        free(source_quoted);
        free(side_quoted);
        die("%s unity fixture ownership check failed", side);
    }
    char ownership_record[4096];
    format_text(ownership_record, sizeof(ownership_record), "%s/%s-ownership", records, side);
    {
        FILE* record = fopen(ownership_record, "wb");
        FILE* log = fopen(ownership_log, "rb");
        if (record == NULL || log == NULL)
        {
            if (record != NULL)
            {
                fclose(record);
            }
            if (log != NULL)
            {
                fclose(log);
            }
            free(binary);
            free(source_quoted);
            free(side_quoted);
            fail_status(1);
        }
        fputs("passed\n", record);
        char chunk[4096];
        size_t got = 0;
        while ((got = fread(chunk, 1, sizeof(chunk), log)) != 0)
        {
            (void)fwrite(chunk, 1, got, record);
        }
        fclose(log);
        if (fclose(record) != 0)
        {
            free(binary);
            free(source_quoted);
            free(side_quoted);
            fail_status(1);
        }
    }
    char compiler_destination[4096];
    format_text(compiler_destination, sizeof(compiler_destination), "%s/compiler", side_build);
    copy_required_file(binary, compiler_destination, false);
    if (chmod(compiler_destination, 0755) != 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(1);
    }
    char binary_directory[4096];
    char buster_source[4096];
    char buster_destination[4096];
    dirname_of(binary, binary_directory, sizeof(binary_directory));
    static const char* const bundle_binaries[] = { "buster-ld", "buster-wf", "buster-cc", "wf_gates", "wf_bench" };
    for (size_t i = 0; i < sizeof(bundle_binaries) / sizeof(bundle_binaries[0]); i += 1)
    {
        format_text(buster_source, sizeof(buster_source), "%s/%s", binary_directory, bundle_binaries[i]);
        if (!is_regular_file(buster_source))
        {
            free(binary);
            free(source_quoted);
            free(side_quoted);
            die("%s build has no %s", side, bundle_binaries[i]);
        }
        format_text(buster_destination, sizeof(buster_destination), "%s/%s", side_build, bundle_binaries[i]);
        copy_required_file(buster_source, buster_destination, false);
        if (chmod(buster_destination, 0755) != 0)
        {
            free(binary);
            free(source_quoted);
            free(side_quoted);
            fail_status(1);
        }
    }
    char configuration_source[4096];
    char configuration_destination[4096];
    format_text(configuration_source, sizeof(configuration_source), "%s/build.sh.configuration", tree);
    format_text(configuration_destination, sizeof(configuration_destination), "%s/%s-configuration", records, side);
    copy_required_file(configuration_source, configuration_destination, false);
    char* flags_arguments[] = { "./build.sh", "print-compile-flags", "--config", "Release", NULL };
    char* flags_data = NULL;
    size_t flags_length = 0;
    status = run_io(flags_arguments, source, NULL, NULL, NULL, false, &flags_data, &flags_length);
    char flags_path[4096];
    format_text(flags_path, sizeof(flags_path), "%s/%s-flags", records, side);
    if (status != 0 || flags_data == NULL || !write_nul_as_newline(flags_path, flags_data, flags_length))
    {
        free(flags_data);
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status == 0 ? 1 : status);
    }
    free(flags_data);
    const char* sysroot = getenv("BUSTER_SYSROOT");
    const char* gcc_toolchain = getenv("BUSTER_GCC_TOOLCHAIN");
    if (sysroot == NULL || gcc_toolchain == NULL)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(1);
    }
    char sysroot_flag[4096];
    char gcc_flag[4096];
    format_text(sysroot_flag, sizeof(sysroot_flag), "--sysroot=%s", sysroot);
    format_text(gcc_flag, sizeof(gcc_flag), "--gcc-toolchain=%s", gcc_toolchain);
    char* flags_text = NULL;
    size_t flags_text_length = 0;
    {
        FILE* flags_file = fopen(flags_path, "rb");
        if (flags_file != NULL)
        {
            fseek(flags_file, 0, SEEK_END);
            long size = ftell(flags_file);
            rewind(flags_file);
            if (size >= 0)
            {
                flags_text = malloc((size_t)size + 1);
                if (flags_text != NULL)
                {
                    flags_text_length = fread(flags_text, 1, (size_t)size, flags_file);
                    flags_text[flags_text_length] = 0;
                }
            }
            fclose(flags_file);
        }
    }
    bool flags_ok = flags_text != NULL;
    bool has_sysroot = false;
    bool has_gcc = false;
    // The Zen 5 version's flags, or -march=znver5 in a tree from before #5827.
    bool has_znver5 = false;
    bool has_native = false;
    if (flags_ok)
    {
        char* save = NULL;
        for (char* line = strtok_r(flags_text, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            has_sysroot = has_sysroot || strcmp(line, sysroot_flag) == 0;
            has_gcc = has_gcc || strcmp(line, gcc_flag) == 0;
            has_znver5 = has_znver5 || strcmp(line, "-mtune=znver5") == 0 || strcmp(line, "-march=znver5") == 0;
            has_native = has_native || strcmp(line, "-march=native") == 0 || strcmp(line, "-mtune=native") == 0;
        }
    }
    free(flags_text);
    if (!has_sysroot)
    {
        die("%s did not honor the explicit sysroot", side);
    }
    if (!has_gcc)
    {
        die("%s did not honor the GCC prefix", side);
    }
    if (!has_znver5)
    {
        die("%s did not select znver5", side);
    }
    if (has_native)
    {
        die("native host flags are not transferable");
    }
    char target_path[4096];
    format_text(target_path, sizeof(target_path), "%s/%s-target", records, side);
    char* sysroot_quoted = shell_quote(sysroot);
    char* gcc_quoted = shell_quote(gcc_toolchain);
    char* target_quoted = shell_quote(target_path);
    format_text(command, sizeof(command),
        "set -euo pipefail; cd %s; mapfile -d '' -t host_flags < <(./build.sh print-host-flags); test \"${#host_flags[@]}\" -gt 0; "
        "clang --target=x86_64-unknown-linux-gnu --sysroot=%s --gcc-toolchain=%s "
        "\"${host_flags[@]}\" -dM -E -x c /dev/null | LC_ALL=C sort > %s",
        source_quoted, sysroot_quoted, gcc_quoted, target_quoted);
    free(sysroot_quoted);
    free(gcc_quoted);
    free(target_quoted);
    status = bash_status(command, NULL, NULL, NULL);
    if (status != 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status);
    }
    char link_inputs_path[4096];
    format_text(link_inputs_path, sizeof(link_inputs_path), "%s/%s-link-inputs", records, side);
    char* ninja_arguments[] = {
        "ninja", "-C", tree, "-f", "build-Release.ninja", "-t", "commands", "compiler", NULL
    };
    status = run_command_argv(ninja_arguments, NULL, NULL, link_inputs_path, NULL, false);
    if (status != 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status);
    }
    char* link_text = NULL;
    size_t link_length = 0;
    {
        FILE* link_file = fopen(link_inputs_path, "rb");
        if (link_file != NULL)
        {
            fseek(link_file, 0, SEEK_END);
            long size = ftell(link_file);
            rewind(link_file);
            if (size >= 0)
            {
                link_text = malloc((size_t)size + 1);
                if (link_text != NULL)
                {
                    link_length = fread(link_text, 1, (size_t)size, link_file);
                    link_text[link_length] = 0;
                }
            }
            fclose(link_file);
        }
    }
    bool link_ok = link_text != NULL && strstr(link_text, sysroot_flag) != NULL;
    free(link_text);
    if (!link_ok)
    {
        die("%s has no recorded sysroot link", side);
        }
    char generated_path[4096];
    format_text(generated_path, sizeof(generated_path), "%s/%s-generated-inputs.sha256", records, side);
    char* generated_quoted = shell_quote(generated_path);
    format_text(command, sizeof(command),
        "set -euo pipefail; (cd %s && find . -type f ! -name '.ninja_log' ! -name '.ninja_deps' -print0 | "
        "LC_ALL=C sort -z | xargs -0 -r -n 64 sha256sum) > %s",
        side_quoted, generated_quoted);
    free(generated_quoted);
    status = bash_status(command, NULL, NULL, NULL);
    if (status != 0)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status);
    }
    char cmake_source[4096];
    char cmake_destination[4096];
    format_text(cmake_source, sizeof(cmake_source), "%s/CMakeCache.txt", tree);
    format_text(cmake_destination, sizeof(cmake_destination), "%s/%s-cmake-cache", records, side);
    copy_required_file(cmake_source, cmake_destination, false);
    char* sources_arguments[] = { "./build.sh", "print-sources", NULL };
    char* sources_data = NULL;
    size_t sources_length = 0;
    status = run_io(sources_arguments, source, NULL, NULL, NULL, false, &sources_data, &sources_length);
    char sources_path[4096];
    format_text(sources_path, sizeof(sources_path), "%s/%s-sources", records, side);
    if (status != 0 || sources_data == NULL || !write_nul_as_newline(sources_path, sources_data, sources_length))
    {
        free(sources_data);
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status == 0 ? 1 : status);
    }
    free(sources_data);
    char source_record_path[4096];
    format_text(source_record_path, sizeof(source_record_path), "%s/%s-source", records, side);
    char* source_revision_arguments[] = { "git", "-C", (char*)source, "rev-parse", "HEAD", "HEAD^{tree}", NULL };
    char* source_revision = NULL;
    size_t source_revision_length = 0;
    status = run_io(source_revision_arguments, NULL, NULL, NULL, NULL, false, &source_revision, &source_revision_length);
    if (status != 0 || source_revision == NULL)
    {
        free(source_revision);
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(status == 0 ? 1 : status);
    }
    FILE* source_record = fopen(source_record_path, "wb");
    bool written = source_record != NULL && fwrite(source_revision, 1, source_revision_length, source_record) == source_revision_length &&
                   fclose(source_record) == 0;
    free(source_revision);
    if (!written)
    {
        free(binary);
        free(source_quoted);
        free(side_quoted);
        fail_status(1);
    }
    free(binary);
    free(source_quoted);
    free(side_quoted);
}

static void read_cpu_model(char* out, size_t capacity)
{
    out[0] = 0;
    FILE* file = fopen("/proc/cpuinfo", "r");
    if (file != NULL)
    {
        char* line = NULL;
        size_t line_capacity = 0;
        ssize_t got = 0;
        while ((got = getline(&line, &line_capacity, file)) >= 0)
        {
            if (strncmp(line, "model name", 10) == 0)
            {
                char* colon = strchr(line, ':');
                if (colon != NULL)
                {
                    char* start = colon + 1;
                    while (*start == ' ' || *start == '\t')
                    {
                        start += 1;
                    }
                    size_t length = strlen(start);
                    while (length > 0 && (start[length - 1] == '\n' || start[length - 1] == '\r' || start[length - 1] == ' ' || start[length - 1] == '\t'))
                    {
                        length -= 1;
                    }
                    if (length < capacity)
                    {
                        memcpy(out, start, length);
                        out[length] = 0;
                    }
                    break;
                }
            }
        }
        free(line);
        fclose(file);
    }
}

static void prepare_campaign(const char* output, const char* base)
{
    const char* runner = require_env("RUNNER_TEMP");
    const char* run_id = require_env("GITHUB_RUN_ID");
    const char* run_attempt = require_env("GITHUB_RUN_ATTEMPT");
    const char* repository_id = require_env("GITHUB_REPOSITORY_ID");
    const char* github_sha = require_env("GITHUB_SHA");
    if (strcmp(repository_id, "1421805693") != 0 || !valid_digits(run_id, 20, true) || !valid_digits(run_attempt, 20, true))
    {
        die("invalid producer identity");
    }
    if (strcmp(base, "none") != 0 && !valid_hex(base, 40))
    {
        die("base must be a full commit or none");
    }
    if (chdir(source_root) != 0)
    {
        fail_status(1);
    }
    char* diff_arguments[] = { "git", "diff", "--quiet", "HEAD", "--", NULL };
    if (run_status(diff_arguments, NULL) != 0)
    {
        die("producer source differs from its commit");
    }
    char* head_arguments[] = { "git", "rev-parse", "HEAD", NULL };
    int head_status = 1;
    char* head = run_value(&head_status, head_arguments, NULL, NULL, NULL);
    char* tree_arguments[] = { "git", "rev-parse", "HEAD^{tree}", NULL };
    int tree_status = 1;
    char* head_tree = run_value(&tree_status, tree_arguments, NULL, NULL, NULL);
    if (head_status != 0 || tree_status != 0 || head == NULL || head_tree == NULL)
    {
        free(head);
        free(head_tree);
        fail_status(1);
    }
    const char* requested_head = getenv("BUSTER_BUNDLE_HEAD");
    if (requested_head == NULL || requested_head[0] == 0)
    {
        requested_head = github_sha;
    }
    if (strcmp(head, requested_head) != 0)
    {
        die("producer is not the requested head");
    }
    char* show_head_arguments[] = { "git", "show", "HEAD:build.sh", NULL };
    int show_status = 1;
    char* head_build = run_value(&show_status, show_head_arguments, NULL, NULL, NULL);
    bool head_contract = show_status == 0 && head_build != NULL && strstr(head_build, "BUSTER_SYSROOT") != NULL;
    free(head_build);
    if (!head_contract)
    {
        die("head predates the explicit sysroot build contract");
    }
    char base_tree[64] = "none";
    if (strcmp(base, "none") != 0)
    {
        char lookup[128];
        format_text(lookup, sizeof(lookup), "%s^{commit}", base);
        char* exists_arguments[] = { "git", "cat-file", "-e", lookup, NULL };
        if (run_command_argv(exists_arguments, NULL, NULL, "/dev/null", "/dev/null", false) != 0)
        {
            char* fetch_arguments[] = {
                "git", "fetch", "--no-tags", "--no-recurse-submodules", "--depth=1", "origin", (char*)base, NULL
            };
            int status = run_status(fetch_arguments, NULL);
            if (status != 0)
            {
                fail_status(status);
            }
        }
        char tree_arg[128];
        format_text(tree_arg, sizeof(tree_arg), "%s^{tree}", base);
        char* base_tree_args[] = { "git", "rev-parse", tree_arg, NULL };
        int base_tree_status = 1;
        char* base_tree_value = run_value(&base_tree_status, base_tree_args, NULL, NULL, NULL);
        if (base_tree_status != 0 || base_tree_value == NULL || strlen(base_tree_value) != 40)
        {
            free(base_tree_value);
            fail_status(1);
        }
        memcpy(base_tree, base_tree_value, 41);
        free(base_tree_value);
        char object[128];
        format_text(object, sizeof(object), "%s:build.sh", base);
        char* show_base_arguments[] = { "git", "show", object, NULL };
        int base_show_status = 1;
        char* base_build = run_value(&base_show_status, show_base_arguments, NULL, NULL, NULL);
        bool base_contract = base_show_status == 0 && base_build != NULL && strstr(base_build, "BUSTER_SYSROOT") != NULL;
        free(base_build);
        if (!base_contract)
        {
            die("base predates the explicit sysroot build contract");
        }
    }
    char template[4096];
    format_text(template, sizeof(template), "%s/zen5-bundle.XXXXXX", runner);
    if (mkdtemp(template) == NULL)
    {
        fail_status(1);
    }
    format_text(work, sizeof(work), "%s", template);
    char bundle[4096];
    format_text(bundle, sizeof(bundle), "%s/bundle", work);
    char records_directory[4096];
    format_text(records_directory, sizeof(records_directory), "%s/records", bundle);
    if (!mkdir_p(records_directory))
    {
        fail_status(1);
    }
    (void)require_env("BUSTER_HOSTED_RELEASES");
    char hosted[4096];
    int status = 0;
    const char* preinstalled = getenv("BUSTER_HOSTED_TOOLS");
    if (preinstalled != NULL && preinstalled[0] != 0 && is_directory(preinstalled))
    {
        format_text(hosted, sizeof(hosted), "%s", preinstalled);
    }
    else
    {
        format_text(hosted, sizeof(hosted), "%s/toolchain-install", work);
        char install_tools_tool[4096];
        if (!build_ci_tool("install-hosted-tools", install_tools_tool, sizeof(install_tools_tool)))
        {
            fail_status(1);
        }
        char source_environment[4096 + 64];
        format_text(source_environment, sizeof(source_environment), "BUSTER_SOURCE_ROOT=%s", root);
        char* install_tools_args[] = { "env", source_environment, install_tools_tool, hosted, NULL };
        status = run_status(install_tools_args, NULL);
        if (status != 0)
        {
            fail_status(status);
        }
    }
    char source_environment[4096 + 64];
    format_text(source_environment, sizeof(source_environment), "BUSTER_SOURCE_ROOT=%s", root);
    char toolchain[4096];
    format_text(toolchain, sizeof(toolchain), "%s/toolchain", bundle);
    normalize(hosted, toolchain);
    remove_tree(hosted);
    char hosted_release_tool[4096];
    if (!build_ci_tool("hosted-release", hosted_release_tool, sizeof(hosted_release_tool)))
    {
        fail_status(1);
    }
    char* version_args[] = { "env", source_environment, hosted_release_tool, "version", "llvm", NULL };
    int version_status = 1;
    char* version = run_value(&version_status, version_args, NULL, NULL, NULL);
    if (version_status != 0 || version == NULL || version[0] == 0)
    {
        free(version);
        fail_status(1);
    }
    char build_tools_path[4096];
    format_text(build_tools_path, sizeof(build_tools_path), "%s/build-tools", toolchain);
    char setup_tools_tool[4096];
    if (!build_ci_tool("setup-build-tools", setup_tools_tool, sizeof(setup_tools_tool)))
    {
        free(version);
        fail_status(1);
    }
    char* build_tools_args[] = { "env", source_environment, setup_tools_tool, build_tools_path, NULL };
    int build_tools_status = 1;
    char* build_tools = run_value(&build_tools_status, build_tools_args, NULL, NULL, NULL);
    if (build_tools_status != 0 || build_tools == NULL)
    {
        free(build_tools);
        free(version);
        fail_status(1);
    }
    char llvm_prefix[4096];
    format_text(llvm_prefix, sizeof(llvm_prefix), "%s/llvm-%s", toolchain, version);
    char new_path[16384];
    const char* old_path = getenv("PATH");
    format_text(new_path, sizeof(new_path), "%s/bin:%s:%s", llvm_prefix, build_tools, old_path != NULL ? old_path : "/usr/bin:/bin");
    if (setenv("PATH", new_path, 1) != 0)
    {
        free(build_tools);
        free(version);
        fail_status(1);
    }
    char library_path[8192];
    const char* old_library = getenv("LD_LIBRARY_PATH");
    format_text(library_path, sizeof(library_path), "%s/lib%s%s", llvm_prefix, old_library != NULL && old_library[0] != 0 ? ":" : "",
        old_library != NULL && old_library[0] != 0 ? old_library : "");
    char resource_dir[4096];
    format_text(resource_dir, sizeof(resource_dir), "%s/lib/clang/23", llvm_prefix);
    if (setenv("LD_LIBRARY_PATH", library_path, 1) != 0 || setenv("BUSTER_CLANG_RESOURCE_DIR", resource_dir, 1) != 0)
    {
        free(build_tools);
        free(version);
        fail_status(1);
    }
    char* clang_version_args[] = { "clang", "-dumpversion", NULL };
    int clang_status = 1;
    char* clang_version = run_value(&clang_status, clang_version_args, NULL, NULL, NULL);
    bool clang_ok = clang_status == 0 && clang_version != NULL && strcmp(clang_version, version) == 0;
    free(clang_version);
    if (!clang_ok)
    {
        free(build_tools);
        free(version);
        fail_status(1);
    }
    char sysroot_directory[4096];
    format_text(sysroot_directory, sizeof(sysroot_directory), "%s/sysroot", bundle);
    snapshot_sysroot(sysroot_directory, records_directory);
    char* toolchain_digest = helper_tree_digest(toolchain);
    char* sysroot_digest = helper_tree_digest(sysroot_directory);
    const char* environment_values[][2] = {
        { "BUSTER_HOST_ARCH", "znver5" },
        { "BUSTER_DEBUG_INFO", "0" },
        { "BUSTER_LINKER", "lld" },
        { "BUSTER_TOOLCHAIN", "path" },
        { "BUSTER_SYSROOT", sysroot_directory },
        { "BUSTER_GCC_TOOLCHAIN", "" },
        { "BUSTER_SANITIZER", "" },
        { "BUSTER_BUILD_DEFINES", "" },
        { "BUSTER_FUZZ_AVAILABLE", "0" },
        { "BUSTER_FUZZ_ENTRY", "" },
        { "BUSTER_CLANG_TIMING", "off" },
        { "BUSTER_PARALLEL_CODEGEN", "auto" },
        { "BUSTER_RELEASE_PARTS", "0" }
    };
    char gcc_toolchain[4096];
    format_text(gcc_toolchain, sizeof(gcc_toolchain), "%s/usr", sysroot_directory);
    for (size_t i = 0; i < sizeof(environment_values) / sizeof(environment_values[0]); i += 1)
    {
        const char* value = strcmp(environment_values[i][0], "BUSTER_GCC_TOOLCHAIN") == 0 ? gcc_toolchain : environment_values[i][1];
        if (setenv(environment_values[i][0], value, 1) != 0)
        {
            free(build_tools);
            free(version);
            free(toolchain_digest);
            free(sysroot_digest);
            fail_status(1);
        }
    }
    time_t build_started = time(NULL);
    char build_env[4096];
    char build_output[4096];
    format_text(build_env, sizeof(build_env), "GITHUB_ENV=%s/build.env", work);
    format_text(build_output, sizeof(build_output), "GITHUB_OUTPUT=%s/build.output", work);
    const char* base_or_empty = strcmp(base, "none") == 0 ? "" : base;
    char ab_env[512];
    char paired_env[512];
    char build_tool[4096];
    char control_env[4096 + 64];
    format_text(ab_env, sizeof(ab_env), "AB_BASE_SHA=%s", base_or_empty);
    format_text(paired_env, sizeof(paired_env), "PAIRED_BASE=%s", base_or_empty);
    char build_env_path[4096];
    char build_output_path[4096];
    format_text(build_env_path, sizeof(build_env_path), "%s/build.env", work);
    format_text(build_output_path, sizeof(build_output_path), "%s/build.output", work);
    if (!build_benchmarks_tool(build_tool, sizeof(build_tool)) ||
        snprintf(control_env, sizeof(control_env), "BUSTER_BUILD_BENCHMARKS_CONTROL=%s", root) < 0)
    {
        free(build_tools);
        free(version);
        free(toolchain_digest);
        free(sysroot_digest);
        fail_status(1);
    }
    char* build_arguments[] = {
        "env", build_env, build_output, "GITHUB_EVENT_NAME=workflow_dispatch", ab_env, paired_env,
        control_env, build_tool, "--source-root", source_root, NULL
    };
    int build_status = run_status(build_arguments, NULL);
    if (is_regular_file(build_output_path))
    {
        FILE* file = fopen(build_output_path, "r");
        if (file != NULL)
        {
            char* line = NULL;
            size_t capacity = 0;
            ssize_t got = 0;
            while ((got = getline(&line, &capacity, file)) >= 0)
            {
                if (strncmp(line, "directory=", 10) == 0)
                {
                    size_t length = (size_t)got - 10;
                    while (length > 0 && (line[10 + length - 1] == '\n' || line[10 + length - 1] == '\r'))
                    {
                        length -= 1;
                    }
                    if (length < sizeof(build_directory))
                    {
                        memcpy(build_directory, line + 10, length);
                        build_directory[length] = 0;
                    }
                    break;
                }
            }
            free(line);
            fclose(file);
        }
    }
    if (build_status != 0)
    {
        finish_all(build_status);
    }
    time_t build_seconds = time(NULL) - build_started;
    char* post_diff_args[] = { "git", "diff", "--quiet", "HEAD", "--", NULL };
    char* post_head_args[] = { "git", "rev-parse", "HEAD", NULL };
    int post_head_status = 1;
    char* post_head = run_value(&post_head_status, post_head_args, NULL, NULL, NULL);
    bool head_unchanged = run_status(post_diff_args, NULL) == 0 && post_head_status == 0 && post_head != NULL && strcmp(post_head, head) == 0;
    free(post_head);
    if (!head_unchanged)
    {
        die("head source changed while it was built");
    }
    if (strcmp(base, "none") != 0)
    {
        char base_tree_path[4096];
        format_text(base_tree_path, sizeof(base_tree_path), "%s/base", build_directory);
        char* base_diff_args[] = { "git", "-C", base_tree_path, "diff", "--quiet", "HEAD", "--", NULL };
        char* base_head_args[] = { "git", "-C", base_tree_path, "rev-parse", "HEAD", NULL };
        int base_head_status = 1;
        char* base_head = run_value(&base_head_status, base_head_args, NULL, NULL, NULL);
        bool base_unchanged = run_status(base_diff_args, NULL) == 0 && base_head_status == 0 && base_head != NULL && strcmp(base_head, base) == 0;
        free(base_head);
        if (!base_unchanged)
        {
            die("base source changed while it was built");
        }
    }
    char* head_driver_flags_args[] = { build_tool, "driver-flags", source_root, NULL };
    int driver_flags_status = 1;
    char* head_driver_flags = run_value(&driver_flags_status, head_driver_flags_args, NULL, NULL, NULL);
    char* base_driver_flags = NULL;
    if (driver_flags_status == 0 && strcmp(base, "none") != 0)
    {
        char base_tree_path[4096];
        format_text(base_tree_path, sizeof(base_tree_path), "%s/base", build_directory);
        char* base_driver_flags_args[] = { build_tool, "driver-flags", base_tree_path, NULL };
        base_driver_flags = run_value(&driver_flags_status, base_driver_flags_args, NULL, NULL, NULL);
    }
    if (driver_flags_status != 0)
    {
        die("cannot tell which flags the wavefront drivers were built with");
    }
    snapshot_revision(source_root, "head", bundle);
    if (strcmp(base, "none") != 0)
    {
        char base_tree_path[4096];
        format_text(base_tree_path, sizeof(base_tree_path), "%s/base", build_directory);
        snapshot_revision(base_tree_path, "base", bundle);
    }
    const char* harness = "a00d16e47b6f1090b8a0424ab0dd8cb4e6016713";
    char harness_directory[4096];
    char lengths_path[4096];
    format_text(harness_directory, sizeof(harness_directory), "%s/harness", bundle);
    format_text(lengths_path, sizeof(lengths_path), "%s/lengths", work);
    if (!mkdir_p(harness_directory))
    {
        fail_status(1);
    }
    char fetch_tool[4096];
    if (!fetch_performance_tool(fetch_tool, sizeof(fetch_tool)))
    {
        fail_status(1);
    }
    char* fetch_arguments[] = {
        "env", "BUSTER_CI_OFFLINE=0", fetch_tool, (char*)harness,
        "docs/measurements/x86-lengths-2026-10-23", lengths_path, NULL
    };
    status = run_status(fetch_arguments, NULL);
    if (status != 0)
    {
        fail_status(status);
    }
    char lengths_source[4096];
    char lengths_destination[4096];
    format_text(lengths_source, sizeof(lengths_source), "%s/docs/measurements/x86-lengths-2026-10-23", lengths_path);
    format_text(lengths_destination, sizeof(lengths_destination), "%s/lengths", harness_directory);
    normalize(lengths_source, lengths_destination);
    char revision_path[4096];
    format_text(revision_path, sizeof(revision_path), "%s/REVISION", harness_directory);
    {
        FILE* file = fopen(revision_path, "wb");
        if (file == NULL || fprintf(file, "%s\n", harness) < 0 || fclose(file) != 0)
        {
            fail_status(1);
        }
    }
    char* current_toolchain = helper_tree_digest(toolchain);
    if (strcmp(current_toolchain, toolchain_digest) != 0)
    {
        free(current_toolchain);
        die("toolchain changed during preparation");
    }
    free(current_toolchain);
    char* current_sysroot = helper_tree_digest(sysroot_directory);
    if (strcmp(current_sysroot, sysroot_digest) != 0)
    {
        free(current_sysroot);
        die("sysroot changed during preparation");
    }
    free(current_sysroot);
    char identity_path[4096];
    format_text(identity_path, sizeof(identity_path), "%s/identity.tsv", work);
    char recipe_source[4096];
    format_text(recipe_source, sizeof(recipe_source), "%s/src/buster/tools/ci/zen5-bundle.c", root);
    char recipe_digest[65];
    if (!hash_file(recipe_source, recipe_digest))
    {
        fail_status(1);
    }
    {
        FILE* file = fopen(identity_path, "wb");
        if (file == NULL)
        {
            fail_status(1);
        }
        fprintf(file, "format\tbuster-zen5-bundle-v3\nrepository\t%s\nrun\t%s\nattempt\t%s\n",
            repository_id, run_id, run_attempt);
        fprintf(file, "head\t%s\nhead_tree\t%s\nbase\t%s\nbase_tree\t%s\n", head, head_tree, base, base_tree);
        fprintf(file, "target\tznver5\nconfig\tRelease\n");
        fprintf(file, "toolchain\t%s\nsysroot\t%s\nharness\t%s\n", toolchain_digest, sysroot_digest, harness);
        fprintf(file, "recipe\t%s\n", recipe_digest);
        if (fclose(file) != 0)
        {
            fail_status(1);
        }
    }
    char preparation_path[4096];
    format_text(preparation_path, sizeof(preparation_path), "%s/preparation.tsv", records_directory);
    char cpu_model[512];
    read_cpu_model(cpu_model, sizeof(cpu_model));
    {
        FILE* file = fopen(preparation_path, "wb");
        if (file == NULL)
        {
            fail_status(1);
        }
        fprintf(file, "hosted_preparation_seconds\t%lld\nhosted_build_seconds\t%lld\n",
            (long long)(time(NULL) - start_time), (long long)build_seconds);
        fprintf(file, "producer_cpu\t%s\n", cpu_model);
        fprintf(file, "producer_image\t%s %s\n", env_or_empty("ImageOS")[0] != 0 ? env_or_empty("ImageOS") : "unknown",
            env_or_empty("ImageVersion")[0] != 0 ? env_or_empty("ImageVersion") : "unknown");
        fprintf(file, "target_binaries\tnever executed on producer\n");
        // Whether each side's wavefront drivers have its own flags or build-benchmarks' fixed copy (#5964).
        fprintf(file, "head_wavefront_flags\t%s\n", head_driver_flags);
        if (base_driver_flags != NULL)
        {
            fprintf(file, "base_wavefront_flags\t%s\n", base_driver_flags);
        }
        if (fclose(file) != 0)
        {
            fail_status(1);
        }
    }
    pack_bundle(bundle, identity_path, output);
    free(head_driver_flags);
    free(base_driver_flags);
    free(build_tools);
    free(version);
    free(toolchain_digest);
    free(sysroot_digest);
    free(head);
    free(head_tree);
}

int main(int argc, char** argv)
{
    int result = 2;
    start_time = time(NULL);
    if (argc < 2)
    {
        fputs("usage: zen5-bundle sysroot ROOT RECORD | prepare OUTPUT BASE|none [SOURCE_ROOT] | pack ROOT IDENTITY OUTPUT | download NAME OUTPUT | install DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT | install-runtime DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT HEAD_ROOT BUILDS | verify-runtime BUILDS DIGEST\n", stderr);
    }
    else
    {
        resolve_prefix();
        struct sigaction action;
        memset(&action, 0, sizeof(action));
        action.sa_handler = signal_handler;
        sigemptyset(&action.sa_mask);
        (void)sigaction(SIGINT, &action, NULL);
        (void)sigaction(SIGTERM, &action, NULL);
        (void)sigaction(SIGHUP, &action, NULL);
        result = 0;
        if (strcmp(argv[1], "sysroot") == 0)
        {
            if (argc != 4)
            {
                fail_status(1);
            }
            const char* runner = getenv("RUNNER_TEMP");
            const char* base = runner != NULL && runner[0] != 0 ? runner : "/tmp";
            char template[4096];
            format_text(template, sizeof(template), "%s/zen5-sysroot.XXXXXX", base);
            if (mkdtemp(template) == NULL)
            {
                fail_status(1);
            }
            format_text(work, sizeof(work), "%s", template);
            snapshot_sysroot(argv[2], argv[3]);
        }
        else if (strcmp(argv[1], "prepare") == 0)
        {
            if (argc != 4 && argc != 5)
            {
                fail_status(1);
            }
            const char* source = argc == 5 ? argv[4] : root;
            if (realpath(source, source_root) == NULL)
            {
                fail_status(1);
            }
            prepare_campaign(argv[2], argv[3]);
        }
        else if (strcmp(argv[1], "pack") == 0)
        {
            if (argc != 5)
            {
                fail_status(1);
            }
            pack_bundle(argv[2], argv[3], argv[4]);
        }
        else if (strcmp(argv[1], "download") == 0)
        {
            if (argc != 4)
            {
                fail_status(1);
            }
            download_bundle(argv[2], argv[3]);
        }
        else if (strcmp(argv[1], "install") == 0)
        {
            if (argc != 6)
            {
                fail_status(1);
            }
            install_bundle(4, argv + 2);
        }
        else if (strcmp(argv[1], "install-runtime") == 0)
        {
            if (argc != 8)
            {
                fail_status(1);
            }
            install_bundle(6, argv + 2);
        }
        else if (strcmp(argv[1], "verify-runtime") == 0)
        {
            if (argc != 4)
            {
                fail_status(1);
            }
            verify_runtime(argv[2], argv[3]);
        }
        else
        {
            fputs("usage: zen5-bundle sysroot ROOT RECORD | prepare OUTPUT BASE|none [SOURCE_ROOT] | pack ROOT IDENTITY OUTPUT | download NAME OUTPUT | install DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT | install-runtime DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT HEAD_ROOT BUILDS | verify-runtime BUILDS DIGEST\n", stderr);
            result = 2;
        }
        if (result == 0)
        {
            finish_all(0);
        }
    }
    return result;
}
