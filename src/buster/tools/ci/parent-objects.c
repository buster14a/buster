// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// First-parent ccache object restoration and export for hosted vector builders. The compiler launcher mode
// executes the real compiler directly unless a verified object cache launcher is configured.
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

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

#define BUSTER_PARENT_MAX_DEPTH 8
#define BUSTER_PARENT_JQ_RUNS "\n            first(.workflow_runs[] | select(.status==\"completed\" and .conclusion==\"success\" and .event==\"merge_group\"\n              and .path==\".github/workflows/9700x.yml\" and .head_sha==$sha and (.head_branch|startswith(\"gh-readonly-queue/main/\"))\n              and (.repository.id|tostring)==$repo and (.head_repository.id|tostring)==$repo and (.id|tostring)!=$current)\n              | [.id,.run_attempt] | @tsv)"
#define BUSTER_PARENT_JQ_ARTIFACT "\n            [.artifacts[] | select(.expired==false and .name==$name and (.workflow_run.id|tostring)==$run\n              and .workflow_run.head_sha==$sha and .size_in_bytes>0 and .size_in_bytes<=536870912)] | select(length==1)\n              | .[0] | [.id,.digest] | @tsv"

static char root_directory[PATH_MAX];
static char self_executable[PATH_MAX];
static char release_name[128];
static char release_digest[65];
static char download_timeout[128];
static int download_attempts;
static char download_backoff[128];

typedef struct ParentList ParentList;
struct ParentList
{
    char** items;
    size_t count;
    size_t capacity;
};

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("parent-objects: path or command too long\n", stderr);
        exit(1);
    }
}

static const char* require_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        fprintf(stderr, "parent-objects: missing %s\n", name);
        exit(1);
    }
    return value;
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

static bool append_item(ParentList* list, const char* item, size_t length)
{
    bool ok = list->count < list->capacity || (list->capacity = list->capacity == 0 ? 64 : list->capacity * 2,
        (list->items = realloc(list->items, list->capacity * sizeof(char*))) != NULL);
    if (ok)
    {
        char* copy = malloc(length + 1);
        ok = copy != NULL;
        if (ok)
        {
            memcpy(copy, item, length);
            copy[length] = 0;
            list->items[list->count++] = copy;
        }
    }
    return ok;
}

static bool append_string(ParentList* list, const char* item)
{
    return append_item(list, item, strlen(item));
}

