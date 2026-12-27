// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Isolated Git integration fixtures for the shell hooks and src/buster/tools/ci/dco.c,
// which it builds with cc; no compiler build.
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
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_ARGV(...) ((char*[]){ __VA_ARGS__, NULL })

static char source[PATH_MAX];
static char temporary[PATH_MAX];
static char dco_path[PATH_MAX];
static const char trailer[] = "Signed-off-by: David Gonzalez Martin <davidgmbb@gmail.com>";
static int number;

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("FAIL: ", stderr);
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
        fail_fixture("formatted path or text too long");
    }
}

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_all(void)
{
    if (temporary[0] != 0)
    {
        (void)nftw(temporary, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_v(char* const arguments[], const char* out_path, bool append, const char* err_path, bool merge_err)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        int out_fd = -1;
        if (out_path != NULL)
        {
            int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
            out_fd = open(out_path, flags, 0666);
            ok = out_fd >= 0 && dup2(out_fd, STDOUT_FILENO) >= 0;
        }
        if (ok && merge_err)
        {
            if (out_fd >= 0)
            {
                ok = dup2(out_fd, STDERR_FILENO) >= 0;
            }
            else
            {
                ok = dup2(STDOUT_FILENO, STDERR_FILENO) >= 0;
            }
        }
        else if (ok && err_path != NULL)
        {
            int err_fd = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            ok = err_fd >= 0 && dup2(err_fd, STDERR_FILENO) >= 0;
            if (err_fd >= 0 && err_fd != STDERR_FILENO)
            {
                close(err_fd);
            }
        }
        if (out_fd >= 0 && out_fd != STDOUT_FILENO && out_fd != STDERR_FILENO)
        {
            close(out_fd);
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
            result = status_value(raw);
        }
    }
    return result;
}

static int run_command(char* const arguments[])
{
    return run_v(arguments, NULL, false, NULL, false);
}

static void require_status(int status, const char* message)
{
    if (status != 0)
    {
        fail_fixture("%s", message);
    }
}

static char* capture_command(char* const arguments[], int* status_out)
{
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        fail_fixture("cannot create pipe");
    }
    pid_t child = fork();
    char* result = NULL;
    if (child == 0)
    {
        close(descriptors[0]);
        if (dup2(descriptors[1], STDOUT_FILENO) < 0)
        {
            _exit(127);
        }
        close(descriptors[1]);
        execvp(arguments[0], arguments);
        _exit(127);
    }
    close(descriptors[1]);
    size_t capacity = 4096;
    size_t length = 0;
    result = malloc(capacity + 1);
    bool ok = child > 0 && result != NULL;
    while (ok)
    {
        if (length == capacity)
        {
            capacity *= 2;
            char* grown = realloc(result, capacity + 1);
            ok = grown != NULL;
            if (ok)
            {
                result = grown;
            }
        }
        if (ok)
        {
            ssize_t got = read(descriptors[0], result + length, capacity - length);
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
    close(descriptors[0]);
    int raw = 0;
    int status = 1;
    if (child > 0)
    {
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        status = waited == child ? status_value(raw) : 1;
    }
    if (!ok)
    {
        free(result);
        result = NULL;
    }
    else
    {
        while (length > 0 && result[length - 1] == '\n')
        {
            result[--length] = 0;
        }
        result[length] = 0;
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return result;
}

static char* slurp(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long length = ftell(file);
            if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
            {
                data = malloc((size_t)length + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)length, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static void trim_trailing_newlines(char* text)
{
    size_t length = strlen(text);
    while (length > 0 && text[length - 1] == '\n')
    {
        text[--length] = 0;
    }
}

static char* slurp_trimmed_or_empty(const char* path)
{
    char* data = slurp(path);
    char* result = data != NULL ? data : strdup("");
    if (result == NULL)
    {
        fail_fixture("out of memory");
    }
    trim_trailing_newlines(result);
    return result;
}

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fputs(text, file) >= 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    if (!ok)
    {
        fail_fixture("cannot write %s", path);
    }
}

static void write_format(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fail_fixture("cannot format content for %s", path);
    }
    write_text(path, text);
    free(text);
}

static void append_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fputs(text, file) >= 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    if (!ok)
    {
        fail_fixture("cannot append %s", path);
    }
}

static bool entry_exists(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static bool is_symlink(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0 && S_ISLNK(info.st_mode);
}

static bool is_executable(const char* path)
{
    return access(path, X_OK) == 0;
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static void make_directory(const char* path)
{
    if (mkdir(path, 0777) != 0)
    {
        fail_fixture("cannot create directory %s", path);
    }
}

static void make_directories(const char* path)
{
    char buffer[PATH_MAX];
    if (strlen(path) >= sizeof(buffer))
    {
        fail_fixture("path too long");
    }
    strcpy(buffer, path);
    for (char* at = buffer + 1; *at != 0; at += 1)
    {
        if (*at == '/')
        {
            *at = 0;
            if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
            {
                fail_fixture("cannot create %s", buffer);
            }
            *at = '/';
        }
    }
    if (mkdir(buffer, 0777) != 0 && errno != EEXIST)
    {
        fail_fixture("cannot create %s", buffer);
    }
}

static void remove_path(const char* path)
{
    if (entry_exists(path) && (nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0))
    {
        fail_fixture("cannot remove %s", path);
    }
}

static void touch_file(const char* path)
{
    FILE* file = fopen(path, "ab");
    if (file == NULL || fclose(file) != 0)
    {
        fail_fixture("cannot touch %s", path);
    }
}

static void copy_file(const char* from, const char* to)
{
    FILE* input = fopen(from, "rb");
    if (input == NULL)
    {
        fail_fixture("cannot read %s", from);
    }
    FILE* output = fopen(to, "wb");
    if (output == NULL)
    {
        fclose(input);
        fail_fixture("cannot write %s", to);
    }
    bool ok = true;
    unsigned char buffer[8192];
    while (ok)
    {
        size_t got = fread(buffer, 1, sizeof(buffer), input);
        if (got > 0)
        {
            ok = fwrite(buffer, 1, got, output) == got;
        }
        if (got < sizeof(buffer))
        {
            if (ferror(input))
            {
                ok = false;
            }
            break;
        }
    }
    ok = fclose(output) == 0 && ok;
    fclose(input);
    if (!ok)
    {
        fail_fixture("cannot copy %s to %s", from, to);
    }
}

static void copy_tree(const char* from, const char* to)
{
    require_status(run_command(BUSTER_ARGV("cp", "-R", (char*)from, (char*)to)), "cannot copy tree");
}

static void replace_exact_line(const char* path, const char* old_line, const char* new_line)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail_fixture("cannot read %s", path);
    }
    char old_with_newline[PATH_MAX];
    char new_with_newline[PATH_MAX];
    format_text(old_with_newline, sizeof(old_with_newline), "%s\n", old_line);
    format_text(new_with_newline, sizeof(new_with_newline), "%s\n", new_line);
    char* at = strstr(data, old_with_newline);
    bool found = at != NULL && (at == data || at[-1] == '\n');
    if (found)
    {
        size_t prefix_length = (size_t)(at - data);
        size_t old_length = strlen(old_with_newline);
        size_t suffix_length = strlen(at + old_length);
        size_t new_length = strlen(new_with_newline);
        char* updated = malloc(prefix_length + new_length + suffix_length + 1);
        if (updated == NULL)
        {
            fail_fixture("out of memory");
        }
        memcpy(updated, data, prefix_length);
        memcpy(updated + prefix_length, new_with_newline, new_length);
        memcpy(updated + prefix_length + new_length, at + old_length, suffix_length + 1);
        write_text(path, updated);
        free(updated);
    }
    free(data);
    if (!found)
    {
        fail_fixture("line not found in %s: %s", path, old_line);
    }
}

static void remove_last_line(const char* path)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail_fixture("cannot read %s", path);
    }
    size_t length = strlen(data);
    if (length > 0 && data[length - 1] == '\n')
    {
        length -= 1;
    }
    while (length > 0 && data[length - 1] != '\n')
    {
        length -= 1;
    }
    data[length] = 0;
    write_text(path, data);
    free(data);
}

