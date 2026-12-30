// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Hosted API/Git glue for #1432. Policy is bench.c; candidate files are never
// executed here. The native worker receives data, a read-only token, and exact
// reviewed commits. BENCH_GH/NOW/REMOTE exist for the offline fixtures.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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

typedef struct Worker Worker;
struct Worker
{
    char root[4096];
    char work[4096];
    char tool[4096];
    char gh[4096];
    char remote[8192];
};

static Worker worker;

static void failf(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("bench-request: ", stderr);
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
        failf("formatted path too long");
    }
}

static int run_argv(char** argv, char** out, size_t* out_len, bool quiet_stderr)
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
    int fds[2] = { -1, -1 };
    bool piped = out != NULL;
    if (!piped || pipe(fds) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            if (quiet_stderr)
            {
                int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0)
                {
                    (void)dup2(null_fd, STDERR_FILENO);
                    (void)close(null_fd);
                }
            }
            if (piped)
            {
                (void)close(fds[0]);
                if (dup2(fds[1], STDOUT_FILENO) < 0)
                {
                    _exit(127);
                }
                (void)close(fds[1]);
            }
            execvp(argv[0], argv);
            _exit(127);
        }
        if (child > 0)
        {
            if (piped)
            {
                (void)close(fds[1]);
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
                        ssize_t got = read(fds[0], buffer + length, capacity - length - 1);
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
                (void)close(fds[0]);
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
            while (waited < 0 && errno == EINTR);
            if (waited == child)
            {
                result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
            }
            if (piped)
            {
                if (out != NULL)
                {
                    *out = buffer;
                }
                else
                {
                    free(buffer);
                }
                if (out_len != NULL)
                {
                    *out_len = length;
                }
            }
        }
        else
        {
            if (piped)
            {
                (void)close(fds[0]);
                (void)close(fds[1]);
            }
        }
    }
    return result;
}

static int run_shell(const char* command, char** out, size_t* out_len, bool quiet_stderr)
{
    char* arguments[] = { "bash", "-c", (char*)command, NULL };
    return run_argv(arguments, out, out_len, quiet_stderr);
}

static int shell_run(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        status = run_shell(command, NULL, NULL, false);
    }
    free(command);
    return status;
}

static int shell_status(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        status = run_shell(command, NULL, NULL, true);
    }
    free(command);
    return status;
}

static char* shell_value(int* status, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* out = NULL;
    size_t length = 0;
    int code = 1;
    if (size >= 0 && command != NULL)
    {
        code = run_shell(command, &out, &length, false);
    }
    free(command);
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
        while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
        {
            length -= 1;
        }
        out[length] = 0;
    }
    return out;
}

static char* argv_value(int* status, char** argv)
{
    char* out = NULL;
    size_t length = 0;
    int code = run_argv(argv, &out, &length, false);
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
        while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
        {
            length -= 1;
        }
        out[length] = 0;
    }
    return out;
}

static char* shell_quote(const char* value)
{
    size_t length = strlen(value);
    char* quoted = malloc(length * 4 + 3);
    if (quoted != NULL)
    {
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
    }
    return quoted;
}

static char* read_file_bytes(const char* path, size_t* length)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t count = 0;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    count = fread(data, 1, (size_t)size, file);
                    data[count] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length != NULL)
    {
        *length = count;
    }
    return data;
}

static bool write_file_bytes(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool append_file_bytes(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static void append_text(const char* path, const char* text)
{
    if (!append_file_bytes(path, text, strlen(text)))
    {
        failf("cannot append %s", path);
    }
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
                buffer[i] = saved;
            }
        }
    }
    return ok;
}

static bool same_file(const char* left, const char* right)
{
    size_t left_length = 0;
    size_t right_length = 0;
    char* left_data = read_file_bytes(left, &left_length);
    char* right_data = read_file_bytes(right, &right_length);
    bool same = left_data != NULL && right_data != NULL && left_length == right_length &&
                (left_length == 0 || memcmp(left_data, right_data, left_length) == 0);
    free(left_data);
    free(right_data);
    return same;
}

static long long file_size(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 ? (long long)info.st_size : -1;
}

static bool copy_file(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_bytes(source, &length);
    bool ok = data != NULL && write_file_bytes(destination, data, length);
    free(data);
    return ok;
}

static char* hash_file(const char* path)
{
    char* arguments[] = { "sha256sum", (char*)path, NULL };
    int status = 1;
    char* out = argv_value(&status, arguments);
    if (status != 0 || out == NULL || strlen(out) < 64)
    {
        free(out);
        failf("cannot hash %s", path);
    }
    out[64] = 0;
    return out;
}

static bool valid_number(const char* value)
{
    bool ok = value != NULL && value[0] >= '1' && value[0] <= '9';
    size_t length = value != NULL ? strlen(value) : 0;
    ok = ok && length <= 16;
    for (size_t i = 1; ok && i < length; i += 1)
    {
        ok = value[i] >= '0' && value[i] <= '9';
    }
    return ok;
}

static bool valid_sha(const char* value)
{
    bool ok = value != NULL && strlen(value) == 40;
    for (size_t i = 0; ok && i < 40; i += 1)
    {
        ok = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    return ok;
}

static bool valid_digest(const char* value)
{
    bool ok = value != NULL && strlen(value) == 64;
    for (size_t i = 0; ok && i < 64; i += 1)
    {
        ok = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    return ok;
}

static char* kv(const char* path, const char* key)
{
    char* result = strdup("");
    FILE* file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char* line = NULL;
        size_t capacity = 0;
        ssize_t got = 0;
        size_t key_length = strlen(key);
        while (!found && (got = getline(&line, &capacity, file)) >= 0)
        {
            while (got > 0 && (line[got - 1] == '\n' || line[got - 1] == '\r'))
            {
                got -= 1;
                line[got] = 0;
            }
            char* tab = strchr(line, '\t');
            if (tab != NULL && (size_t)(tab - line) == key_length && memcmp(line, key, key_length) == 0)
            {
                free(result);
                result = strdup(tab + 1);
                found = true;
            }
        }
        free(line);
        fclose(file);
    }
    if (result == NULL)
    {
        result = strdup("");
    }
    return result;
}

static char* out_value(const char* path, const char* key)
{
    char* result = strdup("");
    FILE* file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char* line = NULL;
        size_t capacity = 0;
        ssize_t got = 0;
        size_t key_length = strlen(key);
        while (!found && (got = getline(&line, &capacity, file)) >= 0)
        {
            char* equals = strchr(line, '=');
            if (equals != NULL && (size_t)(equals - line) == key_length && memcmp(line, key, key_length) == 0)
            {
                char* start = equals + 1;
                char* end = start;
                while (*end != 0 && *end != '=' && *end != '\n' && *end != '\r')
                {
                    end += 1;
                }
                free(result);
                result = strndup(start, (size_t)(end - start));
                found = true;
            }
        }
        free(line);
        fclose(file);
    }
    if (result == NULL)
    {
        result = strdup("");
    }
    return result;
}

static char* now_value(void)
{
    const char* fixed = getenv("BENCH_NOW");
    char* result = NULL;
    if (fixed != NULL && fixed[0] != 0)
    {
        result = strdup(fixed);
    }
    else
    {
        char buffer[64];
        format_text(buffer, sizeof(buffer), "%lld", (long long)time(NULL));
        result = strdup(buffer);
    }
    return result;
}

static void output_kv(const char* key, const char* value)
{
    const char* output = getenv("GITHUB_OUTPUT");
    const char* path = output != NULL && output[0] != 0 ? output : "/dev/null";
    FILE* file = fopen(path, "ab");
    if (file == NULL)
    {
        failf("cannot write outputs");
    }
    fprintf(file, "%s=%s\n", key, value);
    if (fclose(file) != 0)
    {
        failf("cannot write outputs");
    }
}

static void summary_file(const char* path)
{
    const char* summary = getenv("GITHUB_STEP_SUMMARY");
    const char* destination = summary != NULL && summary[0] != 0 ? summary : "/dev/null";
    size_t length = 0;
    char* data = read_file_bytes(path, &length);
    if (data == NULL || !append_file_bytes(destination, data, length))
    {
        free(data);
        failf("cannot write step summary");
    }
    free(data);
}

static char* revision_digest(const char* facts)
{
    char* quoted = shell_quote(facts);
    int status = 1;
    char* value = shell_value(&status, "set -o pipefail; awk -F '\\t' '$1 ~ /^(head|head_tree|head_repository_id|base|base_tree|base_ref|base_repository_id)$/ {print}' %s | sha256sum | cut -d' ' -f1", quoted);
    free(quoted);
    if (status != 0)
    {
        failf("cannot digest revision");
    }
    return value;
}

static char* recipe(const char* controller)
{
    int status = 1;
    char* root_quoted = shell_quote(worker.root);
    char* controller_quoted = shell_quote(controller);
    char* value = shell_value(&status, "set -o pipefail; git -C %s ls-tree -rz %s -- .github/workflows/9700x.yml src/buster/tools/ci src/buster/tools/dev/performance src/buster/tools/dev/profile.c src/buster/tools/dev/profile_order.h | sha256sum | cut -d' ' -f1", root_quoted, controller_quoted);
    free(root_quoted);
    free(controller_quoted);
    if (status != 0)
    {
        failf("cannot compute recipe");
    }
    return value;
}

// What bench-run is built from: its unit and all that this includes.
static const char* const recipe_reader_paths[] = { "src/buster/tools/ci/bench-run.c", "src/buster/tools/ci/changes.c", "src/buster/tools/ci/moves.h", "src/buster/tools/dev/profile_order.h" };
#define BUSTER_RECIPE_READER_PATHS (sizeof(recipe_reader_paths) / sizeof(recipe_reader_paths[0]))

static void recipe_reader(const char* controller)
{
    const char* const* const paths = recipe_reader_paths;
    for (size_t i = 0; i < BUSTER_RECIPE_READER_PATHS; i += 1)
    {
        char destination[4096];
        char directory[4096];
        format_text(destination, sizeof(destination), "%s/reader/%s", worker.work, paths[i]);
        format_text(directory, sizeof(directory), "%s/reader/%s", worker.work, paths[i]);
        char* slash = strrchr(directory, '/');
        if (slash != NULL)
        {
            *slash = 0;
            if (!mkdir_p(directory))
            {
                failf("cannot create reader directory");
            }
        }
        char object[512];
        format_text(object, sizeof(object), "%s:%s", controller, paths[i]);
        char* arguments[] = { "git", "-C", worker.root, "show", object, NULL };
        char* out = NULL;
        size_t length = 0;
        if (run_argv(arguments, &out, &length, false) != 0 || out == NULL)
        {
            free(out);
            failf("cannot read pinned controller file");
        }
        bool written = write_file_bytes(destination, out, length);
        free(out);
        if (!written)
        {
            failf("cannot write reader file");
        }
    }
    char source[4096];
    char output[4096];
    format_text(source, sizeof(source), "%s/reader/src/buster/tools/ci/bench-run.c", worker.work);
    format_text(output, sizeof(output), "%s/bench-run", worker.work);
    const char* cache_directory = getenv("BENCH_READER_CACHE");
    bool cache_enabled = cache_directory != NULL && cache_directory[0] != 0;
    char cache_path[4096] = { 0 };
    if (cache_enabled)
    {
        // The files in their order, each as recipe_reader wrote it.
        char list[2048] = { 0 };
        for (size_t i = 0; i < BUSTER_RECIPE_READER_PATHS; i += 1)
        {
            const size_t used = strlen(list);
            format_text(list + used, sizeof(list) - used, " %s", paths[i]);
        }
        char reader[4096];
        format_text(reader, sizeof(reader), "%s/reader", worker.work);
        char* reader_quoted = shell_quote(reader);
        int key_status = 1;
        char* key = shell_value(&key_status, "set -euo pipefail; cd %s; cat%s | sha256sum | cut -d' ' -f1", reader_quoted, list);
        free(reader_quoted);
        if (key_status != 0 || key == NULL || strlen(key) < 64)
        {
            free(key);
            failf("cannot hash the pinned reader sources");
        }
        key[64] = 0;
        format_text(cache_path, sizeof(cache_path), "%s/%s", cache_directory, key);
        free(key);
    }
    if (cache_enabled && access(cache_path, X_OK) == 0)
    {
        if (!copy_file(cache_path, output) || chmod(output, 0755) != 0)
        {
            failf("cannot use the cached pinned bench-run");
        }
    }
    else
    {
        char* arguments[] = { "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", source, "-lm", "-o", output, NULL };
        if (run_argv(arguments, NULL, NULL, false) != 0)
        {
            failf("cannot build pinned bench-run");
        }
        if (cache_enabled)
        {
            char temporary[4096];
            if (!mkdir_p(cache_directory))
            {
                failf("cannot create the bench reader cache");
            }
            format_text(temporary, sizeof(temporary), "%s.%ld", cache_path, (long)getpid());
            if (!copy_file(output, temporary) || chmod(temporary, 0755) != 0 || rename(temporary, cache_path) != 0)
            {
                (void)unlink(temporary);
                failf("cannot cache the pinned bench-run");
            }
        }
    }
}

static void fetch_commit(const char* commit)
{
    if (!valid_sha(commit))
    {
        failf("invalid commit");
    }
    char object[128];
    format_text(object, sizeof(object), "%s^{commit}", commit);
    char* check[] = { "git", "-C", worker.root, "cat-file", "-e", object, NULL };
    if (run_argv(check, NULL, NULL, true) != 0)
    {
        char* root_quoted = shell_quote(worker.root);
        char* remote_quoted = shell_quote(worker.remote);
        char* commit_quoted = shell_quote(commit);
        int status = shell_run("GIT_TERMINAL_PROMPT=0 timeout --kill-after=5s 60s git -C %s -c credential.helper= -c http.extraHeader= fetch --no-tags --no-recurse-submodules %s %s", root_quoted, remote_quoted, commit_quoted);
        free(root_quoted);
        free(remote_quoted);
        free(commit_quoted);
        if (status != 0)
        {
            failf("cannot fetch commit");
        }
    }
}

// Whether the request's head or base is from before #6269's move of the files, whose map every later commit has. The selection names today's places: in an
// old revision it would find nothing to measure, or another benchmark than the change's own.
static bool is_before_move(const char* facts_path)
{
    static const char* const sides[] = { "head", "base" };
    bool before = false;
    for (size_t i = 0; i < sizeof(sides) / sizeof(sides[0]); i += 1)
    {
        char* commit = kv(facts_path, sides[i]);
        fetch_commit(commit);
        char object[512];
        format_text(object, sizeof(object), "%s:src/buster/tools/ci/restructure.map", commit);
        char* check[] = { "git", "-C", worker.root, "cat-file", "-e", object, NULL };
        before = run_argv(check, NULL, NULL, true) != 0 || before;
        free(commit);
    }
    return before;
}

static int api_call(const char* method, const char* endpoint, const char* input, char** out, size_t* out_len)
{
    char* arguments[16];
    size_t count = 0;
    arguments[count++] = "timeout";
    arguments[count++] = "--kill-after=5s";
    arguments[count++] = "45s";
    arguments[count++] = worker.gh;
    arguments[count++] = "api";
    if (method != NULL)
    {
        arguments[count++] = "-X";
        arguments[count++] = (char*)method;
    }
    arguments[count++] = (char*)endpoint;
    if (input != NULL)
    {
        arguments[count++] = "--input";
        arguments[count++] = (char*)input;
    }
    arguments[count] = NULL;
    return run_argv(arguments, out, out_len, false);
}

static int api_to_file(const char* method, const char* endpoint, const char* input, const char* path)
{
    char* out = NULL;
    size_t length = 0;
    int status = api_call(method, endpoint, input, &out, &length);
    if (out != NULL)
    {
        bool written = write_file_bytes(path, out, length);
        free(out);
        if (!written)
        {
            status = 1;
        }
    }
    return status;
}

static void pages(const char* endpoint, const char* destination)
{
    char pages_path[4096];
    char page_path[4096];
    format_text(pages_path, sizeof(pages_path), "%s.pages", destination);
    format_text(page_path, sizeof(page_path), "%s.page", destination);
    if (!write_file_bytes(pages_path, "", 0))
    {
        failf("cannot write API pages");
    }
    long count = 0;
    bool completed = false;
    for (int page = 1; page <= 20 && !completed; page += 1)
    {
        char request[8192];
        format_text(request, sizeof(request), "%s?per_page=100&page=%d", endpoint, page);
        if (api_to_file(NULL, request, NULL, page_path) != 0)
        {
            failf("API collection unavailable");
        }
        char* jq_args[] = { "jq", "-er", "if type == \"array\" then length else error(\"not an array\") end", page_path, NULL };
        int status = 1;
        char* count_text = argv_value(&status, jq_args);
        if (status != 0)
        {
            free(count_text);
            failf("invalid API collection");
        }
        count = strtol(count_text, NULL, 10);
        free(count_text);
        char* compact_args[] = { "jq", "-c", ".", page_path, NULL };
        char* compact = NULL;
        size_t compact_len = 0;
        if (run_argv(compact_args, &compact, &compact_len, false) != 0 || compact == NULL)
        {
            free(compact);
            failf("invalid API page");
        }
        bool appended = append_file_bytes(pages_path, compact, compact_len);
        free(compact);
        if (!appended)
        {
            failf("cannot append API page");
        }
        if (count < 100)
        {
            completed = true;
        }
    }
    if (!completed)
    {
        failf("API collection exceeded 2,000 entries");
    }
    char* combine_args[] = { "jq", "-s", "add", pages_path, NULL };
    char* combined = NULL;
    size_t combined_len = 0;
    if (run_argv(combine_args, &combined, &combined_len, false) != 0 || combined == NULL)
    {
        free(combined);
        failf("invalid collected pages");
    }
    bool written = write_file_bytes(destination, combined, combined_len);
    free(combined);
    (void)unlink(pages_path);
    (void)unlink(page_path);
    if (!written)
    {
        failf("cannot write API collection");
    }
}

