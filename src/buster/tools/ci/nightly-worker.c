// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The Actions API and Git glue of main's nightly measurements (#1207; docs/ci.md, "Nightly main measurements").
// jq turns API responses into the facts src/buster/tools/ci/nightly.c reads; every decision is the C tool's. Hosted
// runners only.
//   nightly-worker evidence DIRECTORY
//   nightly-worker coverage DIRECTORY
//   nightly-worker stale DIRECTORY
//   nightly-worker record DIRECTORY
//   nightly-worker coordinate DIRECTORY --phase prepare|window --mode run|dry-run
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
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
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_NIGHTLY_WORKFLOW_FILE ".github/workflows/9700x.yml"

static char repository_name[128];
static char work_directory[PATH_MAX];
static char gh_command[PATH_MAX];
static char tool_path[PATH_MAX];
static char source_root[PATH_MAX];
static char main_head[64];
static long long earlier_states;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("nightly-worker: path or command too long\n", stderr);
        exit(1);
    }
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            va_list copy;
            va_start(copy, format);
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
            va_end(copy);
        }
    }
    return result;
}

static void fail_status(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("nightly-worker: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int wait_for(pid_t child)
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

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static bool remove_tree_path(const char* path)
{
    struct stat info;
    bool ok = lstat(path, &info) != 0 && errno == ENOENT;
    if (!ok)
    {
        ok = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return ok;
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static char* read_file_data(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        size_t capacity = 4096;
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

static bool write_data(const char* path, const char* data, size_t length, bool append)
{
    int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    int descriptor = open(path, flags, 0666);
    bool ok = descriptor >= 0;
    size_t offset = 0;
    while (ok && offset < length)
    {
        ssize_t written = write(descriptor, data + offset, length - offset);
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
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static bool write_text(const char* path, const char* text, bool append)
{
    return write_data(path, text, strlen(text), append);
}

static void trim_newlines(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
        text[*length] = 0;
    }
}

static int run_argv_io(char** arguments, const char* cwd, const char* stdin_path, const char* stdout_path, bool append, const char* stderr_path)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdin_path != NULL)
        {
            int descriptor = open(stdin_path, O_RDONLY);
            ok = descriptor >= 0 && dup2(descriptor, STDIN_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && stdout_path != NULL)
        {
            int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
            int descriptor = open(stdout_path, flags, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && stderr_path != NULL)
        {
            int descriptor = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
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
        result = wait_for(child);
    }
    return result;
}

static int run_argv(char** arguments, const char* cwd, const char* stdin_path, const char* stdout_path)
{
    return run_argv_io(arguments, cwd, stdin_path, stdout_path, false, NULL);
}

static int run_argv_append(char** arguments, const char* cwd, const char* stdout_path, bool stdout_append, const char* stderr_path, bool stderr_append)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_path != NULL)
        {
            int flags = O_WRONLY | O_CREAT | (stdout_append ? O_APPEND : O_TRUNC);
            int descriptor = open(stdout_path, flags, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && stderr_path != NULL)
        {
            int flags = O_WRONLY | O_CREAT | (stderr_append ? O_APPEND : O_TRUNC);
            int descriptor = open(stderr_path, flags, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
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
        result = wait_for(child);
    }
    return result;
}

static char* base64_encode(const char* data, size_t length)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t capacity = ((length + 2) / 3) * 4 + 1;
    char* result = malloc(capacity);
    size_t at = 0;
    for (size_t i = 0; result != NULL && i < length; i += 3)
    {
        unsigned int value = (unsigned char)data[i] << 16;
        if (i + 1 < length)
        {
            value |= (unsigned char)data[i + 1] << 8;
        }
        if (i + 2 < length)
        {
            value |= (unsigned char)data[i + 2];
        }
        result[at++] = alphabet[(value >> 18) & 63];
        result[at++] = alphabet[(value >> 12) & 63];
        result[at++] = i + 1 < length ? alphabet[(value >> 6) & 63] : '=';
        result[at++] = i + 2 < length ? alphabet[value & 63] : '=';
    }
    if (result != NULL)
    {
        result[at] = 0;
    }
    return result;
}

static char* capture_argv_data(char** arguments, const char* cwd, const void* input, size_t input_length, int stderr_mode,
                               int* status_out, size_t* length_out)
{
    int descriptors[2];
    char* data = NULL;
    int status = 1;
    size_t length = 0;
    if (pipe(descriptors) == 0)
    {
        int input_fd = -1;
        bool input_ready = true;
        if (input != NULL)
        {
            input_fd = (int)memfd_create("nightly-worker-input", MFD_CLOEXEC);
            input_ready = input_fd >= 0;
            if (input_ready)
            {
                size_t offset = 0;
                while (input_ready && offset < input_length)
                {
                    ssize_t written = write(input_fd, (const char*)input + offset, input_length - offset);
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
                        input_ready = false;
                    }
                }
                input_ready = input_ready && lseek(input_fd, 0, SEEK_SET) == 0;
            }
        }
        pid_t child = input_ready ? fork() : -1;
        if (child == 0)
        {
            close(descriptors[0]);
            bool ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
            close(descriptors[1]);
            if (ok && input_fd >= 0)
            {
                ok = dup2(input_fd, STDIN_FILENO) >= 0;
            }
            if (input_fd >= 0)
            {
                close(input_fd);
            }
            if (ok && stderr_mode == 1)
            {
                int descriptor = open("/dev/null", O_WRONLY);
                ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
            }
            else if (ok && stderr_mode == 2)
            {
                ok = dup2(STDOUT_FILENO, STDERR_FILENO) >= 0;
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
        if (input_fd >= 0)
        {
            close(input_fd);
        }
        close(descriptors[1]);
        if (child > 0)
        {
            size_t capacity = 4096;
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
            status = wait_for(child);
        }
        close(descriptors[0]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static char* capture_argv(char** arguments, const char* cwd, const char* stdin_path, int stderr_mode, int* status_out)
{
    char* data = NULL;
    size_t length = 0;
    if (stdin_path != NULL)
    {
        size_t input_length = 0;
        char* input = read_file_data(stdin_path, &input_length);
        if (input != NULL)
        {
            data = capture_argv_data(arguments, cwd, input, input_length, stderr_mode, status_out, &length);
        }
        else
        {
            int descriptors[2];
            int status = 1;
            if (pipe(descriptors) == 0)
            {
                close(descriptors[0]);
                close(descriptors[1]);
            }
            data = capture_argv_data(arguments, cwd, "", 0, stderr_mode, &status, &length);
            if (status_out != NULL)
            {
                *status_out = status;
            }
        }
        free(input);
    }
    else
    {
        data = capture_argv_data(arguments, cwd, NULL, 0, stderr_mode, status_out, &length);
    }
    if (data != NULL)
    {
        trim_newlines(data, &length);
    }
    return data;
}



static bool valid_sha(const char* value)
{
    bool valid = strlen(value) == 40;
    for (size_t i = 0; valid && i < 40; i += 1)
    {
        valid = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    return valid;
}

static bool text_has_line(const char* text, const char* line)
{
    bool found = false;
    size_t length = strlen(text);
    size_t target = strlen(line);
    size_t offset = 0;
    while (!found && offset < length)
    {
        size_t end = offset;
        while (end < length && text[end] != '\n')
        {
            end += 1;
        }
        found = end - offset == target && memcmp(text + offset, line, target) == 0;
        offset = end < length ? end + 1 : end;
    }
    return found;
}

static char* now_value(void)
{
    const char* setting = getenv("NIGHTLY_NOW");
    char* result = NULL;
    if (setting != NULL && setting[0] != 0)
    {
        result = format_alloc("%s", setting);
    }
    else
    {
        char* date_args[] = { "date", "+%s", NULL };
        int status = 1;
        result = capture_argv(date_args, NULL, NULL, 0, &status);
        if (status != 0 || result == NULL)
        {
            free(result);
            fail_status("can't read the clock");
        }
        size_t length = strlen(result);
        trim_newlines(result, &length);
    }
    return result;
}

static long long now_number(void)
{
    char* value = now_value();
    long long number = strtoll(value, NULL, 10);
    free(value);
    return number;
}

static void append_output(const char* key, const char* value)
{
    const char* path = getenv("GITHUB_OUTPUT");
    if (path == NULL || path[0] == 0)
    {
        fail_status("GITHUB_OUTPUT is required");
    }
    char* line = format_alloc("%s=%s\n", key, value);
    if (line == NULL || !write_data(path, line, strlen(line), true))
    {
        free(line);
        fail_status("can't write GITHUB_OUTPUT");
    }
    free(line);
}

static void append_line_fmt(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* line = length >= 0 ? malloc((size_t)length + 1) : NULL;
    if (line == NULL)
    {
        fail_status("out of memory");
    }
    va_list copy;
    va_start(copy, format);
    (void)vsnprintf(line, (size_t)length + 1, format, copy);
    va_end(copy);
    if (!write_data(path, line, (size_t)length, true))
    {
        free(line);
        fail_status("can't append to %s", path);
    }
    free(line);
}

static void append_summary(const char* text, size_t length)
{
    const char* path = getenv("GITHUB_STEP_SUMMARY");
    if (path != NULL && path[0] != 0)
    {
        if (!write_data(path, text, length, true))
        {
            fail_status("can't write GITHUB_STEP_SUMMARY");
        }
    }
}



// The API response body, only from a call that succeeded.


static const char* const runs_facts_filter =
    ".workflow_runs[]? | [\"run\", .id, .run_attempt, .event, .status, (.conclusion // \"-\"), .head_sha, (.path // \"-\"), "
    "((.head_branch // \"-\")[0:60]), (.created_at | fromdateiso8601), (.updated_at | fromdateiso8601), "
    "(.head_repository.id // 0), ((.display_title // \"-\") | if startswith(\"Nightly \") then .[0:200] else .[0:40] end)] | @tsv";

static const char* const jobs_facts_filter =
    ".jobs[]? | [\"job\", $run, .status, (.conclusion // \"-\"), .name] | @tsv";

static bool runs_facts_file(const char* json_path, const char* output_path, bool append)
{
    char* arguments[] = { "jq", "-r", (char*)runs_facts_filter, (char*)json_path, NULL };
    int status = run_argv_io(arguments, NULL, NULL, output_path, append, NULL);
    return status == 0;
}

static bool jobs_facts_file(const char* json_path, const char* run, const char* output_path, bool append)
{
    char* arguments[] = { "jq", "-r", "--arg", "run", (char*)run, (char*)jobs_facts_filter, (char*)json_path, NULL };
    int status = run_argv_io(arguments, NULL, NULL, output_path, append, NULL);
    return status == 0;
}

static bool jobs_facts_data(const char* data, size_t length, const char* run, const char* output_path)
{
    char* arguments[] = { "jq", "-r", "--arg", "run", (char*)run, (char*)jobs_facts_filter, NULL };
    int status = 1;
    size_t output_length = 0;
    char* output = capture_argv_data(arguments, NULL, data, length, 0, &status, &output_length);
    bool ok = status == 0 && output != NULL && write_data(output_path, output, output_length, false);
    free(output);
    return ok;
}

static bool fetch_jobs(const char* run, const char* output_path)
{
    (void)write_data(output_path, "", 0, false);
    char pages[PATH_MAX];
    format_text(pages, sizeof(pages), "%s/job-pages.json", work_directory);
    char endpoint[512];
    format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/jobs?per_page=100&filter=latest", repository_name, run);
    char* gh_arguments[] = { gh_command, "api", "--paginate", endpoint, NULL };
    bool result = false;
    if (run_argv(gh_arguments, NULL, NULL, pages) == 0)
    {
        char* validation_arguments[] = {
            "jq", "-e", "-s", "--argjson", "run", (char*)run,
            "def whole($limit): type == \"number\" and . >= 0 and . <= $limit and . == floor;\n"
            "def id: whole(9007199254740991) and . > 0;\n"
            "if length > 0 and all(.[];\n"
            "    type == \"object\" and (.total_count | whole(65536)) and\n"
            "    (.jobs | type == \"array\" and length <= 100) and\n"
            "    all(.jobs[]; type == \"object\" and (.id | id) and .run_id == $run and\n"
            "        (.name | type == \"string\") and (.status | type == \"string\") and\n"
            "        has(\"conclusion\") and (.conclusion == null or (.conclusion | type == \"string\")))) then\n"
            "    .[0].total_count as $expected | [.[].jobs[]] as $jobs |\n"
            "    if all(.[]; .total_count == $expected) and ($jobs | length) == $expected and\n"
            "        ($jobs | map(.id) | unique | length) == $expected then true\n"
            "    else error(\"incomplete or inconsistent nightly job pages\") end\n"
            "else error(\"malformed nightly job pages\") end",
            pages, NULL
        };
        if (run_argv_io(validation_arguments, NULL, NULL, "/dev/null", false, NULL) == 0)
        {
            result = jobs_facts_file(pages, run, output_path, false);
        }
    }
    return result;
}

static bool fetch_campaign_jobs(const char* run, const char* attempt, const char* output_path)
{
    (void)write_data(output_path, "", 0, false);
    char accumulator[PATH_MAX];
    char page_path[PATH_MAX];
    format_text(accumulator, sizeof(accumulator), "%s/campaign-jobs.json", work_directory);
    format_text(page_path, sizeof(page_path), "%s/campaign-jobs-page.json", work_directory);
    bool attempt_valid = attempt[0] >= '1' && attempt[0] <= '9';
    long long attempt_number = 0;
    for (size_t i = 0; attempt_valid && attempt[i] != 0; i += 1)
    {
        attempt_valid = attempt[i] >= '0' && attempt[i] <= '9';
    }
    if (attempt_valid)
    {
        attempt_number = strtoll(attempt, NULL, 10);
    }
    bool ok = attempt_valid && attempt_number >= 1 && attempt_number <= 100;
    if (ok && !write_data(accumulator, "", 0, false))
    {
        ok = false;
    }
    long long received = 0;
    for (long long page = 1; ok && page <= 10; page += 1)
    {
        char endpoint[512];
        format_text(endpoint, sizeof(endpoint),
                    "repos/%s/actions/runs/%s/jobs?per_page=100&filter=all&page=%lld",
                    repository_name, run, page);
        char* gh_arguments[] = { gh_command, "api", endpoint, NULL };
        if (run_argv(gh_arguments, NULL, NULL, page_path) != 0)
        {
            ok = false;
            break;
        }
        char* page_check[] = {
            "jq", "-e",
            "(.jobs | type == \"array\" and length <= 100) and "
            "(.total_count | type == \"number\" and . >= 0 and . <= 1000 and floor == .)",
            page_path, NULL
        };
        if (run_argv_io(page_check, NULL, NULL, "/dev/null", false, NULL) != 0)
        {
            ok = false;
            break;
        }
        char* total_args[] = { "jq", "-r", ".total_count", page_path, NULL };
        char* count_args[] = { "jq", ".jobs | length", page_path, NULL };
        int total_status = 1;
        int count_status = 1;
        char* total_text = capture_argv(total_args, NULL, NULL, 0, &total_status);
        char* count_text = capture_argv(count_args, NULL, NULL, 0, &count_status);
        if (total_status != 0 || count_status != 0 || total_text == NULL || count_text == NULL)
        {
            free(total_text);
            free(count_text);
            ok = false;
            break;
        }
        long long total = strtoll(total_text, NULL, 10);
        long long count = strtoll(count_text, NULL, 10);
        free(total_text);
        free(count_text);
        received += count;
        size_t page_length = 0;
        char* page_data = read_file_data(page_path, &page_length);
        if (page_data == NULL || !write_data(accumulator, page_data, page_length, true) ||
            !write_data(accumulator, "\n", 1, true))
        {
            free(page_data);
            ok = false;
            break;
        }
        free(page_data);
        if (received >= total || count < 100)
        {
            break;
        }
    }
    if (ok)
    {
        char* validation_arguments[] = {
            "jq", "-e", "-s", "--argjson", "run", (char*)run, "--argjson", "attempt", (char*)attempt,
            "def whole($limit): type == \"number\" and . >= 0 and . <= $limit and . == floor;\n"
            "def id: whole(9007199254740991) and . > 0;\n"
            "length > 0 and length <= 10 and\n"
            "all(.[]; type == \"object\" and (.jobs | type == \"array\" and length <= 100) and (.total_count | whole(1000))) and\n"
            "([.[].total_count] | unique | length) == 1 and\n"
            "([.[].jobs[]] | length) == .[0].total_count and\n"
            "all(.[].jobs[]; type == \"object\" and .run_id == $run and (.run_attempt | whole($attempt) and . >= 1) and\n"
            "    (.id | id) and (.name | type == \"string\") and (.status | type == \"string\") and\n"
            "    has(\"conclusion\") and (.conclusion == null or (.conclusion | type == \"string\"))) and\n"
            "([.[].jobs[].id] | length == (unique | length))",
            accumulator, NULL
        };
        ok = run_argv_io(validation_arguments, NULL, NULL, "/dev/null", false, NULL) == 0;
    }
    if (ok)
    {
        char* normalize_args[] = {
            "jq", "-s",
            "{jobs: ([.[].jobs[]] | group_by(.name) | [.[] | (map(.run_attempt) | max) as $latest | .[] | select(.run_attempt == $latest)])} | "
            "if (.jobs | length) == (.jobs | map(.name) | unique | length) then . else error(\"duplicate latest campaign job\") end",
            accumulator, NULL
        };
        int normalize_status = 1;
        size_t normalize_length = 0;
        char* normalized = capture_argv_data(normalize_args, NULL, NULL, 0, 1, &normalize_status, &normalize_length);
        ok = normalize_status == 0 && normalized != NULL &&
             jobs_facts_data(normalized, normalize_length, run, output_path);
        free(normalized);
    }
    return ok;
}

static bool extract_member_limit(const char* archive, const char* member, const char* destination, size_t limit)
{
    char* arguments[] = { "unzip", "-p", (char*)archive, (char*)member, NULL };
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = -1;
    if (ok)
    {
        child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            if (dup2(descriptors[1], STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            close(descriptors[1]);
            int error_fd = open("/dev/null", O_WRONLY);
            if (error_fd >= 0)
            {
                dup2(error_fd, STDERR_FILENO);
                close(error_fd);
            }
            execvp(arguments[0], arguments);
            _exit(127);
        }
        close(descriptors[1]);
    }
    int output = child > 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    size_t total = 0;
    ok = child > 0 && output >= 0;
    char buffer[8192];
    while (ok && total < limit)
    {
        size_t want = limit - total < sizeof(buffer) ? limit - total : sizeof(buffer);
        ssize_t got = read(descriptors[0], buffer, want);
        if (got > 0)
        {
            if (write(output, buffer, (size_t)got) != got)
            {
                ok = false;
            }
            total += (size_t)got;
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
    if (ok)
    {
        close(descriptors[0]);
    }
    if (output >= 0)
    {
        ok = close(output) == 0 && ok;
    }
    if (child > 0)
    {
        (void)wait_for(child);
    }
    bool result = ok && total > 0;
    if (!result)
    {
        unlink(destination);
    }
    return result;
}

static bool fetch_record(const char* run, const char* attempt, const char* destination)
{
    unlink(destination);
    char endpoint[512];
    format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/artifacts?name=coverage-record-%s&per_page=10",
                repository_name, run, attempt);
    char* list_arguments[] = { gh_command, "api", endpoint, NULL };
    int list_status = 1;
    char* listing = capture_argv(list_arguments, NULL, NULL, 0, &list_status);
    bool result = list_status == 0 && listing != NULL;
    char id[64] = { 0 };
    if (result)
    {
        char* id_arguments[] = {
            "jq", "-r", "[.artifacts[]? | select(.expired == false)] | first | .id // empty", NULL
        };
        int id_status = 1;
        size_t id_length = 0;
        char* id_text = capture_argv_data(id_arguments, NULL, listing, strlen(listing), 0, &id_status, &id_length);
        if (id_status != 0 || id_text == NULL)
        {
            result = false;
        }
        else
        {
            size_t trimmed = strlen(id_text);
            trim_newlines(id_text, &trimmed);
            format_text(id, sizeof(id), "%s", id_text);
        }
        free(id_text);
    }
    free(listing);
    if (result && id[0] >= '1' && id[0] <= '9')
    {
        bool digits = true;
        for (size_t i = 0; digits && id[i] != 0; i += 1)
        {
            digits = id[i] >= '0' && id[i] <= '9';
        }
        result = digits;
        if (result)
        {
            char zip_path[PATH_MAX];
            format_text(zip_path, sizeof(zip_path), "%s/record.zip", work_directory);
            char zip_endpoint[512];
            format_text(zip_endpoint, sizeof(zip_endpoint), "repos/%s/actions/artifacts/%s/zip", repository_name, id);
            char* zip_arguments[] = { gh_command, "api", zip_endpoint, NULL };
            if (run_argv(zip_arguments, NULL, NULL, zip_path) != 0)
            {
                result = false;
            }
            else
            {
                // A published record that can't be read stays there, empty: the harvest tells it from none (#5838).
                result = extract_member_limit(zip_path, "record.tsv", destination, 65536) || write_data(destination, "", 0, false);
            }
        }
    }
    else if (result)
    {
        result = true;
    }
    return result;
}

static bool fetch_main(const char* history, const char* filter)
{
    struct stat info;
    bool ok = true;
    if (stat(history, &info) != 0 || !S_ISDIR(info.st_mode))
    {
        char* init_arguments[] = { "git", "init", "-q", "--bare", (char*)history, NULL };
        ok = run_argv(init_arguments, NULL, NULL, NULL) == 0;
        if (ok)
        {
            const char* remote_setting = getenv("NIGHTLY_REMOTE");
            char remote[512];
            if (remote_setting != NULL && remote_setting[0] != 0)
            {
                format_text(remote, sizeof(remote), "%s", remote_setting);
            }
            else
            {
                format_text(remote, sizeof(remote), "https://github.com/%s.git", repository_name);
            }
            char* remote_arguments[] = { "git", "-C", (char*)history, "remote", "add", "origin", remote, NULL };
            ok = run_argv(remote_arguments, NULL, NULL, NULL) == 0;
        }
    }
    if (ok)
    {
        char filter_argument[128];
        format_text(filter_argument, sizeof(filter_argument), "--filter=%s", filter);
        char* fetch_arguments[] = {
            "git", "-C", (char*)history, "fetch", "-q", "--no-tags", filter_argument, "origin",
            "+refs/heads/main:refs/heads/main", NULL
        };
        ok = run_argv(fetch_arguments, NULL, NULL, NULL) == 0;
    }
    return ok;
}

static char* tsv_field(const char* line, int index)
{
    const char* start = line;
    int current = 0;
    while (current < index && start != NULL)
    {
        const char* tab = strchr(start, '\t');
        if (tab == NULL)
        {
            start = NULL;
        }
        else
        {
            start = tab + 1;
        }
        current += 1;
    }
    return start != NULL ? format_alloc("%.*s", (int)strcspn(start, "\t\n"), start) : format_alloc("%s", "");
}

static char* line_first_field(const char* text, const char* key)
{
    char* result = NULL;
    size_t length = strlen(text);
    size_t offset = 0;
    while (result == NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && text[end] != '\n')
        {
            end += 1;
        }
        const char* line = text + offset;
        size_t line_length = end - offset;
        size_t key_length = strlen(key);
        if (line_length > key_length + 1 && memcmp(line, key, key_length) == 0 && line[key_length] == '\t')
        {
            result = format_alloc("%.*s", (int)(line_length - key_length - 1), line + key_length + 1);
        }
        offset = end < length ? end + 1 : end;
    }
    return result != NULL ? result : format_alloc("%s", "");
}

static bool file_has_line(const char* path, const char* prefix, bool exact)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    bool found = false;
    size_t offset = 0;
    while (!found && data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t line_length = end - offset;
        if (exact)
        {
            found = line_length == strlen(prefix) && memcmp(data + offset, prefix, line_length) == 0;
        }
        else
        {
            found = line_length >= strlen(prefix) && memcmp(data + offset, prefix, strlen(prefix)) == 0;
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    return found;
}

static bool coverage_format_line(const char* path)
{
    return file_has_line(path, "format\tbuster-coverage-record-2", true) ||
           file_has_line(path, "format\tbuster-coverage-record-3", true);
}

static void fetch_top_level(const char* event, const char* commit, const char* run)
{
    char scope[32] = "full";
    char hosted[32] = "run";
    char hosted_source[128] = { 0 };
    char native[32] = "run";
    char native_source[128] = { 0 };
    char measurement[32] = "run";
    char measurement_source[128] = { 0 };
    char hardware[32] = "admit";
    char reason[64] = "admitted";
    char retired[16] = "false";
    char notes[2048] = { 0 };
    char window_start[64] = { 0 };
    char window_deadline[64] = { 0 };
    char window_override[16] = "false";
    const char* nightly_mode = getenv("EVIDENCE_NIGHTLY");
    bool nightly_on = nightly_mode != NULL && strcmp(nightly_mode, "on") == 0;
    if (strcmp(event, "pull_request") == 0)
    {
        format_text(scope, sizeof(scope), "plain");
        format_text(native, sizeof(native), "-");
        format_text(measurement, sizeof(measurement), "-");
        format_text(hardware, sizeof(hardware), "skip");
        format_text(reason, sizeof(reason), "pull-request");
    }
    else if (strcmp(event, "push") == 0)
    {
        if (nightly_on)
        {
            format_text(scope, sizeof(scope), "plain");
            format_text(native, sizeof(native), "-");
            format_text(measurement, sizeof(measurement), "-");
            format_text(hardware, sizeof(hardware), "skip");
            format_text(reason, sizeof(reason), "deferred");
            format_text(notes, sizeof(notes),
                        "the nightly mode runs a push's plain rows only; its sanitizer rows and fuzzing run on the nightly snapshot, and its native correctness and measurements in the 02:00-08:00 Europe/Madrid window");
        }
    }
    else if (strcmp(event, "merge_group") == 0)
    {
        format_text(scope, sizeof(scope), "full");
        format_text(native, sizeof(native), "-");
        format_text(measurement, sizeof(measurement), "-");
        format_text(hardware, sizeof(hardware), "skip");
        format_text(reason, sizeof(reason), "merge-group");
        format_text(notes, sizeof(notes),
                    "a merge-queue candidate runs every hosted row, the vector pool and the fuzz campaigns; its native correctness and measurements are its first-parent state's, in the 02:00-08:00 Europe/Madrid window");
    }
    else if (strcmp(event, "schedule") == 0)
    {
        if (nightly_on)
        {
            format_text(retired, sizeof(retired), "true");
            format_text(hosted, sizeof(hosted), "none");
            format_text(hardware, sizeof(hardware), "skip");
            format_text(reason, sizeof(reason), "retired");
            format_text(notes, sizeof(notes),
                        "the nightly mode retired the daily run: its comprehensive measurements are the nightly snapshot's");
        }
    }
    else if (strcmp(event, "workflow_dispatch") == 0)
    {
        const char* purpose_setting = getenv("EVIDENCE_PURPOSE");
        char purpose[32];
        format_text(purpose, sizeof(purpose), "%s", purpose_setting != NULL && purpose_setting[0] != 0 ? purpose_setting : "full");
        if (strcmp(purpose, "full") != 0 && strcmp(purpose, "backlog") != 0 && strcmp(purpose, "snapshot") != 0)
        {
            printf("::error::unknown dispatch purpose %s\n", purpose);
            exit(1);
        }
        if (strcmp(purpose, "backlog") == 0 || strcmp(purpose, "snapshot") == 0)
        {
            char history[PATH_MAX];
            format_text(history, sizeof(history), "%s/history.git", work_directory);
            if (!fetch_main(history, "tree:0"))
            {
                exit(1);
            }
            const char* snapshot_setting = getenv("EVIDENCE_SNAPSHOT");
            char snapshot[64];
            format_text(snapshot, sizeof(snapshot), "%s", snapshot_setting != NULL ? snapshot_setting : "");
            if (snapshot[0] == 0)
            {
                char* rev_arguments[] = { "git", "-C", history, "rev-parse", "main", NULL };
                int rev_status = 1;
                char* rev_text = capture_argv(rev_arguments, NULL, NULL, 0, &rev_status);
                if (rev_status == 0 && rev_text != NULL)
                {
                    format_text(snapshot, sizeof(snapshot), "%s", rev_text);
                }
                free(rev_text);
            }
            bool first_parent = valid_sha(snapshot);
            if (first_parent)
            {
                char* list_main[] = { "git", "-C", history, "rev-list", "--first-parent", "main", NULL };
                char* list_snapshot[] = { "git", "-C", history, "rev-list", "--first-parent", snapshot, NULL };
                int status1 = 1;
                int status2 = 1;
                char* revisions_main = capture_argv(list_main, NULL, NULL, 0, &status1);
                char* revisions_snapshot = status1 == 0 ? capture_argv(list_snapshot, NULL, NULL, 0, &status2) : NULL;
                first_parent = status1 == 0 && revisions_main != NULL && text_has_line(revisions_main, snapshot) &&
                               status2 == 0 && revisions_snapshot != NULL && text_has_line(revisions_snapshot, commit);
                free(revisions_main);
                free(revisions_snapshot);
            }
            if (!first_parent)
            {
                printf("::error title=Nightly dispatch::%s is not a first-parent state of main at or before %s\n",
                       commit, snapshot[0] != 0 ? snapshot : "main");
                exit(1);
            }
            format_text(scope, sizeof(scope), "plain");
            char now_text[64];
            char* now_value_text = now_value();
            format_text(now_text, sizeof(now_text), "%s", now_value_text);
            free(now_value_text);
            char* times_arguments[] = { tool_path, "window-times", "--now", now_text, NULL };
            int times_status = 1;
            char* times = capture_argv(times_arguments, NULL, NULL, 0, &times_status);
            if (times_status != 0 || times == NULL)
            {
                free(times);
                exit(1);
            }
            char* start_field = line_first_field(times, "start");
            char* deadline_field = line_first_field(times, "deadline");
            format_text(window_start, sizeof(window_start), "%s", start_field);
            format_text(window_deadline, sizeof(window_deadline), "%s", deadline_field);
            free(start_field);
            free(deadline_field);
            const char* hardware_setting = getenv("EVIDENCE_HARDWARE");
            const char* hardware_choice = hardware_setting != NULL && hardware_setting[0] != 0 ? hardware_setting : "admit";
            if (strcmp(hardware_choice, "defer") == 0)
            {
                if (strcmp(purpose, "snapshot") == 0)
                {
                    format_text(scope, sizeof(scope), "full");
                }
                format_text(hardware, sizeof(hardware), "skip");
                format_text(reason, sizeof(reason), "deferred");
            }
            else
            {
                char facts[PATH_MAX];
                char runs_json[PATH_MAX];
                char jobs_tsv[PATH_MAX];
                format_text(facts, sizeof(facts), "%s/hosted.tsv", work_directory);
                format_text(runs_json, sizeof(runs_json), "%s/runs.json", work_directory);
                format_text(jobs_tsv, sizeof(jobs_tsv), "%s/jobs.tsv", work_directory);
                if (!write_data(facts, "", 0, false))
                {
                    fail_status("can't write hosted facts");
                }
                bool complete = true;
                char endpoint[512];
                format_text(endpoint, sizeof(endpoint), "repos/%s/actions/workflows/9700x.yml/runs?head_sha=%s&per_page=50",
                            repository_name, commit);
                char* runs_arguments[] = { gh_command, "api", endpoint, NULL };
                if (run_argv(runs_arguments, NULL, NULL, runs_json) == 0)
                {
                    if (!runs_facts_file(runs_json, facts, true))
                    {
                        exit(1);
                    }
                    char* ids_arguments[] = {
                        "jq", "-r",
                        ".workflow_runs[]? | select(.status == \"completed\" and (.event == \"push\" or "
                        ".event == \"workflow_dispatch\" or .event == \"merge_group\")) | .id",
                        runs_json, NULL
                    };
                    int ids_status = 1;
                    char* ids = capture_argv(ids_arguments, NULL, NULL, 0, &ids_status);
                    if (ids_status != 0 || ids == NULL)
                    {
                        free(ids);
                        exit(1);
                    }
                    size_t ids_length = strlen(ids);
                    size_t offset = 0;
                    while (offset < ids_length)
                    {
                        size_t end = offset;
                        while (end < ids_length && ids[end] != '\n')
                        {
                            end += 1;
                        }
                        if (end > offset)
                        {
                            char found[64];
                            size_t found_length = end - offset;
                            if (found_length < sizeof(found))
                            {
                                memcpy(found, ids + offset, found_length);
                                found[found_length] = 0;
                                if (strcmp(found, run) != 0)
                                {
                                    if (fetch_jobs(found, jobs_tsv))
                                    {
                                        size_t job_length = 0;
                                        char* job_facts = read_file_data(jobs_tsv, &job_length);
                                        if (job_facts == NULL || !write_data(facts, job_facts, job_length, true))
                                        {
                                            free(job_facts);
                                            exit(1);
                                        }
                                        free(job_facts);
                                    }
                                    else
                                    {
                                        complete = false;
                                    }
                                }
                            }
                        }
                        offset = end < ids_length ? end + 1 : end;
                    }
                    free(ids);
                }
                char* hosted_arguments[] = { tool_path, "hosted", "--commit", (char*)commit, "--exclude", (char*)run, NULL };
                int verdict_status = 1;
                char* verdict = capture_argv(hosted_arguments, NULL, facts, 0, &verdict_status);
                if (verdict_status != 0 || verdict == NULL)
                {
                    free(verdict);
                    verdict = format_alloc("hosted\tnone\t0\n");
                }
                char* first_line = verdict;
                char* first_newline = strchr(first_line, '\n');
                if (first_newline != NULL)
                {
                    *first_newline = 0;
                }
                char* verdict_field = tsv_field(first_line, 1);
                char* source_field = tsv_field(first_line, 2);
                char* target_field = tsv_field(first_line, 3);
                if (complete && strcmp(verdict_field, "reused") == 0)
                {
                    format_text(hosted, sizeof(hosted), "reused");
                    format_text(hosted_source, sizeof(hosted_source), "%s", source_field);
                    if (strcmp(purpose, "backlog") == 0 && strcmp(target_field, "vector") == 0)
                    {
                        format_text(native, sizeof(native), "smoke");
                        format_text(native_source, sizeof(native_source), "%s", hosted_source);
                    }
                }
                free(verdict_field);
                free(source_field);
                free(target_field);
                free(verdict);
                const char* override_setting = getenv("EVIDENCE_OVERRIDE");
                const char* override_value = override_setting != NULL ? override_setting : "";
                if (override_value[0] != 0)
                {
                    format_text(window_override, sizeof(window_override), "true");
                }
                long long bound = strcmp(purpose, "backlog") == 0 ? 25 : 30;
                char bound_text[64];
                format_text(bound_text, sizeof(bound_text), "%lld", bound * 60);
                char* now_for_window = now_value();
                char* window_arguments[] = {
                    tool_path, "window", "--now", now_for_window, "--bound", bound_text, "--override", (char*)override_value, NULL
                };
                int window_status = 1;
                char* window_output = capture_argv(window_arguments, NULL, NULL, 0, &window_status);
                free(now_for_window);
                char* window_reason = tsv_field(window_output != NULL ? window_output : "", 1);
                format_text(notes, sizeof(notes), "window: %s", window_reason);
                free(window_reason);
                if (window_status != 0)
                {
                    format_text(hardware, sizeof(hardware), "skip");
                    format_text(reason, sizeof(reason), "window");
                }
                free(window_output);
            }
            free(times);
        }
    }
    else
    {
        printf("::error::unexpected event %s\n", event);
        exit(1);
    }
    append_output("scope", scope);
    append_output("hosted", hosted);
    append_output("hosted_source", hosted_source);
    append_output("native", native);
    append_output("native_source", native_source);
    append_output("measurement", measurement);
    append_output("measurement_source", measurement_source);
    append_output("hardware", hardware);
    append_output("hardware_reason", reason);
    append_output("retired", retired);
    append_output("window_start", window_start);
    append_output("window_deadline", window_deadline);
    append_output("window_override", window_override);
    char* summary_text = format_alloc(
        "### Reuse evidence and hardware admission\n\n| | |\n| --- | --- |\n"
        "| scope | %s |\n| hosted rows | %s %s |\n| native correctness | %s %s |\n"
        "| measurements | %s %s |\n| 9700X | %s (%s) |\n%s%s%s",
        scope, hosted, hosted_source, native, native_source, measurement, measurement_source, hardware, reason,
        notes[0] != 0 ? "\n" : "", notes, notes[0] != 0 ? "\n" : "");
    if (summary_text != NULL)
    {
        append_summary(summary_text, strlen(summary_text));
        free(summary_text);
    }
    printf("scope=%s hosted=%s native=%s measurement=%s hardware=%s (%s) %s\n",
           scope, hosted, native, measurement, hardware, reason, notes);
    fflush(stdout);
}

static void touch_file(const char* path)
{
    int descriptor = open(path, O_WRONLY | O_CREAT, 0666);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
}

static void coverage_command(void)
{
    const char* run = getenv("GITHUB_RUN_ID");
    if (run == NULL || run[0] == 0)
    {
        fail_status("GITHUB_RUN_ID is required");
    }
    const char* tries_setting = getenv("NIGHTLY_COVERAGE_TRIES");
    long long tries = tries_setting != NULL && tries_setting[0] != 0 ? strtoll(tries_setting, NULL, 10) : 3;
    if (tries < 1)
    {
        tries = 1;
    }
    const char* sleep_setting = getenv("NIGHTLY_SLEEP");
    const char* sleep_value = sleep_setting != NULL && sleep_setting[0] != 0 ? sleep_setting : "15";
    char coverage_path[PATH_MAX];
    char facts_path[PATH_MAX];
    format_text(coverage_path, sizeof(coverage_path), "%s/coverage.tsv", work_directory);
    format_text(facts_path, sizeof(facts_path), "%s/coverage-facts.tsv", work_directory);
    int verdict = 1;
    for (long long attempt = 1; attempt <= tries; attempt += 1)
    {
        (void)write_data(coverage_path, "", 0, false);
        if (fetch_jobs(run, facts_path))
        {
            const char* auxiliary = getenv("AUXILIARY");
            char* arguments[] = {
                tool_path, "coverage", "--run", (char*)run, "--auxiliary",
                (char*)(auxiliary != NULL ? auxiliary : ""), NULL
            };
            if (run_argv_io(arguments, NULL, facts_path, coverage_path, false, NULL) == 0)
            {
                verdict = 0;
                break;
            }
        }
        if (attempt < tries)
        {
            char* sleep_arguments[] = { "sleep", (char*)sleep_value, NULL };
            if (run_argv(sleep_arguments, NULL, NULL, NULL) != 0)
            {
                break;
            }
        }
    }
    size_t coverage_length = 0;
    char* coverage = read_file_data(coverage_path, &coverage_length);
    char* summary_start = format_alloc("### Merge-queue coverage\n\n```text\n");
    if (summary_start != NULL)
    {
        append_summary(summary_start, strlen(summary_start));
        free(summary_start);
    }
    if (coverage != NULL)
    {
        append_summary(coverage, coverage_length);
        fwrite(coverage, 1, coverage_length, stdout);
        fflush(stdout);
    }
    append_summary("```\n", 4);
    free(coverage);
    if (verdict != 0)
    {
        fputs("::error title=Merge-queue coverage::the candidate's hosted rows, vector verdict, fuzz campaigns, "
              "wavefront gates or auxiliary workflows are incomplete (above)\n", stdout);
    }
    exit(verdict);
}

static bool valid_candidate_branch(const char* branch)
{
    static const char prefix[] = "gh-readonly-queue/main/pr-";
    size_t prefix_length = sizeof(prefix) - 1;
    bool valid = strncmp(branch, prefix, prefix_length) == 0;
    const char* at = branch + prefix_length;
    bool digits = false;
    while (valid && *at >= '0' && *at <= '9')
    {
        digits = true;
        at += 1;
    }
    valid = valid && digits && *at == '-' && valid_sha(at + 1);
    return valid;
}

static char* gh_api_answer(char** extra, int* status_out)
{
    char* arguments[32] = { 0 };
    size_t count = 0;
    arguments[count++] = gh_command;
    arguments[count++] = "api";
    for (size_t i = 0; extra[i] != NULL && count + 1 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
    {
        arguments[count++] = extra[i];
    }
    arguments[count] = NULL;
    return capture_argv(arguments, NULL, NULL, 0, status_out);
}

static void stale_command(void)
{
    const char* own = getenv("GITHUB_RUN_ID");
    if (own == NULL || own[0] == 0)
    {
        fail_status("GITHUB_RUN_ID is required");
    }
    char runs_path[PATH_MAX];
    format_text(runs_path, sizeof(runs_path), "%s/stale-runs.tsv", work_directory);
    (void)write_data(runs_path, "", 0, false);
    static const char* const statuses[] = { "queued", "in_progress", "waiting", "pending", "requested" };
    for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i += 1)
    {
        char endpoint[512];
        format_text(endpoint, sizeof(endpoint),
                    "repos/%s/actions/workflows/9700x.yml/runs?event=merge_group&status=%s&per_page=100",
                    repository_name, statuses[i]);
        char* extra[] = { endpoint, NULL };
        int status = 1;
        char* listing = gh_api_answer(extra, &status);
        char* jq_arguments[] = {
            "jq", "-r", ".workflow_runs[]? | [.id, (.head_branch // \"-\"), .head_sha] | @tsv", NULL
        };
        int jq_status = 1;
        size_t jq_length = 0;
        const char* input = status == 0 && listing != NULL ? listing : "{}";
        char* lines = capture_argv_data(jq_arguments, NULL, input, strlen(input), 0, &jq_status, &jq_length);
        if (status == 0 && jq_status == 0 && lines != NULL && !write_data(runs_path, lines, jq_length, true))
        {
            free(lines);
            free(listing);
            fail_status("can't write stale runs");
        }
        free(lines);
        free(listing);
    }
    int sort_status = 1;
    char* sort_arguments[] = { "sort", "-u", runs_path, NULL };
    char* sorted = capture_argv(sort_arguments, NULL, NULL, 0, &sort_status);
    char facts_path[PATH_MAX];
    format_text(facts_path, sizeof(facts_path), "%s/stale-facts.tsv", work_directory);
    (void)write_data(facts_path, "", 0, false);
    if (sort_status == 0 && sorted != NULL)
    {
        size_t offset = 0;
        size_t length = strlen(sorted);
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && sorted[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), sorted + offset);
                char* tab1 = line != NULL ? strchr(line, '\t') : NULL;
                char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
                if (line != NULL && tab1 != NULL && tab2 != NULL)
                {
                    *tab1 = 0;
                    *tab2 = 0;
                    const char* run = line;
                    const char* branch = tab1 + 1;
                    const char* sha = tab2 + 1;
                    char present[16] = "unknown";
                    char merged[16] = "unknown";
                    if (strcmp(run, own) != 0 && valid_candidate_branch(branch) && valid_sha(sha))
                    {
                        char ref_endpoint[512];
                        format_text(ref_endpoint, sizeof(ref_endpoint), "repos/%s/git/ref/heads/%s", repository_name, branch);
                        char answer_path[PATH_MAX];
                        char error_path[PATH_MAX];
                        format_text(answer_path, sizeof(answer_path), "%s/stale-answer", work_directory);
                        format_text(error_path, sizeof(error_path), "%s/stale-error", work_directory);
                        char* ref_arguments[] = { gh_command, "api", ref_endpoint, "--jq", ".object.sha", NULL };
                        int ref_status = run_argv_io(ref_arguments, NULL, NULL, answer_path, false, error_path);
                        if (ref_status == 0)
                        {
                            size_t answer_length = 0;
                            char* answer = read_file_data(answer_path, &answer_length);
                            trim_newlines(answer != NULL ? answer : (char*)"", &answer_length);
                            format_text(present, sizeof(present), "moved");
                            if (answer != NULL && strcmp(answer, sha) == 0)
                            {
                                format_text(present, sizeof(present), "present");
                            }
                            else if (answer == NULL || !valid_sha(answer))
                            {
                                format_text(present, sizeof(present), "unknown");
                            }
                            free(answer);
                        }
                        else
                        {
                            size_t error_length = 0;
                            char* error_text = read_file_data(error_path, &error_length);
                            if (error_text != NULL && strstr(error_text, "HTTP 404") != NULL)
                            {
                                format_text(present, sizeof(present), "gone");
                            }
                            free(error_text);
                        }
                        if (strcmp(present, "gone") == 0 || strcmp(present, "moved") == 0)
                        {
                            char compare_endpoint[512];
                            format_text(compare_endpoint, sizeof(compare_endpoint), "repos/%s/compare/%s...main",
                                        repository_name, sha);
                            char* extra[] = { compare_endpoint, "--jq", ".status", NULL };
                            int compare_status = 1;
                            char* comparison = gh_api_answer(extra, &compare_status);
                            if (compare_status == 0 && comparison != NULL)
                            {
                                if (strcmp(comparison, "identical") == 0 || strcmp(comparison, "ahead") == 0)
                                {
                                    format_text(merged, sizeof(merged), "merged");
                                }
                                else if (strcmp(comparison, "behind") == 0 || strcmp(comparison, "diverged") == 0)
                                {
                                    format_text(merged, sizeof(merged), "unmerged");
                                }
                            }
                            free(comparison);
                        }
                    }
                    append_line_fmt(facts_path, "candidate\t%s\t%s\t%s\n", run, present, merged);
                }
                free(line);
            }
            offset = end < length ? end + 1 : end;
        }
    }
    free(sorted);
    char table_path[PATH_MAX];
    format_text(table_path, sizeof(table_path), "%s/stale.tsv", work_directory);
    char* stale_arguments[] = { tool_path, "stale", "--run", (char*)own, NULL };
    if (run_argv_io(stale_arguments, NULL, facts_path, table_path, false, NULL) != 0)
    {
        exit(1);
    }
    char log_path[PATH_MAX];
    format_text(log_path, sizeof(log_path), "%s/stale.log", work_directory);
    (void)write_data(log_path, "", 0, false);
    long long cancelled = 0;
    long long failed = 0;
    size_t table_length = 0;
    char* table = read_file_data(table_path, &table_length);
    if (table != NULL)
    {
        size_t offset = 0;
        while (offset < table_length)
        {
            size_t end = offset;
            while (end < table_length && table[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), table + offset);
                char* tab1 = line != NULL ? strchr(line, '\t') : NULL;
                char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
                if (line != NULL && tab1 != NULL)
                {
                    *tab1 = 0;
                    if (tab2 != NULL)
                    {
                        *tab2 = 0;
                    }
                    const char* verdict = line;
                    const char* run = tab1 + 1;
                    const char* why = tab2 != NULL ? tab2 + 1 : "";
                    if (strcmp(verdict, "cancel") == 0)
                    {
                        char endpoint[512];
                        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/cancel", repository_name, run);
                        char* extra[] = { "-X", "POST", endpoint, NULL };
                        int cancel_status = 1;
                        char* ignored = gh_api_answer(extra, &cancel_status);
                        free(ignored);
                        if (cancel_status == 0)
                        {
                            cancelled += 1;
                            append_line_fmt(log_path, "cancelled\t%s\n", run);
                        }
                        else
                        {
                            failed += 1;
                            append_line_fmt(log_path, "not cancelled\t%s\n", run);
                        }
                    }
                    else
                    {
                        append_line_fmt(log_path, "kept\t%s\t%s\n", run, why);
                    }
                }
                free(line);
            }
            offset = end < table_length ? end + 1 : end;
        }
    }
    free(table);
    touch_file(log_path);
    const char* summary_prefix = "### Invalidated merge-queue candidates\n\n```text\n";
    append_summary(summary_prefix, strlen(summary_prefix));
    size_t log_length = 0;
    char* log = read_file_data(log_path, &log_length);
    if (log != NULL)
    {
        append_summary(log, log_length);
        fwrite(log, 1, log_length, stdout);
        fflush(stdout);
        free(log);
    }
    append_summary("```\n", 4);
    printf("Cancelled %lld invalidated candidate runs; %lld cancels failed\n", cancelled, failed);
    fflush(stdout);
    exit(failed == 0 ? 0 : 1);
}

static char* field_from_file(const char* path, const char* key)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    char* result = line_first_field(data != NULL ? data : "", key);
    free(data);
    return result;
}

static void export_value(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_status("can't export %s", name);
    }
}

static char* git_capture(char** arguments, bool allow_failure)
{
    int status = 1;
    char* value = capture_argv(arguments, NULL, NULL, 0, &status);
    if (!allow_failure && (status != 0 || value == NULL))
    {
        free(value);
        exit(status == 0 ? 1 : status);
    }
    if (status != 0 || value == NULL)
    {
        free(value);
        value = format_alloc("%s", "");
    }
    return value;
}

static void record_command(void)
{
    char* commit_args[] = { "git", "rev-parse", "HEAD", NULL };
    char* tree_args[] = { "git", "rev-parse", "HEAD^{tree}", NULL };
    char* parent_args[] = { "git", "rev-parse", "-q", "--verify", "HEAD^1", NULL };
    char* parent_tree_args[] = { "git", "rev-parse", "-q", "--verify", "HEAD^1^{tree}", NULL };
    char* pr_head_args[] = { "git", "rev-parse", "-q", "--verify", "HEAD^2", NULL };
    char* workflow_args[] = { "git", "rev-parse", "HEAD:.github/workflows/9700x.yml", NULL };
    char* selector_args[] = { "git", "rev-parse", "HEAD:src/buster/tools/ci/changes.c", NULL };
    char* inventory_args[] = { "git", "rev-parse", "HEAD:src/buster/tools/ci/correctness.tests", NULL };
    char* toolchain_args[] = { "git", "rev-parse", "HEAD:src/buster/tools/ci/setup-benchpress.c", NULL };
    char* commit = git_capture(commit_args, false);
    char* tree = git_capture(tree_args, false);
    char* parent = git_capture(parent_args, true);
    char* parent_tree = git_capture(parent_tree_args, true);
    const char* event = getenv("RECORD_EVENT");
    char* pr_head = NULL;
    if (event != NULL && strcmp(event, "merge_group") == 0)
    {
        pr_head = git_capture(pr_head_args, true);
    }
    char* workflow = git_capture(workflow_args, false);
    char* selector = git_capture(selector_args, false);
    char* inventory = git_capture(inventory_args, false);
    char* toolchain = git_capture(toolchain_args, false);
    export_value("RECORD_COMMIT", commit);
    export_value("RECORD_TREE", tree);
    export_value("RECORD_PARENT", parent);
    export_value("RECORD_PARENT_TREE", parent_tree);
    if (pr_head != NULL)
    {
        export_value("RECORD_PR_HEAD", pr_head);
    }
    export_value("RECORD_WORKFLOW", workflow);
    export_value("RECORD_SELECTOR", selector);
    export_value("RECORD_INVENTORY", inventory);
    export_value("RECORD_TOOLCHAIN", toolchain);
    free(commit);
    free(tree);
    free(parent);
    free(parent_tree);
    free(pr_head);
    free(workflow);
    free(selector);
    free(inventory);
    free(toolchain);
    const char* outputs_setting = getenv("CHANGES_OUTPUTS");
    const char* outputs = outputs_setting != NULL && outputs_setting[0] != 0 ? outputs_setting : "{}";
    char* gate_arguments[] = {
        "jq", "-r", "[to_entries[]? | select(.value == \"true\" and .key != \"code\") | .key] | join(\",\")", NULL
    };
    int gate_status = 1;
    size_t gate_length = 0;
    char* gates = capture_argv_data(gate_arguments, NULL, outputs, strlen(outputs), 0, &gate_status, &gate_length);
    if (gate_status != 0 || gates == NULL)
    {
        free(gates);
        exit(gate_status == 0 ? 1 : gate_status);
    }
    trim_newlines(gates, &gate_length);
    export_value("RECORD_GATES", gates);
    free(gates);
    char record_path[PATH_MAX];
    char outcome_path[PATH_MAX];
    format_text(record_path, sizeof(record_path), "%s/record.tsv", work_directory);
    format_text(outcome_path, sizeof(outcome_path), "%s/outcome.tsv", work_directory);
    char* record_arguments[] = { tool_path, "record", "--output", record_path, NULL };
    int record_status = run_argv_io(record_arguments, NULL, NULL, outcome_path, false, NULL);
    if (record_status != 0)
    {
        exit(record_status);
    }
    char* outcome = field_from_file(outcome_path, "outcome");
    append_output("outcome", outcome);
    char* summary_text = format_alloc("### Coverage record\n\n```text\n");
    size_t record_length = 0;
    char* record_data = read_file_data(record_path, &record_length);
    if (summary_text != NULL)
    {
        append_summary(summary_text, strlen(summary_text));
        free(summary_text);
    }
    if (record_data != NULL)
    {
        append_summary(record_data, record_length);
    }
    free(record_data);
    append_summary("```\n", 4);
    char* coverage = field_from_file(outcome_path, "coverage");
    printf("Coverage %s, outcome %s\n", coverage, outcome);
    free(coverage);
    free(outcome);
}

static void copy_file_path(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_data(source, &length);
    if (data == NULL || !write_data(destination, data, length, false))
    {
        free(data);
        fail_status("can't copy %s to %s", source, destination);
    }
    free(data);
}

static bool positive_decimal_string(const char* value)
{
    bool valid = value[0] >= '1' && value[0] <= '9';
    for (size_t i = 0; valid && value[i] != 0; i += 1)
    {
        valid = value[i] >= '0' && value[i] <= '9';
    }
    return valid;
}

static char* last_line_of(const char* text)
{
    size_t length = strlen(text);
    trim_newlines((char*)text, &length);
    const char* newline = NULL;
    for (size_t i = 0; i < length; i += 1)
    {
        if (text[i] == '\n')
        {
            newline = text + i;
        }
    }
    return newline != NULL ? format_alloc("%.*s", (int)(length - (size_t)(newline + 1 - text)), newline + 1)
                           : format_alloc("%.*s", (int)length, text);
}

static char* ledger_artifact(const char* run)
{
    static const char* const attempts[] = { "window", "prepare" };
    char* result = format_alloc("%s", "");
    for (size_t i = 0; i < 2; i += 1)
    {
        char endpoint[512];
        char filter[512];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/artifacts?per_page=50", repository_name, run);
        format_text(filter, sizeof(filter),
                    "[.artifacts[]? | select(.expired == false and (.name | startswith(\"nightly-ledger-%s-\")))] | "
                    "max_by(.id) | .id // empty",
                    attempts[i]);
        char* arguments[] = { gh_command, "api", endpoint, "--jq", filter, NULL };
        int status = 1;
        char* output = capture_argv(arguments, NULL, NULL, 0, &status);
        if (status == 0 && output != NULL)
        {
            char* save = NULL;
            char* token = strtok_r(output, "\n", &save);
            while (token != NULL)
            {
                if (positive_decimal_string(token))
                {
                    free(result);
                    result = format_alloc("%s", token);
                    break;
                }
                token = strtok_r(NULL, "\n", &save);
            }
        }
        free(output);
        if (positive_decimal_string(result))
        {
            break;
        }
    }
    return result;
}

static bool copy_limited(const char* source, const char* destination, size_t limit)
{
    size_t length = 0;
    char* data = read_file_data(source, &length);
    bool ok = data != NULL;
    if (ok)
    {
        size_t write_length = length < limit ? length : limit;
        ok = write_data(destination, data, write_length, false);
        free(data);
    }
    return ok;
}

static void load_ledger(const char* ledger_path)
{
    write_text(ledger_path, "# buster-nightly-ledger 3\n", false);
    char previous[PATH_MAX];
    char zip_path[PATH_MAX];
    format_text(previous, sizeof(previous), "%s/ledger.previous", work_directory);
    format_text(zip_path, sizeof(zip_path), "%s/ledger.zip", work_directory);
    (void)write_data(previous, "", 0, false);
    const char* run = getenv("GITHUB_RUN_ID");
    if (run == NULL || run[0] == 0)
    {
        fail_status("GITHUB_RUN_ID is required");
    }
    char* id = ledger_artifact(run);
    if (!positive_decimal_string(id))
    {
        char endpoint[512];
        format_text(endpoint, sizeof(endpoint),
                    "repos/%s/actions/workflows/nightly-backfill.yml/runs?branch=main&status=completed&per_page=10",
                    repository_name);
        char* arguments[] = {
            gh_command, "api", endpoint, "--jq", ".workflow_runs[]? | select(.event == \"schedule\" or .event == \"workflow_dispatch\") | .id", NULL
        };
        int status = 1;
        char* listing = capture_argv(arguments, NULL, NULL, 0, &status);
        if (status == 0 && listing != NULL)
        {
            char* save = NULL;
            char* token = strtok_r(listing, "\n", &save);
            while (token != NULL && !positive_decimal_string(id))
            {
                if (positive_decimal_string(token))
                {
                    free(id);
                    id = ledger_artifact(token);
                }
                token = strtok_r(NULL, "\n", &save);
            }
        }
        free(listing);
    }
    bool extracted = false;
    if (positive_decimal_string(id))
    {
        char endpoint[512];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/artifacts/%s/zip", repository_name, id);
        char* zip_arguments[] = { gh_command, "api", endpoint, NULL };
        if (run_argv(zip_arguments, NULL, NULL, zip_path) == 0)
        {
            (void)extract_member_limit(zip_path, "ledger.tsv", previous, 67108864);
            extracted = true;
        }
    }
    free(id);
    if (!extracted)
    {
        const char* remote_setting = getenv("NIGHTLY_PERFORMANCE_REMOTE");
        char remote[512];
        format_text(remote, sizeof(remote), "%s",
                    remote_setting != NULL && remote_setting[0] != 0 ? remote_setting
                                                                      : "https://github.com/buster14a/buster-performance.git");
        char published[PATH_MAX];
        format_text(published, sizeof(published), "%s/published", work_directory);
        char* clone_arguments[] = {
            "env", "GIT_TERMINAL_PROMPT=0", "git", "-c", "advice.detachedHead=false", "clone", "-q", "--depth", "1",
            "--branch", "nightly-ledger", remote, published, NULL
        };
        if (run_argv_io(clone_arguments, NULL, NULL, NULL, false, "/dev/null") == 0)
        {
            char published_ledger[PATH_MAX];
            format_text(published_ledger, sizeof(published_ledger), "%s/nightly/main-coverage.tsv", published);
            if (regular_file(published_ledger))
            {
                (void)copy_limited(published_ledger, previous, 67108864);
            }
        }
    }
    if (nonempty_file(previous))
    {
        char current[PATH_MAX];
        format_text(current, sizeof(current), "%s/ledger.current", work_directory);
        char* upgrade_arguments[] = { tool_path, "ledger", "--ledger", previous, NULL };
        if (run_argv_io(upgrade_arguments, NULL, NULL, current, false, NULL) == 0)
        {
            copy_file_path(current, ledger_path);
        }
        else
        {
            fputs("::warning title=Nightly ledger::the previous ledger is invalid; starting a new one from the runs' records\n", stdout);
        }
    }
}

static void load_states(const char* states_path)
{
    char history[PATH_MAX];
    format_text(history, sizeof(history), "%s/history.git", work_directory);
    if (!fetch_main(history, "blob:none"))
    {
        exit(1);
    }
    const char* configured_epoch = getenv("NIGHTLY_EPOCH");
    for (int retry = 0; retry < 4; retry += 1)
    {
        if (configured_epoch != NULL && configured_epoch[0] != 0)
        {
            break;
        }
        break;
    }
    char epoch[64] = { 0 };
    if (configured_epoch != NULL && configured_epoch[0] != 0)
    {
        format_text(epoch, sizeof(epoch), "%s", configured_epoch);
    }
    else
    {
        char* log_arguments[] = {
            "git", "-C", history, "log", "--first-parent", "--diff-filter=A", "--format=%H", "main", "--", "src/buster/tools/ci/nightly.c", "tools/ci/nightly.c", NULL
        };
        int log_status = 1;
        char* log_output = capture_argv(log_arguments, NULL, NULL, 0, &log_status);
        if (log_status == 0 && log_output != NULL)
        {
            char* last = last_line_of(log_output);
            format_text(epoch, sizeof(epoch), "%s", last);
            free(last);
        }
        free(log_output);
    }
    const char* since = getenv("NIGHTLY_EPOCH_SINCE");
    if (epoch[0] == 0 && since != NULL && since[0] != 0)
    {
        char since_arg[128];
        format_text(since_arg, sizeof(since_arg), "--since=%s", since);
        char* log_arguments[] = {
            "git", "-C", history, "log", "--first-parent", since_arg, "--format=%H", "main", NULL
        };
        int log_status = 1;
        char* log_output = capture_argv(log_arguments, NULL, NULL, 0, &log_status);
        if (log_status == 0 && log_output != NULL)
        {
            char* last = last_line_of(log_output);
            format_text(epoch, sizeof(epoch), "%s", last);
            free(last);
        }
        free(log_output);
    }
    bool epoch_valid = valid_sha(epoch);
    if (epoch_valid)
    {
        char* list_arguments[] = { "git", "-C", history, "rev-list", "--first-parent", "main", NULL };
        int list_status = 1;
        char* revisions = capture_argv(list_arguments, NULL, NULL, 0, &list_status);
        epoch_valid = list_status == 0 && revisions != NULL && text_has_line(revisions, epoch);
        free(revisions);
    }
    if (!epoch_valid)
    {
        printf("::error title=Nightly coordinator::no epoch: main has no first-parent commit that added src/buster/tools/ci/nightly.c (%s)\n",
               epoch[0] != 0 ? epoch : "none");
        exit(1);
    }
    (void)write_data(states_path, "", 0, false);
    char workers[PATH_MAX];
    format_text(workers, sizeof(workers), "%s/worker-windows", work_directory);
    if (!make_directories(workers))
    {
        exit(1);
    }
    char* log_arguments[] = {
        "git", "-C", history, "log", "--first-parent", "--reverse", "--format=%H %P %ct", "main", NULL
    };
    int log_status = 1;
    char* log_output = capture_argv(log_arguments, NULL, NULL, 0, &log_status);
    if (log_status != 0 || log_output == NULL)
    {
        free(log_output);
        exit(1);
    }
    bool started = false;
    size_t offset = 0;
    size_t length = strlen(log_output);
    while (offset < length)
    {
        size_t end = offset;
        while (end < length && log_output[end] != '\n')
        {
            end += 1;
        }
        if (end > offset)
        {
            char* line = format_alloc("%.*s", (int)(end - offset), log_output + offset);
            char* tokens[8] = { 0 };
            int token_count = 0;
            char* save = NULL;
            char* token = strtok_r(line, " ", &save);
            while (token != NULL && token_count < 8)
            {
                tokens[token_count++] = token;
                token = strtok_r(NULL, " ", &save);
            }
            if (token_count >= 2)
            {
                char* commit = tokens[0];
                const char* parent = token_count == 2 ? "-" : tokens[1];
                const char* committed = tokens[token_count - 1];
                if (strcmp(commit, epoch) == 0)
                {
                    started = true;
                }
                if (started)
                {
                    append_line_fmt(states_path, "state\t%s\t%s\t%s\n", commit, parent, committed);
                    // A state from before #6269's move has its worker at the second path.
                    static const char* const places[] = { "src/buster/tools/ci/nightly.c", "tools/ci/nightly.c" };
                    int blob_status = 1;
                    char* blob = NULL;
                    for (size_t place = 0; blob_status != 0 && place < sizeof(places) / sizeof(places[0]); place += 1)
                    {
                        char blob_key[128];
                        format_text(blob_key, sizeof(blob_key), "%s:%s", commit, places[place]);
                        char* blob_arguments[] = { "git", "-C", history, "rev-parse", "-q", "--verify", blob_key, NULL };
                        free(blob);
                        blob = capture_argv(blob_arguments, NULL, NULL, 0, &blob_status);
                    }
                    if (blob_status == 0 && blob != NULL && valid_sha(blob))
                    {
                        char cached[PATH_MAX];
                        format_text(cached, sizeof(cached), "%s/%s.tsv", workers, blob);
                        if (!regular_file(cached))
                        {
                            char source[PATH_MAX];
                            format_text(source, sizeof(source), "%s/source.c", workers);
                            char* cat_arguments[] = { "git", "-C", history, "cat-file", "blob", blob, NULL };
                            if (run_argv(cat_arguments, NULL, NULL, source) != 0)
                            {
                                free(blob);
                                free(line);
                                free(log_output);
                                exit(1);
                            }
                            char* worker_arguments[] = { tool_path, "worker-window", NULL };
                            if (run_argv_io(worker_arguments, NULL, source, cached, false, NULL) != 0)
                            {
                                free(blob);
                                free(line);
                                free(log_output);
                                exit(1);
                            }
                        }
                        size_t cached_length = 0;
                        char* cached_data = read_file_data(cached, &cached_length);
                        if (cached_data == NULL || !write_data(states_path, cached_data, cached_length, true))
                        {
                            free(cached_data);
                            free(blob);
                            free(line);
                            free(log_output);
                            exit(1);
                        }
                        free(cached_data);
                    }
                    else
                    {
                        append_line_fmt(states_path, "worker-window\t-\t-\n");
                    }
                    free(blob);
                    if (strcmp(parent, "-") != 0)
                    {
                        char* diff_arguments[] = {
                            "git", "-C", history, "diff", "--no-renames", "--name-only", (char*)parent, commit, NULL
                        };
                        int diff_status = 1;
                        char* diff_text = capture_argv(diff_arguments, NULL, NULL, 0, &diff_status);
                        if (diff_status == 0 && diff_text != NULL)
                        {
                            size_t diff_offset = 0;
                            size_t diff_length = strlen(diff_text);
                            while (diff_offset < diff_length)
                            {
                                size_t diff_end = diff_offset;
                                while (diff_end < diff_length && diff_text[diff_end] != '\n')
                                {
                                    diff_end += 1;
                                }
                                if (diff_end > diff_offset)
                                {
                                    append_line_fmt(states_path, "path\t%.*s\n", (int)(diff_end - diff_offset), diff_text + diff_offset);
                                }
                                diff_offset = diff_end < diff_length ? diff_end + 1 : diff_end;
                            }
                        }
                        free(diff_text);
                    }
                }
            }
            free(line);
        }
        offset = end < length ? end + 1 : end;
    }
    free(log_output);
    char* head_arguments[] = { "git", "-C", history, "rev-parse", "main", NULL };
    int head_status = 1;
    char* head = capture_argv(head_arguments, NULL, NULL, 0, &head_status);
    if (head_status == 0 && head != NULL)
    {
        format_text(main_head, sizeof(main_head), "%s", head);
    }
    free(head);
    earlier_states = 0;
    char epoch_parent[128];
    format_text(epoch_parent, sizeof(epoch_parent), "%s^1", epoch);
    char* verify_parent[] = { "git", "-C", history, "rev-parse", "-q", "--verify", epoch_parent, NULL };
    if (run_argv_io(verify_parent, NULL, NULL, "/dev/null", false, NULL) == 0)
    {
        long long since_epoch = now_number() - 14 * 86400;
        char since_text[64];
        format_text(since_text, sizeof(since_text), "--since=%lld", since_epoch);
        char* count_arguments[] = {
            "git", "-C", history, "rev-list", "--first-parent", "--count", since_text, epoch_parent, NULL
        };
        int count_status = 1;
        char* count = capture_argv(count_arguments, NULL, NULL, 0, &count_status);
        if (count_status == 0 && count != NULL)
        {
            earlier_states = strtoll(count, NULL, 10);
        }
        free(count);
    }
}

static bool load_runs(const char* facts_path, int days)
{
    long long since_epoch = now_number() - (long long)days * 86400;
    char day_argument[64];
    format_text(day_argument, sizeof(day_argument), "@%lld", since_epoch);
    char* date_arguments[] = { "date", "-u", "-d", day_argument, "+%Y-%m-%d", NULL };
    int date_status = 1;
    char* since_day = capture_argv(date_arguments, NULL, NULL, 0, &date_status);
    bool result = date_status == 0 && since_day != NULL;
    if (result)
    {
        (void)write_data(facts_path, "", 0, false);
        static const char* const events[] = { "push", "schedule", "workflow_dispatch", "merge_group" };
        bool ok = true;
        for (size_t i = 0; ok && i < sizeof(events) / sizeof(events[0]); i += 1)
        {
            char endpoint[512];
            char file_path[PATH_MAX];
            format_text(endpoint, sizeof(endpoint),
                        "repos/%s/actions/workflows/9700x.yml/runs?event=%s&created=%%3E%%3D%s&per_page=100",
                        repository_name, events[i], since_day);
            format_text(file_path, sizeof(file_path), "%s/runs-%s.json", work_directory, events[i]);
            char* gh_arguments[] = { gh_command, "api", "--paginate", endpoint, NULL };
            if (run_argv(gh_arguments, NULL, NULL, file_path) != 0)
            {
                ok = false;
            }
            else if (!runs_facts_file(file_path, facts_path, true))
            {
                ok = false;
            }
        }
        if (ok)
        {
            char unique_path[PATH_MAX];
            format_text(unique_path, sizeof(unique_path), "%s/facts.unique", work_directory);
            size_t facts_length = 0;
            char* facts = read_file_data(facts_path, &facts_length);
            char** seen = NULL;
            size_t seen_count = 0;
            size_t seen_capacity = 0;
            char* unique = format_alloc("");
            ok = facts != NULL && unique != NULL;
            size_t offset = 0;
            while (ok && offset < facts_length)
            {
                size_t end = offset;
                while (end < facts_length && facts[end] != '\n')
                {
                    end += 1;
                }
                size_t line_length = end - offset;
                const char* line = facts + offset;
                const char* tab1 = memchr(line, '\t', line_length);
                const char* key = tab1 != NULL ? tab1 + 1 : NULL;
                size_t key_length = key != NULL ? line_length - (size_t)(tab1 + 1 - line) : line_length;
                const char* tab2 = key != NULL ? memchr(key, '\t', key_length) : NULL;
                if (tab2 != NULL)
                {
                    key_length = (size_t)(tab2 - key);
                }
                bool duplicate = false;
                char* key_copy = key != NULL ? format_alloc("%.*s", (int)key_length, key) : format_alloc("%.*s", (int)line_length, line);
                for (size_t j = 0; j < seen_count && !duplicate; j += 1)
                {
                    duplicate = strcmp(seen[j], key_copy) == 0;
                }
                if (duplicate)
                {
                    free(key_copy);
                }
                else
                {
                    if (seen_count == seen_capacity)
                    {
                        size_t next = seen_capacity == 0 ? 32 : seen_capacity * 2;
                        char** grown = realloc(seen, next * sizeof(char*));
                        if (grown == NULL)
                        {
                            free(key_copy);
                            ok = false;
                            break;
                        }
                        seen = grown;
                        seen_capacity = next;
                    }
                    seen[seen_count++] = key_copy;
                    char* next = format_alloc("%s%.*s\n", unique, (int)line_length, line);
                    free(unique);
                    unique = next;
                    ok = unique != NULL;
                }
                offset = end < facts_length ? end + 1 : end;
            }
            for (size_t i = 0; i < seen_count; i += 1)
            {
                free(seen[i]);
            }
            free(seen);
            free(facts);
            if (ok)
            {
                ok = write_data(unique_path, unique, strlen(unique), false) && rename(unique_path, facts_path) == 0;
            }
            free(unique);
        }
        result = ok;
    }
    free(since_day);
    return result;
}

static void harvest_command(const char* ledger_path, const char* states_path, const char* facts_path)
{
    char records[PATH_MAX];
    format_text(records, sizeof(records), "%s/records", work_directory);
    if (!make_directories(records))
    {
        exit(1);
    }
    char fetch_path[PATH_MAX];
    char jobs_path[PATH_MAX];
    char unfetched_path[PATH_MAX];
    char run_jobs[PATH_MAX];
    char harvest_path[PATH_MAX];
    format_text(fetch_path, sizeof(fetch_path), "%s/fetch.tsv", work_directory);
    format_text(jobs_path, sizeof(jobs_path), "%s/jobs.tsv", work_directory);
    format_text(unfetched_path, sizeof(unfetched_path), "%s/unfetched", work_directory);
    format_text(run_jobs, sizeof(run_jobs), "%s/run-jobs.tsv", work_directory);
    format_text(harvest_path, sizeof(harvest_path), "%s/harvest.tsv", work_directory);
    char* list_arguments[] = {
        tool_path, "harvest", "--ledger", (char*)ledger_path, "--facts", (char*)facts_path,
        "--states", (char*)states_path, "--list", NULL
    };
    if (run_argv_io(list_arguments, NULL, NULL, fetch_path, false, NULL) != 0)
    {
        exit(1);
    }
    (void)write_data(jobs_path, "", 0, false);
    (void)write_data(unfetched_path, "", 0, false);
    size_t fetch_length = 0;
    char* fetch = read_file_data(fetch_path, &fetch_length);
    size_t offset = 0;
    while (fetch != NULL && offset < fetch_length)
    {
        size_t end = offset;
        while (end < fetch_length && fetch[end] != '\n')
        {
            end += 1;
        }
        if (end > offset)
        {
            char* line = format_alloc("%.*s", (int)(end - offset), fetch + offset);
            char* tab1 = line != NULL ? strchr(line, '\t') : NULL;
            char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
            if (line != NULL && tab1 != NULL && tab2 != NULL)
            {
                *tab1 = 0;
                *tab2 = 0;
                const char* run = tab1 + 1;
                const char* attempt = tab2 + 1;
                char record_path[PATH_MAX];
                format_text(record_path, sizeof(record_path), "%s/%s.tsv", records, run);
                bool fetched = false;
                if (fetch_record(run, attempt, record_path))
                {
                    if (regular_file(record_path) && coverage_format_line(record_path) &&
                        file_has_line(record_path, "hardware_protocol\tcampaign", true))
                    {
                        if (fetch_campaign_jobs(run, attempt, run_jobs))
                        {
                            fetched = true;
                        }
                    }
                    else if (fetch_jobs(run, run_jobs))
                    {
                        fetched = true;
                    }
                }
                if (fetched)
                {
                    size_t job_length = 0;
                    char* job_data = read_file_data(run_jobs, &job_length);
                    if (job_data == NULL || !write_data(jobs_path, job_data, job_length, true))
                    {
                        free(job_data);
                        free(line);
                        free(fetch);
                        exit(1);
                    }
                    free(job_data);
                }
                else
                {
                    append_line_fmt(unfetched_path, "%s\n", run);
                    printf("::warning title=Nightly harvest::run %s could not be read; it is harvested later\n", run);
                }
            }
            free(line);
        }
        offset = end < fetch_length ? end + 1 : end;
    }
    free(fetch);
    size_t unfetched_length = 0;
    char* unfetched = read_file_data(unfetched_path, &unfetched_length);
    size_t facts_length = 0;
    char* facts = read_file_data(facts_path, &facts_length);
    int descriptor = open(harvest_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = descriptor >= 0 && facts != NULL;
    if (ok)
    {
        size_t offset2 = 0;
        while (offset2 < facts_length)
        {
            size_t end = offset2;
            while (end < facts_length && facts[end] != '\n')
            {
                end += 1;
            }
            const char* line = facts + offset2;
            size_t line_length = end - offset2;
            bool skip = false;
            if (line_length > 4 && memcmp(line, "run\t", 4) == 0)
            {
                size_t id_start = 4;
                size_t id_end = id_start;
                while (id_end < line_length && line[id_end] != '\t')
                {
                    id_end += 1;
                }
                size_t run_offset = 0;
                while (!skip && unfetched != NULL && run_offset < unfetched_length)
                {
                    size_t run_end = run_offset;
                    while (run_end < unfetched_length && unfetched[run_end] != '\n')
                    {
                        run_end += 1;
                    }
                    skip = run_end - run_offset == id_end - id_start &&
                           memcmp(unfetched + run_offset, line + id_start, id_end - id_start) == 0;
                    run_offset = run_end < unfetched_length ? run_end + 1 : run_end;
                }
            }
            if (!skip && write(descriptor, line, line_length) != (ssize_t)line_length)
            {
                ok = false;
            }
            if (!skip && write(descriptor, "\n", 1) != 1)
            {
                ok = false;
            }
            offset2 = end < facts_length ? end + 1 : end;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    free(unfetched);
    free(facts);
    if (!ok)
    {
        exit(1);
    }
    size_t job_length = 0;
    char* job_data = read_file_data(jobs_path, &job_length);
    if (job_data != NULL)
    {
        if (!write_data(harvest_path, job_data, job_length, true))
        {
            free(job_data);
            exit(1);
        }
        free(job_data);
    }
    char* harvest_arguments[] = {
        tool_path, "harvest", "--ledger", (char*)ledger_path, "--facts", harvest_path,
        "--states", (char*)states_path, "--records", records, NULL
    };
    if (run_argv_io(harvest_arguments, NULL, NULL, ledger_path, true, NULL) != 0)
    {
        exit(1);
    }
}

static bool contains_any(const char* text, const char* const* needles, size_t count)
{
    bool found = false;
    for (size_t i = 0; i < count && !found; i += 1)
    {
        found = strstr(text, needles[i]) != NULL;
    }
    return found;
}

static char* run_env_capture(char** command, const char* env_name, const char* env_value, int* status_out)
{
    char* arguments[40] = { 0 };
    size_t count = 0;
    arguments[count++] = "env";
    char* assignment = format_alloc("%s=%s", env_name, env_value);
    arguments[count++] = assignment;
    for (size_t i = 0; command[i] != NULL && count + 1 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
    {
        arguments[count++] = command[i];
    }
    arguments[count] = NULL;
    int status = 1;
    size_t length = 0;
    char* output = capture_argv_data(arguments, NULL, NULL, 0, 2, &status, &length);
    free(assignment);
    if (output != NULL)
    {
        trim_newlines(output, &length);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return output;
}

static char* branch_api_capture(char** extra, int* status_out)
{
    char rejected_path[PATH_MAX];
    format_text(rejected_path, sizeof(rejected_path), "%s/branch-token-rejected", work_directory);
    const char* token = getenv("NIGHTLY_BRANCH_TOKEN");
    bool use_fallback = token == NULL || token[0] == 0 || regular_file(rejected_path);
    bool rejected = false;
    int status = 1;
    char* output = NULL;
    if (!use_fallback)
    {
        char* command[32] = { 0 };
        command[0] = gh_command;
        command[1] = "api";
        for (size_t i = 0; extra[i] != NULL && i + 2 < sizeof(command) / sizeof(command[0]); i += 1)
        {
            command[i + 2] = extra[i];
        }
        output = run_env_capture(command, "GH_TOKEN", token, &status);
        if (status != 0)
        {
            static const char* const auth_words[] = {
                "HTTP 401", "Bad credentials", "not accessible by personal access token"
            };
            rejected = output != NULL && contains_any(output, auth_words, 3);
            if (!rejected && output != NULL && strstr(output, "HTTP 404") != NULL)
            {
                char* check_args[] = { gh_command, "api", "repos/buster14a/buster", "--jq", ".id", NULL };
                int check_status = 1;
                char* ignored = run_env_capture(check_args, "GH_TOKEN", token, &check_status);
                free(ignored);
                rejected = check_status != 0;
            }
        }
        if (rejected)
        {
            char* last = last_line_of(output != NULL ? output : "");
            char* warning = format_alloc(
                "::warning title=Nightly branch token::GitHub rejected BUSTER_NIGHTLY_BRANCH_TOKEN (%s), so this job makes "
                "the nightly branches with the workflow token (docs/ci.md, \"Refused branches\")\n",
                last);
            if (warning == NULL || !write_data(rejected_path, warning, strlen(warning), false))
            {
                free(warning);
                free(last);
                free(output);
                fail_status("can't write branch token warning");
            }
            free(warning);
            free(last);
            free(output);
            output = NULL;
            use_fallback = true;
            status = 0;
        }
    }
    if (use_fallback)
    {
        char* arguments[32] = { 0 };
        arguments[0] = gh_command;
        arguments[1] = "api";
        for (size_t i = 0; extra[i] != NULL && i + 2 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
        {
            arguments[i + 2] = extra[i];
        }
        int fallback_status = 1;
        size_t length = 0;
        char* fallback_output = capture_argv_data(arguments, NULL, NULL, 0, 2, &fallback_status, &length);
        if (fallback_output != NULL)
        {
            trim_newlines(fallback_output, &length);
        }
        if (output != NULL)
        {
            free(output);
        }
        output = fallback_output;
        status = fallback_status;
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return output != NULL ? output : format_alloc("%s", "");
}

static void branch_token_warning(void)
{
    char rejected_path[PATH_MAX];
    char warned_path[PATH_MAX];
    format_text(rejected_path, sizeof(rejected_path), "%s/branch-token-rejected", work_directory);
    format_text(warned_path, sizeof(warned_path), "%s/branch-token-warned", work_directory);
    if (nonempty_file(rejected_path) && !regular_file(warned_path))
    {
        size_t length = 0;
        char* data = read_file_data(rejected_path, &length);
        if (data != NULL)
        {
            fwrite(data, 1, length, stdout);
            fflush(stdout);
            free(data);
        }
        touch_file(warned_path);
    }
}

static char* lookup_branch(const char* commit)
{
    char endpoint[512];
    format_text(endpoint, sizeof(endpoint), "repos/%s/git/ref/heads/nightly/%s", repository_name, commit);
    char* arguments[] = { gh_command, "api", endpoint, "--jq", ".object.sha", NULL };
    int status = 1;
    char* output = capture_argv(arguments, NULL, NULL, 1, &status);
    if (status != 0)
    {
        free(output);
        output = format_alloc("%s", "");
    }
    return output != NULL ? output : format_alloc("%s", "");
}

static int ensure_branch(const char* commit)
{
    char* found = lookup_branch(commit);
    int result = 0;
    if (found[0] == 0)
    {
        char endpoint[512];
        char ref_field[256];
        char sha_field[128];
        format_text(endpoint, sizeof(endpoint), "repos/%s/git/refs", repository_name);
        format_text(ref_field, sizeof(ref_field), "ref=refs/heads/nightly/%s", commit);
        format_text(sha_field, sizeof(sha_field), "sha=%s", commit);
        char* extra[] = { "-X", "POST", endpoint, "-f", ref_field, "-f", sha_field, NULL };
        int branch_status = 1;
        char* answer = branch_api_capture(extra, &branch_status);
        if (branch_status != 0)
        {
            free(found);
            found = lookup_branch(commit);
            if (strcmp(found, commit) == 0)
            {
                result = 0;
            }
            else if (strstr(answer, "Resource not accessible by integration") != NULL && strstr(answer, "HTTP 403") != NULL)
            {
                result = 2;
                printf("::warning title=Nightly branch::GitHub refused the workflow token nightly/%s, so nothing is "
                       "dispatched for it in this job; later states are planned instead (docs/ci.md)\n",
                       commit);
            }
            else
            {
                result = 1;
                char* last = last_line_of(answer);
                printf("::warning title=Nightly branch::nightly/%s could not be created (%s); a later step tries again\n",
                       commit, last);
                free(last);
            }
        }
        free(answer);
    }
    else if (strcmp(found, commit) != 0)
    {
        printf("::error title=Nightly branch::nightly/%s points at %s; refusing to dispatch it in this job, and "
               "planning later states instead\n",
               commit, found);
        result = 2;
    }
    free(found);
    return result;
}

static void publish_ledger(const char* cycle)
{
    const char* token = getenv("NIGHTLY_PUBLICATION_TOKEN");
    if (token == NULL || token[0] == 0)
    {
        puts("The ledger is not published: no BUSTER_PERFORMANCE_LEDGER_TOKEN in the nightly-ledger environment (docs/ci.md).");
    }
    else
    {
    char auth_data[1024];
    format_text(auth_data, sizeof(auth_data), "x-access-token:%s", token);
    char* header = base64_encode(auth_data, strlen(auth_data));
    if (header == NULL)
    {
        fail_status("out of memory");
    }
    printf("::add-mask::%s\n", header);
    char header_argument[2048];
    format_text(header_argument, sizeof(header_argument), "http.https://github.com/.extraheader=AUTHORIZATION: basic %s", header);
    char log_path[PATH_MAX];
    char target[PATH_MAX];
    format_text(log_path, sizeof(log_path), "%s/publication.log", work_directory);
    format_text(target, sizeof(target), "%s/publication", work_directory);
    (void)write_data(log_path, "", 0, false);
    if (!remove_tree_path(target))
    {
        free(header);
        fail_status("can't clear publication directory");
    }
    const char* remote_setting = getenv("NIGHTLY_PERFORMANCE_REMOTE");
    char remote[512];
    format_text(remote, sizeof(remote), "%s",
                remote_setting != NULL && remote_setting[0] != 0 ? remote_setting
                                                                   : "https://github.com/buster14a/buster-performance.git");
    char* clone_arguments[] = {
        "env", "GIT_TERMINAL_PROMPT=0", "git", "-c", header_argument, "clone", "-q", "--depth", "1",
        "--branch", "nightly-ledger", remote, target, NULL
    };
    bool published = true;
    if (run_argv_append(clone_arguments, NULL, NULL, false, log_path, true) != 0)
    {
        if (!remove_tree_path(target))
        {
            free(header);
            fail_status("can't clear publication directory");
        }
        char* init_arguments[] = { "git", "init", "-q", "-b", "nightly-ledger", target, NULL };
        if (run_argv(init_arguments, NULL, NULL, NULL) != 0)
        {
            free(header);
            exit(1);
        }
    }
    char reports[PATH_MAX];
    char ledger_target[PATH_MAX];
    char report_target[PATH_MAX];
    format_text(reports, sizeof(reports), "%s/nightly/reports", target);
    format_text(ledger_target, sizeof(ledger_target), "%s/nightly/main-coverage.tsv", target);
    format_text(report_target, sizeof(report_target), "%s/nightly/reports/%s.md", target, cycle);
    if (!make_directories(reports))
    {
        free(header);
        fail_status("can't create publication reports");
    }
    char ledger_source[PATH_MAX];
    char report_source[PATH_MAX];
    format_text(ledger_source, sizeof(ledger_source), "%s/ledger.tsv", work_directory);
    format_text(report_source, sizeof(report_source), "%s/report.md", work_directory);
    copy_file_path(ledger_source, ledger_target);
    if (regular_file(report_source))
    {
        copy_file_path(report_source, report_target);
    }
    char* add_arguments[] = { "git", "-C", target, "add", "nightly", NULL };
    if (run_argv(add_arguments, NULL, NULL, NULL) != 0)
    {
        free(header);
        exit(1);
    }
    char* diff_arguments[] = { "git", "-C", target, "diff", "--cached", "--quiet", NULL };
    if (run_argv(diff_arguments, NULL, NULL, "/dev/null") != 0)
    {
        const char* run = getenv("GITHUB_RUN_ID");
        char message[256];
        format_text(message, sizeof(message), "Nightly ledger: cycle %s (buster run %s)", cycle,
                    run != NULL && run[0] != 0 ? run : "local");
        char* commit_arguments[] = {
            "git", "-C", target, "-c", "user.name=github-actions[bot]", "-c",
            "user.email=41898282+github-actions[bot]@users.noreply.github.com", "commit", "-q", "-m", message, NULL
        };
        int commit_status = run_argv_append(commit_arguments, NULL, NULL, false, log_path, true);
        if (commit_status != 0)
        {
            published = false;
        }
        else
        {
            char* push_arguments[] = {
                "env", "GIT_TERMINAL_PROMPT=0", "git", "-C", target, "-c", header_argument, "push", "-q", remote,
                "HEAD:nightly-ledger", NULL
            };
            if (run_argv_append(push_arguments, NULL, NULL, false, log_path, true) != 0)
            {
                published = false;
            }
        }
    }
    if (published)
    {
        printf("The ledger is published: buster-performance, branch nightly-ledger, nightly/reports/%s.md.\n", cycle);
    }
    else
    {
        size_t log_length = 0;
        char* log = read_file_data(log_path, &log_length);
        char reason[1024] = { 0 };
        bool have_reason = false;
        char last[1024] = { 0 };
        if (log != NULL)
        {
            size_t offset = 0;
            int picked = 0;
            while (offset < log_length)
            {
                size_t end = offset;
                while (end < log_length && log[end] != '\n')
                {
                    end += 1;
                }
                size_t line_length = end - offset;
                char* line = format_alloc("%.*s", (int)line_length, log + offset);
                if (line != NULL)
                {
                    format_text(last, sizeof(last), "%s", line);
                    if ((strncmp(line, "remote: ", 8) == 0 || strncmp(line, "fatal: ", 7) == 0) && picked < 3)
                    {
                        if (have_reason)
                        {
                            size_t current = strlen(reason);
                            if (current + 1 < sizeof(reason))
                            {
                                reason[current] = ' ';
                                reason[current + 1] = 0;
                            }
                        }
                        size_t current = strlen(reason);
                        snprintf(reason + current, sizeof(reason) - current, "%s", line);
                        have_reason = true;
                        picked += 1;
                    }
                }
                free(line);
                offset = end < log_length ? end + 1 : end;
            }
            free(log);
        }
        const char* detail = have_reason ? reason : last;
        printf("::warning title=Nightly ledger::the ledger could not be published to buster-performance (%s); this run's "
               "artifact keeps it, and the next run publishes it again\n",
               detail);
    }
    free(header);
    }
}

static char* pending_handoff(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    long long count = 0;
    char* entries = format_alloc("");
    if (data != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && data[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), data + offset);
                char* fields[6] = { 0 };
                size_t field_count = 0;
                char* start = line;
                while (field_count < 6)
                {
                    fields[field_count] = start;
                    char* tab = strchr(start, '\t');
                    field_count += 1;
                    if (tab == NULL)
                    {
                        start = NULL;
                        break;
                    }
                    *tab = 0;
                    start = tab + 1;
                }
                if (line != NULL && strcmp(fields[0], "pending") == 0 && field_count >= 6)
                {
                    count += 1;
                    char* next = format_alloc("%s %s,%s,%s,%s,%s", entries, fields[1], fields[2], fields[3], fields[4], fields[5]);
                    free(entries);
                    entries = next;
                }
                free(line);
            }
            offset = end < length ? end + 1 : end;
        }
    }
    free(data);
    char* result = format_alloc("buster-nightly-pending-1 %lld%s", count, entries != NULL ? entries : "");
    free(entries);
    return result != NULL ? result : format_alloc("%s", "");
}

static bool valid_pending_entry(const char* entry, char out[512])
{
    size_t comma_positions[4] = { 0 };
    int commas = 0;
    size_t length = strlen(entry);
    for (size_t i = 0; i < length; i += 1)
    {
        if (entry[i] == ',')
        {
            if (commas >= 4)
            {
                commas = 5;
                break;
            }
            comma_positions[commas++] = i;
        }
    }
    bool valid = commas == 4;
    size_t start = 0;
    for (int i = 0; valid && i < 4; i += 1)
    {
        valid = comma_positions[i] > start;
        start = comma_positions[i] + 1;
    }
    valid = valid && length > start;
    if (valid)
    {
        size_t at = 0;
        for (size_t i = 0; i < length; i += 1)
        {
            out[at++] = entry[i] == ',' ? '\t' : entry[i];
        }
        out[at] = 0;
    }
    return valid;
}

static bool pending_received(const char* text, const char* output_path)
{
    char** words = NULL;
    size_t word_count = 0;
    size_t word_capacity = 0;
    const char* at = text != NULL ? text : "";
    while (*at != 0 && *at != '\n')
    {
        while (*at == ' ' || *at == '\t')
        {
            at += 1;
        }
        if (*at == 0 || *at == '\n')
        {
            break;
        }
        const char* start = at;
        while (*at != 0 && *at != '\n' && *at != ' ' && *at != '\t')
        {
            at += 1;
        }
        if (word_count == word_capacity)
        {
            size_t next = word_capacity == 0 ? 16 : word_capacity * 2;
            char** grown = realloc(words, next * sizeof(char*));
            if (grown == NULL)
            {
                fail_status("out of memory");
            }
            words = grown;
            word_capacity = next;
        }
        words[word_count++] = format_alloc("%.*s", (int)(at - start), start);
    }
    bool valid = word_count >= 2 && strcmp(words[0], "buster-nightly-pending-1") == 0;
    long long count = -1;
    if (valid)
    {
        const char* number = words[1];
        bool syntax = number[0] == '0' ? number[1] == 0 : number[0] >= '1' && number[0] <= '9';
        for (size_t i = 0; syntax && number[i] != 0; i += 1)
        {
            syntax = number[i] >= '0' && number[i] <= '9' && i < 4;
        }
        valid = syntax;
        if (valid)
        {
            count = strtoll(number, NULL, 10);
            valid = word_count == (size_t)count + 2;
        }
    }
    int descriptor = open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (valid)
    {
        for (size_t i = 2; i < word_count && valid; i += 1)
        {
            char converted[512];
            valid = valid_pending_entry(words[i], converted);
            if (valid)
            {
                append_line_fmt(output_path, "pending\t%s\n", converted);
            }
        }
    }
    for (size_t i = 0; i < word_count; i += 1)
    {
        free(words[i]);
    }
    free(words);
    return valid;
}

static long long monotonic_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec;
}

static bool wait_for_plan(long long pause, const char* run, long long deadline)
{
    long long remaining = pause;
    const long long interval = 30;
    char run_copy[64];
    format_text(run_copy, sizeof(run_copy), "%s", run);
    bool result = false;
    bool immediate = false;
    while (positive_decimal_string(run_copy) && remaining > interval && !immediate && !result)
    {
        char* sleep_arguments[] = { "sleep", "30", NULL };
        if (run_argv(sleep_arguments, NULL, NULL, NULL) != 0)
        {
            immediate = true;
            break;
        }
        const char* override = getenv("NIGHTLY_OVERRIDE");
        if ((override == NULL || override[0] == 0) && now_number() >= deadline)
        {
            immediate = true;
            break;
        }
        long long started = monotonic_seconds();
        char endpoint[512];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s", repository_name, run_copy);
        char* lookup_arguments[] = {
            "timeout", "--kill-after=1s", "5s", gh_command, "api", endpoint, NULL
        };
        int lookup_status = 1;
        char* response = capture_argv(lookup_arguments, NULL, NULL, 1, &lookup_status);
        if (lookup_status == 0 && response != NULL)
        {
            char* check_arguments[] = {
                "jq", "-e", "-s", "--arg", "run", run_copy,
                "length == 1 and (.[0] | type == \"object\" and\n"
                "    (.id | type == \"number\" and tostring == $run) and .event == \"workflow_dispatch\" and\n"
                "    .path == \".github/workflows/9700x.yml\" and .status == \"completed\" and\n"
                "    (.conclusion | type == \"string\" and length > 0))",
                NULL
            };
            int check_status = 1;
            size_t ignored_length = 0;
            char* ignored = capture_argv_data(check_arguments, NULL, response, strlen(response), 1, &check_status, &ignored_length);
            free(ignored);
            if (check_status == 0)
            {
                result = true;
            }
        }
        else
        {
            run_copy[0] = 0;
        }
        free(response);
        remaining -= interval + (monotonic_seconds() - started);
    }
    if (!immediate && !result)
    {
        long long wait_seconds = remaining > 0 ? remaining : 0;
        char sleep_text[32];
        format_text(sleep_text, sizeof(sleep_text), "%lld", wait_seconds);
        char* sleep_arguments[] = { "sleep", sleep_text, NULL };
        if (run_argv(sleep_arguments, NULL, NULL, NULL) != 0)
        {
            result = false;
        }
    }
    return immediate ? false : result;
}

static char* ledger_cycle_snapshot(const char* ledger_path, const char* cycle)
{
    size_t length = 0;
    char* data = read_file_data(ledger_path, &length);
    char* result = format_alloc("%s", "");
    if (data != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && data[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), data + offset);
                char* tab1 = line != NULL ? strchr(line, '\t') : NULL;
                char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
                char* tab3 = tab2 != NULL ? strchr(tab2 + 1, '\t') : NULL;
                if (line != NULL && tab1 != NULL && tab2 != NULL && tab3 != NULL)
                {
                    *tab1 = 0;
                    *tab2 = 0;
                    *tab3 = 0;
                    if (strcmp(line, "cycle") == 0 && strcmp(tab1 + 1, cycle) == 0)
                    {
                        free(result);
                        result = format_alloc("%s", tab2 + 1);
                    }
                }
                free(line);
            }
            offset = end < length ? end + 1 : end;
        }
    }
    free(data);
    return result;
}

static bool collect_nightly_refs(char* refs_path)
{
    char endpoint[512];
    format_text(endpoint, sizeof(endpoint), "repos/%s/git/matching-refs/heads/nightly/", repository_name);
    char* arguments[] = { gh_command, "api", "--paginate", endpoint, "--jq", ".[].ref", NULL };
    int status = 1;
    char* output = capture_argv(arguments, NULL, NULL, 1, &status);
    bool ok = status == 0 && output != NULL;
    if (!ok)
    {
        (void)write_data(refs_path, "", 0, false);
    }
    else
    {
        char* filtered = format_alloc("");
        size_t offset = 0;
        size_t length = strlen(output);
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && output[end] != '\n')
            {
                end += 1;
            }
            char* line = format_alloc("%.*s", (int)(end - offset), output + offset);
            const char* prefix = "refs/heads/nightly/";
            if (line != NULL && strlen(line) == strlen(prefix) + 40 && strncmp(line, prefix, strlen(prefix)) == 0 &&
                valid_sha(line + strlen(prefix)))
            {
                char* next = format_alloc("%s%s\n", filtered, line + strlen(prefix));
                free(filtered);
                filtered = next;
            }
            free(line);
            offset = end < length ? end + 1 : end;
        }
        ok = filtered != NULL && write_data(refs_path, filtered, strlen(filtered), false);
        free(filtered);
    }
    free(output);
    return ok;
}



static void coordinate_command(int argc, char** argv)
{
    const char* phase = NULL;
    const char* mode = NULL;
    for (int i = 0; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--phase") == 0 && i + 1 < argc)
        {
            phase = argv[++i];
        }
        else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
        {
            mode = argv[++i];
        }
        else
        {
            fprintf(stderr, "nightly-worker: unknown option %s\n", argv[i]);
            exit(2);
        }
    }
    if (phase == NULL || mode == NULL || (strcmp(phase, "prepare") != 0 && strcmp(phase, "window") != 0) ||
        (strcmp(mode, "run") != 0 && strcmp(mode, "dry-run") != 0))
    {
        exit(1);
    }
    const char* coordinator = getenv("GITHUB_RUN_ID");
    if (coordinator == NULL || coordinator[0] == 0)
    {
        fail_status("GITHUB_RUN_ID is required");
    }
    char states_path[PATH_MAX];
    char facts_path[PATH_MAX];
    char ledger_path[PATH_MAX];
    char refs_path[PATH_MAX];
    char pending_path[PATH_MAX];
    char refused_path[PATH_MAX];
    char report_path[PATH_MAX];
    char plan_path[PATH_MAX];
    format_text(states_path, sizeof(states_path), "%s/states.tsv", work_directory);
    format_text(facts_path, sizeof(facts_path), "%s/facts.tsv", work_directory);
    format_text(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", work_directory);
    format_text(refs_path, sizeof(refs_path), "%s/refs.tsv", work_directory);
    format_text(pending_path, sizeof(pending_path), "%s/pending.tsv", work_directory);
    format_text(refused_path, sizeof(refused_path), "%s/refused.tsv", work_directory);
    format_text(report_path, sizeof(report_path), "%s/report.md", work_directory);
    format_text(plan_path, sizeof(plan_path), "%s/plan.tsv", work_directory);
    const char* started_setting = getenv("NIGHTLY_STARTED");
    long long started = started_setting != NULL && started_setting[0] != 0 ? strtoll(started_setting, NULL, 10) : now_number();
    const char* job_limit_setting = getenv("NIGHTLY_JOB_LIMIT");
    long long job_limit = job_limit_setting != NULL && job_limit_setting[0] != 0 ? strtoll(job_limit_setting, NULL, 10) : 20700;
    long long sequence = 1;
    (void)write_data(pending_path, "", 0, false);
    (void)write_data(refused_path, "", 0, false);
    if (strcmp(phase, "window") == 0)
    {
        const char* sequence_setting = getenv("NIGHTLY_SEQUENCE");
        sequence = sequence_setting != NULL && sequence_setting[0] != 0 ? strtoll(sequence_setting, NULL, 10) : 10001;
        const char* pending_input = getenv("NIGHTLY_PENDING");
        if (!pending_received(pending_input != NULL ? pending_input : "", pending_path))
        {
            printf("::error title=Nightly coordinator::the prepare job's pending dispatches did not reach this job, so "
                   "nothing is planned (a dispatch the runs do not show yet could be repeated): %s\n",
                   pending_input != NULL && pending_input[0] != 0 ? pending_input : "none");
            exit(1);
        }
    }
    load_states(states_path);
    char main_value[64];
    format_text(main_value, sizeof(main_value), "%s", main_head);
    load_ledger(ledger_path);
    char* now_text = now_value();
    char* times_arguments[] = { tool_path, "window-times", "--now", now_text, NULL };
    int times_status = 1;
    char* times = capture_argv(times_arguments, NULL, NULL, 0, &times_status);
    if (times_status != 0 || times == NULL)
    {
        free(times);
        free(now_text);
        exit(1);
    }
    char* cycle = line_first_field(times, "cycle");
    char* start_text = line_first_field(times, "start");
    char* deadline_text = line_first_field(times, "deadline");
    long long start = strtoll(start_text, NULL, 10);
    long long deadline = strtoll(deadline_text, NULL, 10);
    free(start_text);
    free(deadline_text);
    free(times);
    free(now_text);
    const char* snapshot = getenv("NIGHTLY_SNAPSHOT");
    if (strcmp(phase, "window") == 0 && snapshot != NULL && valid_sha(snapshot))
    {
        size_t ledger_length = 0;
        char* ledger_data = read_file_data(ledger_path, &ledger_length);
        bool has_cycle = false;
        char* expected = format_alloc("cycle\t%s", cycle);
        size_t expected_length = expected != NULL ? strlen(expected) : 0;
        size_t offset = 0;
        while (!has_cycle && ledger_data != NULL && offset < ledger_length)
        {
            size_t end = offset;
            while (end < ledger_length && ledger_data[end] != '\n')
            {
                end += 1;
            }
            has_cycle = end - offset >= expected_length && memcmp(ledger_data + offset, expected, expected_length) == 0 &&
                        (end - offset == expected_length || ledger_data[offset + expected_length] == '\t');
            offset = end < ledger_length ? end + 1 : end;
        }
        free(expected);
        free(ledger_data);
        if (!has_cycle)
        {
            char* current = now_value();
            append_line_fmt(ledger_path, "cycle\t%s\t%s\t%s\t%s\n", cycle, snapshot, coordinator, current);
            free(current);
        }
    }
    const char* iterations_setting = getenv("NIGHTLY_ITERATIONS");
    const char* nightly_now_setting = getenv("NIGHTLY_NOW");
    long long limit = -1;
    if (iterations_setting != NULL && iterations_setting[0] != 0)
    {
        limit = strtoll(iterations_setting, NULL, 10);
    }
    else if (nightly_now_setting != NULL && nightly_now_setting[0] != 0)
    {
        limit = 1;
    }
    const char* sleep_setting = getenv("NIGHTLY_SLEEP");
    long long pause = sleep_setting != NULL && sleep_setting[0] != 0 ? strtoll(sleep_setting, NULL, 10) : 90;
    bool waits = strcmp(phase, "prepare") == 0 && strcmp(mode, "run") == 0 &&
                 (getenv("NIGHTLY_OVERRIDE") == NULL || getenv("NIGHTLY_OVERRIDE")[0] == 0) &&
                 now_number() < start && (start - started) <= 21300;
    long long iterations = 0;
    bool handoff = false;
    const char* override_setting = getenv("NIGHTLY_OVERRIDE");
    const char* override_value = override_setting != NULL ? override_setting : "";
    char last_woken_run[64] = { 0 };
    for (;;)
    {
        iterations += 1;
        int days = iterations == 1 ? 14 : 1;
        if (!load_runs(facts_path, days))
        {
            if (iterations == 1)
            {
                puts("::error title=Nightly coordinator::the runs could not be listed");
                exit(1);
            }
            puts("::warning title=Nightly coordinator::the runs could not be listed; nothing is planned until they are");
            if (limit >= 0 && iterations >= limit)
            {
                break;
            }
            char sleep_text[32];
            format_text(sleep_text, sizeof(sleep_text), "%lld", pause);
            char* sleep_arguments[] = { "sleep", sleep_text, NULL };
            (void)run_argv(sleep_arguments, NULL, NULL, NULL);
            continue;
        }
        harvest_command(ledger_path, states_path, facts_path);
        (void)collect_nightly_refs(refs_path);
        char* now_for_plan = now_value();
        const char* preparations_setting = getenv("NIGHTLY_PREPARATIONS");
        const char* preparations_value = preparations_setting != NULL && preparations_setting[0] != 0 ? preparations_setting : "3";
        char sequence_text[32];
        char earlier_text[32];
        format_text(sequence_text, sizeof(sequence_text), "%lld", sequence);
        format_text(earlier_text, sizeof(earlier_text), "%lld", earlier_states);
        char* plan_arguments[48] = { 0 };
        int plan_count = 0;
        plan_arguments[plan_count++] = tool_path;
        plan_arguments[plan_count++] = "plan";
        plan_arguments[plan_count++] = "--states";
        plan_arguments[plan_count++] = states_path;
        plan_arguments[plan_count++] = "--ledger";
        plan_arguments[plan_count++] = ledger_path;
        plan_arguments[plan_count++] = "--facts";
        plan_arguments[plan_count++] = facts_path;
        plan_arguments[plan_count++] = "--now";
        plan_arguments[plan_count++] = now_for_plan;
        plan_arguments[plan_count++] = "--main";
        plan_arguments[plan_count++] = main_value;
        plan_arguments[plan_count++] = "--mode";
        plan_arguments[plan_count++] = (char*)mode;
        plan_arguments[plan_count++] = "--coordinator";
        plan_arguments[plan_count++] = (char*)coordinator;
        plan_arguments[plan_count++] = "--sequence";
        plan_arguments[plan_count++] = sequence_text;
        plan_arguments[plan_count++] = "--pending";
        plan_arguments[plan_count++] = pending_path;
        plan_arguments[plan_count++] = "--refs";
        plan_arguments[plan_count++] = refs_path;
        plan_arguments[plan_count++] = "--report";
        plan_arguments[plan_count++] = report_path;
        plan_arguments[plan_count++] = "--override";
        plan_arguments[plan_count++] = (char*)override_value;
        plan_arguments[plan_count++] = "--earlier";
        plan_arguments[plan_count++] = earlier_text;
        plan_arguments[plan_count++] = "--preparations";
        plan_arguments[plan_count++] = (char*)preparations_value;
        plan_arguments[plan_count++] = "--refused";
        plan_arguments[plan_count++] = refused_path;
        if (strcmp(phase, "prepare") == 0)
        {
            plan_arguments[plan_count++] = "--prepare-only";
        }
        plan_arguments[plan_count] = NULL;
        if (run_argv(plan_arguments, NULL, NULL, plan_path) != 0)
        {
            free(now_for_plan);
            exit(1);
        }
        free(now_for_plan);
        size_t plan_length = 0;
        char* plan_data = read_file_data(plan_path, &plan_length);
        if (plan_data != NULL)
        {
            fwrite(plan_data, 1, plan_length, stdout);
            fflush(stdout);
            free(plan_data);
        }
        char verdict[32] = { 0 };
        char watch_run[64] = { 0 };
        bool replan = false;
        size_t plan_offset = 0;
        size_t current_plan_length = 0;
        char* full_read = read_file_data(plan_path, &current_plan_length);
        while (full_read != NULL && plan_offset < current_plan_length)
        {
            size_t end = plan_offset;
            while (end < current_plan_length && full_read[end] != '\n')
            {
                end += 1;
            }
            if (end > plan_offset)
            {
                char* line = format_alloc("%.*s", (int)(end - plan_offset), full_read + plan_offset);
                char* original_line = line != NULL ? strdup(line) : NULL;
                char* fields[16] = { 0 };
                int field_count = 0;
                if (line != NULL)
                {
                    char* cursor = line;
                    while (field_count < 16)
                    {
                        fields[field_count++] = cursor;
                        char* tab = strchr(cursor, '\t');
                        if (tab == NULL)
                        {
                            break;
                        }
                        *tab = 0;
                        cursor = tab + 1;
                    }
                }
                if (field_count > 0)
                {
                    if (strcmp(fields[0], "pin") == 0)
                    {
                        const char* rest = original_line != NULL ? strchr(original_line, '\t') : NULL;
                        if (rest != NULL)
                        {
                            append_line_fmt(ledger_path, "%s\n", rest + 1);
                        }
                    }
                    else if (strcmp(fields[0], "dispatch") == 0 && field_count >= 5)
                    {
                        const char* purpose = fields[1];
                        const char* hardware = fields[2];
                        const char* commit = fields[3];
                        const char* request = fields[4];
                        const char* pinned = field_count > 5 ? fields[5] : "";
                        const char* base = field_count > 6 ? fields[6] : "-";
                        if (!valid_sha(commit) || !valid_sha(pinned))
                        {
                            exit(1);
                        }
                        int branch = ensure_branch(commit);
                        if (branch == 0)
                        {
                            char ref_name[128];
                            format_text(ref_name, sizeof(ref_name), "nightly/%s", commit);
                            char purpose_field[256];
                            char hardware_field[256];
                            char snapshot_field[256];
                            char request_field[512];
                            format_text(purpose_field, sizeof(purpose_field), "purpose=%s", purpose);
                            format_text(hardware_field, sizeof(hardware_field), "hardware=%s", hardware);
                            format_text(snapshot_field, sizeof(snapshot_field), "snapshot=%s", pinned);
                            format_text(request_field, sizeof(request_field), "request=%s", request);
                            char override_field[512];
                            char base_field[128];
                            bool has_override = override_value[0] != 0;
                            if (has_override)
                            {
                                format_text(override_field, sizeof(override_field), "override=%s", override_value);
                            }
                            bool has_base = false;
                            if (strcmp(base, "-") != 0)
                            {
                                if (!valid_sha(base))
                                {
                                    exit(1);
                                }
                                char blob_key[128];
                                format_text(blob_key, sizeof(blob_key), "%s:.github/workflows/9700x.yml", commit);
                                char history_command[PATH_MAX];
                                format_text(history_command, sizeof(history_command), "%s/history.git", work_directory);
                                char* cat_arguments[] = { "git", "-C", history_command, "cat-file", "blob", blob_key, NULL };
                                int cat_status = 1;
                                char* workflow_text = capture_argv(cat_arguments, NULL, NULL, 1, &cat_status);
                                has_base = cat_status == 0 && workflow_text != NULL &&
                                           text_has_line(workflow_text, "      paired_base:");
                                free(workflow_text);
                                if (has_base)
                                {
                                    format_text(base_field, sizeof(base_field), "paired_base=%s", base);
                                }
                            }
                            char* run_arguments[32] = { 0 };
                            int run_count = 0;
                            run_arguments[run_count++] = gh_command;
                            run_arguments[run_count++] = "workflow";
                            run_arguments[run_count++] = "run";
                            run_arguments[run_count++] = "9700x.yml";
                            run_arguments[run_count++] = "--repo";
                            run_arguments[run_count++] = repository_name;
                            run_arguments[run_count++] = "--ref";
                            run_arguments[run_count++] = ref_name;
                            run_arguments[run_count++] = "-f";
                            run_arguments[run_count++] = purpose_field;
                            run_arguments[run_count++] = "-f";
                            run_arguments[run_count++] = hardware_field;
                            run_arguments[run_count++] = "-f";
                            run_arguments[run_count++] = snapshot_field;
                            run_arguments[run_count++] = "-f";
                            run_arguments[run_count++] = request_field;
                            if (has_override)
                            {
                                run_arguments[run_count++] = "-f";
                                run_arguments[run_count++] = override_field;
                            }
                            if (has_base)
                            {
                                run_arguments[run_count++] = "-f";
                                run_arguments[run_count++] = base_field;
                            }
                            run_arguments[run_count] = NULL;
                            int workflow_status = run_argv(run_arguments, NULL, NULL, NULL);
                            if (workflow_status != 0)
                            {
                                free(line);
                                free(full_read);
                                exit(workflow_status);
                            }
                            char* dispatched_at = now_value();
                            append_line_fmt(pending_path, "pending\t%s\t%s\t%s\t%s\t%s\n", request, purpose, hardware,
                                            commit, dispatched_at);
                            free(dispatched_at);
                        }
                        else if (branch == 2)
                        {
                            append_line_fmt(refused_path, "%s\n", commit);
                            replan = true;
                        }
                        sequence += 1;
                    }
                    else if (strcmp(fields[0], "cancel") == 0 && field_count >= 2)
                    {
                        char endpoint[512];
                        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/cancel", repository_name, fields[1]);
                        char* cancel_arguments[] = { gh_command, "api", "-X", "POST", endpoint, NULL };
                        (void)run_argv_io(cancel_arguments, NULL, NULL, "/dev/null", false, NULL);
                    }
                    else if (strcmp(fields[0], "prune") == 0 && field_count >= 2)
                    {
                        char endpoint[512];
                        format_text(endpoint, sizeof(endpoint), "repos/%s/git/refs/heads/nightly/%s", repository_name, fields[1]);
                        char* extra[] = { "-X", "DELETE", endpoint, NULL };
                        int prune_status = 1;
                        char* ignored = branch_api_capture(extra, &prune_status);
                        free(ignored);
                    }
                    else if (strcmp(fields[0], "alert") == 0 && field_count >= 2)
                    {
                        printf("::warning title=Nightly backlog::%s\n", fields[1]);
                    }
                    else if (strcmp(fields[0], "would-dispatch") == 0)
                    {
                        sequence += 1;
                    }
                    else if (strcmp(fields[0], "watch-run") == 0)
                    {
                        format_text(watch_run, sizeof(watch_run), "%s", field_count >= 2 ? fields[1] : "");
                    }
                    else if (strcmp(fields[0], "wait") == 0 || strcmp(fields[0], "done") == 0)
                    {
                        format_text(verdict, sizeof(verdict), "%s", fields[0]);
                    }
                }
                free(original_line);
                free(line);
            }
            plan_offset = end < current_plan_length ? end + 1 : end;
        }
        free(full_read);
        branch_token_warning();
        long long now_check = now_number();
        if (strcmp(phase, "window") == 0 && strcmp(verdict, "wait") == 0 && (now_check - started) >= job_limit &&
            (override_value[0] != 0 || now_check < deadline))
        {
            handoff = true;
            printf("The window is still open after %lld minutes of this job: the continuation job takes over.\n",
                   (now_check - started) / 60);
            break;
        }
        if (limit >= 0 && iterations >= limit)
        {
            break;
        }
        if (replan)
        {
            continue;
        }
        if (strcmp(phase, "prepare") == 0)
        {
            if (!waits || now_number() >= start)
            {
                break;
            }
            long long remaining = start - now_number();
            long long sleep_seconds = pause;
            if (sleep_setting == NULL || sleep_setting[0] == 0)
            {
                sleep_seconds = remaining < 300 ? remaining : 300;
            }
            char sleep_text[32];
            format_text(sleep_text, sizeof(sleep_text), "%lld", sleep_seconds);
            char* sleep_arguments[] = { "sleep", sleep_text, NULL };
            (void)run_argv(sleep_arguments, NULL, NULL, NULL);
            continue;
        }
        if (strcmp(verdict, "wait") != 0 || (override_value[0] == 0 && now_number() >= deadline))
        {
            break;
        }
        if (strcmp(watch_run, last_woken_run) == 0)
        {
            watch_run[0] = 0;
        }
        if (wait_for_plan(pause, watch_run, deadline))
        {
            format_text(last_woken_run, sizeof(last_woken_run), "%s", watch_run);
        }
    }
    size_t report_length = 0;
    char* report = read_file_data(report_path, &report_length);
    if (report != NULL)
    {
        append_summary(report, report_length);
        free(report);
    }
    if (strcmp(phase, "prepare") == 0 || handoff)
    {
        char* snapshot_output = ledger_cycle_snapshot(ledger_path, cycle);
        append_output("snapshot", snapshot_output);
        free(snapshot_output);
        char* pending_output = pending_handoff(pending_path);
        append_output("pending", pending_output);
        free(pending_output);
    }
    if (strcmp(phase, "window") == 0)
    {
        append_output("continue", handoff ? "reachable" : "closed");
    }
    publish_ledger(cycle);
    if (strcmp(phase, "prepare") == 0)
    {
        long long current = now_number();
        if (strcmp(mode, "run") == 0 && override_value[0] != 0)
        {
            printf("Override: %s; the window job admits hardware now.\n", override_value);
            append_output("window", "reachable");
        }
        else if (waits)
        {
            if (current < start && (nightly_now_setting == NULL || nightly_now_setting[0] == 0))
            {
                long long wait_seconds = start - current;
                char sleep_text[32];
                format_text(sleep_text, sizeof(sleep_text), "%lld", wait_seconds);
                char* sleep_arguments[] = { "sleep", sleep_text, NULL };
                (void)run_argv(sleep_arguments, NULL, NULL, NULL);
            }
            append_output("window", "reachable");
        }
        else if (strcmp(mode, "run") == 0 && current >= start && current < deadline)
        {
            append_output("window", "reachable");
        }
        else
        {
            append_output("window", "closed");
        }
    }
    free(cycle);
}

static bool copy_executable(const char* source, const char* destination)
{
    int input = open(source, O_RDONLY);
    int output = input >= 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    bool ok = input >= 0 && output >= 0;
    struct stat info;
    if (ok && fstat(input, &info) == 0)
    {
        (void)fchmod(output, info.st_mode & 07777);
    }
    unsigned char buffer[65536];
    while (ok)
    {
        ssize_t got = read(input, buffer, sizeof(buffer));
        if (got > 0)
        {
            size_t offset = 0;
            while (ok && offset < (size_t)got)
            {
                ssize_t written = write(output, buffer + offset, (size_t)got - offset);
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
        }
        else if (got == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            ok = false;
        }
    }
    if (input >= 0)
    {
        close(input);
    }
    if (output >= 0)
    {
        ok = close(output) == 0 && ok;
    }
    return ok;
}

static bool resolve_worker_source_root(void)
{
    char cwd[PATH_MAX];
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    const char* candidates[2] = { configured, getcwd(cwd, sizeof(cwd)) ? cwd : NULL };
    bool found = false;
    for (int i = 0; i < 2 && !found; i += 1)
    {
        if (candidates[i] != NULL && candidates[i][0] != 0)
        {
            char path[PATH_MAX];
            format_text(path, sizeof(path), "%s/src/buster/tools/ci/nightly.c", candidates[i]);
            if (regular_file(path))
            {
                format_text(source_root, sizeof(source_root), "%s", candidates[i]);
                found = true;
            }
        }
    }
    return found;
}

int main(int argc, char** argv)
{
    const char* repository = getenv("GITHUB_REPOSITORY");
    if (repository == NULL || strcmp(repository, "buster14a/buster") != 0)
    {
        exit(1);
    }
    format_text(repository_name, sizeof(repository_name), "%s", repository);
    if (argc < 3)
    {
        fputs("usage: nightly-worker evidence|coverage|stale|record|coordinate DIRECTORY [OPTIONS]\n", stderr);
        exit(1);
    }
    const char* command = argv[1];
    format_text(work_directory, sizeof(work_directory), "%s", argv[2]);
    if (!make_directories(work_directory))
    {
        exit(1);
    }
    const char* gh_setting = getenv("NIGHTLY_GH");
    format_text(gh_command, sizeof(gh_command), "%s", gh_setting != NULL && gh_setting[0] != 0 ? gh_setting : "gh");
    format_text(tool_path, sizeof(tool_path), "%s/nightly", work_directory);
    const char* test_tool = getenv("NIGHTLY_TEST_TOOL");
    if (test_tool != NULL && test_tool[0] != 0)
    {
        if (!copy_executable(test_tool, tool_path))
        {
            exit(1);
        }
    }
    else
    {
        if (!resolve_worker_source_root())
        {
            fputs("nightly-worker: cannot find src/buster/tools/ci/nightly.c\n", stderr);
            exit(1);
        }
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s/src/buster/tools/ci/nightly.c", source_root);
        char* compile_arguments[] = {
            "cc", "-std=c17", "-O0", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            source, "-o", tool_path, NULL
        };
        int compile_status = run_argv(compile_arguments, NULL, NULL, NULL);
        if (compile_status != 0)
        {
            exit(compile_status);
        }
    }
    int result = 0;
    if (strcmp(command, "evidence") == 0)
    {
        const char* event = getenv("GITHUB_EVENT_NAME");
        const char* commit = getenv("GITHUB_SHA");
        const char* run = getenv("GITHUB_RUN_ID");
        if (event == NULL || commit == NULL || run == NULL)
        {
            exit(1);
        }
        fetch_top_level(event, commit, run);
    }
    else if (strcmp(command, "coverage") == 0)
    {
        coverage_command();
    }
    else if (strcmp(command, "stale") == 0)
    {
        stale_command();
    }
    else if (strcmp(command, "record") == 0)
    {
        record_command();
    }
    else if (strcmp(command, "coordinate") == 0)
    {
        coordinate_command(argc - 3, argv + 3);
    }
    else
    {
        fprintf(stderr, "nightly-worker: unknown command %s\n", command);
        result = 2;
    }
    return result;
}