static bool has_exact_line(const char* text, const char* wanted)
{
    bool found = false;
    if (text != NULL)
    {
        size_t wanted_length = strlen(wanted);
        const char* at = text;
        while (*at != 0 && !found)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length == wanted_length && memcmp(at, wanted, length) == 0)
            {
                found = true;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    return found;
}

static size_t count_exact_line(const char* text, const char* wanted)
{
    size_t count = 0;
    if (text != NULL)
    {
        size_t wanted_length = strlen(wanted);
        const char* at = text;
        while (*at != 0)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length == wanted_length && memcmp(at, wanted, length) == 0)
            {
                count += 1;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    return count;
}

static bool has_nonempty_line(const char* text, const char* wanted, bool last_only)
{
    const char* last = NULL;
    bool found = false;
    if (text != NULL)
    {
        const char* at = text;
        while (*at != 0)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length > 0)
            {
                last = at;
                if (length == strlen(wanted) && memcmp(at, wanted, length) == 0)
                {
                    found = true;
                }
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    bool result = found;
    if (last_only)
    {
        if (last == NULL)
        {
            result = false;
        }
        else
        {
            const char* newline = strchr(last, '\n');
            size_t length = newline != NULL ? (size_t)(newline - last) : strlen(last);
            result = length == strlen(wanted) && memcmp(last, wanted, length) == 0;
        }
    }
    return result;
}

static void expect_true(bool condition, const char* message)
{
    if (!condition)
    {
        fail_fixture("%s", message);
    }
}

static void expect_contains(const char* text, const char* needle, const char* message)
{
    if (text == NULL || strstr(text, needle) == NULL)
    {
        fail_fixture("%s", message);
    }
}

static void expect_file_contains(const char* path, const char* needle, const char* message)
{
    char* data = slurp(path);
    expect_contains(data, needle, message);
    free(data);
}

static void expect_file_prefix_line(const char* path, const char* prefix, const char* message)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        const char* at = data;
        while (*at != 0 && !found)
        {
            if (strncmp(at, prefix, strlen(prefix)) == 0)
            {
                found = true;
            }
            const char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    expect_true(found, message);
    free(data);
}

static char* marker_value(void)
{
    int status = 1;
    char* marker_path = capture_command(BUSTER_ARGV("git", "rev-parse", "--git-path", "buster-dco-sign-off"), &status);
    if (status != 0 || marker_path == NULL)
    {
        free(marker_path);
        fail_fixture("cannot locate the sign-off marker");
    }
    char* value = slurp_trimmed_or_empty(marker_path);
    free(marker_path);
    return value;
}

static void new_repository(void)
{
    number += 1;
    char repository[PATH_MAX];
    format_text(repository, sizeof(repository), "%s/repo-%d", temporary, number);
    make_directory(repository);
    if (chdir(repository) != 0)
    {
        fail_fixture("cannot enter %s", repository);
    }
    require_status(run_command(BUSTER_ARGV("git", "init", "-q", "--template=", "-b", "main")), "cannot initialize repository");
    make_directory(".git/hooks");
    require_status(run_command(BUSTER_ARGV("git", "config", "user.name", "DCO test agent")), "cannot set user name");
    require_status(run_command(BUSTER_ARGV("git", "config", "user.email", "agent@example.invalid")), "cannot set user email");
    require_status(run_command(BUSTER_ARGV("git", "config", "core.commentChar", "#")), "cannot set comment character");
    char hooks_source[PATH_MAX];
    format_text(hooks_source, sizeof(hooks_source), "%s/.githooks", source);
    copy_tree(hooks_source, ".");
}

static void new_empty_repository(void)
{
    number += 1;
    char repository[PATH_MAX];
    format_text(repository, sizeof(repository), "%s/repo-%d", temporary, number);
    make_directory(repository);
    if (chdir(repository) != 0)
    {
        fail_fixture("cannot enter %s", repository);
    }
    require_status(run_command(BUSTER_ARGV("git", "init", "-q", "--template=", "-b", "main")), "cannot initialize repository");
    make_directory(".git/hooks");
    require_status(run_command(BUSTER_ARGV("git", "config", "user.name", "DCO test agent")), "cannot set user name");
    require_status(run_command(BUSTER_ARGV("git", "config", "user.email", "agent@example.invalid")), "cannot set user email");
    require_status(run_command(BUSTER_ARGV("git", "config", "core.commentChar", "#")), "cannot set comment character");
}

static void signed_commit(void)
{
    int status = 1;
    char* message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && message != NULL, "cannot read the commit message");
    expect_true(count_exact_line(message, trailer) == 1, "expected exactly one maintainer trailer");
    expect_true(has_nonempty_line(message, trailer, true), "maintainer trailer must be last");
    free(message);
    char* email = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%ae"), &status);
    expect_true(status == 0 && email != NULL && strcmp(email, "agent@example.invalid") == 0, "author identity changed");
    free(email);
}

static void unsigned_commit(void)
{
    int status = 1;
    char* message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && message != NULL, "cannot read the commit message");
    if (has_exact_line(message, trailer))
    {
        free(message);
        fail_fixture("unexpected maintainer certification");
    }
    free(message);
}

static char* config_get(const char* scope, const char* key)
{
    int status = 1;
    char* value;
    if (scope != NULL)
    {
        value = capture_command(BUSTER_ARGV("git", "config", (char*)scope, "--get", (char*)key), &status);
    }
    else
    {
        value = capture_command(BUSTER_ARGV("git", "config", "--get", (char*)key), &status);
    }
    if (value == NULL)
    {
        value = strdup("");
        if (value == NULL)
        {
            fail_fixture("out of memory");
        }
    }
    return value;
}

static void config_set(const char* scope, const char* key, const char* value)
{
    int status;
    if (scope != NULL)
    {
        status = run_command(BUSTER_ARGV("git", "config", (char*)scope, (char*)key, (char*)value));
    }
    else
    {
        status = run_command(BUSTER_ARGV("git", "config", (char*)key, (char*)value));
    }
    require_status(status, "git config failed");
}

static int run_with_env(char* const arguments[], const char* name1, const char* value1, const char* name2,
                        const char* value2, const char* out_path, bool append, const char* err_path, bool merge_err)
{
    const char* old1 = name1 != NULL ? getenv(name1) : NULL;
    const char* old2 = name2 != NULL ? getenv(name2) : NULL;
    bool had1 = old1 != NULL;
    bool had2 = old2 != NULL;
    char* saved1 = had1 ? strdup(old1) : NULL;
    char* saved2 = had2 ? strdup(old2) : NULL;
    if (name1 != NULL)
    {
        if (value1 != NULL)
        {
            (void)setenv(name1, value1, 1);
        }
        else
        {
            (void)unsetenv(name1);
        }
    }
    if (name2 != NULL)
    {
        if (value2 != NULL)
        {
            (void)setenv(name2, value2, 1);
        }
        else
        {
            (void)unsetenv(name2);
        }
    }
    int status = run_v(arguments, out_path, append, err_path, merge_err);
    if (name1 != NULL)
    {
        if (had1)
        {
            (void)setenv(name1, saved1, 1);
        }
        else
        {
            (void)unsetenv(name1);
        }
    }
    if (name2 != NULL)
    {
        if (had2)
        {
            (void)setenv(name2, saved2, 1);
        }
        else
        {
            (void)unsetenv(name2);
        }
    }
    free(saved1);
    free(saved2);
    return status;
}

static void section_startup(void)
{
    new_repository();
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "enable-sign-off failed");
    char* marker = marker_value();
    expect_true(marker[0] == 0, "startup persisted consent");
    free(marker);
    char* hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "startup enabled unrequested hooks");
    free(hooks);
    require_status(run_command(BUSTER_ARGV("git", "-c", "core.hooksPath=.githooks", "commit", "--allow-empty", "-qm", "No opt-in")),
                   "No opt-in commit failed");
    unsigned_commit();
    puts("PASS: unconfigured startup and installed hook do not sign");

    char global_path[PATH_MAX];
    format_text(global_path, sizeof(global_path), "%s/global", temporary);
    require_status(run_command(BUSTER_ARGV("git", "config", "--file", global_path, "buster.dcoSignOff", "davidgmbb")),
                   "cannot write global configuration");
    require_status(run_with_env(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh"), "GIT_CONFIG_GLOBAL", global_path,
                                NULL, NULL, NULL, false, NULL, false),
                   "enable-sign-off with global setting failed");
    hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "global consent installed hooks");
    free(hooks);
    require_status(run_with_env(BUSTER_ARGV("git", "-c", "core.hooksPath=.githooks", "commit", "--allow-empty", "-qm",
                                             "Global setting is not consent"),
                                "GIT_CONFIG_GLOBAL", global_path, NULL, NULL, NULL, false, NULL, false),
                   "global setting commit failed");
    unsigned_commit();
    puts("PASS: global configuration cannot opt in another checkout");

    new_empty_repository();
    char hook_path[PATH_MAX];
    format_text(hook_path, sizeof(hook_path), "%s/.githooks/enable-sign-off.sh", source);
    require_status(run_v(BUSTER_ARGV("sh", hook_path), "setup-output", false, NULL, false), "startup without .githooks failed");
    marker = marker_value();
    expect_true(marker[0] == 0, "startup without .githooks persisted consent");
    free(marker);
    hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "startup without .githooks installed hooks");
    free(hooks);
    char bad_project[PATH_MAX];
    format_text(bad_project, sizeof(bad_project), "%s/does-not-exist", temporary);
    int status = run_with_env(BUSTER_ARGV("sh", hook_path), "CLAUDE_PROJECT_DIR", bad_project, NULL, NULL, NULL, false, NULL, false);
    expect_true(status == 0, "no-argument startup failed on a bad project directory");
    puts("PASS: no-argument startup without .githooks or a valid project directory is a no-op");

    new_empty_repository();
    status = run_v(BUSTER_ARGV("sh", hook_path, "--maintainer-session"), "setup-output", false, NULL, true);
    expect_true(status != 0, "maintainer setup succeeded without .githooks");
    marker = marker_value();
    expect_true(marker[0] == 0, "failed setup persisted consent");
    free(marker);
    hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "failed setup installed hooks");
    free(hooks);
    puts("PASS: maintainer setup without .githooks fails without recording consent");
}

static void run_nested_maintainer_setup(void)
{
    char previous[PATH_MAX];
    if (getcwd(previous, sizeof(previous)) == NULL || chdir("nested") != 0)
    {
        fail_fixture("cannot enter nested directory");
    }
    int status = run_v(BUSTER_ARGV("sh", "../.githooks/enable-sign-off.sh", "--maintainer-session"), "../setup-output",
                       false, NULL, true);
    if (chdir(previous) != 0)
    {
        fail_fixture("cannot leave nested directory");
    }
    require_status(status, "nested maintainer setup failed");
}

