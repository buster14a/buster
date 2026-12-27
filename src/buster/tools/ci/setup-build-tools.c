// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Stage the pinned CMake and Ninja under PARENT, verifying cached completion markers and archive digests through
// the hosted-release handoff.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

static char tool_directory[PATH_MAX];
static char temporary_directory[PATH_MAX];
static char release_tool[PATH_MAX];
static bool release_tool_temporary;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("setup-build-tools: path or command too long\n", stderr);
        exit(1);
    }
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
    struct stat info;
    bool removed = lstat(path, &info) != 0 && errno == ENOENT;
    if (!removed)
    {
        removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return removed;
}

static void cleanup_temporary(void)
{
    if (temporary_directory[0] != 0)
    {
        (void)remove_tree(temporary_directory);
        temporary_directory[0] = 0;
    }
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

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_command(char** arguments, const char* cwd, int stdout_mode, int stderr_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        if (ok && stderr_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDERR_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        if (ok && cwd != NULL && chdir(cwd) != 0)
        {
            ok = false;
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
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

static char* capture_line(char** arguments, int* status_out)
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
            char* newline = strchr(data, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            char* carriage = strchr(data, '\r');
            if (carriage != NULL)
            {
                *carriage = 0;
            }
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

static bool tool_source(const char* directory)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/hosted-tools.lock", directory);
    struct stat info;
    return length > 0 && (size_t)length < sizeof(path) && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool resolve_tools(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    char candidate[PATH_MAX];
    if (configured != NULL && configured[0] != 0)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci", configured);
        if (tool_source(candidate))
        {
            format_text(tool_directory, sizeof(tool_directory), "%s", candidate);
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
                if (tool_source(executable))
                {
                    format_text(tool_directory, sizeof(tool_directory), "%s", executable);
                    found = true;
                }
            }
        }
    }
    char cwd[PATH_MAX];
    if (!found && getcwd(cwd, sizeof(cwd)) != NULL)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci", cwd);
        if (tool_source(candidate))
        {
            format_text(tool_directory, sizeof(tool_directory), "%s", candidate);
            found = true;
        }
    }
    return found;
}

static void bootstrap_compiler(char* out, size_t capacity)
{
    const char* configured = getenv("BUSTER_BOOTSTRAP_COMPILER");
    format_text(out, capacity, "%s", configured != NULL && configured[0] != 0 ? configured : "clang");
}

static bool resolve_release_tool(void)
{
    bool ok = true;
    char sibling[PATH_MAX];
    format_text(sibling, sizeof(sibling), "%s/hosted-release", tool_directory);
    if (access(sibling, X_OK) == 0)
    {
        format_text(release_tool, sizeof(release_tool), "%s", sibling);
    }
    else
    {
        char source[PATH_MAX];
        char template[PATH_MAX];
        format_text(source, sizeof(source), "%s/hosted-release.c", tool_directory);
        format_text(template, sizeof(template), "/tmp/hosted-release-tool.XXXXXX");
        int descriptor = mkstemp(template);
        ok = descriptor >= 0;
        if (ok)
        {
            close(descriptor);
            (void)unlink(template);
            char compiler[PATH_MAX];
            bootstrap_compiler(compiler, sizeof(compiler));
            char* arguments[] = {
                compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                source, "-o", template, NULL
            };
            int status = run_command(arguments, NULL, -1, -1);
            ok = status == 0;
            if (ok)
            {
                format_text(release_tool, sizeof(release_tool), "%s", template);
                release_tool_temporary = true;
            }
        }
    }
    return ok;
}

static void cleanup_release_tool(void)
{
    if (release_tool_temporary && release_tool[0] != 0)
    {
        (void)unlink(release_tool);
    }
}

static char* release_value(const char* command, const char* component)
{
    char* arguments[] = { release_tool, (char*)command, (char*)component, NULL };
    int status = 1;
    char* value = capture_line(arguments, &status);
    if (status != 0 || value == NULL)
    {
        free(value);
        exit(status == 0 ? 1 : status);
    }
    return value;
}

static bool reads_line(const char* path, const char* expected)
{
    FILE* file = fopen(path, "rb");
    bool matches = false;
    if (file != NULL)
    {
        char buffer[1024];
        size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
        buffer[got] = 0;
        while (got > 0 && (buffer[got - 1] == '\n' || buffer[got - 1] == '\r'))
        {
            got -= 1;
        }
        buffer[got] = 0;
        matches = strcmp(buffer, expected) == 0;
        fclose(file);
    }
    return matches;
}

static void check_version(const char* binary, char** arguments, const char* expected)
{
    arguments[0] = (char*)binary;
    int status = 1;
    char* value = capture_line(arguments, &status);
    bool ok = status == 0 && value != NULL && strcmp(value, expected) == 0;
    free(value);
    if (!ok)
    {
        exit(1);
    }
}

static void write_completion(const char* path, const char* expected)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL && fprintf(file, "%s\n", expected) > 0;
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    if (!ok)
    {
        exit(1);
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fputs("usage: setup-build-tools PARENT\n", stderr);
        exit(2);
    }
    struct utsname system_info;
    if (uname(&system_info) != 0 || strcmp(system_info.sysname, "Linux") != 0 || strcmp(system_info.machine, "x86_64") != 0 ||
        !resolve_tools() || !resolve_release_tool())
    {
        exit(1);
    }
    atexit(cleanup_release_tool);
    char* cmake_version = release_value("version", "cmake");
    char* cmake_digest = release_value("digest", "cmake");
    char* ninja_version = release_value("version", "ninja");
    char* ninja_digest = release_value("digest", "ninja");
    char destination[PATH_MAX];
    format_text(destination, sizeof(destination), "%s/cmake-%s-ninja-%s", argv[1], cmake_version, ninja_version);
    char expected[1024];
    format_text(expected, sizeof(expected), "cmake %s %s, ninja %s %s", cmake_version, cmake_digest, ninja_version, ninja_digest);
    char parent[PATH_MAX];
    format_text(parent, sizeof(parent), "%s", argv[1]);
    if (!make_directories(parent))
    {
        exit(1);
    }
    char lock_path[PATH_MAX];
    format_text(lock_path, sizeof(lock_path), "%s.lock", destination);
    int lock = open(lock_path, O_CREAT | O_WRONLY, 0666);
    bool locked = lock >= 0;
    while (locked && flock(lock, LOCK_EX) != 0)
    {
        locked = errno == EINTR;
    }
    if (!locked)
    {
        exit(1);
    }
    atexit(cleanup_temporary);
    char complete_path[PATH_MAX];
    format_text(complete_path, sizeof(complete_path), "%s/.complete", destination);
    if (!reads_line(complete_path, expected))
    {
        char template[PATH_MAX];
        format_text(template, sizeof(template), "%s.XXXXXXXX", destination);
        if (mkdtemp(template) == NULL)
        {
            exit(1);
        }
        format_text(temporary_directory, sizeof(temporary_directory), "%s", template);
        char tree[PATH_MAX];
        char cmake_archive[PATH_MAX];
        char cmake_tarball[PATH_MAX];
        char ninja_zip[PATH_MAX];
        char cmake_path[PATH_MAX];
        char ctest_path[PATH_MAX];
        char ninja_path[PATH_MAX];
        format_text(cmake_archive, sizeof(cmake_archive), "cmake-%s-linux-x86_64", cmake_version);
        format_text(cmake_tarball, sizeof(cmake_tarball), "%s/cmake.tar.gz", temporary_directory);
        format_text(ninja_zip, sizeof(ninja_zip), "%s/ninja.zip", temporary_directory);
        format_text(tree, sizeof(tree), "%s/tree", temporary_directory);
        format_text(cmake_path, sizeof(cmake_path), "%s/bin/cmake", tree);
        format_text(ctest_path, sizeof(ctest_path), "%s/bin/ctest", tree);
        format_text(ninja_path, sizeof(ninja_path), "%s/bin/ninja", tree);
        char* get_cmake[] = { release_tool, "get", "cmake", cmake_tarball, NULL };
        int status = run_command(get_cmake, NULL, -1, -1);
        if (status != 0)
        {
            exit(status);
        }
        if (mkdir(tree, 0777) != 0)
        {
            exit(1);
        }
        char short_version[256];
        format_text(short_version, sizeof(short_version), "%s", cmake_version);
        char* dot = strrchr(short_version, '.');
        if (dot != NULL)
        {
            *dot = 0;
        }
        char shared_path[PATH_MAX];
        char license_path[PATH_MAX];
        char bin_member[PATH_MAX];
        char ctest_member[PATH_MAX];
        char share_member[PATH_MAX];
        char license_member[PATH_MAX];
        format_text(bin_member, sizeof(bin_member), "%s/bin/cmake", cmake_archive);
        format_text(ctest_member, sizeof(ctest_member), "%s/bin/ctest", cmake_archive);
        format_text(share_member, sizeof(share_member), "%s/share/cmake-%s", cmake_archive, short_version);
        format_text(license_member, sizeof(license_member), "%s/doc/cmake/LICENSE.rst", cmake_archive);
        format_text(shared_path, sizeof(shared_path), "%s", share_member);
        format_text(license_path, sizeof(license_path), "%s", license_member);
        char* tar_arguments[] = {
            "tar", "-xzf", cmake_tarball, "-C", tree, "--strip-components=1", "--no-same-owner",
            bin_member, ctest_member, share_member, license_member, NULL
        };
        status = run_command(tar_arguments, NULL, -1, -1);
        if (status != 0)
        {
            exit(status);
        }
        (void)unlink(cmake_tarball);
        char* get_ninja[] = { release_tool, "get", "ninja", ninja_zip, NULL };
        status = run_command(get_ninja, NULL, -1, -1);
        if (status != 0)
        {
            exit(status);
        }
        char bin_directory[PATH_MAX];
        format_text(bin_directory, sizeof(bin_directory), "%s/bin", tree);
        char* extract_ninja[] = { "../bin/cmake", "-E", "tar", "xf", ninja_zip, NULL };
        status = run_command(extract_ninja, bin_directory, -1, -1);
        if (status != 0)
        {
            exit(status);
        }
        if (chmod(ninja_path, 0755) != 0 || unlink(ninja_zip) != 0)
        {
            exit(1);
        }
        char cmake_expected[512];
        char ctest_expected[512];
        format_text(cmake_expected, sizeof(cmake_expected), "cmake version %s", cmake_version);
        format_text(ctest_expected, sizeof(ctest_expected), "ctest version %s", cmake_version);
        char* cmake_version_args[] = { cmake_path, "--version", NULL };
        char* ctest_version_args[] = { ctest_path, "--version", NULL };
        char* ninja_version_args[] = { ninja_path, "--version", NULL };
        check_version(cmake_path, cmake_version_args, cmake_expected);
        check_version(ctest_path, ctest_version_args, ctest_expected);
        check_version(ninja_path, ninja_version_args, ninja_version);
        char tree_complete[PATH_MAX];
        format_text(tree_complete, sizeof(tree_complete), "%s/.complete", tree);
        write_completion(tree_complete, expected);
        struct stat info;
        if (lstat(destination, &info) == 0 && !remove_tree(destination))
        {
            exit(1);
        }
        if (rename(tree, destination) != 0)
        {
            exit(1);
        }
        (void)remove_tree(temporary_directory);
        temporary_directory[0] = 0;
    }
    char destination_cmake[PATH_MAX];
    char destination_ninja[PATH_MAX];
    format_text(destination_cmake, sizeof(destination_cmake), "%s/bin/cmake", destination);
    format_text(destination_ninja, sizeof(destination_ninja), "%s/bin/ninja", destination);
    char cmake_expected[512];
    char ctest_expected[512];
    format_text(cmake_expected, sizeof(cmake_expected), "cmake version %s", cmake_version);
    format_text(ctest_expected, sizeof(ctest_expected), "ctest version %s", cmake_version);
    char* cmake_version_args[] = { destination_cmake, "--version", NULL };
    char* ninja_version_args[] = { destination_ninja, "--version", NULL };
    check_version(destination_cmake, cmake_version_args, cmake_expected);
    check_version(destination_ninja, ninja_version_args, ninja_version);
    printf("%s/bin\n", destination);
    free(cmake_version);
    free(cmake_digest);
    free(ninja_version);
    free(ninja_digest);
    return 0;
}