static char* permission(const char* login)
{
    char* result = strdup("none");
    size_t length = strlen(login);
    bool valid = length >= 1 && length <= 39 && ((login[0] >= 'A' && login[0] <= 'Z') || (login[0] >= 'a' && login[0] <= 'z') || (login[0] >= '0' && login[0] <= '9'));
    for (size_t i = 1; valid && i < length; i += 1)
    {
        valid = (login[i] >= 'A' && login[i] <= 'Z') || (login[i] >= 'a' && login[i] <= 'z') || (login[i] >= '0' && login[i] <= '9') || login[i] == '-';
    }
    if (valid)
    {
        char endpoint[1024];
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/collaborators/%s/permission", login);
        char* api_out = NULL;
        size_t api_len = 0;
        if (api_call(NULL, endpoint, NULL, &api_out, &api_len) == 0 && api_out != NULL)
        {
            char temp[4096];
            format_text(temp, sizeof(temp), "%s/api-result.json", worker.work);
            if (write_file_bytes(temp, api_out, api_len))
            {
                char* jq_args[] = { "jq", "-er", ".permission | select(type == \"string\")", temp, NULL };
                int status = 1;
                char* value = argv_value(&status, jq_args);
                if (status == 0 && value != NULL && value[0] != 0)
                {
                    free(result);
                    result = value;
                }
                else
                {
                    free(value);
                }
            }
        }
        free(api_out);
    }
    return result;
}

static void reviews(const char* pr)
{
    char endpoint[1024];
    char reviews_path[4096];
    char logins_path[4096];
    char permissions_path[4096];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/pulls/%s/reviews", pr);
    format_text(reviews_path, sizeof(reviews_path), "%s/reviews.json", worker.work);
    format_text(logins_path, sizeof(logins_path), "%s/reviewer-logins", worker.work);
    format_text(permissions_path, sizeof(permissions_path), "%s/permissions.tsv", worker.work);
    pages(endpoint, reviews_path);
    char* jq_args[] = {
        "jq", "-r", "[.[] | select(.user.type == \"User\") | .user.login] | unique[]", reviews_path, NULL
    };
    char* logins = NULL;
    size_t logins_len = 0;
    if (run_argv(jq_args, &logins, &logins_len, false) != 0 || logins == NULL)
    {
        free(logins);
        failf("invalid reviewer identities");
    }
    bool written = write_file_bytes(logins_path, logins, logins_len);
    free(logins);
    if (!written)
    {
        failf("cannot write reviewer logins");
    }
    if (!write_file_bytes(permissions_path, "", 0))
    {
        failf("cannot write permissions");
    }
    char* contents = read_file_bytes(logins_path, NULL);
    if (contents != NULL)
    {
        char* save = NULL;
        for (char* login = strtok_r(contents, "\n", &save); login != NULL; login = strtok_r(NULL, "\n", &save))
        {
            if (login[0] != 0)
            {
                char* perm = permission(login);
                FILE* file = fopen(permissions_path, "ab");
                if (file == NULL)
                {
                    free(perm);
                    free(contents);
                    failf("cannot write permissions");
                }
                fprintf(file, "%s\t%s\n", login, perm);
                fclose(file);
                free(perm);
            }
        }
    }
    free(contents);
    const char* filter =
        "($permissions | split(\"\\n\") | map(select(length > 0) | split(\"\\t\") | {key:.[0],value:.[1]}) | from_entries) as $p |\n"
        ".[] | select(.user.type == \"User\" and .submitted_at != null) |\n"
        "[.id,.user.id,.state,.commit_id,($p[.user.login] // \"none\"),(.submitted_at | fromdateiso8601),\n"
        " (.state == \"COMMENTED\" and .body == (\"Reviewed for shared runner: \" + .commit_id))] | @tsv\n";
    char* filter_quoted = shell_quote(filter);
    char* permissions_quoted = shell_quote(permissions_path);
    char* reviews_quoted = shell_quote(reviews_path);
    char* tsv_path_quoted = NULL;
    char tsv_path[4096];
    format_text(tsv_path, sizeof(tsv_path), "%s/reviews.tsv", worker.work);
    tsv_path_quoted = shell_quote(tsv_path);
    int status = shell_run("jq -r --rawfile permissions %s %s %s > %s", permissions_quoted, filter_quoted, reviews_quoted, tsv_path_quoted);
    free(filter_quoted);
    free(permissions_quoted);
    free(reviews_quoted);
    free(tsv_path_quoted);
    if (status != 0)
    {
        failf("invalid review data");
    }
}

static char* receipt_row(const char* path)
{
    const char* filter =
        "select(.user.login == \"github-actions[bot]\" and .user.type == \"Bot\") |\n"
        ".body | split(\"\\n\") |\n"
        "map(select(startswith(\"<!-- buster-bench-v1\\t\") and endswith(\" -->\"))) |\n"
        "if length == 1 then .[0] | ltrimstr(\"<!-- buster-bench-v1\\t\") | rtrimstr(\" -->\")\n"
        "else empty end\n";
    char* arguments[] = { "jq", "-er", (char*)filter, (char*)path, NULL };
    char* out = NULL;
    size_t length = 0;
    int status = run_argv(arguments, &out, &length, false);
    char* result = NULL;
    if (status == 0 && out != NULL)
    {
        while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
        {
            length -= 1;
        }
        out[length] = 0;
        if (length > 0)
        {
            result = out;
            out = NULL;
        }
    }
    free(out);
    return result;
}