static void section_persistent_opt_in(void)
{
    new_repository();
    make_directory("nested");
    run_nested_maintainer_setup();
    char* marker = marker_value();
    expect_true(strcmp(marker, "davidgmbb") == 0, "consent not persisted");
    free(marker);
    char* shared = config_get(NULL, "buster.dcoSignOff");
    expect_true(shared[0] == 0, "consent went into shared configuration");
    free(shared);
    char* hooks = config_get("--local", "core.hooksPath");
    expect_true(strcmp(hooks, ".githooks") == 0, "hook not installed");
    free(hooks);
    expect_file_contains("setup-output", "every commit made here, by any author, and no other worktree",
                         "missing worktree-scope warning");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Persistent opt-in", "-m",
                                             "Co-Authored-By: Test Agent <agent@example.invalid>")),
                   "signed commit failed");
    signed_commit();
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "idempotent setup failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Already signed", "-m", (char*)trailer)),
                   "already-signed commit failed");
    signed_commit();
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "-b", "merge-side")), "checkout merge-side failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Merge side")), "merge-side commit failed");
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "main")), "checkout main failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Merge main")), "main commit failed");
    require_status(run_command(BUSTER_ARGV("git", "merge", "--no-ff", "-q", "merge-side", "-m", "Merge side into main")),
                   "merge failed");
    signed_commit();
    puts("PASS: persistent opt-in, nested setup, merge, unchanged author and idempotent trailers");

    const char* disabled_values[] = { "off", "", "someone-else" };
    for (size_t i = 0; i < sizeof(disabled_values) / sizeof(disabled_values[0]); i += 1)
    {
        require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Explicit opt-out"),
                                    "BUSTER_DCO_SIGN_OFF", disabled_values[i], NULL, NULL, NULL, false, NULL, false),
                       "explicit opt-out commit failed");
        unsigned_commit();
    }
    puts("PASS: present environment values override persistent consent");

    config_set("--local", "buster.dcoSignOff", "off");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false,
                         NULL, true),
                   "setup with local opt-out failed");
    char* value = config_get("--local", "buster.dcoSignOff");
    expect_true(strcmp(value, "off") == 0, "session overrode revocation");
    free(value);
    expect_file_contains("setup-output", "leaving it disabled", "missing revocation diagnostic");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Persistent opt-out")),
                   "persistent opt-out commit failed");
    unsigned_commit();
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Explicit temporary opt-in"),
                                "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, NULL, false, NULL, false),
                   "temporary opt-in commit failed");
    signed_commit();
    value = config_get("--local", "buster.dcoSignOff");
    expect_true(strcmp(value, "off") == 0, "temporary opt-in changed persistent setting");
    free(value);
    config_set("--local", "buster.dcoSignOff", "someone-else");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false,
                         NULL, true),
                   "setup with local non-consent failed");
    value = config_get("--local", "buster.dcoSignOff");
    expect_true(strcmp(value, "someone-else") == 0, "session overrode a local non-consent");
    free(value);
    expect_file_contains("setup-output", "leaving it disabled", "missing local non-consent diagnostic");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Local non-consent")),
                   "local non-consent commit failed");
    unsigned_commit();
    puts("PASS: persistent revocation and local non-consent survive startup; environment override is temporary");
}

static void section_initial_opt_out_and_legacy(void)
{
    const char* disabled_values[] = { "off", "", "someone-else" };
    for (size_t i = 0; i < sizeof(disabled_values) / sizeof(disabled_values[0]); i += 1)
    {
        new_repository();
        require_status(run_with_env(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"),
                                    "BUSTER_DCO_SIGN_OFF", disabled_values[i], NULL, NULL, "setup-output", false, NULL, true),
                       "disabled session setup failed");
        char* marker = marker_value();
        expect_true(marker[0] == 0, "disabled session persisted consent");
        free(marker);
        char* hooks = config_get("--local", "core.hooksPath");
        expect_true(hooks[0] == 0, "disabled session installed hooks");
        free(hooks);
        expect_file_contains("setup-output", "leaving it disabled", "missing disabled diagnostic");
    }
    puts("PASS: explicit opt-out blocks initial setup");

    new_repository();
    require_status(run_with_env(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh"), "BUSTER_DCO_SIGN_OFF", "davidgmbb",
                                NULL, NULL, NULL, false, NULL, false),
                   "legacy environment setup failed");
    char* marker = marker_value();
    expect_true(marker[0] == 0, "legacy environment consent became persistent");
    free(marker);
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Legacy opt-in"),
                                "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, NULL, false, NULL, false),
                   "legacy opt-in commit failed");
    signed_commit();
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Legacy opt-in removed")),
                   "legacy revocation commit failed");
    unsigned_commit();
    puts("PASS: legacy environment-only setup retains its revocation behavior");
}

static void expect_same_files(const char* left, const char* right, const char* message)
{
    char* a = slurp(left);
    char* b = slurp(right);
    bool same = a != NULL && b != NULL && strcmp(a, b) == 0;
    free(a);
    free(b);
    expect_true(same, message);
}

static void section_copy_guards_and_comment_mode(void)
{
    new_repository();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL, false),
                   "maintainer setup failed");
    const char* states[] = { "rebase-merge", "rebase-apply", "CHERRY_PICK_HEAD" };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i += 1)
    {
        int status = 1;
        char* state_path = capture_command(BUSTER_ARGV("git", "rev-parse", "--git-path", (char*)states[i]), &status);
        expect_true(status == 0 && state_path != NULL, "cannot resolve Git state path");
        if (strcmp(states[i], "CHERRY_PICK_HEAD") == 0)
        {
            touch_file(state_path);
        }
        else
        {
            make_directory(state_path);
        }
        write_text("message", "Copied historical commit\n");
        copy_file("message", "expected");
        require_status(run_command(BUSTER_ARGV("sh", ".githooks/commit-msg", "message")), "commit-msg failed in copy state");
        expect_same_files("message", "expected", "signed while copy state exists");
        remove_path(state_path);
        free(state_path);
    }
    config_set(NULL, "trailer.signed-off-by.key", "Wrong-Trailer");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Trailer configuration is isolated")),
                   "trailer configuration commit failed");
    signed_commit();
    int status = 1;
    char* before = capture_command(BUSTER_ARGV("git", "rev-parse", "HEAD"), &status);
    expect_true(status == 0 && before != NULL, "cannot read HEAD");
    status = run_v(BUSTER_ARGV("git", "-c", "core.commentChar=auto", "commit", "--allow-empty", "-qm", "Ambiguous comments"),
                   NULL, false, "auto-error", false);
    expect_true(status != 0, "automatic comment character was accepted");
    expect_file_contains("auto-error", "BUSTER_DCO_SIGN_OFF=off", "automatic-comment error omits the suppression command");
    char* after = capture_command(BUSTER_ARGV("git", "rev-parse", "HEAD"), &status);
    expect_true(status == 0 && after != NULL && strcmp(before, after) == 0, "failed commit changed HEAD");
    free(before);
    free(after);
    puts("PASS: copy-state guards, trailer isolation and automatic-comment refusal");
}

static void section_existing_hooks_and_options(void)
{
    new_repository();
    config_set(NULL, "core.hooksPath", ".custom-hooks");
    make_directory(".custom-hooks");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false, NULL, false),
                   "setup with custom hooks path failed");
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, ".custom-hooks") == 0, "replaced custom hooks path");
    free(hooks);
    expect_file_contains("setup-output", "hook is off", "missing custom-hook diagnostic");
    puts("PASS: custom hooks path is preserved and reported");

    new_repository();
    write_text(".git/hooks/pre-commit", "#!/bin/sh\nexit 0\n");
    require_status(chmod(".git/hooks/pre-commit", 0755), "cannot make pre-commit executable");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false, NULL, false),
                   "setup with existing hooks failed");
    hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "disabled existing Git hooks");
    free(hooks);
    expect_file_contains("setup-output", "hook is off", "missing existing-hook diagnostic");
    puts("PASS: existing .git/hooks are preserved");

    new_repository();
    require_status(symlink("../missing", ".git/hooks/pre-commit"), "cannot create hook symlink");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false, NULL, false),
                   "setup with hook symlink failed");
    hooks = config_get("--local", "core.hooksPath");
    expect_true(hooks[0] == 0, "ignored existing hook symlink");
    free(hooks);
    puts("PASS: hook symlinks are preserved");

    new_repository();
    int status = run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--unknown"));
    expect_true(status != 0, "unknown option accepted");
    char* marker = marker_value();
    expect_true(marker[0] == 0, "invalid invocation persisted consent");
    free(marker);
    puts("PASS: unknown options fail without recording consent");
}

static void change_directory(const char* path)
{
    if (chdir(path) != 0)
    {
        fail_fixture("cannot enter %s", path);
    }
}

