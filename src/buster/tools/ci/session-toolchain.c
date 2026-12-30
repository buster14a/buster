// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// CI's toolchain for builds outside CI (#2628): the official LLVM release, CMake and Ninja that hosted-tools.lock
// pins, staged once in the user's cache. Commands:
//   identity  the first line of the release's `clang --version`
//   stage     the directories to put first on PATH, ':'-separated, staged first if they aren't
//   layout    the hosted layout's root, its marker's line and its directories, a line each
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

#define BUSTER_TOOLCHAIN_FIELD_LIMIT 256
#define BUSTER_TOOLCHAIN_MARKER_LIMIT 1024

static char tool_directory[PATH_MAX];
static char source_root[PATH_MAX];
static char lock_path[PATH_MAX];
static char cache_directory[PATH_MAX];
static char llvm_version[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char llvm_digest[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char release_commit[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char cmake_version[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char cmake_digest[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char ninja_version[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char ninja_digest[BUSTER_TOOLCHAIN_FIELD_LIMIT];
static char identity_line[BUSTER_TOOLCHAIN_MARKER_LIMIT];
static char tools_name[BUSTER_TOOLCHAIN_FIELD_LIMIT * 2 + 32];
static char tools_marker[BUSTER_TOOLCHAIN_MARKER_LIMIT];
static char key[65];
static char root_path[PATH_MAX];
static char directories[3 * PATH_MAX + 64];
static char bootstrap_compiler[PATH_MAX];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("session-toolchain: path or command too long\n", stderr);
        exit(1);
    }
}

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("session-toolchain: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static bool remove_tree(const char* path)
{
    bool removed = path == NULL || path[0] == 0;
    if (!removed)
    {
        struct stat info;
        removed = lstat(path, &info) != 0 && errno == ENOENT;
        if (!removed)
        {
            removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
        }
    }
    return removed;
}

static bool make_directories(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = path[0] != 0 && strlen(path) < sizeof(buffer);
    if (ok)
    {
        memcpy(buffer, path, strlen(path) + 1);
        for (char* at = buffer + 1; *at != 0; at += 1)
        {
            if (*at == '/')
            {
                *at = 0;
                ok = (mkdir(buffer, 0777) == 0 || errno == EEXIST) && ok;
                *at = '/';
            }
        }
        ok = ok && (mkdir(buffer, 0777) == 0 || errno == EEXIST);
        ok = ok && stat(buffer, &info) == 0 && S_ISDIR(info.st_mode);
    }
    return ok;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static char* read_file_data(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        size_t capacity = 4096;
        data = malloc(capacity);
        bool ok = data != NULL;
        while (ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                if (ok)
                {
                    data = grown;
                }
            }
            if (ok)
            {
                size_t got = fread(data + length, 1, capacity - length, file);
                length += got;
                ok = !ferror(file);
                if (got == 0)
                {
                    break;
                }
            }
        }
        if (ok && data != NULL)
        {
            data[length] = 0;
        }
        else
        {
            free(data);
            data = NULL;
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = data != NULL ? length : 0;
    }
    return data;
}

static bool write_text(const char* path, const char* text)
{
    size_t length = strlen(text);
    int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = descriptor >= 0;
    size_t offset = 0;
    while (ok && offset < length)
    {
        ssize_t written = write(descriptor, text + offset, length - offset);
        if (written > 0)
        {
            offset += (size_t)written;
        }
        else if (written < 0 && errno == EINTR)
        {
            ok = true;
        }
        else
        {
            ok = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static bool marked(const char* path, const char* expected)
{
    bool matches = false;
    struct stat info;
    if (stat(path, &info) == 0 && S_ISREG(info.st_mode))
    {
        size_t length = 0;
        char* data = read_file_data(path, &length);
        if (data != NULL)
        {
            while (length > 0 && data[length - 1] == '\n')
            {
                length -= 1;
            }
            size_t wanted = strlen(expected);
            matches = length == wanted && memcmp(data, expected, wanted) == 0;
            free(data);
        }
    }
    return matches;
}

static int wait_child(pid_t child)
{
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &raw, 0);
    }
    while (waited < 0 && errno == EINTR);
    return waited == child ? status_code(raw) : 1;
}

static int run_command(char** arguments, const char* const* assignments, int stdout_mode, int stderr_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_mode == -2)
        {
            int descriptor = open("/dev/null", O_WRONLY);
            ok = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        else if (stdout_mode == -3)
        {
            ok = dup2(STDERR_FILENO, STDOUT_FILENO) >= 0;
        }
        if (ok && stderr_mode == -2)
        {
            int descriptor = open("/dev/null", O_WRONLY);
            ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        for (size_t i = 0; ok && assignments != NULL && assignments[i] != NULL; i += 1)
        {
            char* assignment = strdup(assignments[i]);
            char* equals = assignment != NULL ? strchr(assignment, '=') : NULL;
            ok = equals != NULL;
            if (ok)
            {
                *equals = 0;
                ok = setenv(assignment, equals + 1, 1) == 0;
            }
            free(assignment);
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        result = wait_child(child);
    }
    return result;
}

static char* capture_stdout(char** arguments, const char* const* assignments, int stderr_mode, int* status_out, size_t* length_out)
{
    int descriptors[2];
    char* data = NULL;
    int status = 1;
    if (pipe(descriptors) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            bool ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
            close(descriptors[1]);
            if (ok && stderr_mode == -2)
            {
                int descriptor = open("/dev/null", O_WRONLY);
                ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
            }
            for (size_t i = 0; ok && assignments != NULL && assignments[i] != NULL; i += 1)
            {
                char* assignment = strdup(assignments[i]);
                char* equals = assignment != NULL ? strchr(assignment, '=') : NULL;
                ok = equals != NULL;
                if (ok)
                {
                    *equals = 0;
                    ok = setenv(assignment, equals + 1, 1) == 0;
                }
                free(assignment);
            }
            if (ok)
            {
                execvp(arguments[0], arguments);
            }
            _exit(127);
        }
        close(descriptors[1]);
        if (child > 0)
        {
            size_t capacity = 4096;
            size_t length = 0;
            data = malloc(capacity + 1);
            bool ok = data != NULL;
            while (ok)
            {
                if (length == capacity)
                {
                    capacity *= 2;
                    char* grown = realloc(data, capacity + 1);
                    ok = grown != NULL;
                    if (ok)
                    {
                        data = grown;
                    }
                }
                if (ok)
                {
                    ssize_t got = read(descriptors[0], data + length, capacity - length);
                    if (got > 0)
                    {
                        length += (size_t)got;
                    }
                    else if (got < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            if (ok)
            {
                data[length] = 0;
            }
            else
            {
                free(data);
                data = NULL;
            }
            status = wait_child(child);
            if (data != NULL && length_out != NULL)
            {
                *length_out = length;
            }
        }
        close(descriptors[0]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return data;
}

static void first_line(const char* binary, char* out, size_t capacity)
{
    char* arguments[] = { (char*)binary, "--version", NULL };
    int status = 1;
    size_t length = 0;
    char* output = capture_stdout(arguments, NULL, -2, &status, &length);
    out[0] = 0;
    if (status == 0 && output != NULL)
    {
        while (length > 0 && output[length - 1] == '\n')
        {
            length -= 1;
        }
        char* newline = memchr(output, '\n', length);
        size_t line_length = newline != NULL ? (size_t)(newline - output) : length;
        if (line_length >= capacity)
        {
            die("version line too long");
        }
        memcpy(out, output, line_length);
        out[line_length] = 0;
    }
    free(output);
}

static bool command_on_path(const char* name)
{
    bool found = false;
    const char* path = getenv("PATH");
    if (path != NULL)
    {
        const char* at = path;
        while (!found && *at != 0)
        {
            const char* colon = strchr(at, ':');
            size_t length = colon != NULL ? (size_t)(colon - at) : strlen(at);
            char candidate[PATH_MAX];
            int written = length == 0 ? snprintf(candidate, sizeof(candidate), "%s", name)
                                      : snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)length, at, name);
            struct stat info;
            found = written > 0 && (size_t)written < sizeof(candidate) && stat(candidate, &info) == 0 &&
                    S_ISREG(info.st_mode) && access(candidate, X_OK) == 0;
            if (colon == NULL)
            {
                break;
            }
            at = colon + 1;
        }
    }
    return found;
}

static bool source_newer(const char* source, const char* output)
{
    struct stat source_info;
    struct stat output_info;
    bool newer = stat(source, &source_info) == 0;
    if (newer && stat(output, &output_info) == 0)
    {
        newer = source_info.st_mtim.tv_sec > output_info.st_mtim.tv_sec ||
                (source_info.st_mtim.tv_sec == output_info.st_mtim.tv_sec &&
                 source_info.st_mtim.tv_nsec > output_info.st_mtim.tv_nsec);
    }
    return newer;
}

static void select_bootstrap_compiler(void)
{
    if (bootstrap_compiler[0] == 0)
    {
        const char* configured = getenv("BUSTER_BOOTSTRAP_COMPILER");
        if (configured != NULL && configured[0] != 0)
        {
            format_text(bootstrap_compiler, sizeof(bootstrap_compiler), "%s", configured);
        }
        else if (command_on_path("cc"))
        {
            format_text(bootstrap_compiler, sizeof(bootstrap_compiler), "%s", "cc");
        }
        else if (command_on_path("clang"))
        {
            format_text(bootstrap_compiler, sizeof(bootstrap_compiler), "%s", "clang");
        }
        else
        {
            die("can't find a bootstrap C compiler (cc or clang)");
        }
        if (setenv("BUSTER_BOOTSTRAP_COMPILER", bootstrap_compiler, 1) != 0)
        {
            die("can't export BUSTER_BOOTSTRAP_COMPILER");
        }
    }
}

static bool compile_tool(const char* name, char* output_path, size_t capacity)
{
    char source[PATH_MAX];
    char output[PATH_MAX];
    format_text(source, sizeof(source), "%s/%s.c", tool_directory, name);
    format_text(output, sizeof(output), "%s/ci-tools-2/%s", cache_directory, name);
    bool need = access(output, X_OK) != 0 || source_newer(source, output);
    bool ok = true;
    if (need)
    {
        select_bootstrap_compiler();
        char directory[PATH_MAX];
        format_text(directory, sizeof(directory), "%s/ci-tools-2", cache_directory);
        ok = make_directories(directory);
        char temporary[PATH_MAX];
        if (ok)
        {
            format_text(temporary, sizeof(temporary), "%s/.%s.XXXXXX", directory, name);
            int descriptor = mkstemp(temporary);
            ok = descriptor >= 0;
            if (ok)
            {
                close(descriptor);
                (void)unlink(temporary);
                char* arguments[] = {
                    bootstrap_compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                    source, "-o", temporary, NULL
                };
                ok = run_command(arguments, NULL, -1, -1) == 0;
            }
            if (ok)
            {
                ok = rename(temporary, output) == 0;
            }
            if (!ok)
            {
                (void)unlink(temporary);
            }
        }
    }
    if (ok)
    {
        format_text(output_path, capacity, "%s", output);
    }
    return ok;
}

static void parse_lock(void)
{
    size_t length = 0;
    char* data = read_file_data(lock_path, &length);
    if (data == NULL)
    {
        die("can't read %s", lock_path);
    }
    char* at = data;
    while (*at != 0)
    {
        char* line = at;
        char* newline = strchr(line, '\n');
        at = newline != NULL ? newline + 1 : line + strlen(line);
        if (newline != NULL)
        {
            *newline = 0;
        }
        char* fields[8] = { 0 };
        size_t count = 0;
        char* cursor = line;
        while (*cursor != 0)
        {
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r')
            {
                cursor += 1;
            }
            if (*cursor == 0)
            {
                break;
            }
            if (count < 8)
            {
                fields[count] = cursor;
            }
            count += 1;
            while (*cursor != 0 && *cursor != ' ' && *cursor != '\t' && *cursor != '\r')
            {
                cursor += 1;
            }
            if (*cursor != 0)
            {
                *cursor++ = 0;
            }
        }
        if (count >= 3 && strcmp(fields[0], "llvm") == 0)
        {
            snprintf(llvm_version, sizeof(llvm_version), "%s", fields[1]);
            snprintf(llvm_digest, sizeof(llvm_digest), "%s", fields[2]);
        }
        else if (count >= 4 && strcmp(fields[0], "llvm-license") == 0)
        {
            const char* marker = "llvm-project/";
            const char* found = strstr(fields[3], marker);
            if (found != NULL)
            {
                found += strlen(marker);
                size_t digits = 0;
                while ((found[digits] >= '0' && found[digits] <= '9') ||
                       (found[digits] >= 'a' && found[digits] <= 'f'))
                {
                    digits += 1;
                }
                if (found[digits] == '/' && digits < sizeof(release_commit))
                {
                    memcpy(release_commit, found, digits);
                    release_commit[digits] = 0;
                }
            }
        }
        else if (count >= 3 && strcmp(fields[0], "cmake") == 0)
        {
            snprintf(cmake_version, sizeof(cmake_version), "%s", fields[1]);
            snprintf(cmake_digest, sizeof(cmake_digest), "%s", fields[2]);
        }
        else if (count >= 3 && strcmp(fields[0], "ninja") == 0)
        {
            snprintf(ninja_version, sizeof(ninja_version), "%s", fields[1]);
            snprintf(ninja_digest, sizeof(ninja_digest), "%s", fields[2]);
        }
    }
    free(data);
    bool version_ok = llvm_version[0] != 0;
    for (size_t i = 0; version_ok && llvm_version[i] != 0; i += 1)
    {
        version_ok = llvm_version[i] == '.' || (llvm_version[i] >= '0' && llvm_version[i] <= '9');
    }
    bool commit_ok = strlen(release_commit) == 40;
    for (size_t i = 0; commit_ok && i < 40; i += 1)
    {
        commit_ok = (release_commit[i] >= '0' && release_commit[i] <= '9') ||
                    (release_commit[i] >= 'a' && release_commit[i] <= 'f');
    }
    if (!version_ok || !commit_ok || ninja_digest[0] == 0)
    {
        die("%s names no LLVM version, release commit, CMake or Ninja", lock_path);
    }
    format_text(identity_line, sizeof(identity_line), "clang version %s (https://github.com/llvm/llvm-project %s)",
                llvm_version, release_commit);
    format_text(tools_name, sizeof(tools_name), "cmake-%s-ninja-%s", cmake_version, ninja_version);
    format_text(tools_marker, sizeof(tools_marker), "cmake %s %s, ninja %s %s", cmake_version, cmake_digest,
                ninja_version, ninja_digest);
}

static void compute_key(void)
{
    size_t length = 0;
    char* data = read_file_data(lock_path, &length);
    if (data == NULL)
    {
        die("can't read %s", lock_path);
    }
    PerfSha256 hash = perf_sha256_start();
    bool ok = true;
    size_t offset = 0;
    while (ok && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t next = end < length && data[end] == '\n' ? end + 1 : end;
        size_t line_length = next - offset;
        bool mirror = line_length >= 7 && memcmp(data + offset, "mirror ", 7) == 0;
        if (!mirror)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)data + offset, .size = line_length });
        }
        offset = next;
    }
    free(data);
    if (!ok)
    {
        die("can't hash %s", lock_path);
    }
    char hex[65];
    perf_sha256_finish(&hash, hex);
    memcpy(key, hex, 16);
    key[16] = 0;
}

static void resolve_paths(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    char candidate[PATH_MAX];
    if (configured != NULL && configured[0] != 0)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/hosted-tools.lock", configured);
        if (regular_file(candidate))
        {
            format_text(source_root, sizeof(source_root), "%s", configured);
            format_text(tool_directory, sizeof(tool_directory), "%s/src/buster/tools/ci", configured);
            found = true;
        }
    }
    if (!found)
    {
        char executable[PATH_MAX];
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            if (slash != NULL)
            {
                *slash = 0;
                format_text(candidate, sizeof(candidate), "%s/hosted-tools.lock", executable);
                if (regular_file(candidate))
                {
                    char root_candidate[PATH_MAX];
                    format_text(root_candidate, sizeof(root_candidate), "%s/../../../..", executable);
                    if (realpath(root_candidate, source_root) != NULL)
                    {
                        format_text(tool_directory, sizeof(tool_directory), "%s", executable);
                        found = true;
                    }
                }
            }
        }
    }
    char cwd[PATH_MAX];
    if (!found && getcwd(cwd, sizeof(cwd)) != NULL)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/hosted-tools.lock", cwd);
        if (regular_file(candidate))
        {
            format_text(source_root, sizeof(source_root), "%s", cwd);
            format_text(tool_directory, sizeof(tool_directory), "%s/src/buster/tools/ci", cwd);
            found = true;
        }
    }
    if (!found)
    {
        die("can't find src/buster/tools/ci/hosted-tools.lock (set BUSTER_SOURCE_ROOT)");
    }
    format_text(lock_path, sizeof(lock_path), "%s/hosted-tools.lock", tool_directory);
    const char* xdg = getenv("XDG_CACHE_HOME");
    if (xdg != NULL && xdg[0] != 0)
    {
        format_text(cache_directory, sizeof(cache_directory), "%s/buster", xdg);
    }
    else
    {
        const char* home = getenv("HOME");
        if (home == NULL || home[0] == 0)
        {
            die("no HOME or XDG_CACHE_HOME for the toolchain cache");
        }
        format_text(cache_directory, sizeof(cache_directory), "%s/.cache/buster", home);
    }
}

static void compute_layout_paths(void)
{
    format_text(root_path, sizeof(root_path), "%s/toolchain/%s", cache_directory, key);
    format_text(directories, sizeof(directories), "%s/build-tools/%s/bin:%s/llvm-%s/bin:%s/bin", root_path,
                tools_name, root_path, llvm_version, root_path);
}

static void stage_toolchain(void)
{
    char benchpress[PATH_MAX];
    char benchpress_marker[PATH_MAX];
    char benchpress_clang[PATH_MAX];
    format_text(benchpress, sizeof(benchpress), "%s/benchpress-clang/%s", cache_directory, llvm_digest);
    format_text(benchpress_marker, sizeof(benchpress_marker), "%s/.manifest-complete", benchpress);
    format_text(benchpress_clang, sizeof(benchpress_clang), "%s/bin/clang", benchpress);
    char version_line[BUSTER_TOOLCHAIN_MARKER_LIMIT];
    bool use_benchpress = marked(benchpress_marker, llvm_digest);
    if (use_benchpress)
    {
        first_line(benchpress_clang, version_line, sizeof(version_line));
        use_benchpress = strcmp(version_line, identity_line) == 0;
    }
    if (use_benchpress)
    {
        char build_tools_base[PATH_MAX];
        char build_tools_root[PATH_MAX];
        char build_tools_complete[PATH_MAX];
        format_text(build_tools_base, sizeof(build_tools_base), "%s/build-tools", cache_directory);
        format_text(build_tools_root, sizeof(build_tools_root), "%s/%s", build_tools_base, tools_name);
        format_text(build_tools_complete, sizeof(build_tools_complete), "%s/.complete", build_tools_root);
        char tools[PATH_MAX];
        if (!marked(build_tools_complete, tools_marker))
        {
            char setup_tool[PATH_MAX];
            if (!compile_tool("setup-build-tools", setup_tool, sizeof(setup_tool)))
            {
                die("couldn't compile setup-build-tools");
            }
            char source_assignment[PATH_MAX + 32];
            format_text(source_assignment, sizeof(source_assignment), "BUSTER_SOURCE_ROOT=%s", source_root);
            const char* assignments[] = { source_assignment, NULL };
            char* arguments[] = { setup_tool, build_tools_base, NULL };
            int status = 1;
            size_t length = 0;
            char* output = capture_stdout(arguments, assignments, -1, &status, &length);
            if (status != 0 || output == NULL)
            {
                free(output);
                die("couldn't stage build tools");
            }
            while (length > 0 && output[length - 1] == '\n')
            {
                length -= 1;
                output[length] = 0;
            }
            format_text(tools, sizeof(tools), "%s", output);
            free(output);
        }
        else
        {
            format_text(tools, sizeof(tools), "%s/bin", build_tools_root);
        }
        printf("%s:%s/bin\n", tools, benchpress);
    }
    else
    {
        char complete_path[PATH_MAX];
        format_text(complete_path, sizeof(complete_path), "%s/.complete", root_path);
        if (!marked(complete_path, key))
        {
            static const char* const required[] = { "curl", "zstd", "tar", "sha256sum", "flock" };
            for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
            {
                if (!command_on_path(required[i]))
                {
                    die("staging CI's toolchain needs %s on PATH (or build with BUSTER_TOOLCHAIN=path)", required[i]);
                }
            }
            char parent[PATH_MAX];
            format_text(parent, sizeof(parent), "%s/toolchain", cache_directory);
            if (!make_directories(parent))
            {
                die("can't make %s", parent);
            }
            char lock_name[PATH_MAX];
            format_text(lock_name, sizeof(lock_name), "%s.lock", root_path);
            int lock_descriptor = open(lock_name, O_CREAT | O_WRONLY, 0666);
            bool locked = lock_descriptor >= 0;
            while (locked && flock(lock_descriptor, LOCK_EX) != 0)
            {
                locked = errno == EINTR;
            }
            if (!locked)
            {
                die("can't lock %s", lock_name);
            }
            if (!marked(complete_path, key))
            {
                fprintf(stderr,
                        "session-toolchain: staging CI's toolchain (LLVM %s, CMake %s, Ninja %s, mold, wild; about 1.3 GB to download) in %s, once\n",
                        llvm_version, cmake_version, ninja_version, root_path);
                if (!remove_tree(root_path))
                {
                    die("can't remove partial %s", root_path);
                }
                char source_assignment[PATH_MAX + 32];
                format_text(source_assignment, sizeof(source_assignment), "BUSTER_SOURCE_ROOT=%s", source_root);
                char release_tool[PATH_MAX];
                if (!compile_tool("hosted-release", release_tool, sizeof(release_tool)))
                {
                    die("couldn't compile hosted-release");
                }
                char inputs_directory[PATH_MAX];
                char inputs_lock[PATH_MAX];
                format_text(inputs_directory, sizeof(inputs_directory), "%s.inputs", root_path);
                format_text(inputs_lock, sizeof(inputs_lock), "%s.inputs.lock", root_path);
                const char* prepare_assignments[] = { source_assignment, NULL };
                char* prepare_arguments[] = { release_tool, "prepare", inputs_directory, NULL };
                if (run_command(prepare_arguments, prepare_assignments, -3, -1) != 0)
                {
                    die("couldn't acquire the release inputs (or build with BUSTER_TOOLCHAIN=path)");
                }
                char install_tool[PATH_MAX];
                if (!compile_tool("install-hosted-tools", install_tool, sizeof(install_tool)))
                {
                    die("couldn't compile install-hosted-tools");
                }
                char releases_assignment[PATH_MAX + 40];
                format_text(releases_assignment, sizeof(releases_assignment), "BUSTER_HOSTED_RELEASES=%s", inputs_directory);
                const char* install_assignments[] = { source_assignment, releases_assignment, NULL };
                char* install_arguments[] = { install_tool, root_path, NULL };
                if (run_command(install_arguments, install_assignments, -3, -1) != 0)
                {
                    die("couldn't install the release in %s", root_path);
                }
                char staged_clang[PATH_MAX];
                format_text(staged_clang, sizeof(staged_clang), "%s/llvm-%s/bin/clang", root_path, llvm_version);
                first_line(staged_clang, version_line, sizeof(version_line));
                if (strcmp(version_line, identity_line) != 0)
                {
                    die("%s's clang isn't the release's", root_path);
                }
                char marker_text[80];
                format_text(marker_text, sizeof(marker_text), "%s\n", key);
                if (!write_text(complete_path, marker_text))
                {
                    die("can't write %s", complete_path);
                }
                (void)remove_tree(inputs_directory);
                (void)remove_tree(inputs_lock);
                fprintf(stderr, "session-toolchain: staged in %s\n", root_path);
            }
            (void)lock_descriptor;
        }
        printf("%s\n", directories);
    }
}

int main(int argc, char** argv)
{
    resolve_paths();
    parse_lock();
    compute_key();
    compute_layout_paths();
    const char* usage = "usage: session-toolchain identity | stage | layout";
    const char* command = argc >= 2 ? argv[1] : "";
    if (argc != 2 || (strcmp(command, "identity") != 0 && strcmp(command, "stage") != 0 && strcmp(command, "layout") != 0))
    {
        die("%s", usage);
    }
    if (strcmp(command, "identity") == 0)
    {
        printf("%s\n", identity_line);
    }
    else if (strcmp(command, "layout") == 0)
    {
        printf("%s\n%s\n%s\n", root_path, key, directories);
    }
    else
    {
        stage_toolchain();
    }
    return 0;
}