static void free_list(ParentList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int compare_items(const void* left, const void* right)
{
    const char* a = *(const char* const*)left;
    const char* b = *(const char* const*)right;
    return strcmp(a, b);
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int open_null(void)
{
    return open("/dev/null", O_WRONLY);
}

static int redirect_child(int descriptor)
{
    int result = descriptor;
    if (descriptor == -2)
    {
        result = open_null();
    }
    return result;
}

static int run_redirected(char** arguments, const char* cwd, int stdin_fd, int stdout_fd, int stderr_fd)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        int in_fd = stdin_fd;
        int out_fd = redirect_child(stdout_fd);
        int err_fd = redirect_child(stderr_fd);
        bool ok = (out_fd == -1 || out_fd >= 0) && (err_fd == -1 || err_fd >= 0) && (in_fd == -1 || in_fd >= 0);
        if (ok && cwd != NULL && chdir(cwd) != 0)
        {
            ok = false;
        }
        if (ok && in_fd >= 0 && dup2(in_fd, STDIN_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && out_fd >= 0 && dup2(out_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && err_fd >= 0 && dup2(err_fd, STDERR_FILENO) < 0)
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

static int run_simple(char** arguments)
{
    return run_redirected(arguments, NULL, -1, -1, -1);
}

static int run_capture(char** arguments, const char* cwd, const char* input, size_t input_size, int stderr_fd,
                       int* status_out, char** output, size_t* output_length)
{
    int input_fd = -1;
    int descriptors[2] = { -1, -1 };
    bool ok = true;
    if (input != NULL)
    {
        char path[] = "/tmp/parent-objects-input.XXXXXX";
        input_fd = mkstemp(path);
        ok = input_fd >= 0;
        if (ok)
        {
            (void)unlink(path);
        }
        size_t offset = 0;
        while (ok && offset < input_size)
        {
            ssize_t written = write(input_fd, input + offset, input_size - offset);
            if (written > 0)
            {
                offset += (size_t)written;
            }
            else if (written < 0 && errno == EINTR)
            {
                continue;
            }
            else
            {
                ok = false;
            }
        }
        if (ok)
        {
            ok = lseek(input_fd, 0, SEEK_SET) >= 0;
        }
    }
    if (ok)
    {
        ok = pipe(descriptors) == 0;
    }
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = true;
        int error_fd = redirect_child(stderr_fd);
        if (input_fd >= 0 && dup2(input_fd, STDIN_FILENO) < 0)
        {
            child_ok = false;
        }
        if (child_ok && dup2(descriptors[1], STDOUT_FILENO) < 0)
        {
            child_ok = false;
        }
        if (child_ok && error_fd >= 0 && dup2(error_fd, STDERR_FILENO) < 0)
        {
            child_ok = false;
        }
        if (child_ok && cwd != NULL && chdir(cwd) != 0)
        {
            child_ok = false;
        }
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
        size_t capacity = 4096;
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
            length = 0;
            status = 1;
        }
        else
        {
            data[length] = 0;
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    if (input_fd >= 0)
    {
        close(input_fd);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    if (output_length != NULL)
    {
        *output_length = length;
    }
    if (output != NULL)
    {
        *output = data;
    }
    else
    {
        free(data);
    }
    return status;
}

static void trim_newlines(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
    }
    if (text != NULL)
    {
        text[*length] = 0;
    }
}

static bool capture_text(char** arguments, const char* cwd, int* status_out, char** text)
{
    size_t length = 0;
    char* data = NULL;
    int status = run_capture(arguments, cwd, NULL, 0, -1, status_out, &data, &length);
    bool ok = data != NULL;
    if (ok)
    {
        trim_newlines(data, &length);
    }
    else
    {
        *status_out = status == 0 ? 1 : status;
    }
    *text = data;
    return ok;
}

static bool write_bytes(const char* path, const char* data, size_t length, bool append)
{
    FILE* file = fopen(path, append ? "ab" : "wb");
    bool ok = file != NULL;
    if (ok)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool append_line_text(const char* path, const char* text)
{
    return write_bytes(path, text, strlen(text), true) &&
           write_bytes(path, "\n", 1, true);
}

static char* read_file_all(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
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
                    length = fread(data, 1, (size_t)size, file);
                    data[length] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool directory_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool file_digest(const char* path, char hex[65])
{
    int descriptor = open(path, O_RDONLY);
    PerfSha256 hash = perf_sha256_start();
    bool ok = descriptor >= 0;
    bool reading = ok;
    unsigned char block[65536];
    while (reading)
    {
        ssize_t size = read(descriptor, block, sizeof(block));
        if (size > 0)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = block, .size = (size_t)size }) && ok;
            reading = ok;
        }
        else if (size == 0)
        {
            reading = false;
        }
        else if (errno != EINTR)
        {
            ok = false;
            reading = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    return ok;
}

static bool valid_hex(const char* text, size_t length, bool require_length)
{
    bool valid = !require_length || length == 40;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        char c = text[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

static bool valid_digits(const char* text)
{
    bool valid = text[0] != 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static bool valid_digest_field(const char* text)
{
    bool valid = strncmp(text, "sha256:", 7) == 0 && strlen(text) >= 7 && valid_hex(text + 7, strlen(text + 7), false) && strlen(text + 7) == 64;
    return valid;
}

static bool valid_receipt_path(const char* entry, bool require_key_length)
{
    bool valid = entry[0] != 0;
    size_t length = strlen(entry);
    size_t slashes = 0;
    size_t key_length = 0;
    size_t position = 0;
    while (valid && position < length)
    {
        size_t end = position;
        while (end < length && entry[end] != '/')
        {
            end += 1;
        }
        size_t part = end - position;
        if (end < length)
        {
            valid = part == 1 && valid_hex(entry + position, 1, false);
            slashes += 1;
        }
        else
        {
            valid = part > 0 && valid_hex(entry + position, part, false);
            key_length += part;
        }
        if (end < length && part == 1)
        {
            key_length += 1;
        }
        position = end < length ? end + 1 : end;
    }
    valid = valid && slashes >= 2 && slashes <= 4 && (!require_key_length || key_length == 40);
    return valid;
}

static char* first_parent(const char* text, size_t length)
{
    size_t line = 1;
    size_t start = 0;
    size_t parent_start = 0;
    size_t parent_end = 0;
    bool found = false;
    for (size_t at = 0; at <= length; at += 1)
    {
        if (at == length || text[at] == '\n')
        {
            if (line == 2 && at - start >= 7 && memcmp(text + start, "parent ", 7) == 0)
            {
                parent_start = start + 7;
                parent_end = at;
                found = true;
            }
            line += 1;
            start = at + 1;
        }
    }
    char* result = malloc(found ? parent_end - parent_start + 1 : 1);
    if (result != NULL)
    {
        if (found)
        {
            memcpy(result, text + parent_start, parent_end - parent_start);
            result[parent_end - parent_start] = 0;
        }
        else
        {
            result[0] = 0;
        }
    }
    return result;
}

static char* git_first_parent(const char* revision, bool* ok)
{
    char* arguments[] = { "git", "cat-file", "commit", (char*)revision, NULL };
    int status = 1;
    char* output = NULL;
    size_t length = 0;
    char* result = NULL;
    bool captured = run_capture(arguments, NULL, NULL, 0, -1, &status, &output, &length) == 0;
    if (captured && output != NULL)
    {
        result = first_parent(output, length);
        free(output);
        *ok = result != NULL;
    }
    else
    {
        free(output);
        *ok = false;
    }
    return result;
}

static bool parse_positive_attempts(const char* value)
{
    bool valid = value[0] >= '0' && value[0] <= '9';
    long long number = 0;
    for (size_t i = 0; valid && value[i] != 0; i += 1)
    {
        valid = value[i] >= '0' && value[i] <= '9' && number < 1000000;
        number = number * 10 + (value[i] - '0');
    }
    valid = valid && number > 0;
    download_attempts = valid ? (int)number : 1;
    return valid;
}

static void load_configuration(void)
{
    format_text(release_name, sizeof(release_name), "ccache-4.14.4-linux-x86_64-glibc");
    format_text(release_digest, sizeof(release_digest), "239cfd2344a3de92629c7a517fea55f6d81f72bfcfae16075e6415628a57202a");
    const char* timeout = getenv("BUSTER_PARENT_DOWNLOAD_TIMEOUT");
    timeout = timeout != NULL && timeout[0] != 0 ? timeout : "90s";
    format_text(download_timeout, sizeof(download_timeout), "%s", timeout);
    const char* attempts = getenv("BUSTER_PARENT_DOWNLOAD_ATTEMPTS");
    attempts = attempts != NULL && attempts[0] != 0 ? attempts : "2";
    if (!parse_positive_attempts(attempts))
    {
        fputs("parent-objects: invalid BUSTER_PARENT_DOWNLOAD_ATTEMPTS\n", stderr);
        exit(1);
    }
    const char* backoff = getenv("BUSTER_PARENT_DOWNLOAD_BACKOFF");
    backoff = backoff != NULL && backoff[0] != 0 ? backoff : "5s";
    format_text(download_backoff, sizeof(download_backoff), "%s", backoff);
}

static bool hosted_product_tool(char* tool, size_t capacity, char* temporary_path, size_t temporary_capacity)
{
    bool ok = access("src/buster/tools/ci/hosted-product", X_OK) == 0;
    temporary_path[0] = 0;
    if (ok)
    {
        format_text(tool, capacity, "src/buster/tools/ci/hosted-product");
    }
    else
    {
        char template[] = "/tmp/parent-objects-product.XXXXXX";
        int descriptor = mkstemp(template);
        ok = descriptor >= 0;
        if (ok)
        {
            close(descriptor);
            (void)unlink(template);
            format_text(temporary_path, temporary_capacity, "%s", template);
            char* arguments[] = {
                "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                "src/buster/tools/ci/hosted-product.c", "-o", template, NULL
            };
            ok = run_simple(arguments) == 0;
            if (ok)
            {
                format_text(tool, capacity, "%s", template);
            }
        }
    }
    return ok;
}

static bool cached_download_tool(char* tool, size_t capacity, char* temporary_path, size_t temporary_capacity)
{
    bool ok = access("src/buster/tools/ci/cached-download", X_OK) == 0;
    temporary_path[0] = 0;
    if (ok)
    {
        format_text(tool, capacity, "src/buster/tools/ci/cached-download");
    }
    else
    {
        char template[] = "/tmp/parent-objects-cached.XXXXXX";
        int descriptor = mkstemp(template);
        ok = descriptor >= 0;
        if (ok)
        {
            close(descriptor);
            (void)unlink(template);
            format_text(temporary_path, temporary_capacity, "%s", template);
            char* arguments[] = {
                "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                "src/buster/tools/ci/cached-download.c", "-o", template, NULL
            };
            ok = run_simple(arguments) == 0;
            if (ok)
            {
                format_text(tool, capacity, "%s", template);
            }
        }
    }
    return ok;
}

static bool json_field_text(const char* fields, char* first, size_t first_capacity, char* second, size_t second_capacity)
{
    char copy[8192];
    bool ok = fields != NULL && strlen(fields) < sizeof(copy);
    if (ok)
    {
        strcpy(copy, fields);
        char* save = NULL;
        char* token = strtok_r(copy, " \t\r\n", &save);
        ok = token != NULL;
        if (ok)
        {
            format_text(first, first_capacity, "%s", token);
            token = strtok_r(NULL, " \t\r\n", &save);
            if (token != NULL)
            {
                format_text(second, second_capacity, "%s", token);
            }
            else
            {
                second[0] = 0;
            }
        }
    }
    return ok;
}

static bool parse_receipt(const char* text, char* repo, size_t repo_capacity, char* sha, size_t sha_capacity,
                          char* run, size_t run_capacity, char* attempt, size_t attempt_capacity, char* row,
                          size_t row_capacity, char* id, size_t id_capacity, char* digest, size_t digest_capacity,
                          char* extra, size_t extra_capacity)
{
    char line[8192];
    size_t length = strlen(text);
    bool ok = length > 0 && length < sizeof(line);
    if (ok)
    {
        memcpy(line, text, length + 1);
        if (line[length - 1] == '\n')
        {
            line[--length] = 0;
        }
        char* save = NULL;
        char* tokens[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
        char* token = strtok_r(line, " \t", &save);
        size_t count = 0;
        while (token != NULL && count < 8)
        {
            tokens[count++] = token;
            token = strtok_r(NULL, " \t", &save);
        }
        if (token != NULL)
        {
            tokens[7] = NULL;
            count = 0;
        }
        if (count == 7 || count == 8)
        {
            format_text(repo, repo_capacity, "%s", tokens[0]);
            format_text(sha, sha_capacity, "%s", tokens[1]);
            format_text(run, run_capacity, "%s", tokens[2]);
            format_text(attempt, attempt_capacity, "%s", tokens[3]);
            format_text(row, row_capacity, "%s", tokens[4]);
            format_text(id, id_capacity, "%s", tokens[5]);
            format_text(digest, digest_capacity, "%s", tokens[6]);
            format_text(extra, extra_capacity, "%s", count == 8 ? tokens[7] : "");
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

static bool discover(const char* directory)
{
    bool result = true;
    const char* repository = require_env("GITHUB_REPOSITORY");
    const char* repository_id = require_env("GITHUB_REPOSITORY_ID");
    const char* run_id = require_env("GITHUB_RUN_ID");
    const char* event = require_env("GITHUB_EVENT_NAME");
    const char* expected_sha = require_env("GITHUB_SHA");
    const char* rows[4] = { "none", "address", "memory", "thread" };
    size_t row_count = strcmp(event, "pull_request") == 0 ? 1 : 4;
    bool parent_ok = false;
    char* parent = git_first_parent("HEAD", &parent_ok);
    char* selected_run = NULL;
    char* selected_attempt = NULL;
    char* selected_parent = NULL;
    bool head_ok = false;
    if (parent_ok && parent != NULL)
    {
        char* head_arguments[] = { "git", "rev-parse", "HEAD", NULL };
        int head_status = 1;
        char* head = NULL;
        bool captured = capture_text(head_arguments, NULL, &head_status, &head);
        head_ok = captured && head_status == 0 && head != NULL && strcmp(head, expected_sha) == 0;
        free(head);
    }
    if (!head_ok)
    {
        result = false;
    }
    else
    {
        bool stop = false;
        for (int depth = 1; depth <= BUSTER_PARENT_MAX_DEPTH && !stop; depth += 1)
        {
            if (!valid_hex(parent, strlen(parent), true))
            {
                stop = true;
            }
            else
            {
                char url[PATH_MAX];
                format_text(url, sizeof(url),
                            "repos/%s/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=%s&per_page=5",
                            repository, parent);
                char* gh_arguments[] = { "timeout", "5s", "gh", "api", url, NULL };
                int gh_status = 1;
                char* runs = NULL;
                size_t runs_length = 0;
                bool gh_ok = run_capture(gh_arguments, NULL, NULL, 0, -1, &gh_status, &runs, &runs_length) == 0;
                if (!gh_ok || gh_status != 0 || runs == NULL)
                {
                    free(runs);
                    stop = true;
                }
                else
                {
                    char* jq_arguments[] = {
                        "jq", "-er", "--arg", "sha", parent, "--arg", "repo", (char*)repository_id,
                        "--arg", "current", (char*)run_id, (char*)BUSTER_PARENT_JQ_RUNS, NULL
                    };
                    int jq_status = 1;
                    char* fields = NULL;
                    size_t fields_length = 0;
                    bool jq_ok = run_capture(jq_arguments, NULL, runs, runs_length, -1, &jq_status, &fields, &fields_length) == 0;
                    free(runs);
                    if (jq_ok && jq_status == 0 && fields != NULL)
                    {
                        trim_newlines(fields, &fields_length);
                        char run[256];
                        char attempt[256];
                        if (json_field_text(fields, run, sizeof(run), attempt, sizeof(attempt)) &&
                            valid_digits(run) && valid_digits(attempt))
                        {
                            selected_run = strdup(run);
                            selected_attempt = strdup(attempt);
                            selected_parent = strdup(parent);
                            result = selected_run != NULL && selected_attempt != NULL && selected_parent != NULL;
                        }
                        stop = true;
                    }
                    else if (depth < BUSTER_PARENT_MAX_DEPTH)
                    {
                        char proof_path[PATH_MAX];
                        format_text(proof_path, sizeof(proof_path), "%s/%s.commit", directory, parent);
                        char* proof_arguments[] = { "git", "cat-file", "commit", parent, NULL };
                        int proof_status = 1;
                        char* proof = NULL;
                        size_t proof_length = 0;
                        bool proof_ok = run_capture(proof_arguments, NULL, NULL, 0, -2, &proof_status, &proof, &proof_length) == 0;
                        if (proof_ok && proof_status == 0 && proof != NULL && write_bytes(proof_path, proof, proof_length, false))
                        {
                            char* next_parent = first_parent(proof, proof_length);
                            free(parent);
                            parent = next_parent;
                            result = parent != NULL;
                        }
                        else
                        {
                            stop = true;
                        }
                        free(proof);
                    }
                    else
                    {
                        stop = true;
                    }
                    free(fields);
                }
            }
        }
        if (result && selected_run != NULL && selected_attempt != NULL && selected_parent != NULL)
        {
            result = make_directories(directory);
            for (size_t i = 0; result && i < row_count; i += 1)
            {
                char name[512];
                format_text(name, sizeof(name), "compiler-objects-vector-%s-O3-%s", rows[i], selected_attempt);
                char url[PATH_MAX];
                format_text(url, sizeof(url), "repos/%s/actions/runs/%s/artifacts?name=%s&per_page=2", repository,
                            selected_run, name);
                char* gh_arguments[] = { "timeout", "5s", "gh", "api", url, NULL };
                int gh_status = 1;
                char* artifacts = NULL;
                size_t artifacts_length = 0;
                bool gh_ok = run_capture(gh_arguments, NULL, NULL, 0, -1, &gh_status, &artifacts, &artifacts_length) == 0;
                if (!gh_ok || gh_status != 0 || artifacts == NULL)
                {
                    free(artifacts);
                    continue;
                }
                char* jq_arguments[] = {
                    "jq", "-er", "--arg", "name", name, "--arg", "sha", selected_parent, "--arg", "run",
                    selected_run, (char*)BUSTER_PARENT_JQ_ARTIFACT, NULL
                };
                int jq_status = 1;
                char* fields = NULL;
                size_t fields_length = 0;
                bool jq_ok = run_capture(jq_arguments, NULL, artifacts, artifacts_length, -1, &jq_status, &fields, &fields_length) == 0;
                free(artifacts);
                if (jq_ok && jq_status == 0 && fields != NULL)
                {
                    trim_newlines(fields, &fields_length);
                    char id[256];
                    char digest[256];
                    if (json_field_text(fields, id, sizeof(id), digest, sizeof(digest)) &&
                        valid_digits(id) && valid_digest_field(digest))
                    {
                        char receipt[PATH_MAX];
                        format_text(receipt, sizeof(receipt), "%s/%s", directory, rows[i]);
                        char line[2048];
                        format_text(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\t%s\t%s\n", repository_id,
                                    selected_parent, selected_run, selected_attempt, rows[i], id, digest);
                        if (!write_bytes(receipt, line, strlen(line), false))
                        {
                            result = false;
                        }
                    }
                }
                free(fields);
            }
        }
    }
    free(parent);
    free(selected_run);
    free(selected_attempt);
    free(selected_parent);
    return result;
}

static int ancestor_distance(const char* current, const char* source, const char* directory)
{
    int distance = 0;
    char* active = strdup(current);
    bool ok = active != NULL;
    for (int depth = 1; ok && distance == 0 && depth <= BUSTER_PARENT_MAX_DEPTH; depth += 1)
    {
        ok = valid_hex(active, strlen(active), true);
        if (ok && strcmp(active, source) == 0)
        {
            distance = depth;
        }
        else if (ok && depth < BUSTER_PARENT_MAX_DEPTH)
        {
            char proof_path[PATH_MAX];
            format_text(proof_path, sizeof(proof_path), "%s/%s.commit", directory, active);
            struct stat info;
            bool proof_ok = lstat(proof_path, &info) == 0 && S_ISREG(info.st_mode);
            size_t proof_length = 0;
            char* proof = proof_ok ? read_file_all(proof_path, &proof_length) : NULL;
            if (proof == NULL)
            {
                ok = false;
            }
            else
            {
                char* hash_arguments[] = { "git", "hash-object", "-t", "commit", "--stdin", NULL };
                int hash_status = 1;
                char* hashed = NULL;
                size_t hashed_length = 0;
                bool hash_ok = run_capture(hash_arguments, NULL, proof, proof_length, -1, &hash_status, &hashed, &hashed_length) == 0;
                if (hash_ok && hash_status == 0 && hashed != NULL)
                {
                    trim_newlines(hashed, &hashed_length);
                    ok = strcmp(hashed, active) == 0;
                }
                else
                {
                    ok = false;
                }
                free(hashed);
                char* next = first_parent(proof, proof_length);
                free(proof);
                free(active);
                active = next;
                ok = ok && active != NULL;
            }
        }
        else
        {
            ok = false;
        }
    }
    free(active);
    return distance;
}

static bool verify_archive(const char* path, const char* digest)
{
    char actual[65];
    bool ok = file_digest(path, actual) && strcmp(actual, digest) == 0;
    return ok;
}

static bool sleep_backoff(void)
{
    bool skip = strcmp(download_backoff, "0") == 0 || strcmp(download_backoff, "0s") == 0;
    bool ok = true;
    if (!skip)
    {
        char* arguments[] = { "sleep", download_backoff, NULL };
        ok = run_simple(arguments) == 0;
    }
    return ok;
}

static bool restore_parent(const char* parent)
{
    bool result = false;
    const char* offline = require_env("BUSTER_HOSTED_OFFLINE");
    const char* sanitizer = require_env("BUSTER_SANITIZER");
    const char* repository = require_env("GITHUB_REPOSITORY");
    const char* repository_id = require_env("GITHUB_REPOSITORY_ID");
    const char* run_id = require_env("GITHUB_RUN_ID");
    char receipt[PATH_MAX];
    format_text(receipt, sizeof(receipt), "%s/parent-objects/%s", offline, sanitizer);
    bool receipt_exists = regular_file(receipt);
    const char* optimization = NULL;
    bool optimization_ok = false;
    if (receipt_exists)
    {
        optimization = require_env("BUSTER_SANITIZER_OPTIMIZATION");
        optimization_ok = strcmp(optimization, "3") == 0;
    }
    if (receipt_exists && optimization_ok)
    {
        char* whole = read_file_all(receipt, NULL);
        char* text = whole;
        if (whole != NULL)
        {
            char* newline = strchr(whole, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
        }
        char repo[512];
        char sha[512];
        char run[512];
        char attempt[512];
        char row[512];
        char id[512];
        char digest[512];
        char extra[512];
        bool parsed = text != NULL && parse_receipt(text, repo, sizeof(repo), sha, sizeof(sha), run, sizeof(run),
                                                    attempt, sizeof(attempt), row, sizeof(row), id, sizeof(id),
                                                    digest, sizeof(digest), extra, sizeof(extra));
        free(whole);
        bool valid = parsed && extra[0] == 0 && strcmp(repo, repository_id) == 0 &&
                     valid_hex(sha, strlen(sha), true) && strcmp(row, sanitizer) == 0 &&
                     valid_digits(run) && strcmp(run, run_id) != 0 && valid_digits(attempt) &&
                     valid_digits(id) && valid_digest_field(digest);
        if (valid)
        {
            char proof_directory[PATH_MAX];
            format_text(proof_directory, sizeof(proof_directory), "%s", receipt);
            char* slash = strrchr(proof_directory, '/');
            if (slash != NULL)
            {
                *slash = 0;
            }
            int depth = ancestor_distance(parent, sha, proof_directory);
            if (depth <= 0)
            {
                valid = false;
            }
            char zip_path[PATH_MAX];
            char error_path[PATH_MAX];
            format_text(zip_path, sizeof(zip_path), "%s/parent.zip", root_directory);
            format_text(error_path, sizeof(error_path), "%s/download.err", root_directory);
            bool verified = false;
            for (int attempt_number = 1; valid && attempt_number <= download_attempts && !verified; attempt_number += 1)
            {
                (void)unlink(zip_path);
                (void)unlink(error_path);
                char url[PATH_MAX];
                format_text(url, sizeof(url), "repos/%s/actions/artifacts/%s/zip", repository, id);
                char* arguments[] = { "timeout", download_timeout, "gh", "api", url, NULL };
                int zip_fd = open(zip_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                int error_fd = open(error_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                int status = 1;
                bool fds_ok = zip_fd >= 0 && error_fd >= 0;
                if (fds_ok)
                {
                    status = run_redirected(arguments, NULL, -1, zip_fd, error_fd);
                }
                if (zip_fd >= 0)
                {
                    close(zip_fd);
                }
                if (error_fd >= 0)
                {
                    close(error_fd);
                }
                const char* hex_digest = digest + 7;
                if (fds_ok && status == 0 && verify_archive(zip_path, hex_digest))
                {
                    verified = true;
                }
                else if (fds_ok)
                {
                    long long bytes = 0;
                    struct stat info;
                    if (regular_file(zip_path) && stat(zip_path, &info) == 0)
                    {
                        bytes = (long long)info.st_size;
                    }
                    char reason[1024];
                    reason[0] = 0;
                    struct stat error_info;
                    if (stat(error_path, &error_info) == 0 && error_info.st_size > 0)
                    {
                        char* error_text = read_file_all(error_path, NULL);
                        if (error_text != NULL)
                        {
                            char* newline = strchr(error_text, '\n');
                            if (newline != NULL)
                            {
                                *newline = 0;
                            }
                            format_text(reason, sizeof(reason), "%s", error_text);
                            free(error_text);
                        }
                    }
                    char suffix[1100];
                    if (reason[0] != 0)
                    {
                        format_text(suffix, sizeof(suffix), ": %s", reason);
                    }
                    else
                    {
                        suffix[0] = 0;
                    }
                    if (status == 124)
                    {
                        printf("Parent object archive %s download attempt %d/%d timed out after %s (%lld bytes%s).\n",
                               id, attempt_number, download_attempts, download_timeout, bytes, suffix);
                    }
                    else if (status != 0)
                    {
                        printf("Parent object archive %s download attempt %d/%d failed (exit %d, %lld bytes%s).\n",
                               id, attempt_number, download_attempts, status, bytes, suffix);
                    }
                    else
                    {
                        printf("Parent object archive %s download attempt %d/%d failed SHA-256 verification (%lld bytes).\n",
                               id, attempt_number, download_attempts, bytes);
                    }
                    (void)unlink(zip_path);
                    (void)unlink(error_path);
                    if (attempt_number < download_attempts && !sleep_backoff())
                    {
                        verified = false;
                        valid = false;
                    }
                }
                else
                {
                    valid = false;
                }
            }
            (void)unlink(error_path);
            if (valid && verified)
            {
                char entries_path[PATH_MAX];
                format_text(entries_path, sizeof(entries_path), "%s/entries", root_directory);
                char* unzip_arguments[] = { "unzip", "-Z1", zip_path, NULL };
                int entries_fd = open(entries_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                int entries_status = entries_fd >= 0 ? run_redirected(unzip_arguments, NULL, -1, entries_fd, -1) : 1;
                if (entries_fd >= 0)
                {
                    close(entries_fd);
                }
                struct stat entries_info;
                bool entries_ok = entries_status == 0 && stat(entries_path, &entries_info) == 0 && entries_info.st_size > 0;
                size_t entries_length = 0;
                char* entries = entries_ok ? read_file_all(entries_path, &entries_length) : NULL;
                bool ends_with_newline = entries_length > 0 && entries[entries_length - 1] == '\n';
                bool extracted = entries != NULL && entries_length > 0 && ends_with_newline;
                size_t start = 0;
                for (size_t at = 0; extracted && at < entries_length; at += 1)
                {
                    if (entries[at] == '\n')
                    {
                        size_t length = at - start;
                        char* entry = malloc(length + 1);
                        extracted = entry != NULL;
                        if (extracted)
                        {
                            memcpy(entry, entries + start, length);
                            entry[length] = 0;
                            char restored[PATH_MAX];
                            format_text(restored, sizeof(restored), "%s/restored/%s", root_directory, entry);
                            struct stat existing;
                            bool entry_valid = valid_receipt_path(entry, true) &&
                                               lstat(restored, &existing) != 0 && errno == ENOENT;
                            char parent_path[PATH_MAX];
                            format_text(parent_path, sizeof(parent_path), "%s", restored);
                            char* slash = strrchr(parent_path, '/');
                            if (slash != NULL)
                            {
                                *slash = 0;
                                entry_valid = entry_valid && make_directories(parent_path);
                            }
                            else
                            {
                                entry_valid = false;
                            }
                            if (entry_valid)
                            {
                                int descriptor = open(restored, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                                char* extract_arguments[] = { "unzip", "-p", zip_path, entry, NULL };
                                int extract_status = descriptor >= 0 ? run_redirected(extract_arguments, NULL, -1, descriptor, -1) : 1;
                                if (descriptor >= 0)
                                {
                                    close(descriptor);
                                }
                                if (extract_status != 0)
                                {
                                    entry_valid = false;
                                }
                            }
                            extracted = entry_valid;
                            free(entry);
                        }
                        start = at + 1;
                    }
                }
                free(entries);
                if (extracted)
                {
                    const char* github_env = require_env("GITHUB_ENV");
                    char line[PATH_MAX + 128];
                    format_text(line, sizeof(line), "CCACHE_REMOTE_STORAGE=file:%s/restored @layout=local", root_directory);
                    if (append_line_text(github_env, line))
                    {
                        printf("Using compiler objects from first-parent ancestor %s at distance %d, passing run %s attempt %s, archive %s\n",
                               sha, depth, run, attempt, digest);
                        result = true;
                    }
                }
            }
        }
    }
    return result;
}

static bool cached_download_prepare(const char* directory)
{
    bool result = false;
    bool unavailable = false;
    char tool[PATH_MAX];
    char temporary[PATH_MAX];
    char partial[PATH_MAX];
    char archive[PATH_MAX];
    bool have_tool = cached_download_tool(tool, sizeof(tool), temporary, sizeof(temporary));
    format_text(partial, sizeof(partial), "%s/ccache.partial", directory);
    format_text(archive, sizeof(archive), "%s/ccache.tar.gz", directory);
    if (have_tool)
    {
        char url[PATH_MAX];
        format_text(url, sizeof(url), "https://github.com/ccache/ccache/releases/download/v4.14.4/%s.tar.gz", release_name);
        char* arguments[] = { "timeout", "15s", tool, url, release_digest, partial, NULL };
        int status = run_simple(arguments);
        if (status != 0)
        {
            (void)unlink(partial);
            unavailable = true;
        }
        else if (rename(partial, archive) != 0)
        {
            (void)unlink(partial);
        }
        else
        {
            const char* attempt = require_env("GITHUB_RUN_ATTEMPT");
            result = strcmp(attempt, "1") != 0 || discover(directory);
        }
    }
    else
    {
        (void)unlink(partial);
        unavailable = true;
    }
    if (unavailable)
    {
        puts("The optional object-cache tool is unavailable. Products will use the normal compiler.");
        result = true;
    }
    if (temporary[0] != 0)
    {
        (void)unlink(temporary);
    }
    (void)unlink(partial);
    return result;
}

static bool append_env_line(const char* line)
{
    const char* path = require_env("GITHUB_ENV");
    return append_line_text(path, line);
}

static bool setup_objects(void)
{
    bool result = false;
    const char* event = require_env("GITHUB_EVENT_NAME");
    const char* architecture = require_env("BUSTER_HOST_ARCH");
    const char* sanitizer = require_env("BUSTER_SANITIZER");
    bool allowed = strcmp(architecture, "vector") == 0;
    if (strcmp(event, "merge_group") == 0)
    {
        allowed = allowed && (strcmp(sanitizer, "none") == 0 || strcmp(sanitizer, "address") == 0 ||
                              strcmp(sanitizer, "memory") == 0 || strcmp(sanitizer, "thread") == 0);
    }
    else if (strcmp(event, "pull_request") == 0)
    {
        allowed = allowed && strcmp(sanitizer, "none") == 0;
    }
    else
    {
        allowed = false;
    }
    if (!allowed)
    {
        exit(2);
    }
    if (mkdir(root_directory, 0777) != 0)
    {
        exit(1);
    }
    char launcher_line[PATH_MAX + 128];
    format_text(launcher_line, sizeof(launcher_line), "BUSTER_QUEUE_OBJECT_LAUNCHER=%s", self_executable);
    if (!append_env_line(launcher_line))
    {
        exit(1);
    }
    // A row that builds its own compiler (the drawn linker fuzzer item) reads the launcher directly; hosted products
    // read the QUEUE name and set this one in hosted-product.c, which is the same value.
    format_text(launcher_line, sizeof(launcher_line), "BUSTER_CI_OBJECT_LAUNCHER=%s", self_executable);
    if (!append_env_line(launcher_line))
    {
        exit(1);
    }
    const char* item = require_env("BUSTER_VECTOR_ITEM");
    const char* run_attempt = require_env("GITHUB_RUN_ATTEMPT");
    bool item_one = strcmp(run_attempt, "1") == 0 &&
                    (strcmp(item, "a1") == 0 || strcmp(item, "m1") == 0 || strcmp(item, "t1") == 0 ||
                     strcmp(item, "n1") == 0 || strcmp(item, "fl1") == 0);
    if (!item_one)
    {
        result = true;
    }
    else
    {
        const char* offline = require_env("BUSTER_HOSTED_OFFLINE");
        char archive[PATH_MAX];
        format_text(archive, sizeof(archive), "%s/parent-objects/ccache.tar.gz", offline);
        bool archive_ok = regular_file(archive) && verify_archive(archive, release_digest);
        if (!archive_ok)
        {
            puts("Using the normal compiler without the optional verified object-cache tool.");
            result = true;
        }
        else
        {
            char bin_directory[PATH_MAX];
            char launcher[PATH_MAX];
            format_text(bin_directory, sizeof(bin_directory), "%s/bin", root_directory);
            format_text(launcher, sizeof(launcher), "%s/bin/ccache", root_directory);
            if (mkdir(bin_directory, 0777) != 0)
            {
                exit(1);
            }
            char member_executable[512];
            char member_license[512];
            format_text(member_executable, sizeof(member_executable), "%s/ccache", release_name);
            format_text(member_license, sizeof(member_license), "%s/LICENSE.md", release_name);
            char* tar_arguments[] = {
                "tar", "-xzf", archive, "-C", bin_directory, "--strip-components=1", "--no-same-owner",
                member_executable, member_license, NULL
            };
            int tar_status = run_simple(tar_arguments);
            if (tar_status != 0)
            {
                exit(tar_status);
            }
            char cache_line[PATH_MAX + 128];
            format_text(cache_line, sizeof(cache_line), "BUSTER_PARENT_OBJECT_CACHE=%s", launcher);
            if (!append_env_line(cache_line))
            {
                exit(1);
            }
            const char* github_sha = require_env("GITHUB_SHA");
            char* head_arguments[] = { "git", "rev-parse", "HEAD", NULL };
            int head_status = 1;
            char* head = NULL;
            bool head_ok = capture_text(head_arguments, NULL, &head_status, &head);
            bool sha_matches = head_ok && head_status == 0 && head != NULL && strcmp(head, github_sha) == 0;
            free(head);
            if (!sha_matches)
            {
                exit(1);
            }
            char* diff_arguments[] = { "git", "diff", "--quiet", "HEAD", "--", NULL };
            if (run_simple(diff_arguments) != 0)
            {
                exit(1);
            }
            const char* optimization = require_env("BUSTER_SANITIZER_OPTIMIZATION");
            const char* image_os = require_env("ImageOS");
            const char* image_version = require_env("ImageVersion");
            char identity_path[PATH_MAX];
            format_text(identity_path, sizeof(identity_path), "%s/identity", root_directory);
            FILE* identity = fopen(identity_path, "wb");
            if (identity == NULL)
            {
                exit(1);
            }
            bool identity_ok = fprintf(identity, "format 1\nrow %s O%s\nimage %s %s\n",
                                       sanitizer, optimization, image_os, image_version) > 0;
            if (identity_ok)
            {
                char hosted_product[PATH_MAX];
                char hosted_temporary[PATH_MAX];
                bool hosted_ok = hosted_product_tool(hosted_product, sizeof(hosted_product), hosted_temporary,
                                                     sizeof(hosted_temporary));
                int product_status = 1;
                char* product_text = NULL;
                size_t product_length = 0;
                bool product_ok = hosted_ok &&
                                  run_capture((char*[]){ hosted_product, "toolchain-digest", NULL }, NULL, NULL, 0, -1,
                                              &product_status, &product_text, &product_length) == 0;
                identity_ok = product_ok && product_status == 0 && product_text != NULL && product_length <= SIZE_MAX - 1;
                if (identity_ok)
                {
                    identity_ok = fwrite(product_text, 1, product_length, identity) == product_length;
                }
                free(product_text);
                if (hosted_temporary[0] != 0)
                {
                    (void)unlink(hosted_temporary);
                }
            }
            if (identity_ok)
            {
                char* tree_arguments[] = {
                    "git", "ls-tree", "-r", "HEAD", "--", "build.sh", "CMakeLists.txt", "cmake", "src/buster/tools/codegen",
                    "src/buster/tools/ci/hosted-tools.lock", "src/buster/tools/ci/parent-objects.c", NULL
                };
                int tree_status = 1;
                char* tree_text = NULL;
                size_t tree_length = 0;
                bool tree_ok = run_capture(tree_arguments, NULL, NULL, 0, -1, &tree_status, &tree_text, &tree_length) == 0;
                identity_ok = tree_ok && tree_status == 0 && tree_text != NULL;
                if (identity_ok)
                {
                    identity_ok = fwrite(tree_text, 1, tree_length, identity) == tree_length;
                }
                free(tree_text);
            }
            if (identity_ok)
            {
                char* dpkg_arguments[] = { "dpkg-query", "-W", "-f=${binary:Package} ${Version}\\n", NULL };
                int dpkg_status = 1;
                char* dpkg_text = NULL;
                size_t dpkg_length = 0;
                bool dpkg_ok = run_capture(dpkg_arguments, NULL, NULL, 0, -1, &dpkg_status, &dpkg_text, &dpkg_length) == 0;
                identity_ok = dpkg_ok && dpkg_status == 0 && dpkg_text != NULL;
                if (identity_ok)
                {
                    ParentList lines = { 0 };
                    size_t start = 0;
                    for (size_t at = 0; at <= dpkg_length && identity_ok; at += 1)
                    {
                        if (at == dpkg_length || dpkg_text[at] == '\n')
                        {
                            if (at > start)
                            {
                                identity_ok = append_item(&lines, dpkg_text + start, at - start);
                            }
                            start = at + 1;
                        }
                    }
                    qsort(lines.items, lines.count, sizeof(char*), compare_items);
                    for (size_t i = 0; identity_ok && i < lines.count; i += 1)
                    {
                        identity_ok = fputs(lines.items[i], identity) >= 0 && fputc('\n', identity) != EOF;
                    }
                    free_list(&lines);
                }
                free(dpkg_text);
            }
            identity_ok = fclose(identity) == 0 && identity_ok;
            if (!identity_ok)
            {
                exit(1);
            }
            char local_directory[PATH_MAX];
            format_text(local_directory, sizeof(local_directory), "%s/local", root_directory);
            if (mkdir(local_directory, 0777) != 0)
            {
                exit(1);
            }
            char config_path[PATH_MAX];
            format_text(config_path, sizeof(config_path), "%s/ccache.conf", root_directory);
            if (!write_bytes(config_path, "", 0, false))
            {
                exit(1);
            }
            char line[PATH_MAX + 128];
            format_text(line, sizeof(line), "CCACHE_CONFIGPATH=%s/ccache.conf", root_directory);
            bool env_ok = append_env_line(line);
            format_text(line, sizeof(line), "CCACHE_DIR=%s/local", root_directory);
            env_ok = env_ok && append_env_line(line);
            format_text(line, sizeof(line), "CCACHE_EXTRAFILES=%s/identity", root_directory);
            env_ok = env_ok && append_env_line(line);
            env_ok = env_ok && append_env_line("CCACHE_NODIRECT=1");
            env_ok = env_ok && append_env_line("CCACHE_COMPILERCHECK=content");
            env_ok = env_ok && append_env_line("CCACHE_NOHARDLINK=1");
            env_ok = env_ok && append_env_line("CCACHE_NOFILECLONE=1");
            if (!env_ok)
            {
                exit(1);
            }
            bool parent_ok = false;
            char* parent = git_first_parent("HEAD", &parent_ok);
            if (!parent_ok || parent == NULL)
            {
                free(parent);
                exit(1);
            }
            if (!restore_parent(parent))
            {
                printf("No verified first-parent objects for %s. Compiling locally.\n", parent);
            }
            free(parent);
            result = true;
        }
    }
    return result;
}

static bool publish_objects(void)
{
    const char* event = require_env("GITHUB_EVENT_NAME");
    if (strcmp(event, "merge_group") != 0)
    {
        exit(2);
    }
    char* output_arguments[] = { "./build.sh", "print-output", "--config", "Release", NULL };
    int output_status = 1;
    char* compiler_path = NULL;
    bool output_ok = capture_text(output_arguments, NULL, &output_status, &compiler_path);
    if (!output_ok || output_status != 0 || compiler_path == NULL)
    {
        free(compiler_path);
        exit(1);
    }
    char* first_slash = strrchr(compiler_path, '/');
    if (first_slash == NULL)
    {
        free(compiler_path);
        exit(1);
    }
    *first_slash = 0;
    char* second_slash = strrchr(compiler_path, '/');
    if (second_slash != NULL)
    {
        *second_slash = 0;
    }
    else
    {
        compiler_path[0] = '.';
        compiler_path[1] = 0;
    }
    char tree_path[PATH_MAX];
    format_text(tree_path, sizeof(tree_path), "%s", compiler_path);
    free(compiler_path);
    char cmake_directory[PATH_MAX];
    char objects_directory[PATH_MAX];
    char codegen_directory[PATH_MAX];
    format_text(cmake_directory, sizeof(cmake_directory), "%s/CMakeFiles", tree_path);
    format_text(objects_directory, sizeof(objects_directory), "%s/Release/objects", tree_path);
    format_text(codegen_directory, sizeof(codegen_directory), "%s/Release/codegen", tree_path);
    bool has_objects = directory_exists(objects_directory);
    bool has_codegen = directory_exists(codegen_directory);
    char* find_arguments[28];
    size_t count = 0;
    find_arguments[count++] = "find";
    find_arguments[count++] = cmake_directory;
    if (has_objects)
    {
        find_arguments[count++] = objects_directory;
    }
    if (has_codegen)
    {
        find_arguments[count++] = codegen_directory;
    }
    find_arguments[count++] = "-type";
    find_arguments[count++] = "f";
    find_arguments[count++] = "(";
    find_arguments[count++] = "-path";
    find_arguments[count++] = "*/Release/objects/*.c.o";
    find_arguments[count++] = "-o";
    find_arguments[count++] = "-path";
    find_arguments[count++] = "*/CMakeFiles/buster_*.dir/Release/src/*.c.o";
    find_arguments[count++] = "-o";
    find_arguments[count++] = "-path";
    find_arguments[count++] = "*/Release/codegen/*/part*.o";
    find_arguments[count++] = ")";
    find_arguments[count++] = "-print0";
    find_arguments[count] = NULL;
    int find_status = 1;
    char* found = NULL;
    size_t found_length = 0;
    (void)run_capture(find_arguments, NULL, NULL, 0, -1, &find_status, &found, &found_length);
    ParentList used = { 0 };
    bool list_ok = true;
    for (size_t offset = 0; offset < found_length && list_ok;)
    {
        size_t end = offset;
        while (end < found_length && found[end] != 0)
        {
            end += 1;
        }
        if (end > offset)
        {
            char* path = malloc(end - offset + 1);
            list_ok = path != NULL;
            if (list_ok)
            {
                memcpy(path, found + offset, end - offset);
                path[end - offset] = 0;
                char digest[65];
                list_ok = file_digest(path, digest) && append_string(&used, digest);
                free(path);
            }
        }
        offset = end + 1;
    }
    free(found);
    if (!list_ok)
    {
        free_list(&used);
        exit(1);
    }
    qsort(used.items, used.count, sizeof(char*), compare_items);
    char extracted[PATH_MAX];
    char publish_directory[PATH_MAX];
    format_text(extracted, sizeof(extracted), "%s/extracted", root_directory);
    format_text(publish_directory, sizeof(publish_directory), "%s/publish", root_directory);
    if (mkdir(extracted, 0777) != 0 || mkdir(publish_directory, 0777) != 0)
    {
        free_list(&used);
        exit(1);
    }
    char local_directory[PATH_MAX];
    format_text(local_directory, sizeof(local_directory), "%s/local", root_directory);
    char* local_arguments[] = { "find", local_directory, "-type", "f", "-print0", NULL };
    int local_status = 1;
    char* local_files = NULL;
    size_t local_length = 0;
    (void)run_capture(local_arguments, NULL, NULL, 0, -1, &local_status, &local_files, &local_length);
    size_t prefix_length = strlen(local_directory) + 1;
    char launcher[PATH_MAX];
    format_text(launcher, sizeof(launcher), "%s/bin/ccache", root_directory);
    size_t seen = 0;
    size_t confirmed = 0;
    bool publish_ok = true;
    for (size_t offset = 0; offset < local_length && publish_ok;)
    {
        size_t end = offset;
        while (end < local_length && local_files[end] != 0)
        {
            end += 1;
        }
        if (end > offset && end - offset > prefix_length && memcmp(local_files + offset, local_directory, strlen(local_directory)) == 0)
        {
            char* record = malloc(end - offset + 1);
            publish_ok = record != NULL;
            if (publish_ok)
            {
                memcpy(record, local_files + offset, end - offset);
                record[end - offset] = 0;
                const char* relative = record + prefix_length;
                if (valid_receipt_path(relative, false))
                {
                    seen += 1;
                    char result_path[PATH_MAX];
                    format_text(result_path, sizeof(result_path), "%s/ccache-result.o", extracted);
                    (void)unlink(result_path);
                    char* extract_arguments[] = { launcher, "--extract-result", record, NULL };
                    int extract_status = run_redirected(extract_arguments, extracted, -1, -1, -1);
                    char digest[65];
                    publish_ok = extract_status == 0 && file_digest(result_path, digest);
                    if (publish_ok)
                    {
                        bool used_digest = false;
                        size_t low = 0;
                        size_t high = used.count;
                        while (low < high)
                        {
                            size_t middle = low + (high - low) / 2;
                            int order = strcmp(used.items[middle], digest);
                            if (order == 0)
                            {
                                used_digest = true;
                                low = high;
                            }
                            else if (order < 0)
                            {
                                low = middle + 1;
                            }
                            else
                            {
                                high = middle;
                            }
                        }
                        if (used_digest)
                        {
                            char target[PATH_MAX];
                            format_text(target, sizeof(target), "%s/publish/%s", root_directory, relative);
                            char* install_arguments[] = { "install", "-D", "-m", "644", "--", record, target, NULL };
                            publish_ok = run_simple(install_arguments) == 0;
                            confirmed += publish_ok ? 1 : 0;
                        }
                    }
                }
                free(record);
            }
        }
        offset = end + 1;
    }
    free(local_files);
    free_list(&used);
    if (publish_ok)
    {
        char* stats_arguments[] = { launcher, "--show-stats", NULL };
        publish_ok = run_simple(stats_arguments) == 0;
    }
    if (publish_ok)
    {
        printf("Confirmed %d of %d cache records against the product objects.\n", (int)confirmed, (int)seen);
        if (confirmed > 0)
        {
            const char* outputs = require_env("GITHUB_OUTPUT");
            publish_ok = append_line_text(outputs, "objects=true");
        }
    }
    return publish_ok;
}

static bool prepare_objects(const char* directory)
{
    bool result = false;
    if (make_directories(directory))
    {
        result = cached_download_prepare(directory);
    }
    return result;
}

static bool self_path(void)
{
    bool ok = realpath("/proc/self/exe", self_executable) != NULL;
    return ok;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc >= 2 && argv[1][0] == '/')
    {
        const char* cache = getenv("BUSTER_PARENT_OBJECT_CACHE");
        if (cache != NULL && cache[0] != 0)
        {
            char** arguments = calloc((size_t)argc + 1, sizeof(char*));
            bool ok = arguments != NULL;
            if (ok)
            {
                arguments[0] = (char*)cache;
                for (int i = 1; i < argc; i += 1)
                {
                    arguments[i] = argv[i];
                }
                arguments[argc] = NULL;
                execvp(arguments[0], arguments);
                result = errno == ENOENT ? 127 : 126;
                free(arguments);
            }
            else
            {
                result = 1;
            }
        }
        else
        {
            execvp(argv[1], argv + 1);
            result = errno == ENOENT ? 127 : 126;
        }
    }
    else if (argc == 2 || argc == 3)
    {
        const char* temp = getenv("RUNNER_TEMP");
        if (temp == NULL || temp[0] == 0)
        {
            result = 1;
        }
        else
        {
            format_text(root_directory, sizeof(root_directory), "%s/parent-objects", temp);
            load_configuration();
            bool ok = self_path();
            if (!ok)
            {
                result = 1;
            }
            else if (strcmp(argv[1], "prepare") == 0 && argc == 3)
            {
                result = prepare_objects(argv[2]) ? 0 : 1;
            }
            else if (strcmp(argv[1], "setup") == 0 && argc == 2)
            {
                result = setup_objects() ? 0 : 1;
            }
            else if (strcmp(argv[1], "publish") == 0 && argc == 2)
            {
                result = publish_objects() ? 0 : 1;
            }
            else
            {
                fputs("usage: parent-objects prepare DIRECTORY | setup | publish\n", stderr);
                result = 2;
            }
        }
    }
    else
    {
        fputs("usage: parent-objects prepare DIRECTORY | setup | publish\n", stderr);
        result = 2;
    }
    return result;
}