static void section_worktree_scope(void)
{
    char main_tree[PATH_MAX];
    char setup_output[PATH_MAX];
    char status_output[PATH_MAX];
    char tree_a[PATH_MAX];
    char tree_b[PATH_MAX];
    char tree_c[PATH_MAX];
    char moved_b[PATH_MAX];
    char global_consent[PATH_MAX];
    char global_opt_out[PATH_MAX];
    format_text(setup_output, sizeof(setup_output), "%s/setup-output", temporary);
    format_text(status_output, sizeof(status_output), "%s/status", temporary);
    format_text(tree_a, sizeof(tree_a), "%s/tree a", temporary);
    format_text(tree_b, sizeof(tree_b), "%s/tree b", temporary);
    format_text(tree_c, sizeof(tree_c), "%s/tree c", temporary);
    format_text(moved_b, sizeof(moved_b), "%s/moved b", temporary);
    format_text(global_consent, sizeof(global_consent), "%s/global-consent", temporary);
    format_text(global_opt_out, sizeof(global_opt_out), "%s/global-opt-out", temporary);

    new_repository();
    require_status(run_command(BUSTER_ARGV("git", "add", ".githooks")), "cannot add .githooks");
    require_status(run_command(BUSTER_ARGV("git", "commit", "-qm", "Track hooks for linked worktrees")), "cannot track hooks");
    if (getcwd(main_tree, sizeof(main_tree)) == NULL)
    {
        fail_fixture("cannot read repository path");
    }
    require_status(run_command(BUSTER_ARGV("git", "worktree", "add", "-q", "-b", "tree-a", tree_a)), "cannot add tree a");
    require_status(run_command(BUSTER_ARGV("git", "worktree", "add", "-q", "-b", "tree-b", tree_b)), "cannot add tree b");
    change_directory(tree_a);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), setup_output, false, NULL, true),
                   "tree a setup failed");
    expect_file_contains(setup_output, "enabled for this worktree only", "setup omits its worktree scope");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Worktree A")), "tree A commit failed");
    signed_commit();
    change_directory(tree_b);
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "tree b startup failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Worktree B")), "tree B commit failed");
    unsigned_commit();
    change_directory(main_tree);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Main worktree")), "main worktree commit failed");
    unsigned_commit();
    require_status(run_command(BUSTER_ARGV("git", "worktree", "add", "-q", "-b", "tree-c", tree_c)), "cannot add tree c");
    change_directory(tree_c);
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "tree c startup failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Worktree C, created later")),
                   "tree C commit failed");
    unsigned_commit();
    puts("PASS: enabling A signs A alone; B, the main worktree and a later C stay unsigned");

    change_directory(tree_b);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL, false),
                   "tree b setup failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, separately enabled")),
                   "tree B enabled commit failed");
    signed_commit();
    change_directory(tree_a);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--revoke"), setup_output, false, NULL, false),
                   "tree a revocation failed");
    char* marker = marker_value();
    expect_true(strcmp(marker, "off") == 0, "revocation not recorded");
    free(marker);
    expect_file_contains(setup_output, "disabled for this worktree", "revocation omits its scope");
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "revoked startup failed");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), setup_output, false, NULL, false),
                   "revoked setup failed");
    expect_file_contains(setup_output, "leaving it disabled", "setup re-enabled a revoked worktree");
    marker = marker_value();
    expect_true(strcmp(marker, "off") == 0, "startup restored a revoked opt-in");
    free(marker);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "A, revoked")), "A revoked commit failed");
    unsigned_commit();
    change_directory(tree_b);
    marker = marker_value();
    expect_true(strcmp(marker, "davidgmbb") == 0, "revoking A changed B's state");
    free(marker);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B after A revoked")),
                   "B after A revoked commit failed");
    signed_commit();
    puts("PASS: revoking A leaves B alone, and neither startup nor setup restores A");

    change_directory(tree_a);
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "A, environment opt-in"),
                                "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, NULL, false, NULL, false),
                   "A environment opt-in commit failed");
    signed_commit();
    marker = marker_value();
    expect_true(strcmp(marker, "off") == 0, "environment opt-in changed the marker");
    free(marker);
    change_directory(tree_b);
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, environment opt-out"),
                                "BUSTER_DCO_SIGN_OFF", "off", NULL, NULL, NULL, false, NULL, false),
                   "B environment opt-out commit failed");
    unsigned_commit();
    change_directory(main_tree);
    require_status(run_command(BUSTER_ARGV("git", "worktree", "move", tree_b, moved_b)), "cannot move tree b");
    change_directory(moved_b);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, moved")), "moved B commit failed");
    signed_commit();
    puts("PASS: the environment overrides a marker either way, and a moved worktree keeps its own");

    change_directory(main_tree);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL, false),
                   "main setup failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Main, enabled")), "main enabled commit failed");
    signed_commit();
    char* main_marker = slurp_trimmed_or_empty(".git/buster-dco-sign-off");
    expect_true(strcmp(main_marker, "davidgmbb") == 0, "the main worktree's marker isn't in .git");
    free(main_marker);
    change_directory(tree_c);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "C after main enabled")),
                   "C after main enabled commit failed");
    unsigned_commit();
    require_status(run_command(BUSTER_ARGV("git", "config", "--file", global_consent, "buster.dcoSignOff", "davidgmbb")),
                   "cannot write global consent");
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "C, global consent"),
                                "GIT_CONFIG_GLOBAL", global_consent, NULL, NULL, NULL, false, NULL, false),
                   "C global consent commit failed");
    unsigned_commit();
    require_status(run_command(BUSTER_ARGV("git", "config", "--file", global_opt_out, "buster.dcoSignOff", "off")),
                   "cannot write global opt-out");
    change_directory(moved_b);
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, global opt-out"),
                                "GIT_CONFIG_GLOBAL", global_opt_out, NULL, NULL, NULL, false, NULL, false),
                   "B global opt-out commit failed");
    unsigned_commit();
    puts("PASS: the main worktree has its own marker; global configuration opts out, never in");

    change_directory(main_tree);
    char* bare_before = capture_command(BUSTER_ARGV("git", "config", "--get", "core.bare"), NULL);
    if (bare_before == NULL)
    {
        fail_fixture("cannot read core.bare");
    }
    require_status(run_command(BUSTER_ARGV("git", "config", "extensions.worktreeConfig", "true")),
                   "cannot enable worktree configuration");
    change_directory(tree_c);
    config_set("--worktree", "buster.dcoSignOff", "davidgmbb");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "C, worktree configuration consent")),
                   "C worktree config commit failed");
    unsigned_commit();
    require_status(run_command(BUSTER_ARGV("git", "config", "--worktree", "--unset", "buster.dcoSignOff")),
                   "cannot unset worktree consent");
    change_directory(moved_b);
    config_set("--worktree", "buster.dcoSignOff", "off");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, worktree configuration opt-out")),
                   "B worktree opt-out commit failed");
    unsigned_commit();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), setup_output, false, NULL, false),
                   "B worktree opt-out setup failed");
    expect_file_contains(setup_output, "worktree Git configuration; leaving it disabled",
                         "setup overrode a worktree configuration opt-out");
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), status_output, false, NULL, false), "dco status failed");
    expect_file_contains(status_output, "opt-in: off, from buster.dcoSignOff in worktree",
                         "status misses a worktree configuration opt-out");
    require_status(run_command(BUSTER_ARGV("git", "config", "--worktree", "--unset", "buster.dcoSignOff")),
                   "cannot unset worktree opt-out");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "B, worktree opt-out removed")),
                   "B worktree opt-out removed commit failed");
    signed_commit();
    change_directory(main_tree);
    char* bare_after = capture_command(BUSTER_ARGV("git", "config", "--get", "core.bare"), NULL);
    if (bare_after == NULL)
    {
        fail_fixture("cannot read core.bare");
    }
    expect_true(strcmp(bare_before, bare_after) == 0, "core.bare changed");
    free(bare_before);
    free(bare_after);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Main with worktree configuration")),
                   "main worktree config commit failed");
    signed_commit();
    puts("PASS: existing worktree configuration can opt out, never in, and is left as it was");
}

static void section_legacy_shared_consent(void)
{
    new_repository();
    config_set("--local", "buster.dcoSignOff", "davidgmbb");
    config_set("--local", "core.hooksPath", ".githooks");
    config_set("--local", "custom.setting", "kept");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Legacy shared consent")),
                   "legacy commit failed");
    unsigned_commit();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh"), "setup-output", false, NULL, false),
                   "startup with legacy consent failed");
    expect_file_contains("setup-output", "no longer enables", "startup hides inert legacy consent");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false,
                         NULL, false),
                   "migration setup failed");
    expect_file_contains("setup-output", "Removed the clone-wide", "setup did not report the migration");
    char* legacy = config_get(NULL, "buster.dcoSignOff");
    expect_true(legacy[0] == 0, "legacy consent left behind");
    free(legacy);
    char* marker = marker_value();
    expect_true(strcmp(marker, "davidgmbb") == 0, "migration did not enable this worktree");
    free(marker);
    require_status(run_v(BUSTER_ARGV("git", "config", "--local", "--list"), "config-before", false, NULL, false),
                   "cannot snapshot config before");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         false),
                   "idempotent maintainer setup failed");
    require_status(run_command(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh")), "idempotent startup failed");
    require_status(run_v(BUSTER_ARGV("git", "config", "--local", "--list"), "config-after", false, NULL, false),
                   "cannot snapshot config after");
    expect_same_files("config-before", "config-after", "setup is not idempotent");
    char* custom = config_get(NULL, "custom.setting");
    expect_true(strcmp(custom, "kept") == 0, "setup changed unrelated configuration");
    free(custom);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Migrated")), "migrated commit failed");
    signed_commit();
    puts("PASS: legacy shared consent is inert until a directed setup migrates it, idempotently");
}

static void section_status(void)
{
    new_repository();
    config_set(NULL, "core.hooksPath", ".githooks");
    require_status(run_v(BUSTER_ARGV("git", "config", "--local", "--list"), "config-before", false, NULL, false),
                   "cannot snapshot config before");
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), "status", false, NULL, false), "dco status failed");
    expect_file_contains("status", "opt-in: off, from nothing", "status: no opt-in");
    require_status(run_with_env(BUSTER_ARGV(dco_path, "status"), "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, "status",
                                false, NULL, false),
                   "dco status with environment failed");
    expect_file_contains("status", "opt-in: on, from BUSTER_DCO_SIGN_OFF", "status: environment opt-in");
    expect_file_contains("status", "commit-msg: this worktree's .githooks/commit-msg", "status: direct hook");
    config_set(NULL, "buster.dcoSignOff", "off");
    require_status(run_with_env(BUSTER_ARGV(dco_path, "status"), "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, "status",
                                false, NULL, false),
                   "dco status with environment and config failed");
    expect_file_contains("status", "opt-in: on, from BUSTER_DCO_SIGN_OFF", "status: environment over configuration");
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), "status", false, NULL, false), "dco status failed");
    expect_file_contains("status", "opt-in: off, from buster.dcoSignOff in local", "status: local opt-out");
    require_status(run_command(BUSTER_ARGV("git", "config", "--unset", "buster.dcoSignOff")), "cannot unset buster.dcoSignOff");
    require_status(run_v(BUSTER_ARGV("git", "config", "--local", "--list"), "config-after", false, NULL, false),
                   "cannot snapshot config after");
    expect_same_files("config-before", "config-after", "status changed configuration");
    char* marker = marker_value();
    expect_true(marker[0] == 0, "status recorded consent");
    free(marker);

    require_status(chmod(".githooks/commit-msg", 0644), "cannot make commit-msg non-executable");
    require_status(run_with_env(BUSTER_ARGV(dco_path, "status"), "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, "status",
                                false, NULL, false),
                   "dco status with non-executable hook failed");
    expect_file_contains("status", "NOT executable", "status: non-executable hook");
    require_status(chmod(".githooks/commit-msg", 0755), "cannot make commit-msg executable");
    int status_out = 1;
    char* copy_state = capture_command(BUSTER_ARGV("git", "rev-parse", "--git-path", "rebase-merge"), &status_out);
    expect_true(status_out == 0 && copy_state != NULL, "cannot resolve copy state path");
    make_directory(copy_state);
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), "status", false, NULL, false), "dco status in copy state failed");
    expect_file_contains("status", "rebase or cherry-pick is in progress", "status: copy state");
    if (rmdir(copy_state) != 0)
    {
        fail_fixture("cannot remove copy state directory");
    }
    free(copy_state);
    config_set(NULL, "core.commentChar", "auto");
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), "status", false, NULL, false), "dco status with auto comment failed");
    expect_file_contains("status", "comment prefix", "status: automatic comment prefix");
    config_set(NULL, "core.commentChar", "#");
    config_set(NULL, "core.hooksPath", ".custom-hooks");
    make_directory(".custom-hooks");
    write_text(".custom-hooks/commit-msg", "#!/bin/sh\nexit 0\n");
    require_status(chmod(".custom-hooks/commit-msg", 0755), "cannot make custom commit-msg executable");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         false),
                   "setup with custom hook failed");
    require_status(run_v(BUSTER_ARGV(dco_path, "status"), "status", false, NULL, false), "dco status with custom hook failed");
    expect_file_contains("status", "a hook of its own", "status: custom hook");
    expect_file_contains("status", "the hook isn't active", "status: inactive hook");
    puts("PASS: status reports precedence, opt-outs, hooks, copy state and comment prefixes, and changes nothing");
}

