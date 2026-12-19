// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fetch a pinned buster-performance directory through a verified shallow mirror when a cache is available.
// No shell wrapper: Git runs with automatic maintenance disabled, and every publication is hash-checked.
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
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_FETCH_DEFAULT_URL "https://github.com/buster14a/buster-performance"
#define BUSTER_FETCH_STREAM_INHERIT (-1)
#define BUSTER_FETCH_STREAM_NULL (-2)

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("fetch-performance: path or command too long\n", stderr);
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

static bool make_directories(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = strlen(path) < sizeof(buffer);
    if (ok)
    {
        memcpy(buffer, path, strlen(path) + 1);
    }
    if (ok)
    {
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

static int run_argv(char** arguments, const char* cwd, int stdout_stream, int stderr_stream)
{
    int result = 1;
    pid_t child = fork();
    if (child == 0)
    {
        int out_fd = stdout_stream == BUSTER_FETCH_STREAM_NULL ? open("/dev/null", O_WRONLY) : stdout_stream;
        int err_fd = stderr_stream == BUSTER_FETCH_STREAM_NULL ? open("/dev/null", O_WRONLY) : stderr_stream;
        bool ok = (out_fd == BUSTER_FETCH_STREAM_INHERIT || out_fd >= 0) &&
                  (err_fd == BUSTER_FETCH_STREAM_INHERIT || err_fd >= 0);
        if (ok && cwd != NULL && chdir(cwd) != 0)
        {
            ok = false;
        }
        if (ok && out_fd >= 0 && out_fd != STDOUT_FILENO && dup2(out_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && err_fd >= 0 && err_fd != STDERR_FILENO && dup2(err_fd, STDERR_FILENO) < 0)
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

static char* capture_argv(char** arguments, const char* cwd, int* status_out)
{
    char* data = NULL;
    int descriptors[2] = { -1, -1 };
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool closed = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        if (closed && cwd != NULL && chdir(cwd) != 0)
        {
            closed = false;
        }
        if (closed)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 4096;
        size_t length = 0;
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
        if (!ok || waited != child)
        {
            free(data);
            data = NULL;
        }
        else
        {
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                length -= 1;
            }
            data[length] = 0;
        }
        if (status_out != NULL)
        {
            *status_out = waited == child ? status_code(raw) : 1;
        }
    }
    else
    {
        if (ok)
        {
            close(descriptors[0]);
            close(descriptors[1]);
        }
        if (status_out != NULL)
        {
            *status_out = 1;
        }
    }
    return data;
}

static char** git_arguments(char** arguments)
{
    size_t count = 0;
    while (arguments[count] != NULL)
    {
        count += 1;
    }
    char** result = calloc(count + 4, sizeof(char*));
    if (result != NULL)
    {
        result[0] = "git";
        result[1] = "-c";
        result[2] = "maintenance.auto=false";
        for (size_t i = 0; i < count; i += 1)
        {
            result[i + 3] = arguments[i];
        }
        result[count + 3] = NULL;
    }
    return result;
}

static int git_run(char** arguments, const char* cwd, int stdout_stream, int stderr_stream)
{
    char** prepared = git_arguments(arguments);
    int status = prepared != NULL ? run_argv(prepared, cwd, stdout_stream, stderr_stream) : 1;
    free(prepared);
    return status;
}

static char* git_capture(char** arguments, const char* cwd, int* status_out)
{
    char** prepared = git_arguments(arguments);
    char* result = prepared != NULL ? capture_argv(prepared, cwd, status_out) : NULL;
    if (prepared == NULL && status_out != NULL)
    {
        *status_out = 1;
    }
    free(prepared);
    return result;
}

static bool valid_commit(const char* commit)
{
    bool valid = strlen(commit) == 40;
    for (size_t i = 0; valid && i < 40; i += 1)
    {
        char c = commit[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

static bool valid_directory(const char* directory)
{
    bool valid = directory[0] != 0 && directory[0] != '/' && directory[strlen(directory) - 1] != '/';
    size_t start = 0;
    size_t length = strlen(directory);
    while (valid && start < length)
    {
        size_t end = start;
        while (end < length && directory[end] != '/')
        {
            char c = directory[end];
            valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
            end += 1;
        }
        size_t part = end - start;
        if (valid)
        {
            valid = part > 0 && !(part == 1 && directory[start] == '.') &&
                    !(part == 2 && directory[start] == '.' && directory[start + 1] == '.');
        }
        start = end < length ? end + 1 : end;
    }
    return valid;
}

static bool checkout(const char* source, const char* reference, const char* commit, const char* directory, const char* destination)
{
    char child[PATH_MAX];
    format_text(child, sizeof(child), "%s/%s", destination, directory);
    bool ok = remove_tree(destination);
    if (ok)
    {
        char* arguments[] = { "init", "-q", "--template=", (char*)destination, NULL };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char* arguments[] = { "-C", (char*)destination, "sparse-checkout", "set", (char*)directory, NULL };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char* arguments[] = { "-C", (char*)destination, "remote", "add", "origin", (char*)source, NULL };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char* arguments[] = {
            "-C", (char*)destination, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin",
            (char*)reference, NULL
        };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_NULL) == 0;
    }
    if (ok)
    {
        int status = 1;
        char* arguments[] = { "-C", (char*)destination, "rev-parse", "FETCH_HEAD", NULL };
        char* fetched = git_capture(arguments, NULL, &status);
        ok = status == 0 && fetched != NULL && strcmp(fetched, commit) == 0;
        free(fetched);
    }
    if (ok)
    {
        char* arguments[] = { "-C", (char*)destination, "checkout", "-q", "FETCH_HEAD", NULL };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_NULL) == 0;
    }
    if (ok)
    {
        struct stat info;
        ok = stat(child, &info) == 0 && S_ISDIR(info.st_mode);
    }
    return ok;
}

static bool mirror_has_commit(const char* mirror, const char* reference)
{
    char* arguments[] = { "-C", (char*)mirror, "cat-file", "-e", (char*)reference, NULL };
    return git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_NULL) == 0;
}

static bool initialize_mirror(const char* mirror)
{
    bool ok = remove_tree(mirror);
    if (ok)
    {
        char* arguments[] = { "init", "-q", "--bare", "--template=", (char*)mirror, NULL };
        ok = git_run(arguments, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char* filter[] = { "-C", (char*)mirror, "config", "uploadpack.allowFilter", "true", NULL };
        ok = git_run(filter, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char* any_sha[] = { "-C", (char*)mirror, "config", "uploadpack.allowAnySHA1InWant", "true", NULL };
        ok = git_run(any_sha, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    return ok;
}

static bool refresh_mirror(const char* mirror, const char* url, const char* commit, const char* reference)
{
    char* fetch[] = {
        "-C", (char*)mirror, "fetch", "-q", "--depth", "1", (char*)url, (char*)commit, NULL
    };
    bool ok = git_run(fetch, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_NULL) == 0;
    if (ok)
    {
        char* update[] = { "-C", (char*)mirror, "update-ref", (char*)reference, (char*)commit, NULL };
        ok = git_run(update, NULL, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_NULL) == 0;
    }
    return ok;
}

static void fetch_from_cache(const char* cache, const char* url, const char* commit, const char* directory,
                             const char* destination, bool offline)
{
    char mirror[PATH_MAX];
    char lock_path[PATH_MAX];
    char lock_reference[128];
    char reference[128];
    format_text(mirror, sizeof(mirror), "%s/buster-performance.git", cache);
    format_text(lock_path, sizeof(lock_path), "%s/buster-performance.lock", cache);
    format_text(reference, sizeof(reference), "refs/pinned/%s", commit);
    format_text(lock_reference, sizeof(lock_reference), "%s^{commit}", reference);
    if (!make_directories(cache))
    {
        exit(1);
    }
    int lock = open(lock_path, O_CREAT | O_WRONLY, 0666);
    if (lock < 0 || flock(lock, LOCK_EX) != 0)
    {
        exit(1);
    }
    bool fetched = false;
    for (int attempt = 0; attempt < 2 && !fetched; attempt += 1)
    {
        bool refresh = attempt == 1;
        if (refresh || !mirror_has_commit(mirror, lock_reference))
        {
            if (offline)
            {
                break;
            }
            struct stat info;
            bool exists = stat(mirror, &info) == 0 && S_ISDIR(info.st_mode);
            if ((refresh || !exists) && !initialize_mirror(mirror))
            {
                fprintf(stderr, "fetch-performance: %s %s: no mirror\n", url, commit);
                exit(1);
            }
            if (!refresh_mirror(mirror, url, commit, reference))
            {
                if (refresh)
                {
                    fprintf(stderr, "fetch-performance: %s %s: no mirror\n", url, commit);
                    exit(1);
                }
                fputs("fetch-performance: the cached mirror failed; fetching it again\n", stderr);
                continue;
            }
        }
        char mirror_url[PATH_MAX];
        format_text(mirror_url, sizeof(mirror_url), "file://%s", mirror);
        if (checkout(mirror_url, reference, commit, directory, destination))
        {
            fetched = true;
        }
        else if (offline)
        {
            fputs("fetch-performance: the prepared mirror failed\n", stderr);
            break;
        }
        else
        {
            fputs("fetch-performance: the cached mirror failed; fetching it again\n", stderr);
        }
    }
    if (!fetched)
    {
        if (offline)
        {
            fprintf(stderr,
                "fetch-performance: the prepared bundle holds no usable mirror of %s, and BUSTER_CI_OFFLINE forbids fetching it\n",
                commit);
            exit(1);
        }
        if (!checkout(url, commit, commit, directory, destination))
        {
            fprintf(stderr, "fetch-performance: %s %s: no checkout\n", url, commit);
            exit(1);
        }
    }
    close(lock);
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc != 4)
    {
        fputs("usage: fetch-performance COMMIT DIRECTORY DESTINATION\n", stderr);
        result = 1;
    }
    else
    {
        const char* commit = argv[1];
        const char* directory = argv[2];
        const char* destination = argv[3];
        if (!valid_commit(commit))
        {
            fprintf(stderr, "fetch-performance: %s is not a commit hash\n", commit);
            result = 1;
        }
        else if (!valid_directory(directory))
        {
            fprintf(stderr, "fetch-performance: %s is not a relative directory\n", directory);
            result = 1;
        }
        else
        {
            const char* cache_value = getenv("BUSTER_CI_CACHE");
            const char* cache = cache_value != NULL ? cache_value : "";
            const char* offline_value = getenv("BUSTER_CI_OFFLINE");
            const char* offline_text = offline_value != NULL ? offline_value : "0";
            bool offline = strcmp(offline_text, "1") == 0;
            bool arguments_valid = strcmp(offline_text, "0") == 0 || offline;
            if (!arguments_valid || (offline && cache[0] == 0))
            {
                if (!arguments_valid)
                {
                    fprintf(stderr, "fetch-performance: BUSTER_CI_OFFLINE must be 0 or 1, not %s\n", offline_text);
                }
                else
                {
                    fputs("fetch-performance: BUSTER_CI_OFFLINE needs the prepared bundle, BUSTER_CI_CACHE\n", stderr);
                }
                result = 1;
            }
            else
            {
                const char* url_value = getenv("BUSTER_PERFORMANCE_URL");
                const char* url = url_value != NULL && url_value[0] != 0 ? url_value : BUSTER_FETCH_DEFAULT_URL;
                if (cache[0] != 0)
                {
                    fetch_from_cache(cache, url, commit, directory, destination, offline);
                }
                else if (!checkout(url, commit, commit, directory, destination))
                {
                    fprintf(stderr, "fetch-performance: %s %s: no checkout\n", url, commit);
                    result = 1;
                }
                if (result == 0)
                {
                    int status = 1;
                    char* head_arguments[] = { "-C", (char*)destination, "rev-parse", "HEAD", NULL };
                    char* head = git_capture(head_arguments, NULL, &status);
                    bool matches = status == 0 && head != NULL && strcmp(head, commit) == 0;
                    free(head);
                    result = matches ? 0 : 1;
                }
            }
        }
    }
    return result;
}