static void history(const char* pr)
{
    char endpoint[1024];
    char comments_path[4096];
    char lines_path[4096];
    char history_path[4096];
    char single_path[4096];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/%s/comments", pr);
    format_text(comments_path, sizeof(comments_path), "%s/comments.json", worker.work);
    format_text(lines_path, sizeof(lines_path), "%s/comments.lines", worker.work);
    format_text(history_path, sizeof(history_path), "%s/history.tsv", worker.work);
    format_text(single_path, sizeof(single_path), "%s/comment-history.json", worker.work);
    pages(endpoint, comments_path);
    char* jq_args[] = { "jq", "-c", ".[]", comments_path, NULL };
    char* lines = NULL;
    size_t lines_len = 0;
    if (run_argv(jq_args, &lines, &lines_len, false) != 0 || lines == NULL)
    {
        free(lines);
        failf("invalid comments");
    }
    bool written = write_file_bytes(lines_path, lines, lines_len);
    free(lines);
    if (!written || !write_file_bytes(history_path, "", 0))
    {
        failf("cannot write history");
    }
    char* content = read_file_bytes(lines_path, NULL);
    if (content != NULL)
    {
        char* save = NULL;
        for (char* line = strtok_r(content, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            if (line[0] != 0)
            {
                FILE* single = fopen(single_path, "wb");
                if (single == NULL)
                {
                    free(content);
                    failf("cannot write comment");
                }
                fprintf(single, "%s\n", line);
                fclose(single);
                char* row = receipt_row(single_path);
                if (row != NULL)
                {
                    FILE* target = fopen(history_path, "ab");
                    if (target != NULL)
                    {
                        fprintf(target, "%s\n", row);
                        fclose(target);
                    }
                    free(row);
                }
            }
        }
    }
    free(content);
}

static char* history_row(const char* request, const char* status)
{
    char* key = kv(request, "key");
    char* pr = kv(request, "pr");
    char* comment = kv(request, "comment_id");
    char* mode = kv(request, "mode");
    char* requested = kv(request, "requested_at");
    char* head = kv(request, "head");
    char* base = kv(request, "base");
    char* selection = kv(request, "selection");
    char* result = NULL;
    if (asprintf(&result, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s", key, pr, comment, mode, requested, status, head, base, selection) < 0)
    {
        result = strdup("");
    }
    free(key);
    free(pr);
    free(comment);
    free(mode);
    free(requested);
    free(head);
    free(base);
    free(selection);
    return result;
}

static void post_body(const char* pr, const char* body, const char* result)
{
    char write_path[4096];
    format_text(write_path, sizeof(write_path), "%s/comment-write.json", worker.work);
    char* jq_args[] = { "jq", "-n", "--rawfile", "body", (char*)body, "{body:$body}", NULL };
    char* json = NULL;
    size_t json_len = 0;
    if (run_argv(jq_args, &json, &json_len, false) != 0 || json == NULL)
    {
        free(json);
        failf("cannot build comment body");
    }
    bool written = write_file_bytes(write_path, json, json_len);
    free(json);
    if (!written)
    {
        failf("cannot write comment body");
    }
    char endpoint[1024];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/%s/comments", pr);
    if (api_to_file("POST", endpoint, write_path, result) != 0)
    {
        failf("comment publication failed");
    }
}

static void update_body(const char* receipt, const char* body)
{
    if (!valid_number(receipt))
    {
        failf("invalid result comment");
    }
    char write_path[4096];
    format_text(write_path, sizeof(write_path), "%s/comment-write.json", worker.work);
    char* jq_args[] = { "jq", "-n", "--rawfile", "body", (char*)body, "{body:$body}", NULL };
    char* json = NULL;
    size_t json_len = 0;
    if (run_argv(jq_args, &json, &json_len, false) != 0 || json == NULL)
    {
        free(json);
        failf("cannot build comment body");
    }
    bool written = write_file_bytes(write_path, json, json_len);
    free(json);
    if (!written)
    {
        failf("cannot write comment body");
    }
    char endpoint[1024];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/comments/%s", receipt);
    if (api_call("PATCH", endpoint, write_path, NULL, NULL) != 0)
    {
        failf("comment update failed");
    }
}

static char* footer(const char* facts)
{
    char* controller = kv(facts, "controller");
    char* comment = kv(facts, "comment_id");
    char* result = NULL;
    if (asprintf(&result, "\nAutomation: [bench-request.yml](https://github.com/buster14a/buster/blob/%s/.github/workflows/bench-request.yml), request comment %s.\n", controller, comment) < 0)
    {
        result = strdup("");
    }
    free(controller);
    free(comment);
    return result;
}

static void write_text_file(const char* path, const char* text)
{
    if (!write_file_bytes(path, text, strlen(text)))
    {
        failf("cannot write %s", path);
    }
}

static void post_rejection(const char* pr, const char* text)
{
    char path[4096];
    format_text(path, sizeof(path), "%s/rejected.md", worker.work);
    write_text_file(path, text);
    char result[4096];
    format_text(result, sizeof(result), "%s/rejected-comment.json", worker.work);
    post_body(pr, path, result);
    summary_file(path);
}

static void snapshot(const char* pr, const char* requester, const char* requested_at, const char* destination)
{
    char pr_path[4096];
    char command_path[4096];
    char head_path[4096];
    char base_path[4096];
    format_text(pr_path, sizeof(pr_path), "%s/pr.json", worker.work);
    format_text(command_path, sizeof(command_path), "%s/command.json", worker.work);
    format_text(head_path, sizeof(head_path), "%s/head.json", worker.work);
    format_text(base_path, sizeof(base_path), "%s/base.json", worker.work);
    char endpoint[1024];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/pulls/%s", pr);
    if (api_to_file(NULL, endpoint, NULL, pr_path) != 0)
    {
        failf("PR unavailable");
    }
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/comments/%s", requester);
    if (api_to_file(NULL, endpoint, NULL, command_path) != 0)
    {
        failf("command unavailable");
    }
    char* url = NULL;
    if (asprintf(&url, "https://api.github.com/repos/buster14a/buster/issues/%s", pr) < 0)
    {
        url = strdup("");
    }
    char* jq_args[] = {
        "jq", "-e", "--arg", "url", url,
        ".issue_url == $url and .user.type == \"User\" and .created_at == .updated_at", command_path, NULL
    };
    int status = run_argv(jq_args, NULL, NULL, false);
    free(url);
    if (status != 0)
    {
        failf("command was edited, removed, or belongs to another PR");
    }
    char* login_args[] = { "jq", "-er", ".user.login", command_path, NULL };
    int login_status = 1;
    char* login = argv_value(&login_status, login_args);
    if (login_status != 0)
    {
        free(login);
        failf("command unavailable");
    }
    char* perm = permission(login);
    free(login);
    char* head_args[] = { "jq", "-er", ".head.sha", pr_path, NULL };
    int head_status = 1;
    char* head = argv_value(&head_status, head_args);
    char* base_args[] = { "jq", "-er", ".base.sha", pr_path, NULL };
    int base_status = 1;
    char* base = argv_value(&base_status, base_args);
    if (head_status != 0 || base_status != 0 || !valid_sha(head) || !valid_sha(base))
    {
        free(perm);
        free(head);
        free(base);
        failf("PR has invalid commits");
    }
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/git/commits/%s", head);
    if (api_to_file(NULL, endpoint, NULL, head_path) != 0)
    {
        free(perm);
        free(head);
        free(base);
        failf("head commit unavailable");
    }
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/git/commits/%s", base);
    if (api_to_file(NULL, endpoint, NULL, base_path) != 0)
    {
        free(perm);
        free(head);
        free(base);
        failf("base commit unavailable");
    }
    const char* filter =
        "$pr[0] as $p | $command[0] as $c |\n"
        "{repository_id:1421805693,pr:$p.number,comment_id:$c.id,requester_id:$c.user.id,\n"
        " requester_permission:$permission,author_id:$p.user.id,state:$p.state,draft:$p.draft,\n"
        " head_repository_id:($p.head.repo.id // 0),base_repository_id:($p.base.repo.id // 0),\n"
        " base_ref:$p.base.ref,head:$p.head.sha,head_tree:$head[0].tree.sha,base:$p.base.sha,\n"
        " base_tree:$base[0].tree.sha,requested_at:$epoch} |\n"
        "to_entries[] | [.key,(.value | tostring)] | @tsv\n";
    char* snapshot_args[] = {
        "jq", "-n", "-r",
        "--slurpfile", "pr", pr_path,
        "--slurpfile", "command", command_path,
        "--slurpfile", "head", head_path,
        "--slurpfile", "base", base_path,
        "--arg", "permission", perm,
        "--arg", "epoch", (char*)requested_at,
        (char*)filter, NULL
    };
    char* out = NULL;
    size_t out_len = 0;
    if (run_argv(snapshot_args, &out, &out_len, false) != 0 || out == NULL || !write_file_bytes(destination, out, out_len))
    {
        free(out);
        free(perm);
        free(head);
        free(base);
        failf("invalid PR snapshot");
    }
    free(out);
    free(perm);
    free(head);
    free(base);
    reviews(pr);
}

static bool in_window(void)
{
    char* now = now_value();
    int status = 1;
    char* value = shell_value(&status, "TZ=Europe/Madrid date -d '@%s' '+%%H %%M'", now);
    free(now);
    int hour = 0;
    int minute = 0;
    bool ok = status == 0 && sscanf(value, "%2d %2d", &hour, &minute) == 2 && hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59;
    free(value);
    int total = hour * 60 + minute;
    return ok && (total < 90 || total >= 480);
}

static char* tool_names(void)
{
    char* arguments[] = { worker.tool, "names", NULL };
    char* out = NULL;
    size_t length = 0;
    if (run_argv(arguments, &out, &length, false) != 0 || out == NULL)
    {
        free(out);
        failf("cannot list benchmark names");
    }
    return out;
}

static char* comma_names(void)
{
    char* names = tool_names();
    char* result = malloc(strlen(names) * 2 + 2);
    if (result != NULL)
    {
        size_t at = 0;
        bool first = true;
        char* save = NULL;
        for (char* line = strtok_r(names, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            if (line[0] != 0)
            {
                if (!first)
                {
                    memcpy(result + at, ", ", 2);
                    at += 2;
                }
                size_t line_length = strlen(line);
                memcpy(result + at, line, line_length);
                at += line_length;
                first = false;
            }
        }
        result[at] = 0;
    }
    free(names);
    return result != NULL ? result : strdup("");
}

static void probe(size_t argc, char** argv)
{
    (void)argv;
    if (argc != 0)
    {
        failf("probe requires a comment event");
    }
    const char* event_name = getenv("GITHUB_EVENT_NAME");
    const char* attempt = getenv("GITHUB_RUN_ATTEMPT");
    const char* event = getenv("GITHUB_EVENT_PATH");
    if (event_name == NULL || event_name[0] == 0 || strcmp(event_name, "issue_comment") != 0)
    {
        failf("probe requires a comment event");
    }
    if (attempt == NULL || attempt[0] == 0 || strcmp(attempt, "1") != 0)
    {
        failf("reruns are not new requests");
    }
    if (event == NULL || event[0] == 0)
    {
        failf("probe requires a comment event");
    }
    char* event_args[] = {
        "jq", "-e",
        ".action == \"created\" and .repository.id == 1421805693 and\n"
        ".issue.pull_request != null and .comment.user.type == \"User\"",
        (char*)event, NULL
    };
    if (run_argv(event_args, NULL, NULL, false) != 0)
    {
        failf("invalid comment event");
    }
    char* pr_args[] = { "jq", "-er", ".issue.number", (char*)event, NULL };
    int pr_status = 1;
    char* pr = argv_value(&pr_status, pr_args);
    char* comment_args[] = { "jq", "-er", ".comment.id", (char*)event, NULL };
    int comment_status = 1;
    char* comment = argv_value(&comment_status, comment_args);
    if (pr_status != 0 || comment_status != 0 || !valid_number(pr) || !valid_number(comment))
    {
        free(pr);
        free(comment);
        failf("invalid comment");
    }
    char body_path[4096];
    char outputs_path[4096];
    format_text(body_path, sizeof(body_path), "%s/body.txt", worker.work);
    format_text(outputs_path, sizeof(outputs_path), "%s/command.outputs", worker.work);
    char* body_args[] = { "jq", "-jr", ".comment.body", (char*)event, NULL };
    char* body = NULL;
    size_t body_len = 0;
    if (run_argv(body_args, &body, &body_len, false) != 0 || body == NULL || !write_file_bytes(body_path, body, body_len))
    {
        free(body);
        free(pr);
        free(comment);
        failf("cannot read command body");
    }
    free(body);
    char* command_args[] = { worker.tool, "command", "--body", body_path, "--output", outputs_path, NULL };
    if (run_argv(command_args, NULL, NULL, false) != 0)
    {
        free(pr);
        free(comment);
        failf("command parser failed");
    }
    char* decision = out_value(outputs_path, "decision");
    if (strcmp(decision, "ignore") == 0)
    {
        output_kv("eligible", "false");
    }
    else if (strcmp(decision, "reject") == 0)
    {
        char* names = comma_names();
        char* text = NULL;
        if (asprintf(&text, "Unrecognized benchmark command. Use exactly /bench, /bench NAME, /bench compare, or /bench full.\n\nKnown names:\n\n%s\n\nSee docs/ci.md, “Requested PR benchmarks”.\n", names) < 0)
        {
            text = strdup("");
        }
        free(names);
        post_rejection(pr, text);
        output_kv("eligible", "false");
        free(text);
    }
    else if (strcmp(decision, "command") == 0)
    {
        const char* epoch_filter = ".comment.created_at | fromdateiso8601";
        char* epoch_args[] = { "jq", "-er", (char*)epoch_filter, (char*)event, NULL };
        int epoch_status = 1;
        char* epoch = argv_value(&epoch_status, epoch_args);
        char* mode = out_value(outputs_path, "mode");
        char* selector = out_value(outputs_path, "selector");
        char* observed_at = now_value();
        char facts_path[4096];
        format_text(facts_path, sizeof(facts_path), "%s/probe.tsv", worker.work);
        if (epoch_status != 0)
        {
            failf("invalid comment time");
        }
        snapshot(pr, comment, epoch, facts_path);
        char command_json[4096];
        char current_body_path[4096];
        format_text(command_json, sizeof(command_json), "%s/command.json", worker.work);
        format_text(current_body_path, sizeof(current_body_path), "%s/current-body.txt", worker.work);
        char* current_args[] = { "jq", "-jr", ".body", command_json, NULL };
        char* current = NULL;
        size_t current_len = 0;
        if (run_argv(current_args, &current, &current_len, false) != 0 || current == NULL || !write_file_bytes(current_body_path, current, current_len))
        {
            free(current);
            failf("cannot read current command body");
        }
        free(current);
        if (!same_file(body_path, current_body_path))
        {
            failf("command changed before probe");
        }
        const char* controller = getenv("GITHUB_SHA");
        if (controller == NULL || controller[0] == 0)
        {
            failf("missing controller");
        }
        char* appended = NULL;
        if (asprintf(&appended, "controller\t%s\nrecipe\t%064d\nselection\t%064d\nkey\t%064d\nmode\t%s\nselector\t%s\n",
                controller, 0, 0, 0, mode, selector) < 0)
        {
            appended = strdup("");
        }
        append_text(facts_path, appended);
        free(appended);
        char empty_history[4096];
        char decision_outputs[4096];
        format_text(empty_history, sizeof(empty_history), "%s/empty-history.tsv", worker.work);
        format_text(decision_outputs, sizeof(decision_outputs), "%s/decision.outputs", worker.work);
        write_text_file(empty_history, "");
        char reviews_path[4096];
        format_text(reviews_path, sizeof(reviews_path), "%s/reviews.tsv", worker.work);
        char* now = now_value();
        char* admit_args[] = {
            worker.tool, "admit", "--facts", facts_path, "--reviews", reviews_path,
            "--history", empty_history, "--now", now, "--output", decision_outputs, NULL
        };
        if (run_argv(admit_args, NULL, NULL, false) != 0)
        {
            failf("admission failed");
        }
        char* admitted = out_value(decision_outputs, "admitted");
        if (strcmp(admitted, "true") == 0 && in_window())
        {
            char* revision = revision_digest(facts_path);
            char* pin = NULL;
            if (asprintf(&pin, "%s:%s", observed_at, revision) < 0)
            {
                pin = strdup("");
            }
            output_kv("revision_pin", pin);
            output_kv("eligible", "true");
            free(pin);
            free(revision);
        }
        else
        {
            char* reason = out_value(decision_outputs, "reason");
            if (!in_window())
            {
                free(reason);
                reason = strdup("nightly-reservation");
            }
            char* foot = footer(facts_path);
            char* text = NULL;
            if (asprintf(&text,
                    "Benchmark request not admitted: %s.\n\n"
                    "A current repository writer and a review of this exact head are required. Review before requesting; an authorized /bench comment alone does not establish code trust.\n\n"
                    "The 02:00–08:00 Europe/Madrid nightly reservation includes a 30-minute guard. Commands, permissions, review attestation and recovery: docs/ci.md, “Requested PR benchmarks”.\n%s",
                    reason, foot) < 0)
            {
                text = strdup("");
            }
            post_rejection(pr, text);
            output_kv("eligible", "false");
            free(text);
            free(foot);
            free(reason);
        }
        free(admitted);
        free(now);
        free(observed_at);
        free(mode);
        free(selector);
        free(epoch);
    }
    else
    {
        free(decision);
        free(pr);
        free(comment);
        failf("invalid command decision");
    }
    free(decision);
    free(pr);
    free(comment);
}

static char* utc_stamp(const char* epoch)
{
    time_t when = (time_t)strtoll(epoch, NULL, 10);
    struct tm parts;
    char buffer[64] = { 0 };
    if (gmtime_r(&when, &parts) != NULL)
    {
        (void)strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &parts);
    }
    return strdup(buffer);
}

static void request(size_t argc, char** argv)
{
    (void)argv;
    if (argc != 0)
    {
        failf("request has unexpected arguments");
    }
    const char* event_name = getenv("GITHUB_EVENT_NAME");
    const char* attempt = getenv("GITHUB_RUN_ATTEMPT");
    const char* event = getenv("GITHUB_EVENT_PATH");
    if (event_name == NULL || event_name[0] == 0 || strcmp(event_name, "issue_comment") != 0)
    {
        failf("not an issue comment");
    }
    if (attempt == NULL || attempt[0] == 0 || strcmp(attempt, "1") != 0)
    {
        failf("reruns do not authorize another measurement");
    }
    if (event == NULL || event[0] == 0)
    {
        failf("not an issue comment");
    }
    char* event_args[] = {
        "jq", "-e",
        ".action == \"created\" and .repository.id == 1421805693 and\n"
        ".issue.pull_request != null and .comment.user.type == \"User\"",
        (char*)event, NULL
    };
    if (run_argv(event_args, NULL, NULL, false) != 0)
    {
        failf("invalid comment event");
    }
    char* pr_args[] = { "jq", "-er", ".issue.number", (char*)event, NULL };
    int pr_status = 1;
    char* pr = argv_value(&pr_status, pr_args);
    char* comment_args[] = { "jq", "-er", ".comment.id", (char*)event, NULL };
    int comment_status = 1;
    char* comment = argv_value(&comment_status, comment_args);
    if (pr_status != 0 || comment_status != 0 || !valid_number(pr) || !valid_number(comment))
    {
        free(pr);
        free(comment);
        failf("invalid issue or comment");
    }
    char body_path[4096];
    char outputs_path[4096];
    format_text(body_path, sizeof(body_path), "%s/body.txt", worker.work);
    format_text(outputs_path, sizeof(outputs_path), "%s/command.outputs", worker.work);
    char* body_args[] = { "jq", "-jr", ".comment.body", (char*)event, NULL };
    char* body_data = NULL;
    size_t body_len = 0;
    if (run_argv(body_args, &body_data, &body_len, false) != 0 || body_data == NULL || !write_file_bytes(body_path, body_data, body_len))
    {
        free(body_data);
        failf("cannot read command body");
    }
    free(body_data);
    char* command_args[] = { worker.tool, "command", "--body", body_path, "--output", outputs_path, NULL };
    if (run_argv(command_args, NULL, NULL, false) != 0)
    {
        failf("command parser failed");
    }
    char* decision = out_value(outputs_path, "decision");
    bool proceed = false;
    if (strcmp(decision, "ignore") == 0)
    {
        proceed = false;
    }
    else if (strcmp(decision, "reject") == 0)
    {
        char* names = tool_names();
        char* path = NULL;
        if (asprintf(&path, "%s/rejected.md", worker.work) < 0)
        {
            path = strdup("");
        }
        char* text = NULL;
        if (asprintf(&text, "Unrecognized benchmark command. Use exactly /bench, /bench NAME, /bench compare, or /bench full; see docs/ci.md.\n%s", names) < 0)
        {
            text = strdup("");
        }
        write_text_file(path, text);
        char result[4096];
        format_text(result, sizeof(result), "%s/rejected-comment.json", worker.work);
        post_body(pr, path, result);
        summary_file(path);
        free(text);
        free(path);
        free(names);
    }
    else if (strcmp(decision, "command") == 0)
    {
        proceed = true;
    }
    else
    {
        failf("invalid parser decision");
    }
    if (proceed)
    {
        char* mode = out_value(outputs_path, "mode");
        char* selector = out_value(outputs_path, "selector");
        if (selector[0] == 0)
        {
            free(selector);
            selector = strdup("-");
        }
        char* epoch_args[] = { "jq", "-er", ".comment.created_at | fromdateiso8601", (char*)event, NULL };
        int epoch_status = 1;
        char* epoch = argv_value(&epoch_status, epoch_args);
        if (epoch_status != 0)
        {
            failf("invalid comment time");
        }
        const char* controller = getenv("GITHUB_SHA");
        char* head_args[] = { "git", "-C", worker.root, "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* current_head = argv_value(&head_status, head_args);
        if (controller == NULL || !valid_sha(controller) || head_status != 0 || strcmp(current_head, controller) != 0)
        {
            failf("unmatched controller checkout");
        }
        free(current_head);
        const char* pin_env = getenv("BENCH_PROBE_PIN");
        const char* pin = pin_env != NULL ? pin_env : "";
        char* observed_at = NULL;
        char* pinned_revision = NULL;
        const char* colon = strchr(pin, ':');
        if (colon != NULL)
        {
            observed_at = strndup(pin, (size_t)(colon - pin));
            pinned_revision = strdup(colon + 1);
        }
        else
        {
            observed_at = strdup(pin);
            pinned_revision = strdup(pin);
        }
        if (!valid_number(observed_at) || !valid_digest(pinned_revision))
        {
            failf("missing or malformed probe revision");
        }
        char facts_path[4096];
        char reviews_path[4096];
        format_text(facts_path, sizeof(facts_path), "%s/facts.tsv", worker.work);
        format_text(reviews_path, sizeof(reviews_path), "%s/reviews.tsv", worker.work);
        snapshot(pr, comment, epoch, facts_path);
        char command_json[4096];
        char current_body_path[4096];
        format_text(command_json, sizeof(command_json), "%s/command.json", worker.work);
        format_text(current_body_path, sizeof(current_body_path), "%s/current-body.txt", worker.work);
        char* current_args[] = { "jq", "-jr", ".body", command_json, NULL };
        char* current = NULL;
        size_t current_len = 0;
        if (run_argv(current_args, &current, &current_len, false) != 0 || current == NULL || !write_file_bytes(current_body_path, current, current_len))
        {
            free(current);
            failf("cannot read current command body");
        }
        free(current);
        if (!same_file(body_path, current_body_path))
        {
            failf("comment changed before resolution");
        }
        char* actual = revision_digest(facts_path);
        if (strcmp(pinned_revision, actual) != 0)
        {
            char* rejected_path = NULL;
            if (asprintf(&rejected_path, "%s/rejected.md", worker.work) < 0)
            {
                rejected_path = strdup("");
            }
            write_text_file(rejected_path, "Benchmark request became stale before admission. The PR head or base changed after the command was checked. Review the current head and post a fresh command.\n");
            char result[4096];
            format_text(result, sizeof(result), "%s/rejected-comment.json", worker.work);
            post_body(pr, rejected_path, result);
            summary_file(rejected_path);
            free(rejected_path);
            free(actual);
            free(observed_at);
            free(pinned_revision);
            free(mode);
            free(selector);
            free(epoch);
            proceed = false;
        }
        else
        {
            free(actual);
            char* perm = kv(facts_path, "requester_permission");
            bool allowed = strcmp(perm, "write") == 0 || strcmp(perm, "maintain") == 0 || strcmp(perm, "admin") == 0;
            free(perm);
            if (!allowed)
            {
                char* rejected_path = NULL;
                if (asprintf(&rejected_path, "%s/rejected.md", worker.work) < 0)
                {
                    rejected_path = strdup("");
                }
                write_text_file(rejected_path, "Benchmark request denied: current repository write permission is required.\n");
                char result[4096];
                format_text(result, sizeof(result), "%s/rejected-comment.json", worker.work);
                post_body(pr, rejected_path, result);
                summary_file(rejected_path);
                free(rejected_path);
                free(observed_at);
                free(pinned_revision);
                free(mode);
                free(selector);
                free(epoch);
                proceed = false;
            }
            else if (is_before_move(facts_path))
            {
                char rejected_path[4096];
                char result[4096];
                format_text(rejected_path, sizeof(rejected_path), "%s/rejected.md", worker.work);
                format_text(result, sizeof(result), "%s/rejected-comment.json", worker.work);
                write_text_file(rejected_path, "This pull request, or the commit that it starts from, is from before the repository's files got new places (#6269). Its benchmarks can't be chosen or "
                    "compared from here. Bring the branch over with `restructure merge origin/main`, as docs/commands/restructure.md says, and post a fresh command.\n");
                post_body(pr, rejected_path, result);
                summary_file(rejected_path);
                free(observed_at);
                free(pinned_revision);
                free(mode);
                free(selector);
                free(epoch);
                proceed = false;
            }
            else
            {
                char* head = kv(facts_path, "head");
                char* base = kv(facts_path, "base");
                fetch_commit(head);
                fetch_commit(base);
                char files_path[4096];
                char selection_path[4096];
                format_text(files_path, sizeof(files_path), "%s/files.txt", worker.work);
                format_text(selection_path, sizeof(selection_path), "%s/selection.txt", worker.work);
                write_text_file(files_path, "");
                char range[256];
                format_text(range, sizeof(range), "%s...%s", base, head);
                char* diff_args[] = { "git", "-C", worker.root, "diff", "--no-renames", "--name-only", "-z", range, NULL };
                char* diff_out = NULL;
                size_t diff_len = 0;
                if (run_argv(diff_args, &diff_out, &diff_len, false) != 0 || diff_out == NULL)
                {
                    free(diff_out);
                    failf("cannot diff request");
                }
                FILE* files_file = fopen(files_path, "wb");
                if (files_file == NULL)
                {
                    free(diff_out);
                    failf("cannot write changed paths");
                }
                bool bad_path = false;
                size_t offset = 0;
                while (offset < diff_len)
                {
                    char* nul = memchr(diff_out + offset, 0, diff_len - offset);
                    if (nul == NULL)
                    {
                        break;
                    }
                    size_t path_len = (size_t)(nul - (diff_out + offset));
                    const char* path = diff_out + offset;
                    if (path_len > 4096 || memchr(path, '\n', path_len) != NULL || memchr(path, '\r', path_len) != NULL || memchr(path, '\t', path_len) != NULL)
                    {
                        bad_path = true;
                        break;
                    }
                    fwrite(path, 1, path_len, files_file);
                    fputc('\n', files_file);
                    offset += path_len + 1;
                }
                fclose(files_file);
                free(diff_out);
                if (bad_path)
                {
                    failf("unsupported changed path");
                }
                if (file_size(files_path) > 262144)
                {
                    failf("too many changed paths");
                }
                char base_workflow[4096];
                char head_workflow[4096];
                format_text(base_workflow, sizeof(base_workflow), "%s/base-workflow.yml", worker.work);
                format_text(head_workflow, sizeof(head_workflow), "%s/head-workflow.yml", worker.work);
                char base_object[512];
                char head_object[512];
                format_text(base_object, sizeof(base_object), "%s:.github/workflows/9700x.yml", base);
                format_text(head_object, sizeof(head_object), "%s:.github/workflows/9700x.yml", head);
                char* show_base[] = { "git", "-C", worker.root, "show", base_object, NULL };
                char* show_head[] = { "git", "-C", worker.root, "show", head_object, NULL };
                char* base_out = NULL;
                char* head_out = NULL;
                size_t base_len = 0;
                size_t head_len = 0;
                if (run_argv(show_base, &base_out, &base_len, false) != 0 || base_out == NULL ||
                    run_argv(show_head, &head_out, &head_len, false) != 0 || head_out == NULL ||
                    !write_file_bytes(base_workflow, base_out, base_len) ||
                    !write_file_bytes(head_workflow, head_out, head_len))
                {
                    free(base_out);
                    free(head_out);
                    failf("cannot read controller workflows");
                }
                free(base_out);
                free(head_out);
                char* select_args[24];
                size_t select_count = 0;
                select_args[select_count++] = worker.tool;
                select_args[select_count++] = "select";
                select_args[select_count++] = "--mode";
                select_args[select_count++] = mode;
                select_args[select_count++] = "--files";
                select_args[select_count++] = files_path;
                select_args[select_count++] = "--base-workflow";
                select_args[select_count++] = base_workflow;
                select_args[select_count++] = "--workflow";
                select_args[select_count++] = head_workflow;
                select_args[select_count++] = "--root";
                select_args[select_count++] = worker.root;
                select_args[select_count++] = "--output";
                select_args[select_count++] = selection_path;
                if (strcmp(mode, "named") == 0)
                {
                    select_args[select_count++] = "--selector";
                    select_args[select_count++] = selector;
                }
                select_args[select_count] = NULL;
                if (run_argv(select_args, NULL, NULL, false) != 0)
                {
                    failf("benchmark selection failed");
                }
                char* selection_hash = hash_file(selection_path);
                char* recipe_value = recipe(controller);
                char* appended = NULL;
                if (asprintf(&appended, "controller\t%s\nrecipe\t%s\nselection\t%s\nmode\t%s\nselector\t%s\n",
                        controller, recipe_value, selection_hash, mode, selector) < 0)
                {
                    appended = strdup("");
                }
                append_text(facts_path, appended);
                free(appended);
                free(selection_hash);
                free(recipe_value);
                char* quoted_facts = shell_quote(facts_path);
                int key_status = 1;
                char* key = shell_value(&key_status,
                    "set -o pipefail; awk -F '\\t' '$1 !~ /^(comment_id|requester_id|requester_permission|requested_at|state|draft|author_id)$/ {print}' %s | LC_ALL=C sort | sha256sum | cut -d' ' -f1",
                    quoted_facts);
                free(quoted_facts);
                if (key_status != 0)
                {
                    failf("cannot compute request key");
                }
                char* key_line = NULL;
                if (asprintf(&key_line, "key\t%s\n", key) < 0)
                {
                    key_line = strdup("");
                }
                append_text(facts_path, key_line);
                free(key_line);
                history(pr);
                char history_path[4096];
                char decision_outputs[4096];
                format_text(history_path, sizeof(history_path), "%s/history.tsv", worker.work);
                format_text(decision_outputs, sizeof(decision_outputs), "%s/decision.outputs", worker.work);
                char* now = now_value();
                char* admit_args[] = {
                    worker.tool, "admit", "--facts", facts_path, "--reviews", reviews_path,
                    "--history", history_path, "--now", now, "--output", decision_outputs, NULL
                };
                if (run_argv(admit_args, NULL, NULL, false) != 0)
                {
                    failf("admission failed");
                }
                free(now);
                char* admitted = out_value(decision_outputs, "admitted");
                if (strcmp(admitted, "true") != 0 || !in_window())
                {
                    char* reason = out_value(decision_outputs, "reason");
                    bool window_ok = in_window();
                    char* foot = footer(facts_path);
                    char* text = NULL;
                    if (asprintf(&text,
                            "Benchmark request not admitted: %s.\n%s\nCommands, review requirements and limits: docs/ci.md, “Requested PR benchmarks”.\n%s",
                            reason, window_ok ? "" : "The 02:00–08:00 Europe/Madrid nightly reservation (plus a 30-minute guard) is protected; request again after 08:00.\n", foot) < 0)
                    {
                        text = strdup("");
                    }
                    post_rejection(pr, text);
                    free(text);
                    free(foot);
                    free(reason);
                    free(admitted);
                    free(head);
                    free(base);
                    proceed = false;
                }
                else
                {
                    free(admitted);
                    char current_path[4096];
                    format_text(current_path, sizeof(current_path), "%s/current.tsv", worker.work);
                    snapshot(pr, comment, epoch, current_path);
                    const char* fields[] = { "controller", "recipe", "selection", "mode", "selector", "key" };
                    for (size_t i = 0; i < 6; i += 1)
                    {
                        char* value = kv(facts_path, fields[i]);
                        char* line = NULL;
                        if (asprintf(&line, "%s\t%s\n", fields[i], value) < 0)
                        {
                            line = strdup("");
                        }
                        append_text(current_path, line);
                        free(line);
                        free(value);
                    }
                    char current_outputs[4096];
                    format_text(current_outputs, sizeof(current_outputs), "%s/current.outputs", worker.work);
                    now = now_value();
                    char* current_args[] = {
                        worker.tool, "current", "--request", facts_path, "--facts", current_path,
                        "--reviews", reviews_path, "--now", now, "--output", current_outputs, NULL
                    };
                    if (run_argv(current_args, NULL, NULL, false) != 0)
                    {
                        failf("invalid current request");
                    }
                    free(now);
                    char* still = out_value(current_outputs, "admitted");
                    if (strcmp(still, "true") != 0)
                    {
                        failf("PR changed during admission");
                    }
                    free(still);
                    char request_dir[4096];
                    format_text(request_dir, sizeof(request_dir), "%s/request", worker.work);
                    if (mkdir(request_dir, 0755) != 0)
                    {
                        failf("cannot create request directory");
                    }
                    char request_file[4096];
                    char selection_file[4096];
                    char files_file_path[4096];
                    char origin_file[4096];
                    format_text(request_file, sizeof(request_file), "%s/request.tsv", request_dir);
                    format_text(selection_file, sizeof(selection_file), "%s/selection.txt", request_dir);
                    format_text(files_file_path, sizeof(files_file_path), "%s/files.txt", request_dir);
                    format_text(origin_file, sizeof(origin_file), "%s/origin.tsv", request_dir);
                    if (!copy_file(facts_path, request_file) || !copy_file(selection_path, selection_file) || !copy_file(files_path, files_file_path))
                    {
                        failf("cannot copy request files");
                    }
                    char* head_tree = kv(facts_path, "head_tree");
                    char* base_tree = kv(facts_path, "base_tree");
                    char* accepted_path = NULL;
                    if (asprintf(&accepted_path, "%s/accepted.md", worker.work) < 0)
                    {
                        accepted_path = strdup("");
                    }
                    FILE* accepted_file = fopen(accepted_path, "wb");
                    if (accepted_file == NULL)
                    {
                        failf("cannot write accepted report");
                    }
                    fprintf(accepted_file, "### Requested PR benchmarks\n\nAccepted %s for head %s (tree %s), against base %s (tree %s).\n\n",
                        mode, head, head_tree, base, base_tree);
                    char* when = utc_stamp(observed_at);
                    fprintf(accepted_file, "The measured candidate is the PR head, not a prospective merge. The request was resolved at %s UTC; later pushes do not replace these revisions.\n\n", when);
                    free(when);
                    const char* run_id = getenv("GITHUB_RUN_ID");
                    fprintf(accepted_file, "[Request run](https://github.com/buster14a/buster/actions/runs/%s). Waiting for independent native admission; no performance verdict yet.\n", run_id != NULL ? run_id : "");
                    char* foot = footer(facts_path);
                    fputs(foot, accepted_file);
                    free(foot);
                    char* row = history_row(facts_path, "pending");
                    fprintf(accepted_file, "\n<!-- buster-bench-v1\t%s -->\n", row);
                    free(row);
                    if (fclose(accepted_file) != 0)
                    {
                        failf("cannot write accepted report");
                    }
                    char receipt_path[4096];
                    format_text(receipt_path, sizeof(receipt_path), "%s/receipt.json", worker.work);
                    post_body(pr, accepted_path, receipt_path);
                    char* id_args[] = { "jq", "-er", ".id", receipt_path, NULL };
                    int id_status = 1;
                    char* receipt = argv_value(&id_status, id_args);
                    if (id_status != 0 || !valid_number(receipt))
                    {
                        failf("no result comment identity");
                    }
                    char* request_hash = hash_file(request_file);
                    char* files_hash = hash_file(files_file_path);
                    FILE* origin = fopen(origin_file, "wb");
                    if (origin == NULL)
                    {
                        failf("cannot write origin");
                    }
                    fprintf(origin, "version\t1\ndispatcher_run\t%s\ndispatcher_attempt\t1\nreceipt\t%s\nresolved_at\t%s\n",
                        run_id != NULL ? run_id : "", receipt, observed_at);
                    fprintf(origin, "request_sha256\t%s\nfiles_sha256\t%s\n", request_hash, files_hash);
                    fclose(origin);
                    free(request_hash);
                    free(files_hash);
                    free(receipt);
                    output_kv("accepted", "true");
                    output_kv("key", key);
                    output_kv("pr", pr);
                    summary_file(accepted_path);
                    free(accepted_path);
                    free(head_tree);
                    free(base_tree);
                    free(head);
                    free(base);
                }
                free(key);
            }
            if (proceed)
            {
                free(observed_at);
                free(pinned_revision);
                free(mode);
                free(selector);
                free(epoch);
            }
        }
    }
    free(decision);
    free(pr);
    free(comment);
}

static char* api_jq_value(const char* endpoint, const char* filter, int* status)
{
    char* out = NULL;
    size_t length = 0;
    int code = api_call(NULL, endpoint, NULL, &out, &length);
    char* result = strdup("");
    if (code == 0 && out != NULL)
    {
        char temp[4096];
        format_text(temp, sizeof(temp), "%s/api-value.json", worker.work);
        if (write_file_bytes(temp, out, length))
        {
            char* arguments[] = { "jq", "-er", (char*)filter, temp, NULL };
            free(result);
            result = argv_value(&code, arguments);
        }
        else
        {
            code = 1;
        }
    }
    free(out);
    if (status != NULL)
    {
        *status = code;
    }
    return result;
}

static void request_archive(const char* run, const char* attempt, const char* destination)
{
    char zip_path[4096];
    format_text(zip_path, sizeof(zip_path), "%s/request.zip", worker.work);
    bool have_tar = shell_status("command -v bsdtar > /dev/null 2>&1") == 0;
    bool have_unzip = false;
    if (!have_tar)
    {
        have_unzip = shell_status("command -v unzip > /dev/null 2>&1") == 0;
        if (!have_unzip)
        {
            failf("bsdtar or unzip is required for the request archive");
        }
    }
    char destination_buffer[4096];
    format_text(destination_buffer, sizeof(destination_buffer), "%s", destination);
    if (shell_run("mkdir -p %s", shell_quote(destination_buffer)) != 0)
    {
        failf("cannot create request directory");
    }
    char endpoint[1024];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/artifacts?name=bench-request-%s-%s&per_page=100", run, run, attempt);
    char* listing = NULL;
    size_t listing_len = 0;
    if (api_call(NULL, endpoint, NULL, &listing, &listing_len) != 0 || listing == NULL)
    {
        free(listing);
        failf("artifact listing unavailable");
    }
    char listing_path[4096];
    format_text(listing_path, sizeof(listing_path), "%s/listing.json", worker.work);
    if (!write_file_bytes(listing_path, listing, listing_len))
    {
        free(listing);
        failf("cannot write artifact listing");
    }
    free(listing);
    char name[512];
    format_text(name, sizeof(name), "bench-request-%s-%s", run, attempt);
    const char* id_filter =
        "[.artifacts[] | select(.name == $name and .expired == false and .workflow_run.id == $run)] |\n"
        "if length == 1 and .[0].size_in_bytes <= 524288 then .[0].id else error(\"missing or ambiguous request\") end\n";
    char* id_args[] = { "jq", "-er", "--arg", "name", name, "--argjson", "run", (char*)run, (char*)id_filter, listing_path, NULL };
    int id_status = 1;
    char* id = argv_value(&id_status, id_args);
    if (id_status != 0 || !valid_number(id))
    {
        free(id);
        failf("invalid artifact ID");
    }
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/artifacts/%s/zip", id);
    free(id);
    if (api_to_file(NULL, endpoint, NULL, zip_path) != 0)
    {
        failf("cannot download request archive");
    }
    if (file_size(zip_path) > 524288)
    {
        failf("oversized archive");
    }
    char expected_path[4096];
    char members_path[4096];
    format_text(expected_path, sizeof(expected_path), "%s/expected-members", worker.work);
    format_text(members_path, sizeof(members_path), "%s/members", worker.work);
    write_text_file(expected_path, "files.txt\norigin.tsv\nrequest.tsv\nselection.txt\n");
    char* quoted_zip = shell_quote(zip_path);
    int status = 1;
    char* sorted = shell_value(&status,
        have_tar ? "set -o pipefail; bsdtar -tf %s | LC_ALL=C sort" : "set -o pipefail; unzip -Z1 %s | LC_ALL=C sort",
        quoted_zip);
    if (status != 0)
    {
        free(sorted);
        free(quoted_zip);
        failf("cannot list request archive");
    }
    size_t sorted_len = strlen(sorted);
    char* members_data = malloc(sorted_len + 2);
    if (members_data == NULL)
    {
        free(sorted);
        free(quoted_zip);
        failf("cannot list request archive");
    }
    memcpy(members_data, sorted, sorted_len);
    if (sorted_len == 0 || sorted[sorted_len - 1] != '\n')
    {
        members_data[sorted_len++] = '\n';
    }
    members_data[sorted_len] = 0;
    if (!write_file_bytes(members_path, members_data, sorted_len))
    {
        free(members_data);
        free(sorted);
        free(quoted_zip);
        failf("cannot list request archive");
    }
    free(members_data);
    free(sorted);
    if (!same_file(members_path, expected_path))
    {
        failf("unexpected archive members");
    }
    const char* members[] = { "files.txt", "origin.tsv", "request.tsv", "selection.txt" };
    for (size_t i = 0; i < 4; i += 1)
    {
        long limit = strcmp(members[i], "files.txt") == 0 ? 262144 : 16384;
        char* member_quoted = shell_quote(members[i]);
        char command[8192];
        format_text(command, sizeof(command),
            have_tar ? "set -o pipefail; bsdtar -xOf %s %s | head -c %ld" : "set -o pipefail; unzip -p %s %s | head -c %ld",
            quoted_zip, member_quoted, limit + 1);
        char* data = NULL;
        size_t data_len = 0;
        int extract_status = run_shell(command, &data, &data_len, false);
        free(member_quoted);
        if (extract_status != 0 || data == NULL)
        {
            free(data);
            failf("cannot extract request member");
        }
        char destination_file[4096];
        format_text(destination_file, sizeof(destination_file), "%s/%s", destination, members[i]);
        bool written = write_file_bytes(destination_file, data, data_len);
        free(data);
        if (!written || file_size(destination_file) > limit)
        {
            failf("oversized request member");
        }
    }
    free(quoted_zip);
}

static void source_request(const char* run, const char* attempt, const char* destination, const char* live)
{
    if (!valid_number(run) || strcmp(attempt, "1") != 0)
    {
        failf("only an original request attempt is valid");
    }
    char source_run_path[4096];
    char endpoint[1024];
    format_text(source_run_path, sizeof(source_run_path), "%s/source-run.json", worker.work);
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/attempts/%s", run, attempt);
    if (api_to_file(NULL, endpoint, NULL, source_run_path) != 0)
    {
        failf("source run unavailable");
    }
    int workflow_status = 1;
    char* workflow_id = api_jq_value("repos/buster14a/buster/actions/workflows/bench-request.yml", ".id", &workflow_status);
    if (workflow_status != 0 || !valid_number(workflow_id))
    {
        free(workflow_id);
        failf("missing dispatcher workflow");
    }
    const char* provenance =
        ".id == $run and .run_attempt == 1 and .workflow_id == $workflow and\n"
        ".path == \".github/workflows/bench-request.yml\" and .event == \"issue_comment\" and\n"
        ".head_repository.id == 1421805693 and .repository.id == 1421805693 and\n"
        ".head_branch == \"main\" and .status == \"completed\" and .conclusion == \"success\"\n";
    char* provenance_args[] = {
        "jq", "-e", "--argjson", "run", (char*)run, "--argjson", "workflow", workflow_id,
        (char*)provenance, source_run_path, NULL
    };
    if (run_argv(provenance_args, NULL, NULL, false) != 0)
    {
        free(workflow_id);
        failf("untrusted dispatcher provenance");
    }
    free(workflow_id);
    char* controller_args[] = { "jq", "-er", ".head_sha", source_run_path, NULL };
    int controller_status = 1;
    char* source_controller = argv_value(&controller_status, controller_args);
    if (controller_status != 0 || !valid_sha(source_controller))
    {
        free(source_controller);
        failf("invalid dispatcher revision");
    }
    fetch_commit(source_controller);
    char* root_quoted = shell_quote(worker.root);
    char* remote_quoted = shell_quote(worker.remote);
    char* controller_quoted = shell_quote(source_controller);
    int fetch_status = shell_run("GIT_TERMINAL_PROMPT=0 timeout --kill-after=5s 60s git -C %s -c credential.helper= -c http.extraHeader= fetch --no-tags --no-recurse-submodules %s main", root_quoted, remote_quoted);
    if (fetch_status != 0)
    {
        failf("controller fetch failed");
    }
    char* ancestor_args[] = { "git", "-C", worker.root, "merge-base", "--is-ancestor", source_controller, "FETCH_HEAD", NULL };
    if (run_argv(ancestor_args, NULL, NULL, false) != 0)
    {
        failf("controller is not on main");
    }
    request_archive(run, attempt, destination);
    char origin_path[4096];
    format_text(origin_path, sizeof(origin_path), "%s/origin.tsv", destination);
    char* origin_quoted = shell_quote(origin_path);
    int fields_status = 1;
    char* actual_fields = shell_value(&fields_status, "set -o pipefail; cut -f1 %s | LC_ALL=C sort", origin_quoted);
    const char* expected_fields = "dispatcher_attempt\ndispatcher_run\nfiles_sha256\nreceipt\nrequest_sha256\nresolved_at\nversion";
    if (fields_status != 0 || strcmp(actual_fields, expected_fields) != 0)
    {
        free(actual_fields);
        free(origin_quoted);
        failf("invalid origin schema");
    }
    free(actual_fields);
    if (shell_status("awk -F '\\t' 'NF != 2 {exit 1}' %s", origin_quoted) != 0)
    {
        free(origin_quoted);
        failf("invalid origin record");
    }
    free(origin_quoted);
    char* version = kv(origin_path, "version");
    char* dispatcher_run = kv(origin_path, "dispatcher_run");
    char* dispatcher_attempt = kv(origin_path, "dispatcher_attempt");
    bool origin_ok = strcmp(version, "1") == 0 && strcmp(dispatcher_run, run) == 0 && strcmp(dispatcher_attempt, attempt) == 0;
    free(version);
    free(dispatcher_run);
    free(dispatcher_attempt);
    if (!origin_ok)
    {
        failf("origin does not match dispatcher");
    }
    char* origin_receipt = kv(origin_path, "receipt");
    char* origin_resolved = kv(origin_path, "resolved_at");
    if (!valid_number(origin_receipt) || !valid_number(origin_resolved))
    {
        failf("invalid receipt or resolution time");
    }
    free(origin_receipt);
    free(origin_resolved);
    const char* data_fields[] = { "request", "files" };
    const char* data_members[] = { "request.tsv", "files.txt" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char key_name[64];
        format_text(key_name, sizeof(key_name), "%s_sha256", data_fields[i]);
        char* expected = kv(origin_path, key_name);
        if (!valid_digest(expected))
        {
            free(expected);
            failf("invalid data digest");
        }
        char member_path[4096];
        format_text(member_path, sizeof(member_path), "%s/%s", destination, data_members[i]);
        char* actual = hash_file(member_path);
        bool match = strcmp(expected, actual) == 0;
        free(expected);
        free(actual);
        if (!match)
        {
            failf("request data digest mismatch");
        }
    }
    char request_path[4096];
    format_text(request_path, sizeof(request_path), "%s/request.tsv", destination);
    char schema_outputs[4096];
    format_text(schema_outputs, sizeof(schema_outputs), "%s/schema.outputs", worker.work);
    char* now = now_value();
    char* schema_args[] = {
        worker.tool, "current", "--request", request_path, "--facts", request_path,
        "--reviews", "/dev/null", "--now", now, "--output", schema_outputs, NULL
    };
    int schema_status = run_argv(schema_args, NULL, NULL, false);
    free(now);
    if (schema_status != 0)
    {
        failf("invalid request manifest");
    }
    char* pr = kv(request_path, "pr");
    char* comment = kv(request_path, "comment_id");
    char* requested_at = kv(request_path, "requested_at");
    if (!valid_number(pr) || !valid_number(comment) || !valid_number(requested_at))
    {
        failf("invalid request identity");
    }
    char* request_controller = kv(request_path, "controller");
    if (strcmp(request_controller, source_controller) != 0)
    {
        failf("controller mismatch");
    }
    free(request_controller);
    char* expected_recipe = recipe(source_controller);
    char* request_recipe = kv(request_path, "recipe");
    bool recipe_ok = strcmp(request_recipe, expected_recipe) == 0;
    free(expected_recipe);
    free(request_recipe);
    if (!recipe_ok)
    {
        failf("recipe mismatch");
    }
    char selection_path[4096];
    format_text(selection_path, sizeof(selection_path), "%s/selection.txt", destination);
    char* expected_selection = hash_file(selection_path);
    char* request_selection = kv(request_path, "selection");
    bool selection_ok = strcmp(request_selection, expected_selection) == 0;
    free(expected_selection);
    free(request_selection);
    if (!selection_ok)
    {
        failf("selection mismatch");
    }
    char* request_quoted = shell_quote(request_path);
    int key_status = 1;
    char* key = shell_value(&key_status,
        "set -o pipefail; awk -F '\\t' '$1 !~ /^(comment_id|requester_id|requester_permission|requested_at|state|draft|author_id|key)$/ {print}' %s | LC_ALL=C sort | sha256sum | cut -d' ' -f1",
        request_quoted);
    free(request_quoted);
    char* request_key = kv(request_path, "key");
    bool key_ok = key_status == 0 && strcmp(request_key, key) == 0;
    free(request_key);
    free(key);
    if (!key_ok)
    {
        failf("request identity mismatch");
    }
    char* actor = kv(request_path, "requester_id");
    const char* actor_filter =
        ".actor.id == $actor and (.created_at | fromdateiso8601) >= $epoch and\n"
        "(.created_at | fromdateiso8601) <= $epoch + 7200\n";
    char* actor_args[] = {
        "jq", "-e", "--argjson", "actor", actor, "--argjson", "epoch", requested_at,
        (char*)actor_filter, source_run_path, NULL
    };
    if (run_argv(actor_args, NULL, NULL, false) != 0)
    {
        free(actor);
        failf("command is not bound to dispatcher actor/time");
    }
    if (strcmp(live, "live") == 0)
    {
        char bound_command[4096];
        format_text(bound_command, sizeof(bound_command), "%s/bound-command.json", worker.work);
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/comments/%s", comment);
        if (api_to_file(NULL, endpoint, NULL, bound_command) != 0)
        {
            failf("request comment unavailable");
        }
        char* url = NULL;
        if (asprintf(&url, "https://api.github.com/repos/buster14a/buster/issues/%s", pr) < 0)
        {
            url = strdup("");
        }
        const char* binding =
            ".id == $id and .issue_url == $url and .user.id == $actor and\n"
            "(.created_at | fromdateiso8601) == $epoch and .created_at == .updated_at\n";
        char* binding_args[] = {
            "jq", "-e", "--arg", "url", url, "--argjson", "id", comment,
            "--argjson", "actor", actor, "--argjson", "epoch", requested_at,
            (char*)binding, bound_command, NULL
        };
        int binding_status = run_argv(binding_args, NULL, NULL, false);
        free(url);
        if (binding_status != 0)
        {
            failf("request comment binding changed");
        }
        char body_path[4096];
        char command_outputs[4096];
        format_text(body_path, sizeof(body_path), "%s/bound-body.txt", worker.work);
        format_text(command_outputs, sizeof(command_outputs), "%s/bound-command.outputs", worker.work);
        char* body_args[] = { "jq", "-jr", ".body", bound_command, NULL };
        char* body = NULL;
        size_t body_len = 0;
        if (run_argv(body_args, &body, &body_len, false) != 0 || body == NULL || !write_file_bytes(body_path, body, body_len))
        {
            free(body);
            failf("cannot read bound command");
        }
        free(body);
        char* command_args[] = { worker.tool, "command", "--body", body_path, "--output", command_outputs, NULL };
        if (run_argv(command_args, NULL, NULL, false) != 0)
        {
            failf("request command parser failed");
        }
        char* bound_decision = out_value(command_outputs, "decision");
        char* bound_mode = out_value(command_outputs, "mode");
        char* bound_selector = out_value(command_outputs, "selector");
        char* request_mode = kv(request_path, "mode");
        char* request_selector = kv(request_path, "selector");
        bool command_ok = strcmp(bound_decision, "command") == 0 && strcmp(bound_mode, request_mode) == 0 &&
                          strcmp(bound_selector, request_selector) == 0;
        free(bound_decision);
        free(bound_mode);
        free(bound_selector);
        free(request_mode);
        free(request_selector);
        if (!command_ok)
        {
            failf("request command mismatch");
        }
    }
    else if (strcmp(live, "historical") != 0)
    {
        failf("invalid source read mode");
    }
    char* receipt_id = kv(origin_path, "receipt");
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/comments/%s", receipt_id);
    char receipt_path[4096];
    format_text(receipt_path, sizeof(receipt_path), "%s/receipt.json", worker.work);
    if (api_to_file(NULL, endpoint, NULL, receipt_path) != 0)
    {
        failf("receipt comment unavailable");
    }
    free(receipt_id);
    char* url = NULL;
    if (asprintf(&url, "https://api.github.com/repos/buster14a/buster/issues/%s", pr) < 0)
    {
        url = strdup("");
    }
    char* receipt_url_args[] = { "jq", "-e", "--arg", "url", url, ".issue_url == $url", receipt_path, NULL };
    int receipt_url_status = run_argv(receipt_url_args, NULL, NULL, false);
    free(url);
    if (receipt_url_status != 0)
    {
        failf("invalid receipt comment");
    }
    char* receipt_body = receipt_row(receipt_path);
    if (receipt_body == NULL)
    {
        failf("invalid result comment");
    }
    char* expected_row = history_row(request_path, "pending");
    char* expected_receipt = NULL;
    char* actual_receipt = NULL;
    {
        char* copy = strdup(expected_row);
        char* save = NULL;
        char* token = copy != NULL ? strtok_r(copy, "\t", &save) : NULL;
        size_t capacity = strlen(expected_row) + 16;
        expected_receipt = malloc(capacity);
        size_t at = 0;
        int field = 0;
        while (token != NULL)
        {
            const char* piece = field == 5 ? "-" : token;
            size_t piece_len = strlen(piece);
            if (field > 0)
            {
                expected_receipt[at++] = '\t';
            }
            memcpy(expected_receipt + at, piece, piece_len);
            at += piece_len;
            token = strtok_r(NULL, "\t", &save);
            field += 1;
        }
        expected_receipt[at] = 0;
        free(copy);
        copy = strdup(receipt_body);
        save = NULL;
        token = copy != NULL ? strtok_r(copy, "\t", &save) : NULL;
        actual_receipt = malloc(strlen(receipt_body) + 16);
        at = 0;
        field = 0;
        while (token != NULL)
        {
            const char* piece = field == 5 ? "-" : token;
            size_t piece_len = strlen(piece);
            if (field > 0)
            {
                actual_receipt[at++] = '\t';
            }
            memcpy(actual_receipt + at, piece, piece_len);
            at += piece_len;
            token = strtok_r(NULL, "\t", &save);
            field += 1;
        }
        actual_receipt[at] = 0;
        free(copy);
    }
    bool matching = strcmp(expected_receipt, actual_receipt) == 0;
    free(expected_row);
    free(receipt_body);
    free(expected_receipt);
    free(actual_receipt);
    if (!matching)
    {
        failf("result comment identity mismatch");
    }
    free(pr);
    free(comment);
    free(requested_at);
    free(actor);
    free(source_controller);
    free(root_quoted);
    free(remote_quoted);
    free(controller_quoted);
}

static bool current_request(const char* request)
{
    char* pr = kv(request, "pr");
    char* comment = kv(request, "comment_id");
    char* requested_at = kv(request, "requested_at");
    char current_path[4096];
    format_text(current_path, sizeof(current_path), "%s/current.tsv", worker.work);
    snapshot(pr, comment, requested_at, current_path);
    free(pr);
    free(comment);
    free(requested_at);
    const char* fields[] = { "controller", "recipe", "selection", "mode", "selector", "key" };
    for (size_t i = 0; i < 6; i += 1)
    {
        char* value = kv(request, fields[i]);
        char* line = NULL;
        if (asprintf(&line, "%s\t%s\n", fields[i], value) < 0)
        {
            line = strdup("");
        }
        append_text(current_path, line);
        free(line);
        free(value);
    }
    char reviews_path[4096];
    char outputs_path[4096];
    format_text(reviews_path, sizeof(reviews_path), "%s/reviews.tsv", worker.work);
    format_text(outputs_path, sizeof(outputs_path), "%s/current.outputs", worker.work);
    char* now = now_value();
    char* arguments[] = {
        worker.tool, "current", "--request", (char*)request, "--facts", current_path,
        "--reviews", reviews_path, "--now", now, "--output", outputs_path, NULL
    };
    int status = run_argv(arguments, NULL, NULL, false);
    free(now);
    if (status != 0)
    {
        failf("invalid current request");
    }
    char* admitted = out_value(outputs_path, "admitted");
    bool result = strcmp(admitted, "true") == 0;
    free(admitted);
    return result;
}

static bool superseded(const char* request)
{
    char* pr = kv(request, "pr");
    history(pr);
    free(pr);
    char* epoch_text = kv(request, "requested_at");
    char* comment_text = kv(request, "comment_id");
    unsigned long long epoch = strtoull(epoch_text, NULL, 10);
    unsigned long long comment = strtoull(comment_text, NULL, 10);
    free(epoch_text);
    free(comment_text);
    char history_path[4096];
    format_text(history_path, sizeof(history_path), "%s/history.tsv", worker.work);
    char* content = read_file_bytes(history_path, NULL);
    bool result = false;
    if (content != NULL)
    {
        char* save = NULL;
        for (char* line = strtok_r(content, "\n", &save); line != NULL && !result; line = strtok_r(NULL, "\n", &save))
        {
            char* fields[9] = { 0 };
            char* field_save = NULL;
            char* token = strtok_r(line, "\t", &field_save);
            for (size_t i = 0; i < 9 && token != NULL; i += 1)
            {
                fields[i] = token;
                token = strtok_r(NULL, "\t", &field_save);
            }
            if (fields[5] != NULL && fields[4] != NULL && fields[2] != NULL)
            {
                unsigned long long row_epoch = strtoull(fields[4], NULL, 10);
                unsigned long long row_comment = strtoull(fields[2], NULL, 10);
                if (row_epoch > epoch || (row_epoch == epoch && row_comment > comment))
                {
                    result = true;
                }
            }
        }
    }
    free(content);
    return result;
}

static char* worker_binding(void)
{
    char receipt_path[4096];
    format_text(receipt_path, sizeof(receipt_path), "%s/receipt.json", worker.work);
    const char* filter =
        ".body | split(\"\\n\") | map(select(startswith(\"<!-- buster-bench-worker\\t\") and endswith(\" -->\"))) |\n"
        "if length == 1 then .[0] | ltrimstr(\"<!-- buster-bench-worker\\t\") | rtrimstr(\" -->\")\n"
        "elif length == 0 then \"\" else error(\"duplicate worker binding\") end\n";
    char* arguments[] = { "jq", "-er", (char*)filter, receipt_path, NULL };
    char* out = NULL;
    size_t length = 0;
    if (run_argv(arguments, &out, &length, false) != 0 || out == NULL)
    {
        free(out);
        failf("invalid worker binding");
    }
    while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
    {
        length -= 1;
    }
    out[length] = 0;
    return out;
}

static void admit(size_t argc, char** argv)
{
    if (argc != 2)
    {
        failf("admission requires dispatcher run and attempt");
    }
    char request_dir[4096];
    format_text(request_dir, sizeof(request_dir), "%s/request", worker.work);
    source_request(argv[0], argv[1], request_dir, "live");
    char request_path[4096];
    format_text(request_path, sizeof(request_path), "%s/request.tsv", request_dir);
    char* pr = kv(request_path, "pr");
    char* controller = kv(request_path, "controller");
    char* key = kv(request_path, "key");
    output_kv("pr", pr);
    output_kv("controller", controller);
    output_kv("key", key);
    if (!current_request(request_path) || superseded(request_path) || !in_window())
    {
        output_kv("admitted", "false");
        char refused_path[4096];
        format_text(refused_path, sizeof(refused_path), "%s/refused.md", worker.work);
        write_text_file(refused_path, "Request refused before native execution: stale, untrusted, superseded, expired, or inside the nightly reservation.\n");
        summary_file(refused_path);
        free(pr);
        free(controller);
        free(key);
    }
    else
    {
        char* head_args[] = { "git", "-C", worker.root, "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* current_head = argv_value(&head_status, head_args);
        if (head_status != 0 || strcmp(current_head, controller) != 0)
        {
            failf("admission must use pinned control checkout");
        }
        free(current_head);
        recipe_reader(controller);
        char bench_run[4096];
        char selection_path[4096];
        char workflow_path[4096];
        char plan_dir[4096];
        char matrix_path[4096];
        format_text(bench_run, sizeof(bench_run), "%s/bench-run", worker.work);
        format_text(selection_path, sizeof(selection_path), "%s/request/selection.txt", worker.work);
        format_text(workflow_path, sizeof(workflow_path), "%s/.github/workflows/9700x.yml", worker.root);
        format_text(plan_dir, sizeof(plan_dir), "%s/plan", worker.work);
        format_text(matrix_path, sizeof(matrix_path), "%s/matrix.json", worker.work);
        char* mode = kv(request_path, "mode");
        char* plan_args[] = {
            bench_run, "plan", "--mode", mode, "--selection", selection_path,
            "--workflow", workflow_path, "--directory", plan_dir, NULL
        };
        char* matrix = NULL;
        size_t matrix_len = 0;
        if (run_argv(plan_args, &matrix, &matrix_len, false) != 0 || matrix == NULL)
        {
            free(matrix);
            failf("benchmark planning failed");
        }
        free(mode);
        if (!write_file_bytes(matrix_path, matrix, matrix_len))
        {
            free(matrix);
            failf("cannot write benchmark matrix");
        }
        free(matrix);
        char* matrix_value = read_file_bytes(matrix_path, NULL);
        if (matrix_value != NULL)
        {
            size_t length = strlen(matrix_value);
            while (length > 0 && (matrix_value[length - 1] == '\n' || matrix_value[length - 1] == '\r'))
            {
                matrix_value[--length] = 0;
            }
            output_kv("matrix", matrix_value);
            free(matrix_value);
        }
        char* length_args[] = { "jq", "-er", ".include | length", matrix_path, NULL };
        int length_status = 1;
        char* length = argv_value(&length_status, length_args);
        if (length_status != 0)
        {
            free(length);
            failf("invalid benchmark matrix");
        }
        if (strcmp(length, "0") == 0)
        {
            output_kv("admitted", "false");
            char unmeasured_path[4096];
            format_text(unmeasured_path, sizeof(unmeasured_path), "%s/unmeasured.md", worker.work);
            write_text_file(unmeasured_path, "No benchmark recipes are selected by these changed paths; no native job is admitted. Performance is unmeasured.\n");
            summary_file(unmeasured_path);
        }
        else
        {
            output_kv("admitted", "true");
            char* head = kv(request_path, "head");
            char* base = kv(request_path, "base");
            bool bundle = false;
            const char* bundle_setting = getenv("BUSTER_ZEN5_BUNDLES");
            if (bundle_setting != NULL && strcmp(bundle_setting, "on") == 0)
            {
                fetch_commit(head);
                fetch_commit(base);
                char head_object[512];
                char base_object[512];
                format_text(head_object, sizeof(head_object), "%s:build.sh", head);
                format_text(base_object, sizeof(base_object), "%s:build.sh", base);
                char* head_show[] = { "git", "-C", worker.root, "show", head_object, NULL };
                char* base_show[] = { "git", "-C", worker.root, "show", base_object, NULL };
                char* head_out = NULL;
                size_t head_len = 0;
                char* base_out = NULL;
                size_t base_len = 0;
                bool head_has = run_argv(head_show, &head_out, &head_len, false) == 0 && head_out != NULL && strstr(head_out, "BUSTER_SYSROOT") != NULL;
                bool base_has = run_argv(base_show, &base_out, &base_len, false) == 0 && base_out != NULL && strstr(base_out, "BUSTER_SYSROOT") != NULL;
                bundle = head_has && base_has;
                free(head_out);
                free(base_out);
            }
            output_kv("head", head);
            output_kv("base", base);
            output_kv("bundle", bundle ? "true" : "false");
            free(head);
            free(base);
        }
        free(length);
        free(pr);
        free(controller);
        free(key);
    }
}

static int self_source_report(const char* work, const char* source)
{
    char self[4096];
    ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    int status = 1;
    if (length > 0 && (size_t)length < sizeof(self))
    {
        self[length] = 0;
        char* arguments[] = { self, "source-report", (char*)work, (char*)source, "1", NULL };
        status = run_argv(arguments, NULL, NULL, false);
    }
    return status;
}

static void claim(size_t argc, char** argv)
{
    if (argc != 2)
    {
        failf("claim requires an original worker attempt");
    }
    const char* attempt = getenv("GITHUB_RUN_ATTEMPT");
    if (attempt == NULL || strcmp(attempt, "1") != 0)
    {
        failf("claim requires an original worker attempt");
    }
    const char* run_id = getenv("GITHUB_RUN_ID");
    if (run_id == NULL || !valid_number(run_id))
    {
        failf("invalid worker run");
    }
    char request_dir[4096];
    format_text(request_dir, sizeof(request_dir), "%s/request", worker.work);
    source_request(argv[0], argv[1], request_dir, "live");
    char request_path[4096];
    format_text(request_path, sizeof(request_path), "%s/request.tsv", request_dir);
    char* bound = worker_binding();
    bool proceed = true;
    if (bound[0] != 0 && strcmp(bound, run_id) != 0)
    {
        output_kv("admitted", "false");
        proceed = false;
    }
    if (proceed && (!current_request(request_path) || superseded(request_path) || !in_window()))
    {
        output_kv("admitted", "false");
        proceed = false;
    }
    if (proceed)
    {
        int workflow_status = 1;
        char* worker_workflow = api_jq_value("repos/buster14a/buster/actions/workflows/bench-run.yml", ".id", &workflow_status);
        if (workflow_status != 0 || !valid_number(worker_workflow))
        {
            failf("missing worker identity");
        }
        char comments_path[4096];
        format_text(comments_path, sizeof(comments_path), "%s/comments.json", worker.work);
        char* jq_args[] = { "jq", "-c", ".[]", comments_path, NULL };
        char* comments = NULL;
        size_t comments_len = 0;
        if (run_argv(jq_args, &comments, &comments_len, false) != 0 || comments == NULL)
        {
            free(comments);
            failf("invalid comments");
        }
        char* pr = kv(request_path, "pr");
        char* comment = kv(request_path, "comment_id");
        char* copy = strdup(comments);
        char* save = NULL;
        for (char* line = copy != NULL ? strtok_r(copy, "\n", &save) : NULL; line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            if (line[0] == 0)
            {
                continue;
            }
            char older_receipt[4096];
            format_text(older_receipt, sizeof(older_receipt), "%s/older-receipt.json", worker.work);
            char* line_text = NULL;
            if (asprintf(&line_text, "%s\n", line) < 0)
            {
                line_text = strdup("");
            }
            write_text_file(older_receipt, line_text);
            free(line_text);
            char* row = receipt_row(older_receipt);
            bool continue_case = row == NULL;
            char* old_key = NULL;
            char* old_pr = NULL;
            char* old_comment = NULL;
            char* old_mode = NULL;
            char* old_epoch = NULL;
            char* old_state = NULL;
            char* old_head = NULL;
            char* old_base = NULL;
            char* old_selection = NULL;
            if (!continue_case)
            {
                char* fields[9] = { 0 };
                char* field_copy = strdup(row);
                char* field_save = NULL;
                char* token = field_copy != NULL ? strtok_r(field_copy, "\t", &field_save) : NULL;
                for (size_t i = 0; i < 9 && token != NULL; i += 1)
                {
                    fields[i] = token;
                    token = strtok_r(NULL, "\t", &field_save);
                }
                if (fields[8] == NULL)
                {
                    continue_case = true;
                }
                else
                {
                    old_key = strdup(fields[0]);
                    old_pr = strdup(fields[1]);
                    old_comment = strdup(fields[2]);
                    old_mode = strdup(fields[3]);
                    old_epoch = strdup(fields[4]);
                    old_state = strdup(fields[5]);
                    old_head = strdup(fields[6]);
                    old_base = strdup(fields[7]);
                    old_selection = strdup(fields[8]);
                }
                free(field_copy);
            }
            if (!continue_case && !(strcmp(old_pr, pr) == 0 && strcmp(old_comment, comment) != 0))
            {
                continue_case = true;
            }
            if (!continue_case && !(strcmp(old_state, "pending") == 0 || strcmp(old_state, "running") == 0))
            {
                continue_case = true;
            }
            char* old_worker = NULL;
            if (!continue_case)
            {
                const char* worker_filter =
                    ".body | split(\"\\n\")[] | select(startswith(\"<!-- buster-bench-worker\\t\") and endswith(\" -->\")) |\n"
                    "ltrimstr(\"<!-- buster-bench-worker\\t\") | rtrimstr(\" -->\")\n";
                char* worker_args[] = { "jq", "-r", (char*)worker_filter, older_receipt, NULL };
                int worker_status = 1;
                old_worker = argv_value(&worker_status, worker_args);
                if (worker_status != 0 || !valid_number(old_worker) || strcmp(old_worker, run_id) == 0)
                {
                    continue_case = true;
                }
            }
            char older_worker[4096];
            if (!continue_case)
            {
                char endpoint[1024];
                format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s", old_worker);
                format_text(older_worker, sizeof(older_worker), "%s/older-worker.json", worker.work);
                if (api_to_file(NULL, endpoint, NULL, older_worker) != 0)
                {
                    failf("older worker unavailable");
                }
                const char* older_filter =
                    ".id == $id and .workflow_id == $workflow and .run_attempt == 1 and\n"
                    ".path == \".github/workflows/bench-run.yml\" and .event == \"workflow_run\" and .head_branch == \"main\" and\n"
                    ".repository.id == 1421805693 and .head_repository.id == 1421805693 and .status != \"completed\" and\n"
                    "(.display_title | test(\"^Bench request [1-9][0-9]{0,15}$\"))\n";
                char* older_args[] = {
                    "jq", "-e", "--argjson", "id", old_worker, "--argjson", "workflow", worker_workflow,
                    (char*)older_filter, older_worker, NULL
                };
                if (run_argv(older_args, NULL, NULL, false) != 0)
                {
                    continue_case = true;
                }
            }
            char* old_source = NULL;
            if (!continue_case)
            {
                char* source_args[] = { "jq", "-er", ".display_title | ltrimstr(\"Bench request \")", older_worker, NULL };
                int source_status = 1;
                old_source = argv_value(&source_status, source_args);
                if (source_status != 0)
                {
                    continue_case = true;
                }
            }
            if (!continue_case)
            {
                char old_work[4096];
                format_text(old_work, sizeof(old_work), "%s/older-%s", worker.work, old_worker);
                if (self_source_report(old_work, old_source) != 0)
                {
                    continue_case = true;
                }
                else
                {
                    char old_request[4096];
                    char old_origin[4096];
                    format_text(old_request, sizeof(old_request), "%s/request/request.tsv", old_work);
                    format_text(old_origin, sizeof(old_origin), "%s/request/origin.tsv", old_work);
                    char* old_request_pr = kv(old_request, "pr");
                    char* old_request_comment = kv(old_request, "comment_id");
                    char* old_request_key = kv(old_request, "key");
                    char* old_origin_receipt = kv(old_origin, "receipt");
                    char* receipt_args[] = { "jq", "-er", ".id", older_receipt, NULL };
                    int receipt_status = 1;
                    char* receipt_id = argv_value(&receipt_status, receipt_args);
                    bool match = strcmp(old_request_pr, old_pr) == 0 && strcmp(old_request_comment, old_comment) == 0 &&
                                 strcmp(old_request_key, old_key) == 0 && receipt_status == 0 &&
                                 strcmp(old_origin_receipt, receipt_id) == 0;
                    free(old_request_pr);
                    free(old_request_comment);
                    free(old_request_key);
                    free(old_origin_receipt);
                    free(receipt_id);
                    if (match)
                    {
                        char endpoint[1024];
                        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/cancel", old_worker);
                        (void)api_call("POST", endpoint, NULL, NULL, NULL);
                    }
                }
            }
            free(old_source);
            free(old_worker);
            free(old_key);
            free(old_pr);
            free(old_comment);
            free(old_mode);
            free(old_epoch);
            free(old_state);
            free(old_head);
            free(old_base);
            free(old_selection);
            free(row);
        }
        free(copy);
        free(comments);
        free(pr);
        free(comment);
        free(worker_workflow);
        char receipt_path[4096];
        format_text(receipt_path, sizeof(receipt_path), "%s/receipt.json", worker.work);
        char* body_args[] = { "jq", "-r", ".body", receipt_path, NULL };
        char* body = NULL;
        size_t body_len = 0;
        if (run_argv(body_args, &body, &body_len, false) != 0 || body == NULL)
        {
            free(body);
            failf("cannot read receipt body");
        }
        char claimed_path[4096];
        format_text(claimed_path, sizeof(claimed_path), "%s/claimed.md", worker.work);
        FILE* claimed = fopen(claimed_path, "wb");
        if (claimed == NULL)
        {
            free(body);
            failf("cannot write claimed report");
        }
        size_t offset = 0;
        while (offset < body_len)
        {
            char* newline = memchr(body + offset, '\n', body_len - offset);
            size_t chunk = newline != NULL ? (size_t)(newline - (body + offset)) + 1 : body_len - offset;
            bool skip = strncmp(body + offset, "<!-- buster-bench-v1", 20) == 0 || strncmp(body + offset, "<!-- buster-bench-worker", 24) == 0;
            if (!skip)
            {
                fwrite(body + offset, 1, chunk, claimed);
            }
            offset += chunk;
        }
        free(body);
        fputc('\n', claimed);
        fprintf(claimed, "[Measurement run](https://github.com/buster14a/buster/actions/runs/%s). Native blocks remain subject to a fresh trust and window check.\n", run_id);
        char* row = history_row(request_path, "running");
        fprintf(claimed, "\n<!-- buster-bench-v1\t%s -->\n", row);
        free(row);
        fprintf(claimed, "<!-- buster-bench-worker\t%s -->\n", run_id);
        if (fclose(claimed) != 0)
        {
            failf("cannot write claimed report");
        }
        char origin_path[4096];
        format_text(origin_path, sizeof(origin_path), "%s/request/origin.tsv", worker.work);
        char* receipt = kv(origin_path, "receipt");
        update_body(receipt, claimed_path);
        free(receipt);
        output_kv("admitted", "true");
    }
    free(bound);
}

static void preflight(size_t argc, char** argv)
{
    if (argc != 2)
    {
        failf("preflight requires an original worker attempt");
    }
    const char* attempt = getenv("GITHUB_RUN_ATTEMPT");
    if (attempt == NULL || strcmp(attempt, "1") != 0)
    {
        failf("preflight requires an original worker attempt");
    }
    const char* run_id = getenv("GITHUB_RUN_ID");
    if (run_id == NULL || run_id[0] == 0)
    {
        failf("missing worker run");
    }
    char request_dir[4096];
    format_text(request_dir, sizeof(request_dir), "%s/request", worker.work);
    source_request(argv[0], argv[1], request_dir, "live");
    char request_path[4096];
    format_text(request_path, sizeof(request_path), "%s/request.tsv", request_dir);
    char* bound = worker_binding();
    if (strcmp(bound, run_id) != 0)
    {
        free(bound);
        failf("this worker does not own the request");
    }
    free(bound);
    if (!current_request(request_path))
    {
        failf("request no longer trusted or current");
    }
    if (superseded(request_path))
    {
        failf("request superseded");
    }
    if (!in_window())
    {
        failf("nightly reservation is closed to optional measurements");
    }
}

static bool result_record(const char* id, const char* destination)
{
    bool result = valid_number(id);
    if (result)
    {
        char zip_path[4096];
        format_text(zip_path, sizeof(zip_path), "%s/result.zip", worker.work);
        char endpoint[1024];
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/artifacts/%s/zip", id);
        char* out = NULL;
        size_t out_len = 0;
        int status = api_call(NULL, endpoint, NULL, &out, &out_len);
        if (out != NULL)
        {
            write_file_bytes(zip_path, out, out_len);
            free(out);
        }
        result = status == 0;
        if (result && file_size(zip_path) > 33554432)
        {
            result = false;
        }
        if (result)
        {
            char* list_args[] = { "unzip", "-Z1", zip_path, NULL };
            char* listing = NULL;
            size_t listing_len = 0;
            if (run_argv(list_args, &listing, &listing_len, false) != 0 || listing == NULL)
            {
                result = false;
            }
            long count = 0;
            size_t offset = 0;
            if (result)
            {
                while (offset < listing_len)
                {
                    char* newline = memchr(listing + offset, '\n', listing_len - offset);
                    size_t length = newline != NULL ? (size_t)(newline - (listing + offset)) : listing_len - offset;
                    if (length == strlen("record.json") && memcmp(listing + offset, "record.json", length) == 0)
                    {
                        count += 1;
                    }
                    offset += length + (newline != NULL ? 1 : 0);
                    if (newline == NULL)
                    {
                        break;
                    }
                }
                if (count != 1)
                {
                    result = false;
                }
            }
            free(listing);
            if (result)
            {
                char* zip_quoted = shell_quote(zip_path);
                char command[8192];
                format_text(command, sizeof(command), "set -o pipefail; unzip -p %s record.json | head -c 1048577", zip_quoted);
                free(zip_quoted);
                char* data = NULL;
                size_t data_len = 0;
                int extract_status = run_shell(command, &data, &data_len, false);
                if (extract_status != 0 || data == NULL || !write_file_bytes(destination, data, data_len))
                {
                    result = false;
                }
                free(data);
            }
        }
        if (result && file_size(destination) > 1048576)
        {
            result = false;
        }
    }
    return result;
}

static bool valid_result(const char* file, const char* request, const char* group)
{
    const char* filter =
        "def hex($n): type == \"string\" and test(\"^[0-9a-f]{\" + ($n|tostring) + \"}$\");\n"
        "def number_value: type == \"number\" and isfinite and . >= 0 and . < 1e15;\n"
        "def sample: type == \"object\" and (.samples | type == \"number\") and\n"
        "    .samples >= 1 and .samples <= 64 and .samples == (.samples | floor) and\n"
        "    (.median | number_value) and (.min | number_value) and (.max | number_value) and\n"
        "    .min > 0 and .min <= .median and .median <= .max;\n"
        ".version == 1 and .key == $key and .pr == $pr and .group == $group and\n"
        ".head == $head and .head_tree == $head_tree and .base == $base and .base_tree == $base_tree and\n"
        ".controller == $controller and (.control_tree | hex(40)) and .recipe == $recipe and\n"
        ".selection == $selection and .mode == $mode and\n"
        "((has(\"bundle_runtime_sha256\") | not) or (.bundle_runtime_sha256 | . == \"\" or hex(64))) and\n"
        "((has(\"wavefront_flags\") | not) or (.wavefront_flags | type == \"object\" and keys == [\"base\",\"head\"] and\n"
        "  all(.[]; . == \"tree\" or . == \"fixed copy\"))) and\n"
        "(.status == \"complete\" or .status == \"invalid_incomplete\") and\n"
        "(.exit_status | type == \"number\") and .exit_status >= 0 and .exit_status <= 255 and .exit_status == (.exit_status | floor) and\n"
        "(.metrics | type == \"array\") and (.metrics | length) <= 64 and\n"
        "all(.metrics[];\n"
        "    (.group | type == \"string\" and test(\"^[a-z0-9_-]{1,64}$\")) and\n"
        "    (.status == \"invalid_incomplete\" or\n"
        "      (.status == \"complete\" and\n"
        "       .timing_path == (.group + \"/timing.txt\") and (.timing_sha256 | hex(64)) and\n"
        "       (.timing_bytes | type == \"number\") and .timing_bytes > 0 and .timing_bytes <= 1048576 and\n"
        "       .timing_bytes == (.timing_bytes | floor) and\n"
        "       ((.metric == \"complete recipe wall time\" and .unit == \"ms\" and\n"
        "         .direction == \"lower is better\" and .verdict == \"descriptive_only\" and\n"
        "         (.values.head | sample) and .values.head.samples == (if $mode == \"full\" then 1 else 3 end) and\n"
        "         (if $mode == \"compare\" then\n"
        "           (.values.main | sample) and (.values[\"main-again\"] | sample) and\n"
        "           .values.main.samples == .values.head.samples and .values[\"main-again\"].samples == .values.head.samples and\n"
        "           (.delta_percent | type == \"number\" and isfinite and . > -100 and . < 1e12) and\n"
        "           (.control_delta_percent | type == \"number\" and isfinite and . > -100 and . < 1e12)\n"
        "          else true end)) or\n"
        "        (.metric == \"wavefront paired compile time\" and .unit == \"ms\" and\n"
        "         .direction == \"lower is better\" and .verdict == \"descriptive_only\" and\n"
        "         ((.values.head.samples) as $samples |\n"
        "          (.values.main | sample) and (.values.head | sample) and\n"
        "          .values.main.samples == $samples and\n"
        "          (.cases | type == \"array\" and length >= 1 and length <= 16) and\n"
        "          all(.cases[];\n"
        "              (.name | type == \"string\" and test(\"^[a-z0-9_-]{1,64}$\")) and\n"
        "              (.values.main | sample) and (.values.head | sample) and\n"
        "              .values.main.samples == $samples and .values.head.samples == $samples and\n"
        "              (if $mode == \"compare\" then\n"
        "                 (.values[\"main-again\"] | sample) and .values[\"main-again\"].samples == $samples\n"
        "                else true end)) and\n"
        "          (if $mode == \"compare\" then\n"
        "             (.values[\"main-again\"] | sample) and\n"
        "             .values.main.samples == .values.head.samples and .values[\"main-again\"].samples == .values.head.samples and\n"
        "             (.delta_percent | type == \"number\" and isfinite and . > -100 and . < 1e12) and\n"
        "             (.control_delta_percent | type == \"number\" and isfinite and . > -100 and . < 1e12)\n"
        "            else true end))))))) and\n"
        "(if .status == \"complete\" then .exit_status == 0 and (.metrics | length) > 0 and\n"
        "     all(.metrics[]; .status == \"complete\") else true end)\n";
    char* key = kv(request, "key");
    char* pr = kv(request, "pr");
    char* head = kv(request, "head");
    char* head_tree = kv(request, "head_tree");
    char* base = kv(request, "base");
    char* base_tree = kv(request, "base_tree");
    char* controller = kv(request, "controller");
    char* recipe_value = kv(request, "recipe");
    char* selection = kv(request, "selection");
    char* mode = kv(request, "mode");
    char* arguments[] = {
        "jq", "-e", "--arg", "key", key, "--arg", "group", (char*)group,
        "--argjson", "pr", pr, "--arg", "head", head, "--arg", "head_tree", head_tree,
        "--arg", "base", base, "--arg", "base_tree", base_tree, "--arg", "controller", controller,
        "--arg", "recipe", recipe_value, "--arg", "selection", selection, "--arg", "mode", mode,
        (char*)filter, (char*)file, NULL
    };
    bool result = run_argv(arguments, NULL, NULL, false) == 0;
    free(key);
    free(pr);
    free(head);
    free(head_tree);
    free(base);
    free(base_tree);
    free(controller);
    free(recipe_value);
    free(selection);
    free(mode);
    return result;
}

static bool replay_result(const char* record, const char* mode)
{
    char zip_path[4096];
    format_text(zip_path, sizeof(zip_path), "%s/result.zip", worker.work);
    const char* rounds = strcmp(mode, "full") == 0 ? "1" : "3";
    char* group_args[] = { "jq", "-r", ".metrics[] | select(.status == \"complete\") | .group", (char*)record, NULL };
    char* groups = NULL;
    size_t groups_len = 0;
    bool result = run_argv(group_args, &groups, &groups_len, false) == 0 && groups != NULL;
    if (result)
    {
        char* copy = strdup(groups);
        char* save = NULL;
        for (char* group = copy != NULL ? strtok_r(copy, "\n", &save) : NULL; result && group != NULL; group = strtok_r(NULL, "\n", &save))
        {
            if (group[0] == 0)
            {
                continue;
            }
            char member[512];
            format_text(member, sizeof(member), "%s/timing.txt", group);
            char* list_args[] = { "unzip", "-Z1", zip_path, NULL };
            char* listing = NULL;
            size_t listing_len = 0;
            if (run_argv(list_args, &listing, &listing_len, false) != 0 || listing == NULL)
            {
                free(listing);
                result = false;
                break;
            }
            long count = 0;
            size_t offset = 0;
            while (offset < listing_len)
            {
                char* newline = memchr(listing + offset, '\n', listing_len - offset);
                size_t length = newline != NULL ? (size_t)(newline - (listing + offset)) : listing_len - offset;
                if (length == strlen(member) && memcmp(listing + offset, member, length) == 0)
                {
                    count += 1;
                }
                offset += length + (newline != NULL ? 1 : 0);
                if (newline == NULL)
                {
                    break;
                }
            }
            free(listing);
            if (count != 1)
            {
                result = false;
                break;
            }
            char* zip_quoted = shell_quote(zip_path);
            char* member_quoted = shell_quote(member);
            char command[8192];
            format_text(command, sizeof(command), "set -o pipefail; unzip -p %s %s | head -c 1048577", zip_quoted, member_quoted);
            free(zip_quoted);
            free(member_quoted);
            char* timing = NULL;
            size_t timing_len = 0;
            int timing_status = run_shell(command, &timing, &timing_len, false);
            char timing_path[4096];
            format_text(timing_path, sizeof(timing_path), "%s/timing.txt", worker.work);
            if (timing_status != 0 || timing == NULL || !write_file_bytes(timing_path, timing, timing_len))
            {
                free(timing);
                result = false;
                break;
            }
            free(timing);
            char* expected_args[] = {
                "jq", "-er", "--arg", "group", group,
                ".metrics[] | select(.group == $group) | .timing_sha256", (char*)record, NULL
            };
            int expected_status = 1;
            char* expected = argv_value(&expected_status, expected_args);
            char* bytes_args[] = {
                "jq", "-er", "--arg", "group", group,
                ".metrics[] | select(.group == $group) | .timing_bytes", (char*)record, NULL
            };
            int bytes_status = 1;
            char* bytes = argv_value(&bytes_status, bytes_args);
            bool timing_ok = expected_status == 0 && bytes_status == 0;
            if (timing_ok)
            {
                char size_text[64];
                format_text(size_text, sizeof(size_text), "%lld", file_size(timing_path));
                char* digest = hash_file(timing_path);
                timing_ok = strcmp(size_text, bytes) == 0 && strcmp(digest, expected) == 0;
                free(digest);
            }
            free(expected);
            free(bytes);
            if (!timing_ok)
            {
                result = false;
                break;
            }
            char bench_run[4096];
            char replayed_path[4096];
            format_text(bench_run, sizeof(bench_run), "%s/bench-run", worker.work);
            format_text(replayed_path, sizeof(replayed_path), "%s/replayed.json", worker.work);
            char* report_args[] = {
                bench_run, "report", "--mode", (char*)mode, "--timing", timing_path, "--rounds", (char*)rounds, NULL
            };
            char* replayed = NULL;
            size_t replayed_len = 0;
            if (run_argv(report_args, &replayed, &replayed_len, false) != 0 || replayed == NULL || !write_file_bytes(replayed_path, replayed, replayed_len))
            {
                free(replayed);
                result = false;
                break;
            }
            free(replayed);
            const char* projection = "{status,metric,unit,direction,verdict,values,delta_percent,control_delta_percent,limitations}";
            char replayed_values[4096];
            char claimed_values[4096];
            format_text(replayed_values, sizeof(replayed_values), "%s/sort-replayed-%s.json", worker.work, group);
            format_text(claimed_values, sizeof(claimed_values), "%s/sort-claimed-%s.json", worker.work, group);
            char* sort_replayed[] = { "jq", "-S", (char*)projection, replayed_path, NULL };
            char* sorted_replayed = NULL;
            size_t sorted_replayed_len = 0;
            if (run_argv(sort_replayed, &sorted_replayed, &sorted_replayed_len, false) != 0 || sorted_replayed == NULL ||
                !write_file_bytes(replayed_values, sorted_replayed, sorted_replayed_len))
            {
                free(sorted_replayed);
                result = false;
                break;
            }
            free(sorted_replayed);
            char* projection_filter = NULL;
            if (asprintf(&projection_filter, ".metrics[] | select(.group == $group) | %s", projection) < 0)
            {
                projection_filter = strdup("");
            }
            char* claimed_args_list[] = {
                "jq", "-S", "--arg", "group", group, projection_filter, (char*)record, NULL
            };
            char* sorted_claimed = NULL;
            size_t sorted_claimed_len = 0;
            if (run_argv(claimed_args_list, &sorted_claimed, &sorted_claimed_len, false) != 0 || sorted_claimed == NULL ||
                !write_file_bytes(claimed_values, sorted_claimed, sorted_claimed_len))
            {
                free(sorted_claimed);
                free(projection_filter);
                result = false;
                break;
            }
            free(sorted_claimed);
            free(projection_filter);
            char* compare_args[] = {
                "jq", "-e", "--slurpfile", "replay", replayed_values, ". == $replay[0]", claimed_values, NULL
            };
            if (run_argv(compare_args, NULL, NULL, false) != 0)
            {
                result = false;
                break;
            }
        }
        free(copy);
    }
    free(groups);
    return result;
}

static bool valid_group(const char* group)
{
    size_t length = strlen(group);
    bool ok = length >= 1 && length <= 64;
    for (size_t i = 0; ok && i < length; i += 1)
    {
        ok = (group[i] >= 'a' && group[i] <= 'z') || (group[i] >= '0' && group[i] <= '9') || group[i] == '_' || group[i] == '-';
    }
    return ok;
}

static size_t count_lines(const char* text)
{
    size_t count = 0;
    if (text != NULL && text[0] != 0)
    {
        count = 1;
        for (size_t i = 0; text[i] != 0; i += 1)
        {
            if (text[i] == '\n' && text[i + 1] != 0)
            {
                count += 1;
            }
        }
    }
    return count;
}

static size_t unique_lines(const char* text)
{
    char* copy = strdup(text != NULL ? text : "");
    char* seen[256];
    size_t seen_count = 0;
    char* save = NULL;
    for (char* line = copy != NULL ? strtok_r(copy, "\n", &save) : NULL; line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        bool present = false;
        for (size_t i = 0; i < seen_count && !present; i += 1)
        {
            present = strcmp(seen[i], line) == 0;
        }
        if (!present && seen_count < 256)
        {
            seen[seen_count++] = line;
        }
    }
    free(copy);
    return seen_count;
}

static bool line_member(const char* line, const char* token)
{
    size_t token_length = strlen(token);
    const char* at = line;
    bool found = false;
    while (*at != 0 && !found)
    {
        const char* end = strchr(at, '\n');
        size_t length = end != NULL ? (size_t)(end - at) : strlen(at);
        found = length == token_length && memcmp(at, token, length) == 0;
        if (end == NULL)
        {
            break;
        }
        at = end + 1;
    }
    return found;
}

static bool all_lines_in(const char* actual, const char* expected)
{
    char* copy = strdup(actual != NULL ? actual : "");
    char* save = NULL;
    bool ok = true;
    for (char* line = copy != NULL ? strtok_r(copy, "\n", &save) : NULL; ok && line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        ok = line_member(expected, line);
    }
    free(copy);
    return ok;
}

static void append_rowf(const char* path, const char* format, ...)
{
    FILE* file = fopen(path, "ab");
    if (file == NULL)
    {
        failf("cannot write result rows");
    }
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    if (fclose(file) != 0)
    {
        failf("cannot write result rows");
    }
}

static void report(size_t argc, char** argv)
{
    if (argc != 2)
    {
        failf("report requires worker run and attempt");
    }
    const char* run = argv[0];
    const char* attempt = argv[1];
    if (!valid_number(run) || strcmp(attempt, "1") != 0)
    {
        failf("only original worker results are reportable");
    }
    char worker_path[4096];
    format_text(worker_path, sizeof(worker_path), "%s/worker.json", worker.work);
    char endpoint[1024];
    format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/attempts/%s", run, attempt);
    if (api_to_file(NULL, endpoint, NULL, worker_path) != 0)
    {
        failf("worker run unavailable");
    }
    int workflow_status = 1;
    char* workflow_id = api_jq_value("repos/buster14a/buster/actions/workflows/bench-run.yml", ".id", &workflow_status);
    if (workflow_status != 0 || !valid_number(workflow_id))
    {
        failf("missing worker workflow");
    }
    const char* worker_filter =
        ".id == $run and .run_attempt == 1 and .workflow_id == $workflow and\n"
        ".path == \".github/workflows/bench-run.yml\" and .event == \"workflow_run\" and\n"
        ".head_branch == \"main\" and .head_repository.id == 1421805693 and\n"
        ".repository.id == 1421805693 and .status == \"completed\" and\n"
        "(.display_title | test(\"^Bench request [1-9][0-9]{0,15}( no-request-v1)?$\"))\n";
    char* worker_args[] = {
        "jq", "-e", "--argjson", "run", (char*)run, "--argjson", "workflow", workflow_id,
        (char*)worker_filter, worker_path, NULL
    };
    if (run_argv(worker_args, NULL, NULL, false) != 0)
    {
        free(workflow_id);
        failf("untrusted result workflow");
    }
    free(workflow_id);
    char* dispatcher_args[] = { "jq", "-er", ".display_title | ltrimstr(\"Bench request \") | rtrimstr(\" no-request-v1\")", worker_path, NULL };
    int dispatcher_status = 1;
    char* dispatcher = argv_value(&dispatcher_status, dispatcher_args);
    if (dispatcher_status != 0)
    {
        failf("invalid result workflow title");
    }
    bool proceed = self_source_report(worker.work, dispatcher) == 0;
    if (!proceed)
    {
        char unavailable_path[4096];
        format_text(unavailable_path, sizeof(unavailable_path), "%s/unavailable.md", worker.work);
        write_text_file(unavailable_path, "No valid accepted request could be recovered; no result comment was changed.\n");
        summary_file(unavailable_path);
    }
    char* bound = NULL;
    if (proceed)
    {
        char request_path[4096];
        format_text(request_path, sizeof(request_path), "%s/request/request.tsv", worker.work);
        bound = worker_binding();
        if (bound[0] != 0 && strcmp(bound, run) != 0)
        {
            char duplicate_path[4096];
            format_text(duplicate_path, sizeof(duplicate_path), "%s/duplicate.md", worker.work);
            write_text_file(duplicate_path, "This duplicate worker owns no request; the actual worker retains its result.\n");
            summary_file(duplicate_path);
            proceed = false;
        }
    }
    if (proceed)
    {
        char request_path[4096];
        char workflow_path[4096];
        char matrix_path[4096];
        char artifacts_path[4096];
        char rows_path[4096];
        char plan_dir[4096];
        char bench_run[4096];
        format_text(request_path, sizeof(request_path), "%s/request/request.tsv", worker.work);
        format_text(workflow_path, sizeof(workflow_path), "%s/workflow.yml", worker.work);
        format_text(matrix_path, sizeof(matrix_path), "%s/matrix.json", worker.work);
        format_text(artifacts_path, sizeof(artifacts_path), "%s/artifacts.json", worker.work);
        format_text(rows_path, sizeof(rows_path), "%s/rows.md", worker.work);
        format_text(plan_dir, sizeof(plan_dir), "%s/plan", worker.work);
        format_text(bench_run, sizeof(bench_run), "%s/bench-run", worker.work);
        char* controller = kv(request_path, "controller");
        recipe_reader(controller);
        char object[512];
        format_text(object, sizeof(object), "%s:.github/workflows/9700x.yml", controller);
        char* show_args[] = { "git", "-C", worker.root, "show", object, NULL };
        char* workflow = NULL;
        size_t workflow_len = 0;
        if (run_argv(show_args, &workflow, &workflow_len, false) != 0 || workflow == NULL || !write_file_bytes(workflow_path, workflow, workflow_len))
        {
            free(workflow);
            free(controller);
            failf("cannot read workflow");
        }
        free(workflow);
        char* mode = kv(request_path, "mode");
        char selection_path[4096];
        format_text(selection_path, sizeof(selection_path), "%s/request/selection.txt", worker.work);
        char* plan_args[] = {
            bench_run, "plan", "--mode", mode, "--selection", selection_path,
            "--workflow", workflow_path, "--directory", plan_dir, NULL
        };
        char* matrix = NULL;
        size_t matrix_len = 0;
        if (run_argv(plan_args, &matrix, &matrix_len, false) != 0 || matrix == NULL || !write_file_bytes(matrix_path, matrix, matrix_len))
        {
            free(matrix);
            failf("cannot plan result");
        }
        free(matrix);
        char* length_args[] = { "jq", "-er", ".include | length", matrix_path, NULL };
        int length_status = 1;
        char* selected_text = argv_value(&length_status, length_args);
        if (length_status != 0)
        {
            failf("invalid benchmark matrix");
        }
        long selected = strtol(selected_text, NULL, 10);
        free(selected_text);
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/artifacts?per_page=100", run);
        if (api_to_file(NULL, endpoint, NULL, artifacts_path) != 0)
        {
            failf("artifact listing unavailable");
        }
        char* total_args[] = { "jq", "-e", ".total_count <= 100", artifacts_path, NULL };
        if (run_argv(total_args, NULL, NULL, false) != 0)
        {
            failf("incomplete result artifact listing");
        }
        write_text_file(rows_path, "");
        long complete = 0;
        long invalid = 0;
        long missing = 0;
        bool seen_runtime = false;
        char runtime[256] = { 0 };
        char* group_args[] = { "jq", "-r", ".include[].group", matrix_path, NULL };
        char* groups = NULL;
        size_t groups_len = 0;
        if (run_argv(group_args, &groups, &groups_len, false) != 0 || groups == NULL)
        {
            free(groups);
            failf("invalid benchmark matrix groups");
        }
        char* group_copy = strdup(groups);
        char* group_save = NULL;
        for (char* group = group_copy != NULL ? strtok_r(group_copy, "\n", &group_save) : NULL; group != NULL; group = strtok_r(NULL, "\n", &group_save))
        {
            if (!valid_group(group))
            {
                failf("invalid planned group");
            }
            char* key = kv(request_path, "key");
            char* name = NULL;
            if (asprintf(&name, "bench-result-%s-%s-%s", key, group, attempt) < 0)
            {
                name = strdup("");
            }
            free(key);
            const char* id_filter =
                "[.artifacts[] | select(.name == $name and .expired == false and .workflow_run.id == $run and .size_in_bytes <= 33554432)] |\n"
                "if length == 1 then .[0].id else empty end\n";
            char* id_args[] = {
                "jq", "-er", "--arg", "name", name, "--argjson", "run", (char*)run,
                (char*)id_filter, artifacts_path, NULL
            };
            int id_status = 1;
            char* id = argv_value(&id_status, id_args);
            free(name);
            if (id_status != 0 || id[0] == 0)
            {
                free(id);
                append_rowf(rows_path, "| %s | unavailable | — | — | — | Missing or expired evidence |\n", group);
                missing += 1;
                continue;
            }
            char record_path[4096];
            format_text(record_path, sizeof(record_path), "%s/record-%s.json", worker.work, group);
            bool record_ok = result_record(id, record_path) && valid_result(record_path, request_path, group);
            record_ok = record_ok && replay_result(record_path, mode);
            free(id);
            if (!record_ok)
            {
                append_rowf(rows_path, "| %s | invalid | — | — | — | Identity, format or evidence mismatch |\n", group);
                invalid += 1;
                continue;
            }
            char* tree_args[] = { "jq", "-er", ".control_tree", record_path, NULL };
            int tree_status = 1;
            char* control_tree = argv_value(&tree_status, tree_args);
            char rev_arg[128];
            format_text(rev_arg, sizeof(rev_arg), "%s^{tree}", controller);
            char* rev_args[] = { "git", "-C", worker.root, "rev-parse", rev_arg, NULL };
            int rev_status = 1;
            char* actual_tree = argv_value(&rev_status, rev_args);
            bool tree_ok = tree_status == 0 && rev_status == 0 && strcmp(control_tree, actual_tree) == 0;
            free(control_tree);
            free(actual_tree);
            if (!tree_ok)
            {
                append_rowf(rows_path, "| %s | invalid | — | — | — | Controller tree mismatch |\n", group);
                invalid += 1;
                continue;
            }
            char* runtime_args[] = { "jq", "-r", ".bundle_runtime_sha256 // \"\"", record_path, NULL };
            int runtime_status = 1;
            char* block_runtime = argv_value(&runtime_status, runtime_args);
            if (runtime_status != 0)
            {
                free(block_runtime);
                failf("invalid result runtime");
            }
            if (seen_runtime && strcmp(runtime, block_runtime) != 0)
            {
                append_rowf(rows_path, "| %s | invalid | — | — | — | Installed runtime differs between blocks |\n", group);
                invalid += 1;
                free(block_runtime);
                continue;
            }
            format_text(runtime, sizeof(runtime), "%s", block_runtime);
            seen_runtime = true;
            free(block_runtime);
            char blocks_path[4096];
            format_text(blocks_path, sizeof(blocks_path), "%s/plan/blocks.tsv", worker.work);
            char* blocks_quoted = shell_quote(blocks_path);
            char* group_quoted = shell_quote(group);
            int expected_status = 1;
            char* expected_groups = shell_value(&expected_status,
                "set -o pipefail; awk -F '\\t' -v block=%s '$1 == block {print $2}' %s | LC_ALL=C sort", group_quoted, blocks_quoted);
            free(blocks_quoted);
            free(group_quoted);
            char* record_quoted = shell_quote(record_path);
            int actual_status = 1;
            char* actual_groups = shell_value(&actual_status, "set -o pipefail; jq -r '.metrics[].group' %s | LC_ALL=C sort", record_quoted);
            free(record_quoted);
            char* status_args[] = { "jq", "-r", ".status", record_path, NULL };
            int status_status = 1;
            char* record_status = argv_value(&status_status, status_args);
            bool coverage_ok = expected_status == 0 && actual_status == 0 && status_status == 0;
            if (coverage_ok)
            {
                bool duplicates = unique_lines(actual_groups) != count_lines(actual_groups);
                bool unknown = !all_lines_in(actual_groups, expected_groups);
                bool incomplete = strcmp(record_status, "complete") == 0 && strcmp(actual_groups, expected_groups) != 0;
                if (duplicates || unknown || incomplete)
                {
                    coverage_ok = false;
                }
            }
            free(expected_groups);
            free(actual_groups);
            if (!coverage_ok)
            {
                free(record_status);
                append_rowf(rows_path, "| %s | invalid | — | — | — | Declared coverage mismatch |\n", group);
                invalid += 1;
                continue;
            }
            if (strcmp(record_status, "complete") == 0)
            {
                complete += 1;
            }
            else
            {
                invalid += 1;
                append_rowf(rows_path, "| %s | incomplete | — | — | — | Build, smoke, capture or cleanup failed; partial rows are diagnostic |\n", group);
            }
            free(record_status);
            const char* metric_filter =
                // A side from before src/buster/app/drivers.flags is measured with build-benchmarks' fixed copy (#5964).
                "([(.wavefront_flags // {}) | (select(.base == \"fixed copy\") | \"base\"), (select(.head == \"fixed copy\") | \"PR\")] |\n"
                " if length > 0 then \"; \" + join(\" and \") + \" built with the fixed copy of the drivers' flags, perhaps not its own: approximate, doesn't qualify a flag change\" else \"\" end) as $copied |\n"
                ".metrics[] | (if .metric == \"wavefront paired compile time\" then $copied else \"\" end) as $flags |\n"
                "if .status != \"complete\" then\n"
                "    \"| \\(.group) | incomplete | — | — | — | No valid matched sample set |\"\n"
                "elif $mode == \"compare\" then\n"
                "    \"| \\(.group) | \\(.values.main.median) | \\(.values.head.median) | \\(.delta_percent)% | \\(.values.head.samples) | Head range \\(.values.head.min)–\\(.values.head.max) ms; A/A drift \\(.control_delta_percent)%\\($flags) |\"\n"
                "else\n"
                "    \"| \\(.group) | — | \\(.values.head.median) | — | \\(.values.head.samples) | Head range \\(.values.head.min)–\\(.values.head.max) ms\\($flags) |\"\n"
                "end\n";
            char* metric_args[] = { "jq", "-r", "--arg", "mode", mode, (char*)metric_filter, record_path, NULL };
            char* metric_rows = NULL;
            size_t metric_len = 0;
            if (run_argv(metric_args, &metric_rows, &metric_len, false) != 0 || metric_rows == NULL)
            {
                free(metric_rows);
                failf("cannot format result metrics");
            }
            if (!append_file_bytes(rows_path, metric_rows, metric_len))
            {
                free(metric_rows);
                failf("cannot write result rows");
            }
            free(metric_rows);
        }
        free(group_copy);
        free(groups);
        bool stale = false;
        char* pr = kv(request_path, "pr");
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/pulls/%s", pr);
        char report_pr[4096];
        format_text(report_pr, sizeof(report_pr), "%s/report-pr.json", worker.work);
        if (api_to_file(NULL, endpoint, NULL, report_pr) != 0)
        {
            stale = true;
        }
        else
        {
            char* head = kv(request_path, "head");
            char* base = kv(request_path, "base");
            const char* pr_filter =
                ".state == \"open\" and .head.sha == $head and .base.sha == $base and .base.ref == \"main\" and\n"
                ".head.repo.id == 1421805693 and .base.repo.id == 1421805693\n";
            char* pr_args[] = {
                "jq", "-e", "--arg", "head", head, "--arg", "base", base,
                (char*)pr_filter, report_pr, NULL
            };
            if (run_argv(pr_args, NULL, NULL, false) != 0)
            {
                stale = true;
            }
            free(head);
            free(base);
        }
        char* comment = kv(request_path, "comment_id");
        format_text(endpoint, sizeof(endpoint), "repos/buster14a/buster/issues/comments/%s", comment);
        free(comment);
        char report_command[4096];
        format_text(report_command, sizeof(report_command), "%s/report-command.json", worker.work);
        if (api_to_file(NULL, endpoint, NULL, report_command) != 0)
        {
            stale = true;
        }
        else
        {
            char* command_args[] = { "jq", "-e", ".created_at == .updated_at", report_command, NULL };
            if (run_argv(command_args, NULL, NULL, false) != 0)
            {
                stale = true;
            }
        }
        char* conclusion_args[] = { "jq", "-er", ".conclusion", worker_path, NULL };
        int conclusion_status = 1;
        char* conclusion = argv_value(&conclusion_status, conclusion_args);
        const char* state = "failed";
        if (conclusion_status == 0 && strcmp(conclusion, "success") == 0)
        {
            state = invalid == 0 && missing == 0 && !(complete == 0 && selected != 0) ? "completed" : "failed";
        }
        else if (conclusion_status == 0 && strcmp(conclusion, "cancelled") == 0)
        {
            state = "cancelled";
        }
        free(conclusion);
        char report_path[4096];
        format_text(report_path, sizeof(report_path), "%s/report.md", worker.work);
        FILE* report = fopen(report_path, "wb");
        if (report == NULL)
        {
            failf("cannot write result report");
        }
        fprintf(report, "### Requested PR benchmarks\n\n");
        char* head = kv(request_path, "head");
        char* head_tree = kv(request_path, "head_tree");
        char* base = kv(request_path, "base");
        char* base_tree = kv(request_path, "base_tree");
        char* key = kv(request_path, "key");
        fprintf(report, "Head: %s (tree %s). Base: %s (tree %s).\n\n", head, head_tree, base, base_tree);
        fprintf(report, "Candidate: PR head only. Controller: %s. Request: %s.\n\n", controller, key);
        free(head);
        free(head_tree);
        free(base);
        free(base_tree);
        free(key);
        if (runtime[0] != 0)
        {
            fprintf(report, "Verified installed runtime SHA-256 `%s`.\n\n", runtime);
        }
        if (stale)
        {
            fprintf(report, "**Stale:** the PR or request changed, was closed/removed, or could not be revalidated. These observations remain attached to the revisions above.\n\n");
        }
        fprintf(report, "Outcome: **%s**; %ld complete blocks, %ld incomplete/invalid, %ld unavailable. Completion is not a regression-budget verdict.\n\n",
            state, complete, invalid, missing);
        if (selected == 0)
        {
            fprintf(report, "**Not measured:** no existing benchmark recipes were selected by these paths, so no native job was requested.\n\n");
        }
        fprintf(report, "Whole benchmark-recipe wall time in **milliseconds**, median; lower is better. A negative signed delta means lower observed latency; a positive delta means higher observed latency. These descriptive differences are not classified as improvements or regressions.\n\n");
        fprintf(report, "| Benchmark / group | Base ms | PR ms | Signed delta | Samples | Variability / coverage |\n");
        fprintf(report, "| --- | ---: | ---: | ---: | ---: | --- |\n");
        size_t rows_len = 0;
        char* rows = read_file_bytes(rows_path, &rows_len);
        if (rows != NULL && rows_len != 0)
        {
            fwrite(rows, 1, rows_len, report);
        }
        free(rows);
        fprintf(report, "\nRanges are observed minima/maxima, not confidence intervals. Repeated process samples share one build layout. Startup, internal validation/repetitions, and external reference tools are included. Kernel-level numeric output is retained in the raw logs.\n\n");
        fprintf(report, "[Run and raw evidence artifacts](https://github.com/buster14a/buster/actions/runs/%s) · [Request](https://github.com/buster14a/buster/actions/runs/%s). Artifacts retain 90 days; preserve long-lived measurements in buster-performance.\n", run, dispatcher);
        char* foot = footer(request_path);
        fputs(foot, report);
        free(foot);
        char* row = history_row(request_path, state);
        fprintf(report, "\n<!-- buster-bench-v1\t%s -->\n", row);
        free(row);
        if (bound != NULL && bound[0] != 0)
        {
            fprintf(report, "<!-- buster-bench-worker\t%s -->\n", bound);
        }
        if (fclose(report) != 0)
        {
            failf("cannot write result report");
        }
        if (file_size(report_path) > 60000)
        {
            failf("result comment exceeds bound");
        }
        char origin_path[4096];
        format_text(origin_path, sizeof(origin_path), "%s/request/origin.tsv", worker.work);
        char* receipt = kv(origin_path, "receipt");
        update_body(receipt, report_path);
        free(receipt);
        summary_file(report_path);
        free(controller);
        free(mode);
        free(pr);
        free(dispatcher);
    }
    free(bound);
}

static void initialize(const char* work_argument)
{
    bool resolved = false;
    const char* root_override = getenv("BENCH_ROOT");
    if (root_override != NULL && root_override[0] != 0)
    {
        resolved = realpath(root_override, worker.root) != NULL;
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
                    resolved = realpath(candidate, worker.root) != NULL;
                }
            }
        }
    }
    if (!resolved && getcwd(worker.root, sizeof(worker.root)) == NULL)
    {
        failf("cannot determine repository root");
    }
    if (!mkdir_p(work_argument) || realpath(work_argument, worker.work) == NULL)
    {
        failf("invalid work directory");
    }
    const char* repository = getenv("GITHUB_REPOSITORY");
    if (repository == NULL || strcmp(repository, "buster14a/buster") != 0)
    {
        failf("invalid repository");
    }
    const char* gh = getenv("BENCH_GH");
    format_text(worker.gh, sizeof(worker.gh), "%s", gh != NULL && gh[0] != 0 ? gh : "gh");
    const char* remote = getenv("BENCH_REMOTE");
    format_text(worker.remote, sizeof(worker.remote), "%s", remote != NULL && remote[0] != 0 ? remote : "https://github.com/buster14a/buster.git");
    const char* tool = getenv("BENCH_TOOL");
    if (tool != NULL && tool[0] != 0)
    {
        format_text(worker.tool, sizeof(worker.tool), "%s", tool);
    }
    else
    {
        format_text(worker.tool, sizeof(worker.tool), "%s/bench", worker.work);
        char source[4096];
        format_text(source, sizeof(source), "%s/src/buster/tools/ci/bench.c", worker.root);
        char* arguments[] = {
            "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            source, "-o", worker.tool, NULL
        };
        if (run_argv(arguments, NULL, NULL, false) != 0)
        {
            failf("cannot build bench tool");
        }
    }
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc >= 3)
    {
        initialize(argv[2]);
        const char* command = argv[1];
        size_t remaining = (size_t)(argc - 3);
        char** rest = argv + 3;
        result = 0;
        if (strcmp(command, "probe") == 0)
        {
            probe(remaining, rest);
        }
        else if (strcmp(command, "request") == 0)
        {
            request(remaining, rest);
        }
        else if (strcmp(command, "admit") == 0)
        {
            admit(remaining, rest);
        }
        else if (strcmp(command, "claim") == 0)
        {
            claim(remaining, rest);
        }
        else if (strcmp(command, "preflight") == 0)
        {
            preflight(remaining, rest);
        }
        else if (strcmp(command, "report") == 0)
        {
            report(remaining, rest);
        }
        else if (strcmp(command, "source-report") == 0)
        {
            if (remaining != 2)
            {
                failf("source-report requires request run and attempt");
            }
            char destination[4096];
            format_text(destination, sizeof(destination), "%s/request", worker.work);
            source_request(rest[0], rest[1], destination, "historical");
        }
        else
        {
            failf("unknown operation");
        }
    }
    else
    {
        fputs("usage: bench-request-worker request|admit|claim|preflight|report DIRECTORY [RUN ATTEMPT]\n", stderr);
    }
    return result;
}