static size_t count_lines_containing(const char* path, const char* needle)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        const char* at = data;
        while (*at != 0)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            char* line = strndup(at, length);
            if (line != NULL && strstr(line, needle) != NULL)
            {
                count += 1;
            }
            free(line);
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static size_t count_lines_with_prefix(const char* path, const char* prefix)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        size_t prefix_length = strlen(prefix);
        const char* at = data;
        while (*at != 0)
        {
            if (strncmp(at, prefix, prefix_length) == 0)
            {
                count += 1;
            }
            const char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static size_t count_lines_with_prefix_and_suffix(const char* path, const char* prefix, const char* needle)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        size_t prefix_length = strlen(prefix);
        const char* at = data;
        while (*at != 0)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length >= prefix_length && memcmp(at, prefix, prefix_length) == 0)
            {
                char* line = strndup(at, length);
                bool matched = line != NULL && strstr(line, needle) != NULL;
                free(line);
                if (matched)
                {
                    count += 1;
                }
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static void section_audit(void)
{
    new_empty_repository();
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Before the base", "-m",
                                             "Unsigned history the range excludes.")),
                   "before-base commit failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Base")), "base commit failed");
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "-b", "topic")), "checkout topic failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Signed", "-m", (char*)trailer)),
                   "signed topic commit failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Other signer", "-m",
                                             "Signed-off-by: Other Person <other@example.invalid>")),
                   "other signer commit failed");
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Agent author", "-m", (char*)trailer),
                                "GIT_AUTHOR_NAME", "Agent", "GIT_AUTHOR_EMAIL", "noreply@example.invalid", NULL, false, NULL,
                                false),
                   "agent author commit failed");
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "main")), "checkout main failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Main, unsigned")), "main commit failed");
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "topic")), "checkout topic failed");
    require_status(run_command(BUSTER_ARGV("git", "merge", "-q", "--no-ff", "main", "-m", "Merge main", "-m",
                                             (char*)trailer)),
                   "merge failed");
    require_status(run_v(BUSTER_ARGV(dco_path, "audit", "--base", "main", "--head", "topic"), "audit", false, NULL, false),
                   "audit: a fully signed range fails");
    expect_file_prefix_line("audit", "4 commits from", "audit: wrong range");
    char* audit_text = slurp("audit");
    expect_true(audit_text != NULL && strstr(audit_text, "Before the base") == NULL, "audit: commits the base reaches");
    expect_true(audit_text != NULL && strstr(audit_text, "Main, unsigned") == NULL, "audit: commits the base reaches");
    free(audit_text);
    expect_file_contains("audit", "signed: Other Person <other@example.invalid>", "audit: another signer");
    expect_file_contains("audit", "note: the author, Agent <noreply@example.invalid>, is not a signer", "audit: agent author");
    expect_file_contains("audit", "(merge) Merge main", "audit: merge");
    expect_file_prefix_line("audit", "result: every commit", "audit: result");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Unsigned")), "unsigned commit failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Co-author only", "-m",
                                             "Co-Authored-By: Agent <agent@example.invalid>")),
                   "co-author commit failed");
    char quoted[PATH_MAX];
    format_text(quoted, sizeof(quoted), "> %s", trailer);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Quoted", "-m", quoted, "-m",
                                             (char*)trailer, "-m", "A closing paragraph of prose.")),
                   "quoted commit failed");
    char duplicate[PATH_MAX];
    format_text(duplicate, sizeof(duplicate), "%s\n%s", trailer, trailer);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Duplicate", "-m", duplicate)),
                   "duplicate commit failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Malformed", "-m",
                                             "Signed-off-by:David Gonzalez Martin <davidgmbb@gmail.com>\n"
                                             "signed-off-by: David Gonzalez Martin <davidgmbb@gmail.com>\n"
                                             "Signed-off-by: David Gonzalez Martin davidgmbb@gmail.com")),
                   "malformed commit failed");
    int status = run_v(BUSTER_ARGV(dco_path, "audit", "--base", "main", "--head", "HEAD"), "audit", false, NULL, false);
    expect_true(status == 1, "audit: gaps exit");
    expect_true(count_lines_with_prefix("audit", "  MISSING") == 4, "audit: wrong missing count");
    expect_file_contains("audit", "a Co-authored-by trailer certifies nothing", "audit: co-author only");
    expect_true(count_lines_containing("audit", "OUTSIDE") == 2, "audit: sign-offs outside the trailer block");
    expect_file_contains("audit", "DUPLICATE: 2 copies", "audit: duplicate");
    expect_true(count_lines_containing("audit", "MALFORMED") == 3, "audit: malformed");
    expect_file_contains("audit", "summary: 5 signed, 4 missing", "audit: summary");
    puts("PASS: audit reports signers, gaps, duplicates, malformed and outside trailers, and excludes the base");

    new_empty_repository();
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Base")), "base commit failed");
    status = 1;
    char* base = capture_command(BUSTER_ARGV("git", "rev-parse", "HEAD"), &status);
    expect_true(status == 0 && base != NULL, "cannot resolve base");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Unsigned first")), "first commit failed");
    status = 1;
    char* first = capture_command(BUSTER_ARGV("git", "rev-parse", "HEAD"), &status);
    expect_true(status == 0 && first != NULL, "cannot resolve first");
    char certification[PATH_MAX * 2];
    format_text(certification, sizeof(certification), "%s=https://example.invalid/review/1", first);
    require_status(run_v(BUSTER_ARGV(dco_path, "audit", "--base", base, "--head", "HEAD", "--certification", certification),
                         "audit", false, NULL, false),
                   "audit: a current head record");
    expect_file_contains("audit", "covered by a supplied record", "audit: coverage");
    expect_file_contains("audit", "not verified here", "audit: unverified record label");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Unsigned second")), "second commit failed");
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--base", base, "--head", "HEAD", "--certification", certification), "audit",
                   false, NULL, false);
    expect_true(status == 1, "audit: a stale record covers a new head");
    expect_file_contains("audit", "STALE", "audit: stale record not shown");
    expect_true(count_lines_with_prefix_and_suffix("audit", "  MISSING", "covered by a supplied record") == 1,
                "audit: stale record covers later commits");
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--base", "0000000000000000000000000000000000000001", "--head", "HEAD"),
                   "audit", false, NULL, false);
    expect_true(status == 2, "audit: missing base");
    expect_file_contains("audit", "INCOMPLETE", "audit: missing base");
    char repository[PATH_MAX];
    if (getcwd(repository, sizeof(repository)) == NULL)
    {
        fail_fixture("cannot read repository path");
    }
    char url[PATH_MAX * 2];
    format_text(url, sizeof(url), "file://%s", repository);
    char shallow[PATH_MAX];
    format_text(shallow, sizeof(shallow), "%s/shallow", temporary);
    require_status(run_command(BUSTER_ARGV("git", "clone", "-q", "--depth", "1", url, shallow)), "cannot clone shallow repository");
    change_directory(shallow);
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--base", "HEAD", "--head", "HEAD"), "audit", false, NULL, false);
    expect_true(status == 2, "audit: shallow history");
    expect_file_contains("audit", "shallow", "audit: shallow history");
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--base", "HEAD"), "audit", false, NULL, true);
    expect_true(status != 0, "audit: missing --head accepted");
    free(base);
    free(first);
    puts("PASS: head records cover their head alone, stale ones show, and missing history is incomplete");
}

static void section_audit_shapes_and_api(void)
{
    new_repository();
    config_set(NULL, "core.hooksPath", ".githooks");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Base")), "base commit failed");
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Divider", "-m", "Body", "-m",
                                             "---\nSigned-off-by: A U Thor <author@example.invalid>"),
                                "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, NULL, false, NULL, false),
                   "divider commit failed");
    signed_commit();
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Comment after the trailers", "-m",
                                             "Signed-off-by: A U Thor <author@example.invalid>", "-m", "# note"),
                                "BUSTER_DCO_SIGN_OFF", "davidgmbb", NULL, NULL, NULL, false, NULL, false),
                   "comment commit failed");
    int status = 1;
    char* message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && has_exact_line(message, trailer), "the hook did not sign before a comment line");
    free(message);
    make_directory("relative-temporary");
    require_status(run_with_env(BUSTER_ARGV(dco_path, "audit", "--base", "HEAD~2", "--head", "HEAD"), "TMPDIR",
                                "relative-temporary", NULL, NULL, "audit", false, NULL, false),
                   "audit: what the hook signed is not a sign-off");
    expect_file_prefix_line("audit", "summary: 2 signed, 0 missing", "audit: divider and comment shapes");
    puts("PASS: audit parses trailers as the hook does (a --- line, a trailing comment) and takes a relative TMPDIR");

    change_directory(temporary);
    const char* one = "1111111111111111111111111111111111111111";
    const char* two = "2222222222222222222222222222222222222222";
    const char* three = "3333333333333333333333333333333333333333";
    const char* base = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    char commit_one[2048];
    char commit_two[2048];
    char commit_three[2048];
    format_text(commit_one, sizeof(commit_one),
                "{\"sha\":\"%s\",\"parents\":[{\"sha\":\"%s\"}],\"commit\":{\"author\":{\"name\":\"DCO test agent\","
                "\"email\":\"agent@example.invalid\"},\"message\":\"One\\n\\n%s\"}}",
                one, base, trailer);
    format_text(commit_two, sizeof(commit_two),
                "{\"sha\":\"%s\",\"parents\":[{\"sha\":\"%s\"}],\"commit\":{\"author\":{\"name\":\"DCO test agent\","
                "\"email\":\"agent@example.invalid\"},\"message\":\"Two\\n\\nSigned-off-by: Other Person "
                "<other@example.invalid>\"}}",
                two, one);
    format_text(commit_three, sizeof(commit_three),
                "{\"sha\":\"%s\",\"parents\":[{\"sha\":\"%s\"}],\"commit\":{\"author\":{\"name\":\"DCO test agent\","
                "\"email\":\"agent@example.invalid\"},\"message\":\"Three\\n\\nCo-Authored-By: Agent "
                "<agent@example.invalid>\"}}",
                three, two);
    char pull[512];
    char page_one[4096];
    char page_two[2048];
    char slurped[8192];
    format_text(pull, sizeof(pull), "{\"head\":{\"sha\":\"%s\"},\"base\":{\"sha\":\"%s\"},\"commits\":3}", three, base);
    write_text("pull.json", pull);
    format_text(page_one, sizeof(page_one), "[%s,%s]", commit_one, commit_two);
    write_text("page-1.json", page_one);
    format_text(page_two, sizeof(page_two), "[%s]", commit_three);
    write_text("page-2.json", page_two);
    format_text(slurped, sizeof(slurped), "[%s,%s]", page_one, page_two);
    write_text("slurped.json", slurped);
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "pull.json", "--api-commits", "page-1.json",
                               "--api-commits", "page-2.json"), "audit", false, NULL, false);
    expect_true(status == 1, "API audit exit");
    expect_file_prefix_line("audit", "3 commits from GitHub", "API audit: pages");
    expect_file_prefix_line("audit", "- 333333333333 Three", "API audit: pages");
    expect_true(count_lines_with_prefix("audit", "  MISSING") == 1, "API audit: pages");
    (void)run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "pull.json", "--api-commits", "slurped.json", "--head",
                            (char*)three), "audit-slurped", false, NULL, false);
    expect_same_files("audit", "audit-slurped", "API audit: slurped pages differ");
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "pull.json", "--api-commits", "page-1.json"), "audit",
                   false, NULL, false);
    expect_true(status == 2, "API audit: short listing passed");
    expect_file_contains("audit", "INCOMPLETE", "API audit: short listing passed");
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "pull.json", "--api-commits", "slurped.json", "--head",
                               (char*)two), "audit", false, NULL, false);
    expect_true(status == 2, "API audit: stale listing passed");
    expect_file_contains("audit", "INCOMPLETE", "API audit: stale listing passed");
    char moved[512];
    format_text(moved, sizeof(moved), "{\"head\":{\"sha\":\"%s\"},\"base\":{\"sha\":\"%s\"},\"commits\":3}", base, base);
    write_text("moved.json", moved);
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "moved.json", "--api-commits", "slurped.json"), "audit",
                   false, NULL, false);
    expect_true(status == 2, "API audit: moved listing passed");
    expect_file_contains("audit", "INCOMPLETE", "API audit: moved listing passed");
    char large[512];
    format_text(large, sizeof(large), "{\"head\":{\"sha\":\"%s\"},\"base\":{\"sha\":\"%s\"},\"commits\":300}", three, base);
    write_text("large.json", large);
    status = run_v(BUSTER_ARGV(dco_path, "audit", "--api-pull", "large.json", "--api-commits", "slurped.json"), "audit",
                   false, NULL, false);
    expect_true(status == 2, "API audit: the 250-commit cap");
    expect_file_contains("audit", "at most 250", "API audit: the 250-commit cap");
    puts("PASS: API audits read every page, and short, stale or capped listings are incomplete");
}

static void expect_file_not_contains(const char* path, const char* needle, const char* message)
{
    char* data = slurp(path);
    expect_true(data != NULL && strstr(data, needle) == NULL, message);
    free(data);
}

static void capture_head(char* out, size_t capacity)
{
    int status = 1;
    char* head = capture_command(BUSTER_ARGV("git", "rev-parse", "HEAD"), &status);
    expect_true(status == 0 && head != NULL, "cannot read HEAD");
    format_text(out, capacity, "%s", head);
    free(head);
}

static void section_compose_existing_hooks(void)
{
    new_repository();
    write_text(".git/hooks/pre-commit",
        "#!/bin/sh\n"
        "echo ran >> \"$(git rev-parse --git-dir)/pre-commit-ran\"\n");
    require_status(chmod(".git/hooks/pre-commit", 0755), "cannot make pre-commit executable");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "setup-output", false,
                         NULL, false),
                   "setup with pre-commit failed");
    expect_file_contains("setup-output", "dco compose", "setup does not offer composition");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "dco compose failed");
    expect_file_contains("compose-output", "installed", "compose: default hooks");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "second compose failed");
    expect_file_contains("compose-output", "already composed", "compose is not idempotent");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh"), "setup-output", false, NULL, false),
                   "startup after compose failed");
    expect_file_not_contains("setup-output", "hook is off", "startup does not see the adapter");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Composed default hooks")),
                   "composed commit failed");
    signed_commit();
    expect_true(nonempty_file(".git/pre-commit-ran"), "compose: pre-commit did not run");
    write_text(".git/hooks/pre-commit", "#!/bin/sh\nexit 1\n");
    char before[128];
    capture_head(before, sizeof(before));
    int status = run_v(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Rejected by pre-commit"), NULL, false,
                       "/dev/null", false);
    expect_true(status != 0, "compose: a rejecting pre-commit passed");
    char after[128];
    capture_head(after, sizeof(after));
    expect_true(strcmp(before, after) == 0, "compose: rejected commit changed HEAD");
    write_text(".git/hooks/pre-commit", "#!/bin/sh\nexit 0\n");
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Composed, opted out"),
                                "BUSTER_DCO_SIGN_OFF", "off", NULL, NULL, NULL, false, NULL, false),
                   "opted-out composed commit failed");
    unsigned_commit();
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "-b", "composed-side")), "checkout composed-side failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Side")), "side commit failed");
    require_status(run_command(BUSTER_ARGV("git", "checkout", "-q", "main")), "checkout main failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Main")), "main commit failed");
    require_status(run_command(BUSTER_ARGV("git", "merge", "--no-ff", "-q", "composed-side", "-m", "Merge composed side")),
                   "merge composed side failed");
    signed_commit();
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false), "dco uncompose failed");
    expect_true(!entry_exists(".git/hooks/commit-msg"), "uncompose left the adapter");
    expect_true(is_executable(".git/hooks/pre-commit"), "uncompose removed pre-commit");
    puts("PASS: an existing pre-commit composes, rejects, opts out, merges and uncomposes");
}

static void section_compose_commit_msg(void)
{
    new_repository();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         true),
                   "maintainer setup failed");
    require_status(run_command(BUSTER_ARGV("git", "config", "--unset", "core.hooksPath")), "cannot unset core.hooksPath");
    write_text(".git/hooks/commit-msg",
        "#!/bin/sh\n"
        "if grep -q WIP \"$1\"; then\n"
        "    exit 3\n"
        "fi\n"
        "grep -q '^Ticket: ' \"$1\" || git interpret-trailers --in-place --trailer 'Ticket: T-1' \"$1\"\n");
    require_status(chmod(".git/hooks/commit-msg", 0755), "cannot make commit-msg executable");
    copy_file(".git/hooks/commit-msg", "original-commit-msg");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "dco compose failed");
    expect_file_contains("compose-output", "keeping the existing commit-msg", "compose: existing commit-msg");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Ticketed")), "ticketed commit failed");
    signed_commit();
    int status = 1;
    char* message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && has_exact_line(message, "Ticket: T-1"), "compose: the kept hook did not edit the message");
    free(message);
    require_status(run_with_env(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Ticketed, opted out"),
                                "BUSTER_DCO_SIGN_OFF", "off", NULL, NULL, NULL, false, NULL, false),
                   "opted-out ticketed commit failed");
    unsigned_commit();
    message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && has_exact_line(message, "Ticket: T-1"), "compose: an opt-out stopped the kept hook");
    free(message);
    char before[128];
    char after[128];
    capture_head(before, sizeof(before));
    status = run_v(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "WIP"), NULL, false, "/dev/null", false);
    capture_head(after, sizeof(after));
    expect_true(status != 0 && strcmp(before, after) == 0, "compose: rejecting commit-msg");
    write_format(".git/hooks/commit-msg.buster-dco-chained",
                 "#!/bin/sh\nif grep -q \"^%s$\" \"$1\"; then\n    exit 1\nfi\n", trailer);
    status = run_v(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Rejects the signed message"), NULL, false,
                   "commit-error", false);
    expect_true(status != 0, "compose: the kept hook did not see the signed message");
    expect_file_contains("commit-error", "rejects the message once", "compose: rejection of the signed message unexplained");
    write_text(".git/hooks/commit-msg.buster-dco-chained", "#!/bin/sh\necho Checked. >> \"$1\"\n");
    status = run_v(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Unstable hook"), NULL, false, "commit-error", false);
    expect_true(status != 0, "compose: an unsettled message passed");
    expect_file_contains("commit-error", "changes the message again", "compose: an unsettled message unexplained");
    capture_head(after, sizeof(after));
    expect_true(strcmp(before, after) == 0, "compose: refused commits changed HEAD");
    copy_file("original-commit-msg", ".git/hooks/commit-msg.buster-dco-chained");
    append_text(".git/hooks/commit-msg.buster-dco-chained", "# edited by its owner\n");
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false), "dco uncompose failed");
    expect_file_contains(".git/hooks/commit-msg", "edited by its owner", "uncompose lost the owner edit");
    expect_true(!entry_exists(".git/hooks/commit-msg.buster-dco-chained"), "uncompose left the kept hook");
    puts("PASS: an existing commit-msg runs first, may edit or reject, checks the signed message, and comes back edited");
}

static void section_compose_symlinks(void)
{
    new_repository();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         true),
                   "maintainer setup failed");
    require_status(run_command(BUSTER_ARGV("git", "config", "--unset", "core.hooksPath")), "cannot unset core.hooksPath");
    char shared_hooks[PATH_MAX];
    char shared_target[PATH_MAX];
    format_text(shared_hooks, sizeof(shared_hooks), "%s/shared hooks", temporary);
    format_text(shared_target, sizeof(shared_target), "%s/shared hooks/target", temporary);
    make_directory(shared_hooks);
    write_text(shared_target, "#!/bin/sh\nexit 0\n");
    require_status(chmod(shared_target, 0755), "cannot make shared target executable");
    copy_file(shared_target, "target-copy");
    require_status(symlink(shared_target, ".git/hooks/commit-msg"), "cannot symlink commit-msg");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "dco compose failed");
    expect_true(is_symlink(".git/hooks/commit-msg.buster-dco-chained"), "compose replaced a hook symlink");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Symlinked hook")), "symlinked hook commit failed");
    signed_commit();
    expect_same_files(shared_target, "target-copy", "compose changed a symlink target");
    append_text(".git/hooks/commit-msg", "# local\n");
    int status = run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false);
    expect_true(status == 1, "uncompose removed an edited adapter");
    expect_file_contains("compose-output", "changed since compose; left alone", "uncompose removed an edited adapter");
    remove_last_line(".git/hooks/commit-msg");
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "/dev/null", false, NULL, false), "second uncompose failed");
    expect_true(is_symlink(".git/hooks/commit-msg"), "uncompose did not restore the symlink");
    char elsewhere[PATH_MAX];
    format_text(elsewhere, sizeof(elsewhere), "%s/elsewhere hooks", temporary);
    if (rename(".git/hooks", elsewhere) != 0 || symlink(elsewhere, ".git/hooks") != 0)
    {
        fail_fixture("cannot link hooks directory");
    }
    status = run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false);
    expect_true(status == 1, "compose: a linked hooks directory");
    expect_file_contains("compose-output", "unsupported", "compose: a linked hooks directory");
    char unsupported_hook[PATH_MAX];
    char unsupported_chained[PATH_MAX];
    format_text(unsupported_hook, sizeof(unsupported_hook), "%s/commit-msg", elsewhere);
    format_text(unsupported_chained, sizeof(unsupported_chained), "%s/commit-msg.buster-dco-chained", elsewhere);
    expect_true(is_symlink(unsupported_hook) && !entry_exists(unsupported_chained),
                "unsupported compose changed something");
    puts("PASS: symlinked hooks are kept as links, edited adapters stay, and a linked directory is unsupported");
}

static void section_compose_relative_hooks(void)
{
    new_repository();
    make_directory(".custom-hooks");
    write_text(".custom-hooks/pre-commit",
        "#!/bin/sh\n"
        "echo ran >> \"$(git rev-parse --git-dir)/pre-commit-ran\"\n");
    write_text(".custom-hooks/commit-msg",
        "#!/bin/sh\n"
        "grep -q '^Ticket: ' \"$1\" || git interpret-trailers --in-place --trailer 'Ticket: T-2' \"$1\"\n");
    require_status(chmod(".custom-hooks/pre-commit", 0755), "cannot make custom pre-commit executable");
    require_status(chmod(".custom-hooks/commit-msg", 0755), "cannot make custom commit-msg executable");
    config_set(NULL, "core.hooksPath", ".custom-hooks");
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         false),
                   "maintainer setup failed");
    require_status(run_v(BUSTER_ARGV("ls", "-l", ".custom-hooks"), "listing-before", false, NULL, false),
                   "cannot list custom hooks");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "dco compose failed");
    expect_file_contains("compose-output", "now names", "compose: relative hooks directory");
    int status = 1;
    char* common_dir = capture_command(BUSTER_ARGV("git", "rev-parse", "--path-format=absolute", "--git-common-dir"),
                                       &status);
    expect_true(status == 0 && common_dir != NULL, "cannot locate common git directory");
    char dispatcher[PATH_MAX];
    format_text(dispatcher, sizeof(dispatcher), "%s/buster-dco-hooks", common_dir);
    free(common_dir);
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, dispatcher) == 0, "compose: core.hooksPath");
    free(hooks);
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Relative custom hooks")),
                   "relative custom hooks commit failed");
    signed_commit();
    status = 1;
    char* message = capture_command(BUSTER_ARGV("git", "log", "-1", "--format=%B"), &status);
    expect_true(status == 0 && has_exact_line(message, "Ticket: T-2"), "compose: relative commit-msg");
    free(message);
    expect_true(nonempty_file(".git/pre-commit-ran"), "compose: relative pre-commit");
    write_text(".custom-hooks/post-commit",
        "#!/bin/sh\n"
        "echo ran >> \"$(git rev-parse --git-dir)/post-commit-ran\"\n");
    require_status(chmod(".custom-hooks/post-commit", 0755), "cannot make post-commit executable");
    require_status(run_v(BUSTER_ARGV("ls", "-l", ".custom-hooks"), "listing-before", false, NULL, false),
                   "cannot list custom hooks");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "second dco compose failed");
    expect_file_contains("compose-output", "linked any hooks added since", "compose: new hooks");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "New hook")), "new hook commit failed");
    expect_true(nonempty_file(".git/post-commit-ran"), "compose: a hook added later");
    require_status(run_v(BUSTER_ARGV("ls", "-l", ".custom-hooks"), "listing-after", false, NULL, false),
                   "cannot list custom hooks after");
    expect_same_files("listing-before", "listing-after", "compose changed the custom hooks directory");
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "/dev/null", false, NULL, false), "dco uncompose failed");
    hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, ".custom-hooks") == 0 && !entry_exists(dispatcher), "uncompose: relative hooks directory");
    free(hooks);
    puts("PASS: a relative custom hooks directory composes without touching its files, and uncomposes");
}

static void section_compose_global_hooks_path(void)
{
    new_repository();
    char hook_dir[PATH_MAX];
    char hook_file[PATH_MAX];
    char global_hooks[PATH_MAX];
    format_text(hook_dir, sizeof(hook_dir), "%s/hook dir", temporary);
    format_text(hook_file, sizeof(hook_file), "%s/pre-commit", hook_dir);
    format_text(global_hooks, sizeof(global_hooks), "%s/global-hooks", temporary);
    make_directory(hook_dir);
    write_text(hook_file,
        "#!/bin/sh\n"
        "echo ran >> \"$(git rev-parse --git-dir)/pre-commit-ran\"\n");
    require_status(chmod(hook_file, 0755), "cannot make hook dir pre-commit executable");
    require_status(run_command(BUSTER_ARGV("git", "config", "--file", global_hooks, "core.hooksPath", hook_dir)),
                   "cannot set global hooks path");
    (void)setenv("GIT_CONFIG_GLOBAL", global_hooks, 1);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         false),
                   "maintainer setup failed");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "dco compose failed");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Absolute global hooks path with spaces")),
                   "absolute global hooks commit failed");
    signed_commit();
    expect_true(nonempty_file(".git/pre-commit-ran"), "compose: absolute pre-commit");
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "/dev/null", false, NULL, false), "dco uncompose failed");
    char* local = config_get("--local", "core.hooksPath");
    expect_true(local[0] == 0, "uncompose left a local core.hooksPath");
    free(local);
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, hook_dir) == 0, "uncompose changed global configuration");
    free(hooks);
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "second dco compose failed");
    config_set("--local", "core.hooksPath", hook_dir);
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false), "second dco uncompose failed");
    expect_file_contains("compose-output", "no longer names", "uncompose: a user's later core.hooksPath");
    local = config_get("--local", "core.hooksPath");
    expect_true(strcmp(local, hook_dir) == 0, "uncompose overwrote a user's core.hooksPath");
    free(local);
    (void)setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    puts("PASS: an absolute, global hooks path with spaces composes locally and uncomposes, keeping later edits");
}

static void section_compose_worktree_hooks_path(void)
{
    new_repository();
    char repo_path[PATH_MAX];
    char hook_dir[PATH_MAX];
    char scoped[PATH_MAX];
    format_text(repo_path, sizeof(repo_path), "%s/repo-%d", temporary, number);
    format_text(hook_dir, sizeof(hook_dir), "%s/hook dir", temporary);
    format_text(scoped, sizeof(scoped), "%s/scoped tree", temporary);
    require_status(run_command(BUSTER_ARGV("git", "add", ".githooks")), "cannot add .githooks");
    require_status(run_command(BUSTER_ARGV("git", "commit", "-qm", "Track hooks")), "cannot track hooks");
    config_set(NULL, "extensions.worktreeConfig", "true");
    require_status(run_command(BUSTER_ARGV("git", "worktree", "add", "-q", "-b", "scoped", scoped)), "cannot add scoped worktree");
    change_directory(scoped);
    config_set("--worktree", "core.hooksPath", hook_dir);
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         false),
                   "maintainer setup failed");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, false), "dco compose failed");
    expect_file_contains("compose-output", "core.hooksPath (worktree)", "compose: worktree scope");
    require_status(run_command(BUSTER_ARGV("git", "commit", "--allow-empty", "-qm", "Worktree-scoped hooks")),
                   "worktree-scoped hook commit failed");
    signed_commit();
    change_directory(repo_path);
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(hooks[0] == 0, "compose changed another worktree");
    free(hooks);
    change_directory(scoped);
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "/dev/null", false, NULL, false), "dco uncompose failed");
    hooks = config_get("--worktree", "core.hooksPath");
    expect_true(strcmp(hooks, hook_dir) == 0, "uncompose: worktree scope");
    free(hooks);
    puts("PASS: a worktree-scoped hooks path composes in that worktree alone");
}

static void section_compose_failures(void)
{
    new_repository();
    require_status(run_v(BUSTER_ARGV("sh", ".githooks/enable-sign-off.sh", "--maintainer-session"), "/dev/null", false, NULL,
                         true),
                   "maintainer setup failed");
    require_status(run_command(BUSTER_ARGV("git", "config", "--unset", "core.hooksPath")), "cannot unset core.hooksPath");
    write_text(".git/hooks/commit-msg", "#!/bin/sh\nexit 0\n");
    require_status(chmod(".git/hooks/commit-msg", 0755), "cannot make commit-msg executable");
    copy_file(".git/hooks/commit-msg", "kept-copy");
    if (getuid() != 0)
    {
        require_status(chmod(".git/hooks", 0555), "cannot make hooks directory read-only");
        int status = run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, true);
        require_status(chmod(".git/hooks", 0755), "cannot restore hooks directory mode");
        expect_true(status == 1, "compose: a failed install");
        expect_file_contains("compose-output", "nothing changed", "compose: a failed install");
        expect_same_files(".git/hooks/commit-msg", "kept-copy", "a failed compose moved the existing commit-msg");
        expect_true(!entry_exists(".git/hooks/commit-msg.buster-dco-chained"), "a failed compose moved the existing commit-msg");
    }
    write_text(".git/hooks/commit-msg.buster-dco-new", "leftover\n");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "compose: a leftover temporary file");
    expect_true(!entry_exists(".git/hooks/commit-msg.buster-dco-new"), "compose: the retry");
    expect_same_files(".git/hooks/commit-msg.buster-dco-chained", "kept-copy", "compose: the retry");
    puts("PASS: a failed compose leaves the existing commit-msg in place, and a retry succeeds");
}

static void section_failed_custom_layout(void)
{
    new_repository();
    make_directory(".custom-hooks");
    config_set(NULL, "core.hooksPath", ".custom-hooks");
    touch_file(".git/config.lock");
    int status = run_v(BUSTER_ARGV(dco_path, "compose"), "compose-output", false, NULL, true);
    if (unlink(".git/config.lock") != 0)
    {
        fail_fixture("cannot remove .git/config.lock");
    }
    int parse_status = 1;
    char* common_dir = capture_command(BUSTER_ARGV("git", "rev-parse", "--path-format=absolute", "--git-common-dir"),
                                       &parse_status);
    expect_true(parse_status == 0 && common_dir != NULL, "cannot locate common git directory");
    char dispatcher[PATH_MAX];
    format_text(dispatcher, sizeof(dispatcher), "%s/buster-dco-hooks", common_dir);
    free(common_dir);
    expect_true(status == 1, "compose: a failed core.hooksPath write");
    expect_file_contains("compose-output", "nothing changed", "compose: a failed core.hooksPath write");
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(!entry_exists(dispatcher) && strcmp(hooks, ".custom-hooks") == 0,
                "a failed compose left a dispatcher behind");
    free(hooks);
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "compose retry failed");
    hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, dispatcher) == 0, "compose: the retry after a failed core.hooksPath write");
    free(hooks);
    puts("PASS: a failed custom-layout compose removes its dispatcher, and a retry succeeds");
}

static void section_uncompose_edited_records(void)
{
    new_repository();
    make_directory(".custom-hooks");
    config_set(NULL, "core.hooksPath", ".custom-hooks");
    require_status(run_v(BUSTER_ARGV(dco_path, "compose"), "/dev/null", false, NULL, false), "dco compose failed");
    int status = 1;
    char* common_dir = capture_command(BUSTER_ARGV("git", "rev-parse", "--path-format=absolute", "--git-common-dir"),
                                       &status);
    expect_true(status == 0 && common_dir != NULL, "cannot locate common git directory");
    char dispatcher[PATH_MAX];
    char restore_file[PATH_MAX];
    char original_file[PATH_MAX];
    format_text(dispatcher, sizeof(dispatcher), "%s/buster-dco-hooks", common_dir);
    format_text(restore_file, sizeof(restore_file), "%s/restore", dispatcher);
    format_text(original_file, sizeof(original_file), "%s/original", dispatcher);
    free(common_dir);
    replace_exact_line(restore_file, "--local", "--global");
    status = run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false);
    expect_true(status == 1, "uncompose trusted an edited restore record");
    expect_file_contains("compose-output", "changed since compose; left alone", "uncompose trusted an edited restore record");
    char* hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, dispatcher) == 0 && entry_exists(restore_file),
                "uncompose acted on an edited restore record");
    free(hooks);
    replace_exact_line(restore_file, "--global", "--local");
    write_text(original_file, ".custom-hooks\nextra\n");
    status = run_v(BUSTER_ARGV(dco_path, "uncompose"), "compose-output", false, NULL, false);
    expect_true(status == 1 && entry_exists(original_file), "uncompose removed an edited original record");
    write_text(original_file, ".custom-hooks\n");
    require_status(run_v(BUSTER_ARGV(dco_path, "uncompose"), "/dev/null", false, NULL, false), "dco uncompose failed");
    hooks = config_get(NULL, "core.hooksPath");
    expect_true(strcmp(hooks, ".custom-hooks") == 0 && !entry_exists(dispatcher),
                "uncompose after the records were restored");
    free(hooks);
    puts("PASS: uncompose leaves edited dispatcher records alone");
}

/* SECTIONS_END */

int main(void)
{
    char scratch[] = "/tmp/test-sign-off.XXXXXX";
    int result = 0;
    if (getcwd(source, sizeof(source)) == NULL)
    {
        fail_fixture("cannot get current directory");
    }
    int status = 1;
    char* local_variables = capture_command(BUSTER_ARGV("git", "rev-parse", "--local-env-vars"), &status);
    if (status == 0 && local_variables != NULL)
    {
        char* copy = strdup(local_variables);
        char* save = NULL;
        for (char* name = strtok_r(copy, " \n\t", &save); name != NULL; name = strtok_r(NULL, " \n\t", &save))
        {
            (void)unsetenv(name);
        }
        free(copy);
    }
    free(local_variables);
    (void)unsetenv("BUSTER_DCO_SIGN_OFF");
    (void)unsetenv("CLAUDE_PROJECT_DIR");
    (void)unsetenv("GIT_CONFIG_PARAMETERS");
    (void)unsetenv("GIT_CONFIG_COUNT");
    (void)unsetenv("GIT_AUTHOR_NAME");
    (void)unsetenv("GIT_AUTHOR_EMAIL");
    (void)unsetenv("GIT_COMMITTER_NAME");
    (void)unsetenv("GIT_COMMITTER_EMAIL");
    if (mkdtemp(scratch) == NULL)
    {
        fail_fixture("cannot create temporary directory");
    }
    format_text(temporary, sizeof(temporary), "%s", scratch);
    atexit(cleanup_all);
    char home[PATH_MAX];
    char xdg[PATH_MAX];
    format_text(home, sizeof(home), "%s/home", temporary);
    format_text(xdg, sizeof(xdg), "%s/.config", home);
    make_directories(home);
    (void)setenv("HOME", home, 1);
    (void)setenv("XDG_CONFIG_HOME", xdg, 1);
    (void)setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
    (void)setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    format_text(dco_path, sizeof(dco_path), "%s/dco", temporary);
    char dco_source[PATH_MAX];
    format_text(dco_source, sizeof(dco_source), "%s/src/buster/tools/ci/dco.c", source);
    require_status(run_command(BUSTER_ARGV("cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-o", dco_path, dco_source)),
                   "cannot compile src/buster/tools/ci/dco.c");
    section_startup();
    section_persistent_opt_in();
    section_initial_opt_out_and_legacy();
    section_copy_guards_and_comment_mode();
    section_existing_hooks_and_options();
    section_worktree_scope();
    section_legacy_shared_consent();
    section_status();
    section_audit();
    section_audit_shapes_and_api();
    section_compose_existing_hooks();
    section_compose_commit_msg();
    section_compose_symlinks();
    section_compose_relative_hooks();
    section_compose_global_hooks_path();
    section_compose_worktree_hooks_path();
    section_compose_failures();
    section_failed_custom_layout();
    section_uncompose_edited_records();
    return result;
}
