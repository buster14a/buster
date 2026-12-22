// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Read-only collection for nightly.c's calendar-cycle observer (#3627). Never dispatch, cancel, rerun, change a ref or
// publish a replacement ledger here.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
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

#define BUSTER_OBSERVE_PAGE_BYTES 16777216u
#define BUSTER_OBSERVE_JSON_LIMIT 16777217u

typedef struct ObserverBuffer ObserverBuffer;
struct ObserverBuffer
{
    char* data;
    size_t length;
    size_t capacity;
};

static char observer_source_root[PATH_MAX];
static char output_directory[PATH_MAX];
static char repository_name[256];
static char tool_path[PATH_MAX];
static char gh_command[PATH_MAX];
static char since_date[64];
static long long snapshot_seconds;
static long long started_seconds;
static long long request_limit;
static long long time_limit;
static long long page_limit;
static long long attempt_limit;
static long long requests_made;
static bool collection_complete;
static char ledger_status[64];
static long long ledger_published;
static long long ledger_fetched;
static long long worker_start;
static long long worker_end;
static char worker_blocks[256];
static bool finishing_called;

static const char* const run_schema_filter =
    "def positive_integer: type == \"number\" and . > 0 and floor == .;\n"
    "def instant: type == \"string\" and test(\"^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$\") and "
    "(try (fromdateiso8601 | type == \"number\") catch false);\n"
    "def nightly_name:\n"
    "    . as $run |\n"
    "    if (.display_title | startswith(\"Nightly \")) then\n"
    "        ((.display_title | capture(\"^Nightly (?<purpose>snapshot|backlog) \\\\((?<flavor>admit|defer)\\\\) of "
    "(?<sha>[0-9a-f]{40}) \\\\[(?<date>[0-9]{8})\\\\.[0-9]+\\\\.[0-9]+\\\\.(?<request>admit|defer)\\\\]$\")) // null) as $name |\n"
    "        $name != null and $name.sha == $run.head_sha and $name.flavor == $name.request and "
    "$run.head_branch == (\"nightly/\" + $run.head_sha)\n"
    "    else true end;\n"
    "def valid_run:\n"
    "    try ((.id | positive_integer) and (.run_attempt | positive_integer) and\n"
    "        .head_repository.id == 1421805693 and .event == \"workflow_dispatch\" and\n"
    "        .path == \".github/workflows/9700x.yml\" and (.head_sha | type == \"string\" and test(\"^[0-9a-f]{40}$\")) and\n"
    "        (.head_branch | type == \"string\" and length > 0) and (.display_title | type == \"string\" and length > 0) and\n"
    "        (.status | IN(\"completed\", \"queued\", \"in_progress\", \"waiting\", \"pending\", \"requested\")) and\n"
    "        (.conclusion == null or (.conclusion | type == \"string\" and length > 0)) and\n"
    "        (.created_at | instant) and (.updated_at | instant) and nightly_name) catch false;\n";

static const char* const native_window_filter =
    "    def epoch: if . == null then 0 else fromdateiso8601 end;\n"
    "    def ordered_times:\n"
    "        try ((.started_at | instant) and (.completed_at | instant) and\n"
    "            ((.started_at | fromdateiso8601) <= (.completed_at | fromdateiso8601))) catch false;\n"
    "    [.jobs[] | select(.name == \"Prepare native campaign on Benchpress (Ryzen 7 9700X)\" or "
    "(.name | startswith(\"Native measurement block (\")))] as $native |\n"
    "    if ($native | length) != 0 then\n"
    "        if all($native[]; if .status == \"completed\" and .conclusion == \"success\" then ordered_times else true end) then\n"
    "            [($native | sort_by(.started_at | epoch) | .[0].id),\n"
    "             ($native | map(.started_at | epoch) | min),\n"
    "             ($native | map(.completed_at | epoch) | max)]\n"
    "        else error(\"Successful native job has invalid timestamps\") end\n"
    "    else\n"
    "        .jobs[] | select(.name == \"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\") |\n"
    "        [.id, (.started_at | epoch), (.completed_at | epoch)]\n"
    "    end | @tsv\n";

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("nightly-observe: path or command too long\n", stderr);
        exit(2);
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

static void fail_message(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("nightly-observe: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

static long long monotonic_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec;
}

static long long elapsed_seconds(void)
{
    return monotonic_seconds() - started_seconds;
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

static bool nonempty(const char* path)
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

static void append_line(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (length >= 0)
    {
        text = malloc((size_t)length + 1);
        if (text != NULL)
        {
            va_list copy;
            va_start(copy, format);
            (void)vsnprintf(text, (size_t)length + 1, format, copy);
            va_end(copy);
            if (!write_data(path, text, (size_t)length, true))
            {
                free(text);
                fail_message("cannot append to %s", path);
            }
            free(text);
        }
    }
}

static void truncate_file(const char* path)
{
    if (!write_data(path, "", 0, false))
    {
        fail_message("cannot truncate %s", path);
    }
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
    bool ok = false;
    size_t length = 0;
    char* data = read_file_data(path, &length);
    size_t offset = 0;
    while (!ok && data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t line_length = end - offset;
        const char* line = data + offset;
        static const char* const formats[] = {
            "format\tbuster-coverage-record-2", "format\tbuster-coverage-record-3"
        };
        for (size_t i = 0; i < 2 && !ok; i += 1)
        {
            ok = line_length == strlen(formats[i]) && memcmp(line, formats[i], line_length) == 0;
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    return ok;
}

static int run_argv(char** arguments, const char* cwd, const char* stdin_path, const char* stdout_path, const char* stderr_path)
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
            int descriptor = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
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

static int run_quiet(char** arguments, const char* cwd)
{
    return run_argv(arguments, cwd, NULL, "/dev/null", "/dev/null");
}

static char* capture_argv(char** arguments, const char* cwd, const char* stdin_path, int stderr_mode, int* status_out, size_t* length_out)
{
    int descriptors[2];
    char* data = NULL;
    int status = 1;
    size_t length = 0;
    if (pipe(descriptors) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            bool ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
            close(descriptors[1]);
            if (ok && stdin_path != NULL)
            {
                int descriptor = open(stdin_path, O_RDONLY);
                ok = descriptor >= 0 && dup2(descriptor, STDIN_FILENO) >= 0;
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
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

static void trim_end(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
        text[*length] = 0;
    }
}

static char* capture_trimmed(char** arguments, const char* cwd, const char* stdin_path, int* status_out)
{
    int status = 1;
    size_t length = 0;
    char* data = capture_argv(arguments, cwd, stdin_path, 0, &status, &length);
    if (data != NULL)
    {
        trim_end(data, &length);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return data;
}

static size_t capture_limited(char** arguments, const char* stdout_path, const char* stderr_path, size_t max_bytes, int* status_out)
{
    int descriptor = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int descriptors[2];
    size_t total = 0;
    int status = 1;
    bool ok = descriptor >= 0 && pipe(descriptors) == 0;
    if (ok)
    {
        pid_t child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
            close(descriptors[1]);
            if (child_ok && stderr_path != NULL)
            {
                int error_fd = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                child_ok = error_fd >= 0 && dup2(error_fd, STDERR_FILENO) >= 0;
                if (error_fd >= 0)
                {
                    close(error_fd);
                }
            }
            if (child_ok)
            {
                execvp(arguments[0], arguments);
            }
            _exit(127);
        }
        close(descriptors[1]);
        if (child > 0)
        {
            char buffer[65536];
            bool reading = true;
            while (reading && total <= max_bytes)
            {
                size_t room = max_bytes + 1 - total;
                size_t want = room < sizeof(buffer) ? room : sizeof(buffer);
                ssize_t got = read(descriptors[0], buffer, want);
                if (got > 0)
                {
                    if (write(descriptor, buffer, (size_t)got) != got)
                    {
                        reading = false;
                    }
                    total += (size_t)got;
                    if (total > max_bytes)
                    {
                        reading = false;
                    }
                }
                else if (got < 0 && errno == EINTR)
                {
                    continue;
                }
                else
                {
                    reading = false;
                }
            }
            close(descriptors[0]);
            if (reading == false && total > max_bytes)
            {
                /* head closed the pipe after the byte allowance. */
            }
            status = wait_for(child);
        }
        else
        {
            close(descriptors[0]);
        }
        close(descriptor);
    }
    else
    {
        if (descriptor >= 0)
        {
            close(descriptor);
        }
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return total;
}

static void unavailable(const char* key, const char* message)
{
    collection_complete = false;
    append_line(format_alloc("%s/notes.tsv", output_directory), "%s\t%s\n", key, message);
}

static int finish_report(void);
static void collection_abort(int status);

static void jq_must(char** arguments, const char* stdout_path)
{
    int status = run_argv(arguments, NULL, NULL, stdout_path, NULL);
    if (status != 0)
    {
        collection_abort(status);
    }
}

static char* jq_capture_must(char** arguments)
{
    int status = 1;
    char* value = capture_trimmed(arguments, NULL, NULL, &status);
    if (status != 0)
    {
        free(value);
        collection_abort(status);
    }
    return value;
}

static bool jq_check_file(char** arguments)
{
    return run_argv(arguments, NULL, NULL, "/dev/null", "/dev/null") == 0;
}

static void write_json_initial(void)
{
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/collection.json", output_directory);
    char snapshot_text[64];
    char request_text[64];
    char time_text[64];
    char page_text[64];
    char attempt_text[64];
    format_text(snapshot_text, sizeof(snapshot_text), "%lld", snapshot_seconds);
    format_text(request_text, sizeof(request_text), "%lld", request_limit);
    format_text(time_text, sizeof(time_text), "%lld", time_limit);
    format_text(page_text, sizeof(page_text), "%lld", page_limit);
    format_text(attempt_text, sizeof(attempt_text), "%lld", attempt_limit);
    char* arguments[] = {
        "jq", "-n", "--arg", "since", since_date, "--argjson", "snapshot", snapshot_text,
        "--argjson", "request_limit", request_text, "--argjson", "time_limit", time_text,
        "--argjson", "page_limit", page_text, "--argjson", "attempt_limit", attempt_text,
        "{since:$since,snapshot:$snapshot,request_limit:$request_limit,time_limit:$time_limit,page_limit:$page_limit,attempt_limit:$attempt_limit}",
        NULL
    };
    jq_must(arguments, path);
}

static size_t base64_decode(const char* input, size_t length, char** out)
{
    char* result = malloc(length + 1);
    size_t produced = 0;
    unsigned int accumulator = 0;
    int bits = 0;
    bool ok = result != NULL;
    for (size_t i = 0; ok && i < length; i += 1)
    {
        char c = input[i];
        int value = -1;
        if (c >= 'A' && c <= 'Z')
        {
            value = c - 'A';
        }
        else if (c >= 'a' && c <= 'z')
        {
            value = c - 'a' + 26;
        }
        else if (c >= '0' && c <= '9')
        {
            value = c - '0' + 52;
        }
        else if (c == '+')
        {
            value = 62;
        }
        else if (c == '/')
        {
            value = 63;
        }
        else if (c == '=')
        {
            break;
        }
        else if (c == '\n' || c == '\r' || c == ' ')
        {
            continue;
        }
        if (value >= 0)
        {
            accumulator = (accumulator << 6) | (unsigned int)value;
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                result[produced++] = (char)((accumulator >> bits) & 0xffu);
            }
        }
    }
    if (result != NULL)
    {
        result[produced] = 0;
    }
    if (out != NULL)
    {
        *out = result;
    }
    return ok ? produced : 0;
}

static bool valid_positive_decimal(const char* text)
{
    bool valid = text[0] >= '1' && text[0] <= '9';
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static bool read_api(const char* key, const char* endpoint, const char* kind)
{
    bool result = false;
    char destination[PATH_MAX];
    char partial[PATH_MAX];
    char error_path[PATH_MAX];
    format_text(destination, sizeof(destination), "%s/raw/%s.%s", output_directory, key, strcmp(kind, "json") == 0 ? "json" : "zip");
    format_text(partial, sizeof(partial), "%s.partial", destination);
    format_text(error_path, sizeof(error_path), "%s/raw/%s.error", output_directory, key);
    char requests_path[PATH_MAX];
    format_text(requests_path, sizeof(requests_path), "%s/requests.tsv", output_directory);
    for (int attempt = 1; attempt <= 2 && !result; attempt += 1)
    {
        if (requests_made >= request_limit || elapsed_seconds() >= time_limit)
        {
            unavailable(key, "Collection request/time budget exhausted.");
            break;
        }
        requests_made += 1;
        char* arguments[] = {
            "timeout", "--kill-after=2", "25", gh_command, "api", "--method", "GET", (char*)endpoint, NULL
        };
        int status = 1;
        size_t size = capture_limited(arguments, partial, error_path, BUSTER_OBSERVE_PAGE_BYTES, &status);
        bool ok = status == 0 && size <= BUSTER_OBSERVE_PAGE_BYTES;
        if (ok && strcmp(kind, "json") == 0)
        {
            char* check[] = { "jq", "-e", "type == \"object\" and .message? == null", partial, NULL };
            ok = run_quiet(check, NULL) == 0;
        }
        if (ok)
        {
            if (rename(partial, destination) != 0)
            {
                fail_message("cannot publish %s", destination);
            }
            append_line(requests_path, "%s\t%d\tok\t%s\n", key, attempt, endpoint);
            result = true;
        }
        else
        {
            append_line(requests_path, "%s\t%d\tfailed\t%s\n", key, attempt, endpoint);
            if (attempt == 2)
            {
                unavailable(key, "API read failed, was malformed or exceeded the byte allowance.");
            }
            else
            {
                char* sleep_arguments[] = { "sleep", "1", NULL };
                int sleep_status = run_argv(sleep_arguments, NULL, NULL, NULL, NULL);
                if (sleep_status != 0)
                {
                    collection_abort(sleep_status);
                }
            }
        }
    }
    return result;
}

static bool count_member(const char* archive, const char* member)
{
    char* arguments[] = { "unzip", "-Z1", (char*)archive, NULL };
    int status = 1;
    size_t length = 0;
    char* listing = capture_argv(arguments, NULL, NULL, 0, &status, &length);
    bool ok = status == 0 && listing != NULL;
    size_t count = 0;
    size_t offset = 0;
    while (ok && offset < length)
    {
        size_t end = offset;
        while (end < length && listing[end] != '\n')
        {
            end += 1;
        }
        if (end - offset == strlen(member) && memcmp(listing + offset, member, end - offset) == 0)
        {
            count += 1;
        }
        offset = end < length ? end + 1 : end;
    }
    free(listing);
    return ok && count == 1;
}

static bool read_member(const char* archive, const char* member, const char* destination, size_t limit)
{
    bool result = false;
    if (count_member(archive, member))
    {
        char partial[PATH_MAX];
        char error_path[PATH_MAX];
        format_text(partial, sizeof(partial), "%s.partial", destination);
        format_text(error_path, sizeof(error_path), "%s.error", destination);
        char* arguments[] = {
            "timeout", "--kill-after=2", "20", "unzip", "-p", (char*)archive, (char*)member, NULL
        };
        int status = 1;
        size_t size = capture_limited(arguments, partial, error_path, limit, &status);
        if (status == 0 && size > 0 && size <= limit)
        {
            result = rename(partial, destination) == 0;
        }
    }
    return result;
}

static bool jq_has_valid_count(const char* path)
{
    char* arguments[] = {
        "jq", "-e", ".total_count | type == \"number\" and . >= 0 and floor == .", (char*)path, NULL
    };
    return jq_check_file(arguments);
}

static bool jq_has_array(const char* path, const char* array_name)
{
    char* arguments[] = {
        "jq", "-e", "--arg", "array", (char*)array_name,
        ".[$array] | type == \"array\" and length <= 100", (char*)path, NULL
    };
    return jq_check_file(arguments);
}

static bool jq_list_ids_valid(const char* path, const char* array_name)
{
    char* arguments[] = {
        "jq", "-e", "--arg", "array", (char*)array_name,
        ".[$array] | all(.[]; .id | type == \"number\" and . > 0 and floor == .) and "
        "(length == (map(.id) | unique | length))",
        (char*)path, NULL
    };
    return jq_check_file(arguments);
}

static bool read_pages(const char* key, const char* endpoint, const char* array_name)
{
    char jsonl_path[PATH_MAX];
    char combined_path[PATH_MAX];
    format_text(jsonl_path, sizeof(jsonl_path), "%s/raw/%s.jsonl", output_directory, key);
    format_text(combined_path, sizeof(combined_path), "%s/raw/%s.json", output_directory, key);
    truncate_file(jsonl_path);
    long long total = -1;
    long long expected_total = 0;
    long long count_read = 0;
    long long count = 0;
    bool valid = true;
    for (long long page = 1; valid && page <= page_limit; page += 1)
    {
        char page_key[PATH_MAX];
        char page_path[PATH_MAX];
        char page_endpoint[PATH_MAX * 2];
        format_text(page_key, sizeof(page_key), "%s-%lld", key, page);
        format_text(page_path, sizeof(page_path), "%s/raw/%s.json", output_directory, page_key);
        format_text(page_endpoint, sizeof(page_endpoint), "%s&per_page=100&page=%lld", endpoint, page);
        if (!read_api(page_key, page_endpoint, "json"))
        {
            valid = false;
            break;
        }
        if (!jq_has_valid_count(page_path) || !jq_has_array(page_path, array_name))
        {
            unavailable(key, "List response has no valid total_count and item array.");
            valid = false;
            break;
        }
        char* total_args[] = { "jq", "-r", ".total_count", page_path, NULL };
        char* expected_text = jq_capture_must(total_args);
        char* count_args[] = { "jq", "-r", "--arg", "array", (char*)array_name, ".[$array] | length", page_path, NULL };
        char* count_text = jq_capture_must(count_args);
        expected_total = strtoll(expected_text, NULL, 10);
        count = strtoll(count_text, NULL, 10);
        free(expected_text);
        free(count_text);
        if (total == -1)
        {
            total = expected_total;
        }
        if (expected_total != total || total > page_limit * 100)
        {
            unavailable(key, "List changed during collection or exceeds the complete-pagination allowance.");
            valid = false;
        }
        char* item_args[] = { "jq", "-c", "--arg", "array", (char*)array_name, ".[$array][]", page_path, NULL };
        int item_status = 1;
        size_t item_length = 0;
        char* items = capture_argv(item_args, NULL, NULL, 0, &item_status, &item_length);
        if (item_status != 0 || items == NULL)
        {
            free(items);
            collection_abort(item_status == 0 ? 1 : item_status);
        }
        if (!write_data(jsonl_path, items, item_length, true))
        {
            free(items);
            fail_message("cannot append %s", jsonl_path);
        }
        free(items);
        count_read += count;
        if (!valid || count_read >= total || count < 100)
        {
            break;
        }
    }
    if (total < 0 || count_read != total)
    {
        unavailable(key, "List is incomplete; missing rows are not evidence of absence.");
        valid = false;
    }
    char* combine_args[] = { "jq", "-s", "--arg", "array", (char*)array_name, "{($array):.}", jsonl_path, NULL };
    jq_must(combine_args, combined_path);
    if (!jq_list_ids_valid(combined_path, array_name))
    {
        unavailable(key, "List has invalid or repeated item IDs.");
        valid = false;
    }
    return valid;
}

static bool valid_runs(const char* path, bool collection)
{
    char* filter = format_alloc("%s if $collection then all(.workflow_runs[]; valid_run) else valid_run end",
                                run_schema_filter);
    char* arguments[] = {
        "jq", "-e", filter, "--argjson", "collection", (char*)(collection ? "true" : "false"), (char*)path, NULL
    };
    bool ok = jq_check_file(arguments);
    free(filter);
    return ok;
}

static char* date_value(char** arguments)
{
    int status = 1;
    char* value = capture_trimmed(arguments, NULL, NULL, &status);
    if (status != 0 || value == NULL)
    {
        free(value);
        collection_abort(status == 0 ? 1 : status);
    }
    return value;
}

static void load_ledger(void)
{
    char candidates_path[PATH_MAX];
    format_text(candidates_path, sizeof(candidates_path), "%s/raw/ledger-candidates.jsonl", output_directory);
    truncate_file(candidates_path);
    char endpoint[PATH_MAX];
    format_text(endpoint, sizeof(endpoint), "repos/%s/actions/workflows/nightly-backfill.yml/runs?branch=main&per_page=20",
                repository_name);
    if (!read_api("ledger-coordinators", endpoint, "json"))
    {
        format_text(ledger_status, sizeof(ledger_status), "unavailable");
    }
    else
    {
        char coordinators_path[PATH_MAX];
        format_text(coordinators_path, sizeof(coordinators_path), "%s/raw/ledger-coordinators.json", output_directory);
        char* check_args[] = {
            "jq", "-e", ".workflow_runs | type == \"array\" and length <= 20", coordinators_path, NULL
        };
        if (!jq_check_file(check_args))
        {
            unavailable("ledger", "Coordinator listing malformed.");
            format_text(ledger_status, sizeof(ledger_status), "unavailable");
        }
        else
        {
            char* id_args[] = {
                "jq", "-r",
                ".workflow_runs[] | select(.head_repository.id == 1421805693 and .head_branch == \"main\" and "
                ".path == \".github/workflows/nightly-backfill.yml\" and (.event == \"schedule\" or .event == \"workflow_dispatch\")) | "
                ".id | select(type == \"number\" and . > 0 and floor == .)",
                coordinators_path, NULL
            };
            int ids_status = 1;
            size_t ids_length = 0;
            char* ids = capture_argv(id_args, NULL, NULL, 0, &ids_status, &ids_length);
            if (ids != NULL)
            {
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
                        char run_id[64];
                        size_t run_length = end - offset;
                        if (run_length < sizeof(run_id))
                        {
                            memcpy(run_id, ids + offset, run_length);
                            run_id[run_length] = 0;
                            char key[256];
                            char run_endpoint[PATH_MAX];
                            char run_json[PATH_MAX];
                            format_text(key, sizeof(key), "ledger-artifacts-%s", run_id);
                            format_text(run_endpoint, sizeof(run_endpoint), "repos/%s/actions/runs/%s/artifacts?", repository_name, run_id);
                            if (read_pages(key, run_endpoint, "artifacts"))
                            {
                                format_text(run_json, sizeof(run_json), "%s/raw/%s.json", output_directory, key);
                                char* artifact_args[] = {
                                    "jq", "-c",
                                    ".artifacts[] | select(.expired == false and (.name | "
                                    "test(\"^nightly-ledger-(prepare|window|window-continued)-[1-9][0-9]*$\")))",
                                    run_json, NULL
                                };
                                int artifact_status = 1;
                                size_t artifact_length = 0;
                                char* artifacts = capture_argv(artifact_args, NULL, NULL, 0, &artifact_status, &artifact_length);
                                if (artifact_status != 0 || artifacts == NULL)
                                {
                                    free(artifacts);
                                    collection_abort(artifact_status == 0 ? 1 : artifact_status);
                                }
                                if (!write_data(candidates_path, artifacts, artifact_length, true))
                                {
                                    free(artifacts);
                                    fail_message("cannot append ledger candidates");
                                }
                                free(artifacts);
                            }
                        }
                    }
                    offset = end < ids_length ? end + 1 : end;
                }
            }
            free(ids);
            if (nonempty(candidates_path))
            {
                char* latest_args[] = {
                    "jq", "-sr", "sort_by(.created_at, .id) | last | [.id, (.created_at | fromdateiso8601)] | @tsv",
                    candidates_path, NULL
                };
                int latest_status = 1;
                size_t latest_length = 0;
                char* latest = capture_argv(latest_args, NULL, NULL, 0, &latest_status, &latest_length);
                char id[64] = { 0 };
                char published[64] = { 0 };
                if (latest != NULL)
                {
                    trim_end(latest, &latest_length);
                    char* tab = strchr(latest, '\t');
                    if (tab != NULL)
                    {
                        size_t id_length = (size_t)(tab - latest);
                        if (id_length < sizeof(id))
                        {
                            memcpy(id, latest, id_length);
                            id[id_length] = 0;
                        }
                        format_text(published, sizeof(published), "%s", tab + 1);
                    }
                }
                free(latest);
                bool ok = valid_positive_decimal(id) && valid_positive_decimal(published);
                if (ok)
                {
                    char key[128];
                    char artifact_endpoint[PATH_MAX];
                    char zip_path[PATH_MAX];
                    format_text(key, sizeof(key), "ledger-%s", id);
                    format_text(artifact_endpoint, sizeof(artifact_endpoint), "repos/%s/actions/artifacts/%s/zip", repository_name, id);
                    format_text(zip_path, sizeof(zip_path), "%s/raw/%s.zip", output_directory, key);
                    char ledger_path[PATH_MAX];
                    format_text(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", output_directory);
                    ok = read_api(key, artifact_endpoint, "zip") &&
                         read_member(zip_path, "ledger.tsv", ledger_path, 67108864);
                }
                if (ok)
                {
                    format_text(ledger_status, sizeof(ledger_status), "present");
                    ledger_published = strtoll(published, NULL, 10);
                }
                else
                {
                    unavailable("ledger", "Newest retained ledger could not be read completely.");
                    format_text(ledger_status, sizeof(ledger_status), "unavailable");
                }
            }
        }
    }
}

typedef struct NumericIdList NumericIdList;
struct NumericIdList
{
    unsigned long long* ids;
    size_t count;
    size_t capacity;
};

static void numeric_list_add(NumericIdList* list, unsigned long long value)
{
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
        unsigned long long* grown = realloc(list->ids, next * sizeof(unsigned long long));
        if (grown == NULL)
        {
            fail_message("out of memory");
        }
        list->ids = grown;
        list->capacity = next;
    }
    list->ids[list->count] = value;
    list->count += 1;
}

static bool parse_ull_digits(const char* text, size_t length, unsigned long long* out)
{
    bool valid = length > 0;
    unsigned long long value = 0;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
        if (valid)
        {
            unsigned long long digit = (unsigned long long)(text[i] - '0');
            if (value > (ULLONG_MAX - digit) / 10)
            {
                valid = false;
            }
            else
            {
                value = value * 10 + digit;
            }
        }
    }
    if (valid && out != NULL)
    {
        *out = value;
    }
    return valid;
}

static int compare_unsigned(const void* left, const void* right)
{
    const unsigned long long* a = left;
    const unsigned long long* b = right;
    return *a < *b ? -1 : *a > *b ? 1 : 0;
}

static void append_numeric_ids_source(NumericIdList* list, const char* data, size_t length)
{
    size_t offset = 0;
    while (offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        unsigned long long value = 0;
        if (parse_ull_digits(data + offset, end - offset, &value) && value > 0)
        {
            numeric_list_add(list, value);
        }
        offset = end < length ? end + 1 : end;
    }
}

static void load_runs(void)
{
    char* date_before_args[] = { "date", "-u", "-d", NULL, "+%s", NULL };
    char since_midnight[128];
    format_text(since_midnight, sizeof(since_midnight), "%s 00:00:00", since_date);
    date_before_args[3] = since_midnight;
    char* start_text = date_value(date_before_args);
    long long first = strtoll(start_text, NULL, 10) - 86400;
    free(start_text);
    long long last = snapshot_seconds / 86400 * 86400;
    if (last < first || (last - first) / 86400 > 1024)
    {
        unavailable("runs", "Requested calendar span exceeds the bounded collection range.");
    }
    else
    {
    long long day = first;
    while (day <= last)
    {
        char day_argument[64];
        format_text(day_argument, sizeof(day_argument), "@%lld", day);
        char* day_args[] = { "date", "-u", "-d", day_argument, "+%F", NULL };
        char* date_text = date_value(day_args);
        long long end_epoch = day + 86399 < snapshot_seconds ? day + 86399 : snapshot_seconds;
        char end_argument[64];
        format_text(end_argument, sizeof(end_argument), "@%lld", end_epoch);
        char* end_args[] = { "date", "-u", "-d", end_argument, "+%FT%TZ", NULL };
        char* end_text = date_value(end_args);
        char key[256];
        char endpoint[PATH_MAX];
        format_text(key, sizeof(key), "runs-%s", date_text);
        format_text(endpoint, sizeof(endpoint),
                    "repos/%s/actions/workflows/9700x.yml/runs?event=workflow_dispatch&created=%sT00:00:00Z..%s",
                    repository_name, date_text, end_text);
        (void)read_pages(key, endpoint, "workflow_runs");
        char runs_path[PATH_MAX];
        format_text(runs_path, sizeof(runs_path), "%s/raw/%s.json", output_directory, key);
        char first_bound[64];
        format_text(first_bound, sizeof(first_bound), "%sT00:00:00Z", date_text);
        bool valid = valid_runs(runs_path, true);
        if (valid)
        {
            char* range_args[] = {
                "jq", "-e", "--arg", "first", first_bound, "--arg", "last", end_text,
                "all(.workflow_runs[]; .created_at >= $first and .created_at <= $last)", runs_path, NULL
            };
            valid = jq_check_file(range_args);
        }
        if (!valid)
        {
            char note_key[256];
            format_text(note_key, sizeof(note_key), "runs-%s", date_text);
            unavailable(note_key, "Dispatch listing contains malformed, foreign or out-of-range run metadata.");
        }
        char* snapshot_args[] = {
            "jq", "-c",
            ".workflow_runs[] | select(if (.display_title | type) == \"string\" then "
            "(.display_title | startswith(\"Nightly snapshot \")) else false end)",
            runs_path, NULL
        };
        int snapshot_status = 1;
        size_t snapshot_length = 0;
        char* snapshots = capture_argv(snapshot_args, NULL, NULL, 0, &snapshot_status, &snapshot_length);
        if (snapshot_status != 0 || snapshots == NULL)
        {
            free(snapshots);
            collection_abort(snapshot_status == 0 ? 1 : snapshot_status);
        }
        char snapshot_path[PATH_MAX];
        format_text(snapshot_path, sizeof(snapshot_path), "%s/snapshot-runs.jsonl", output_directory);
        if (!write_data(snapshot_path, snapshots, snapshot_length, true))
        {
            free(snapshots);
            fail_message("cannot append snapshot runs");
        }
        free(snapshots);
        free(date_text);
        free(end_text);
        if (requests_made >= request_limit || elapsed_seconds() >= time_limit)
        {
            break;
        }
        day += 86400;
    }
    if (day < last)
    {
        unavailable("runs", "Calendar-run listing stopped before its final date.");
    }
    NumericIdList ids = { 0 };
    char snapshot_path[PATH_MAX];
    format_text(snapshot_path, sizeof(snapshot_path), "%s/snapshot-runs.jsonl", output_directory);
    size_t snapshot_length = 0;
    char* snapshot_data = read_file_data(snapshot_path, &snapshot_length);
    char* id_args[] = {
        "jq", "-r", ".id | select(type == \"number\" and . > 0 and floor == .)", snapshot_path, NULL
    };
    int id_status = 1;
    size_t id_length = 0;
    char* id_text = capture_argv(id_args, NULL, NULL, 0, &id_status, &id_length);
    if (snapshot_data != NULL && id_status == 0 && id_text != NULL)
    {
        append_numeric_ids_source(&ids, id_text, id_length);
    }
    else if (id_status != 0)
    {
        free(id_text);
        collection_abort(id_status);
    }
    free(id_text);
    free(snapshot_data);
    char* first_token = format_alloc("%s", since_date);
    char compact_first[16] = { 0 };
    size_t compact_count = 0;
    for (size_t i = 0; first_token != NULL && first_token[i] != 0; i += 1)
    {
        if (first_token[i] != '-' && compact_count + 1 < sizeof(compact_first))
        {
            compact_first[compact_count++] = first_token[i];
        }
    }
    free(first_token);
    char snapshot_argument[64];
    format_text(snapshot_argument, sizeof(snapshot_argument), "@%lld", snapshot_seconds);
    char* last_date_args[] = {
        "env", "TZ=Europe/Madrid", "date", "-d", snapshot_argument, "+%Y%m%d", NULL
    };
    char* last_token = date_value(last_date_args);
    char ledger_path[PATH_MAX];
    format_text(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", output_directory);
    size_t ledger_length = 0;
    char* ledger_data = read_file_data(ledger_path, &ledger_length);
    size_t line_offset = 0;
    while (ledger_data != NULL && line_offset < ledger_length)
    {
        size_t line_end = line_offset;
        while (line_end < ledger_length && ledger_data[line_end] != '\n')
        {
            line_end += 1;
        }
        char* fields[8] = { 0 };
        size_t field_count = 0;
        size_t cursor = line_offset;
        while (cursor <= line_end)
        {
            size_t field_start = cursor;
            while (cursor < line_end && ledger_data[cursor] != '\t')
            {
                cursor += 1;
            }
            if (field_count < 8)
            {
                size_t field_length = cursor - field_start;
                fields[field_count] = format_alloc("%.*s", (int)field_length, ledger_data + field_start);
            }
            field_count += 1;
            if (cursor >= line_end)
            {
                break;
            }
            cursor += 1;
        }
        if (field_count >= 7 && strcmp(fields[0], "run") == 0 && strcmp(fields[5], "snapshot") == 0)
        {
            unsigned long long run_id = 0;
            const char* request = fields[6];
            const char* dot = strchr(request, '.');
            size_t prefix_length = dot != NULL ? (size_t)(dot - request) : strlen(request);
            if (valid_positive_decimal(fields[1]) && parse_ull_digits(fields[1], strlen(fields[1]), &run_id) &&
                prefix_length == 8 && strncmp(request, compact_first, 8) >= 0 && strncmp(request, last_token, 8) <= 0)
            {
                numeric_list_add(&ids, run_id);
            }
        }
        for (size_t i = 0; i < field_count && i < 8; i += 1)
        {
            free(fields[i]);
        }
        line_offset = line_end < ledger_length ? line_end + 1 : line_end;
    }
    free(ledger_data);
    free(last_token);
    qsort(ids.ids, ids.count, sizeof(unsigned long long), compare_unsigned);
    char snapshot_tsv[PATH_MAX];
    format_text(snapshot_tsv, sizeof(snapshot_tsv), "%s/snapshot-runs.tsv", output_directory);
    int descriptor = open(snapshot_tsv, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool wrote = descriptor >= 0;
    for (size_t i = 0; wrote && i < ids.count; i += 1)
    {
        if (i > 0 && ids.ids[i] == ids.ids[i - 1])
        {
            continue;
        }
        char line[64];
        int line_length = snprintf(line, sizeof(line), "%llu\n", ids.ids[i]);
        wrote = line_length > 0 && write(descriptor, line, (size_t)line_length) == line_length;
    }
    if (descriptor >= 0)
    {
        wrote = close(descriptor) == 0 && wrote;
    }
    free(ids.ids);
    if (!wrote)
    {
        fail_message("cannot write snapshot runs");
    }
    }
}

static void worker_window(const char* sha)
{
    worker_start = 0;
    worker_end = 0;
    format_text(worker_blocks, sizeof(worker_blocks), "-");
    char worker_path[PATH_MAX];
    format_text(worker_path, sizeof(worker_path), "%s/workers/%s.tsv", output_directory, sha);
    if (!regular_file(worker_path))
    {
        write_text(worker_path, "worker-window\t-\t-\n", false);
        char key[256];
        char endpoint[PATH_MAX];
        format_text(key, sizeof(key), "worker-%s", sha);
        format_text(endpoint, sizeof(endpoint), "repos/%s/contents/tools/ci/nightly.c?ref=%s", repository_name, sha);
        if (read_api(key, endpoint, "json"))
        {
            char json_path[PATH_MAX];
            format_text(json_path, sizeof(json_path), "%s/raw/%s.json", output_directory, key);
            char* check_args[] = {
                "jq", "-e",
                ".type == \"file\" and .encoding == \"base64\" and .path == \"tools/ci/nightly.c\" and "
                "(.sha | test(\"^[0-9a-f]{40}$\")) and (.size | type == \"number\" and . > 0 and . <= 1048576)",
                json_path, NULL
            };
            if (jq_check_file(check_args))
            {
                char* blob_args[] = { "jq", "-r", ".sha", json_path, NULL };
                char* size_args[] = { "jq", "-r", ".size", json_path, NULL };
                char* content_args[] = { "jq", "-r", ".content", json_path, NULL };
                char* blob = jq_capture_must(blob_args);
                char* size_text = jq_capture_must(size_args);
                char* content = jq_capture_must(content_args);
                char* source = NULL;
                size_t decoded = base64_decode(content, strlen(content), &source);
                char source_path[PATH_MAX];
                format_text(source_path, sizeof(source_path), "%s/workers/%s.c", output_directory, sha);
                unsigned long long declared_size = 0;
                bool ok = parse_ull_digits(size_text, strlen(size_text), &declared_size) &&
                          decoded == declared_size && write_data(source_path, source, decoded, false);
                if (ok)
                {
                    char* hash_args[] = { "git", "hash-object", source_path, NULL };
                    int hash_status = 1;
                    char* actual = capture_trimmed(hash_args, NULL, NULL, &hash_status);
                    ok = hash_status == 0 && actual != NULL && strcmp(actual, blob) == 0;
                    free(actual);
                }
                if (ok)
                {
                    char* worker_args[] = { tool_path, "worker-window", NULL };
                    (void)run_argv(worker_args, NULL, source_path, worker_path, NULL);
                }
                free(source);
                free(content);
                free(size_text);
                free(blob);
            }
        }
    }
    size_t length = 0;
    char* content = read_file_data(worker_path, &length);
    char declared[64] = { 0 };
    char start_text[64] = { 0 };
    char end_text[64] = { 0 };
    bool valid = content != NULL;
    if (valid)
    {
        size_t line_end = 0;
        while (line_end < length && content[line_end] != '\n')
        {
            line_end += 1;
        }
        size_t offset = 0;
        char* targets[3] = { declared, start_text, end_text };
        size_t capacities[3] = { sizeof(declared), sizeof(start_text), sizeof(end_text) };
        size_t found = 0;
        while (found < 3)
        {
            while (offset < line_end && (content[offset] == ' ' || content[offset] == '\t'))
            {
                offset += 1;
            }
            if (offset >= line_end)
            {
                break;
            }
            size_t start = offset;
            while (offset < line_end && content[offset] != ' ' && content[offset] != '\t')
            {
                offset += 1;
            }
            size_t token_length = offset - start;
            if (token_length >= capacities[found])
            {
                valid = false;
                break;
            }
            memcpy(targets[found], content + start, token_length);
            targets[found][token_length] = 0;
            found += 1;
        }
        valid = valid && found == 3;
        // The commit's own campaign blocks (#5838), after its window and probes; `-` where they aren't known.
        static const char prefix[] = "\nworker-blocks\t";
        const char* line = strstr(content, prefix);
        const char* value = line != NULL ? line + sizeof(prefix) - 1 : "";
        const size_t value_length = strcspn(value, "\n");
        if (value_length != 0 && value_length < sizeof(worker_blocks))
        {
            memcpy(worker_blocks, value, value_length);
            worker_blocks[value_length] = 0;
        }
    }
    free(content);
    valid = valid && strcmp(declared, "worker-window") == 0 &&
            ((strcmp(start_text, "2") == 0 && strcmp(end_text, "8") == 0) ||
             (strcmp(start_text, "4") == 0 && strcmp(end_text, "7") == 0));
    if (valid)
    {
        worker_start = strtoll(start_text, NULL, 10);
        worker_end = strtoll(end_text, NULL, 10);
    }
    else
    {
        worker_start = 0;
        worker_end = 0;
        char key[256];
        format_text(key, sizeof(key), "worker-%s", sha);
        unavailable(key, "Immutable worker window is unavailable or unrecognized.");
    }
}

static bool run_facts(const char* attempt_path, const char* original_path, const char* output_path)
{
    char* arguments[] = {
        "jq", "-er",
        "[\"run\", .id, .run_attempt, .event, .status, (.conclusion // \"-\"), .head_sha, .path, .head_branch, "
        "($original[0].created_at | fromdateiso8601), (.updated_at | fromdateiso8601), .head_repository.id, .display_title] | @tsv",
        "--slurpfile", "original", (char*)original_path, (char*)attempt_path, NULL
    };
    return run_argv(arguments, NULL, NULL, output_path, NULL) == 0;
}

static void append_file(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_data(source, &length);
    if (data == NULL || !write_data(destination, data, length, true))
    {
        free(data);
        fail_message("cannot append %s to %s", source, destination);
    }
    free(data);
}

static int count_tab_tokens(const char* text, char tokens[][64], int maximum)
{
    int count = 0;
    const char* at = text;
    while (*at != 0 && count < maximum)
    {
        while (*at == ' ' || *at == '\t')
        {
            at += 1;
        }
        if (*at == 0)
        {
            break;
        }
        const char* start = at;
        while (*at != 0 && *at != ' ' && *at != '\t')
        {
            at += 1;
        }
        size_t length = (size_t)(at - start);
        if (length >= 64)
        {
            count = -1;
            break;
        }
        memcpy(tokens[count], start, length);
        tokens[count][length] = 0;
        count += 1;
    }
    return count;
}

static bool parse_int64_digits(const char* text, long long* out)
{
    bool valid = text[0] != 0;
    long long value = 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
        if (valid)
        {
            if (value > (LLONG_MAX - (text[i] - '0')) / 10)
            {
                valid = false;
            }
            else
            {
                value = value * 10 + (text[i] - '0');
            }
        }
    }
    if (valid && out != NULL)
    {
        *out = value;
    }
    return valid;
}

static void load_attempts(const char* run_text)
{
    char original_path[PATH_MAX];
    format_text(original_path, sizeof(original_path), "%s/raw/run-%s.json", output_directory, run_text);
    char run_key[256];
    char run_endpoint[PATH_MAX];
    format_text(run_key, sizeof(run_key), "run-%s", run_text);
    format_text(run_endpoint, sizeof(run_endpoint), "repos/%s/actions/runs/%s", repository_name, run_text);
    bool proceed = read_api(run_key, run_endpoint, "json");
    if (proceed)
    {
        bool run_valid = valid_runs(original_path, false);
        char* identity_args[] = {
            "jq", "-e", "--argjson", "run", (char*)run_text,
            ".id == $run and (.display_title | startswith(\"Nightly snapshot \")) and "
            ".head_branch == (\"nightly/\" + .head_sha)",
            original_path, NULL
        };
        run_valid = run_valid && jq_check_file(identity_args);
        if (!run_valid)
        {
            unavailable(run_key, "Snapshot run identity or latest attempt is invalid.");
            proceed = false;
        }
    }
    char* sha = NULL;
    long long latest = 0;
    if (proceed)
    {
        char* latest_args[] = { "jq", "-r", ".run_attempt", original_path, NULL };
        char* sha_args[] = { "jq", "-r", ".head_sha", original_path, NULL };
        char* latest_text = jq_capture_must(latest_args);
        sha = jq_capture_must(sha_args);
        latest = strtoll(latest_text, NULL, 10);
        free(latest_text);
        if (latest > attempt_limit)
        {
            unavailable(run_key, "Snapshot attempts exceed the collection allowance.");
            proceed = false;
        }
    }
    if (proceed)
    {
    worker_window(sha);
    long long worker_start_value = worker_start;
    long long worker_end_value = worker_end;
    bool artifacts_available = true;
    char records_key[256];
    char records_endpoint[PATH_MAX];
    format_text(records_key, sizeof(records_key), "records-%s", run_text);
    format_text(records_endpoint, sizeof(records_endpoint), "repos/%s/actions/runs/%s/artifacts?", repository_name, run_text);
    if (!read_pages(records_key, records_endpoint, "artifacts"))
    {
        artifacts_available = false;
    }
    char records_json[PATH_MAX];
    format_text(records_json, sizeof(records_json), "%s/raw/%s.json", output_directory, records_key);
    char observations_path[PATH_MAX];
    format_text(observations_path, sizeof(observations_path), "%s/observations.tsv", output_directory);
    for (long long attempt = 1; attempt <= latest; attempt += 1)
    {
        char attempt_key[256];
        char attempt_endpoint[PATH_MAX];
        char attempt_json[PATH_MAX];
        char attempt_file[PATH_MAX];
        format_text(attempt_key, sizeof(attempt_key), "run-%s-%lld", run_text, attempt);
        format_text(attempt_endpoint, sizeof(attempt_endpoint), "repos/%s/actions/runs/%s/attempts/%lld",
                    repository_name, run_text, attempt);
        if (!read_api(attempt_key, attempt_endpoint, "json"))
        {
            continue;
        }
        format_text(attempt_json, sizeof(attempt_json), "%s/raw/%s.json", output_directory, attempt_key);
        bool attempt_valid = valid_runs(attempt_json, false);
        char attempt_text[32];
        format_text(attempt_text, sizeof(attempt_text), "%lld", attempt);
        char* attempt_filter = format_alloc(
            "%s .id == $run and .run_attempt == $attempt and .head_sha == $sha and "
            ".display_title == $original[0].display_title and (.run_started_at | instant)",
            run_schema_filter);
        char* attempt_check_args[] = {
            "jq", "-e", attempt_filter, "--argjson", "run", (char*)run_text,
            "--argjson", "attempt", attempt_text, "--arg", "sha", sha,
            "--slurpfile", "original", original_path, attempt_json, NULL
        };
        attempt_valid = attempt_valid && jq_check_file(attempt_check_args);
        free(attempt_filter);
        if (!attempt_valid)
        {
            unavailable(attempt_key, "Attempt metadata disagrees with its run.");
            continue;
        }
        char* started_args[] = { "jq", "-er", ".run_started_at | fromdateiso8601", attempt_json, NULL };
        char* run_started = jq_capture_must(started_args);
        format_text(attempt_file, sizeof(attempt_file), "%s/attempts/%s-%lld.tsv", output_directory, run_text, attempt);
        if (!run_facts(attempt_json, original_path, attempt_file))
        {
            free(run_started);
            unavailable(attempt_key, "Attempt facts could not be normalized.");
            continue;
        }
        char jobs_key[256];
        char jobs_endpoint[PATH_MAX];
        char jobs_json[PATH_MAX];
        char jobs_file[PATH_MAX];
        format_text(jobs_key, sizeof(jobs_key), "jobs-%s-%lld", run_text, attempt);
        format_text(jobs_endpoint, sizeof(jobs_endpoint), "repos/%s/actions/runs/%s/attempts/%lld/jobs?",
                    repository_name, run_text, attempt);
        format_text(jobs_json, sizeof(jobs_json), "%s/raw/%s.json", output_directory, jobs_key);
        format_text(jobs_file, sizeof(jobs_file), "%s", jobs_json);
        char jobs_status[64] = "complete";
        if (!read_pages(jobs_key, jobs_endpoint, "jobs"))
        {
            format_text(jobs_status, sizeof(jobs_status), "unavailable");
        }
        char* jobs_check_args[] = {
            "jq", "-e", "--argjson", "run", (char*)run_text, "--argjson", "attempt", attempt_text,
            ".jobs | all(.[]; .run_id == $run and .run_attempt == $attempt)", jobs_json, NULL
        };
        if (!jq_check_file(jobs_check_args))
        {
            format_text(jobs_status, sizeof(jobs_status), "unavailable");
            unavailable(jobs_key, "Jobs do not belong to the exact run attempt.");
        }
        if (strcmp(jobs_status, "complete") == 0)
        {
            char valid_path[PATH_MAX];
            format_text(valid_path, sizeof(valid_path), "%s/raw/jobs-%s-%lld.valid", output_directory, run_text, attempt);
            if (!write_data(valid_path, "", 0, false))
            {
                fail_message("cannot write %s", valid_path);
            }
        }
        char record_status[64] = "missing";
        long long published = 0;
        if (!artifacts_available)
        {
            format_text(record_status, sizeof(record_status), "unavailable");
        }
        else
        {
            char record_name[64];
            format_text(record_name, sizeof(record_name), "coverage-record-%lld", attempt);
            char* count_args[] = {
                "jq", "--arg", "name", record_name,
                "[.artifacts[] | select(.name == $name and .expired == false)] | length", records_json, NULL
            };
            int count_status = 1;
            char* count_text = capture_trimmed(count_args, NULL, NULL, &count_status);
            if (count_status != 0 || count_text == NULL)
            {
                free(count_text);
                collection_abort(count_status == 0 ? 1 : count_status);
            }
            long long count = strtoll(count_text, NULL, 10);
            free(count_text);
            if (count == 1)
            {
                char* record_facts_args[] = {
                    "jq", "-r", "--arg", "name", record_name,
                    ".artifacts[] | select(.name == $name and .expired == false) | [.id, (.created_at | fromdateiso8601)] | @tsv",
                    records_json, NULL
                };
                int record_facts_status = 1;
                char* record_facts = capture_trimmed(record_facts_args, NULL, NULL, &record_facts_status);
                char artifact_id[64] = { 0 };
                char published_text[64] = { 0 };
                if (record_facts_status == 0 && record_facts != NULL)
                {
                    char* tab = strchr(record_facts, '\t');
                    if (tab != NULL)
                    {
                        size_t id_length = (size_t)(tab - record_facts);
                        if (id_length < sizeof(artifact_id))
                        {
                            memcpy(artifact_id, record_facts, id_length);
                            artifact_id[id_length] = 0;
                        }
                        format_text(published_text, sizeof(published_text), "%s", tab + 1);
                    }
                }
                free(record_facts);
                char record_key[256];
                char record_endpoint[PATH_MAX];
                char record_zip[PATH_MAX];
                char record_file[PATH_MAX];
                format_text(record_key, sizeof(record_key), "record-%s-%lld", run_text, attempt);
                format_text(record_endpoint, sizeof(record_endpoint), "repos/%s/actions/artifacts/%s/zip",
                            repository_name, artifact_id);
                format_text(record_zip, sizeof(record_zip), "%s/raw/%s.zip", output_directory, record_key);
                format_text(record_file, sizeof(record_file), "%s/records/%s-%lld.tsv", output_directory, run_text, attempt);
                bool record_ok = read_api(record_key, record_endpoint, "zip") &&
                                 read_member(record_zip, "record.tsv", record_file, 65536);
                if (record_ok)
                {
                    format_text(record_status, sizeof(record_status), "present");
                    long long value = 0;
                    if (parse_int64_digits(published_text, &value))
                    {
                        published = value;
                    }
                }
                else
                {
                    format_text(record_status, sizeof(record_status), "unavailable");
                    unavailable(record_key, "Coverage record could not be read completely.");
                }
            }
            else if (count > 1)
            {
                format_text(record_status, sizeof(record_status), "unavailable");
                char record_key[256];
                format_text(record_key, sizeof(record_key), "record-%s-%lld", run_text, attempt);
                unavailable(record_key, "More than one retained coverage record for an attempt.");
            }
            else
            {
                char* expired_args[] = {
                    "jq", "-e", "--arg", "name", record_name,
                    ".artifacts | any(.[]; .name == $name and .expired == true)", records_json, NULL
                };
                if (jq_check_file(expired_args))
                {
                    format_text(record_status, sizeof(record_status), "expired");
                }
            }
        }
        char record_file[PATH_MAX];
        format_text(record_file, sizeof(record_file), "%s/records/%s-%lld.tsv", output_directory, run_text, attempt);
        if (attempt > 1 && strcmp(record_status, "present") == 0 && coverage_format_line(record_file) &&
            file_has_line(record_file, "hardware_protocol\tcampaign", true))
        {
            char inherited_path[PATH_MAX];
            format_text(inherited_path, sizeof(inherited_path), "%s/raw/jobs-%s-%lld-inherited.jsonl",
                        output_directory, run_text, attempt);
            truncate_file(inherited_path);
            for (long long prior = 1; prior <= attempt; prior += 1)
            {
                char prior_valid[PATH_MAX];
                char prior_jsonl[PATH_MAX];
                format_text(prior_valid, sizeof(prior_valid), "%s/raw/jobs-%s-%lld.valid", output_directory, run_text, prior);
                format_text(prior_jsonl, sizeof(prior_jsonl), "%s/raw/jobs-%s-%lld.jsonl", output_directory, run_text, prior);
                if (!regular_file(prior_valid))
                {
                    format_text(jobs_status, sizeof(jobs_status), "unavailable");
                    unavailable(jobs_key, "A campaign rerun lacks independently validated earlier-attempt jobs.");
                }
                else
                {
                    append_file(prior_jsonl, inherited_path);
                }
            }
            format_text(jobs_file, sizeof(jobs_file), "%s/raw/jobs-%s-%lld-effective.json",
                        output_directory, run_text, attempt);
            char* effective_args[] = {
                "jq", "-s",
                "{jobs: (group_by(.name) | [.[] | (map(.run_attempt) | max) as $latest | .[] | select(.run_attempt == $latest)])}",
                inherited_path, NULL
            };
            jq_must(effective_args, jobs_file);
        }
        char* job_lines_args[] = {
            "jq", "-r", "--arg", "run", (char*)run_text,
            ".jobs[] | [\"job\", $run, .status, (.conclusion // \"-\"), .name] | @tsv",
            jobs_file, NULL
        };
        int job_lines_status = 1;
        size_t job_lines_length = 0;
        char* job_lines = capture_argv(job_lines_args, NULL, NULL, 0, &job_lines_status, &job_lines_length);
        if (job_lines_status != 0 || job_lines == NULL)
        {
            free(job_lines);
            collection_abort(job_lines_status == 0 ? 1 : job_lines_status);
        }
        if (!write_data(attempt_file, job_lines, job_lines_length, true))
        {
            free(job_lines);
            fail_message("cannot append job facts");
        }
        free(job_lines);
        char job_id[64] = "0";
        char native_started[64] = "0";
        char native_finished[64] = "0";
        char* native_count_args[] = {
            "jq", "[.jobs[] | select(.name == \"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\")] | length",
            jobs_file, NULL
        };
        int native_count_status = 1;
        char* native_count_text = capture_trimmed(native_count_args, NULL, NULL, &native_count_status);
        if (native_count_status != 0 || native_count_text == NULL)
        {
            free(native_count_text);
            collection_abort(native_count_status == 0 ? 1 : native_count_status);
        }
        long long native_count = strtoll(native_count_text, NULL, 10);
        free(native_count_text);
        if (native_count == 1)
        {
            char* native_filter = format_alloc("%s%s", run_schema_filter, native_window_filter);
            char* window_args[] = { "jq", "-er", native_filter, jobs_file, NULL };
            int window_status = 1;
            char* window_line = capture_trimmed(window_args, NULL, NULL, &window_status);
            free(native_filter);
            char tokens[3][64];
            int token_count = window_line != NULL && window_status == 0
                                  ? count_tab_tokens(window_line, tokens, 3)
                                  : 0;
            bool tokens_ok = token_count == 3;
            long long check_value = 0;
            for (int i = 0; tokens_ok && i < 3; i += 1)
            {
                tokens_ok = parse_int64_digits(tokens[i], &check_value);
            }
            if (tokens_ok)
            {
                format_text(job_id, sizeof(job_id), "%s", tokens[0]);
                format_text(native_started, sizeof(native_started), "%s", tokens[1]);
                format_text(native_finished, sizeof(native_finished), "%s", tokens[2]);
            }
            else
            {
                format_text(jobs_status, sizeof(jobs_status), "unavailable");
                unavailable(jobs_key, "Native job timestamps are invalid.");
            }
            free(window_line);
        }
        else if (native_count > 1)
        {
            format_text(jobs_status, sizeof(jobs_status), "unavailable");
            unavailable(jobs_key, "More than one native job in an attempt.");
        }
        append_line(observations_path, "attempt\t%s\t%lld\t%s\t%s\t%s\t%s\t%s\t%s\t%lld\t%lld\t%lld\t%s\n",
                    run_text, attempt, run_started, job_id, native_started, native_finished, jobs_status,
                    record_status, published, worker_start_value, worker_end_value, worker_blocks);
        free(run_started);
    }
    char final_key[256];
    char final_endpoint[PATH_MAX];
    format_text(final_key, sizeof(final_key), "run-%s-final", run_text);
    format_text(final_endpoint, sizeof(final_endpoint), "repos/%s/actions/runs/%s", repository_name, run_text);
    if (read_api(final_key, final_endpoint, "json"))
    {
        char final_path[PATH_MAX];
        format_text(final_path, sizeof(final_path), "%s/raw/%s.json", output_directory, final_key);
        bool final_valid = valid_runs(final_path, false);
        if (final_valid)
        {
            char* final_check_args[] = {
                "jq", "-e", "--slurpfile", "original", original_path,
                ".id == $original[0].id and .head_sha == $original[0].head_sha and "
                ".created_at == $original[0].created_at and .display_title == $original[0].display_title and "
                ".run_attempt == $original[0].run_attempt",
                final_path, NULL
            };
            final_valid = jq_check_file(final_check_args);
        }
        if (!final_valid)
        {
            char run_note_key[256];
            format_text(run_note_key, sizeof(run_note_key), "run-%s", run_text);
            unavailable(run_note_key, "Run identity changed or a newer rerun appeared during collection; retry the observer.");
        }
    }
    }
    free(sha);
}

static void sort_unique_lines(const char* input, const char* output)
{
    size_t length = 0;
    char* data = read_file_data(input, &length);
    if (data == NULL)
    {
        write_text(output, "", false);
    }
    else
    {
    size_t line_count = 0;
    char** lines = NULL;
    size_t capacity = 0;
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
            if (line_count == capacity)
            {
                size_t next = capacity == 0 ? 16 : capacity * 2;
                char** grown = realloc(lines, next * sizeof(char*));
                if (grown == NULL)
                {
                    fail_message("out of memory");
                }
                lines = grown;
                capacity = next;
            }
            lines[line_count++] = format_alloc("%.*s", (int)(end - offset), data + offset);
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    for (size_t i = 0; i < line_count; i += 1)
    {
        for (size_t j = i + 1; j < line_count; j += 1)
        {
            if (strcmp(lines[j], lines[i]) < 0)
            {
                char* swap = lines[i];
                lines[i] = lines[j];
                lines[j] = swap;
            }
        }
    }
    int descriptor = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = descriptor >= 0;
    for (size_t i = 0; ok && i < line_count; i += 1)
    {
        if (i > 0 && strcmp(lines[i], lines[i - 1]) == 0)
        {
            continue;
        }
        size_t line_length = strlen(lines[i]);
        ok = write(descriptor, lines[i], line_length) == (ssize_t)line_length &&
             write(descriptor, "\n", 1) == 1;
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    for (size_t i = 0; i < line_count; i += 1)
    {
        free(lines[i]);
    }
    free(lines);
    if (!ok)
    {
        fail_message("cannot write %s", output);
    }
    }
}

static bool line_sets_differ(const char* left_path, const char* right_path)
{
    size_t left_length = 0;
    size_t right_length = 0;
    char* left = read_file_data(left_path, &left_length);
    char* right = read_file_data(right_path, &right_length);
    bool differs = false;
    if (left != NULL && right != NULL)
    {
        size_t left_offset = 0;
        size_t right_offset = 0;
        while (!differs)
        {
            while (left_offset < left_length && left[left_offset] == '\n')
            {
                left_offset += 1;
            }
            if (left_offset >= left_length)
            {
                break;
            }
            size_t left_end = left_offset;
            while (left_end < left_length && left[left_end] != '\n')
            {
                left_end += 1;
            }
            while (right_offset < right_length && right[right_offset] == '\n')
            {
                right_offset += 1;
            }
            if (right_offset >= right_length)
            {
                differs = true;
                break;
            }
            size_t right_end = right_offset;
            while (right_end < right_length && right[right_end] != '\n')
            {
                right_end += 1;
            }
            size_t left_size = left_end - left_offset;
            size_t right_size = right_end - right_offset;
            int order = memcmp(left + left_offset, right + right_offset, left_size < right_size ? left_size : right_size);
            if (left_size != right_size || order != 0)
            {
                differs = true;
            }
            else
            {
                left_offset = left_end;
                right_offset = right_end;
            }
        }
    }
    free(left);
    free(right);
    return differs;
}

static void new_admissions(void)
{
    char first_argument[64];
    char last_argument[64];
    format_text(first_argument, sizeof(first_argument), "@%lld", snapshot_seconds);
    format_text(last_argument, sizeof(last_argument), "@%lld", snapshot_seconds + elapsed_seconds());
    char* first_args[] = { "date", "-u", "-d", first_argument, "+%FT%TZ", NULL };
    char* last_args[] = { "date", "-u", "-d", last_argument, "+%FT%TZ", NULL };
    char* first = date_value(first_args);
    char* last = date_value(last_args);
    char endpoint[PATH_MAX];
    format_text(endpoint, sizeof(endpoint),
                "repos/%s/actions/workflows/9700x.yml/runs?event=workflow_dispatch&created=%s..%s",
                repository_name, first, last);
    free(first);
    free(last);
    (void)read_pages("final-dispatches", endpoint, "workflow_runs");
    char final_path[PATH_MAX];
    format_text(final_path, sizeof(final_path), "%s/raw/final-dispatches.json", output_directory);
    if (!valid_runs(final_path, true))
    {
        unavailable("final-dispatches", "Final dispatch listing is malformed.");
    }
    char* id_args[] = {
        "jq", "-r",
        ".workflow_runs[] | select(if (.display_title | type) == \"string\" then "
        "(.display_title | startswith(\"Nightly snapshot \")) else false end) | .id",
        final_path, NULL
    };
    int id_status = 1;
    size_t id_length = 0;
    char* ids = capture_argv(id_args, NULL, NULL, 0, &id_status, &id_length);
    if (id_status != 0 || ids == NULL)
    {
        free(ids);
        collection_abort(id_status == 0 ? 1 : id_status);
    }
    char final_tsv[PATH_MAX];
    char collected_tsv[PATH_MAX];
    char snapshot_tsv[PATH_MAX];
    format_text(final_tsv, sizeof(final_tsv), "%s/raw/final-dispatches.tsv", output_directory);
    format_text(collected_tsv, sizeof(collected_tsv), "%s/raw/collected-dispatches.tsv", output_directory);
    format_text(snapshot_tsv, sizeof(snapshot_tsv), "%s/snapshot-runs.tsv", output_directory);
    char* raw_ids_path = format_alloc("%s/raw/final-dispatches.raw.tsv", output_directory);
    if (!write_data(raw_ids_path, ids, id_length, false))
    {
        free(ids);
        free(raw_ids_path);
        fail_message("cannot write final dispatch ids");
    }
    free(ids);
    sort_unique_lines(raw_ids_path, final_tsv);
    unlink(raw_ids_path);
    free(raw_ids_path);
    sort_unique_lines(snapshot_tsv, collected_tsv);
    if (line_sets_differ(final_tsv, collected_tsv))
    {
        unavailable("final-dispatches", "A new snapshot appeared during collection; retry the observer.");
    }
}

static int finish_report(void)
{
    int final_status = 0;
    if (!finishing_called)
    {
        finishing_called = true;
    long long finished = snapshot_seconds + elapsed_seconds();
    char observations_path[PATH_MAX];
    char ledger_path[PATH_MAX];
    char attempts_directory[PATH_MAX];
    char records_directory[PATH_MAX];
    char report_path[PATH_MAX];
    char status_path[PATH_MAX];
    format_text(observations_path, sizeof(observations_path), "%s/observations.tsv", output_directory);
    format_text(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", output_directory);
    format_text(attempts_directory, sizeof(attempts_directory), "%s/attempts", output_directory);
    format_text(records_directory, sizeof(records_directory), "%s/records", output_directory);
    format_text(report_path, sizeof(report_path), "%s/report.md", output_directory);
    format_text(status_path, sizeof(status_path), "%s/status.tsv", output_directory);
    append_line(observations_path, "collection\t%lld\t%lld\t%s\n", snapshot_seconds, finished,
                collection_complete ? "complete" : "unavailable");
    append_line(observations_path, "ledger\t%lld\t%s\t%lld\n", ledger_fetched, ledger_status, ledger_published);
    char now_text[64];
    format_text(now_text, sizeof(now_text), "%lld", finished);
    char* observe_args[] = {
        tool_path, "observe", "--since", since_date, "--now", now_text, "--ledger", ledger_path,
        "--observations", observations_path, "--attempts", attempts_directory, "--records", records_directory,
        "--report", report_path, NULL
    };
    int status = run_argv(observe_args, NULL, NULL, status_path, NULL);
    final_status = status;
    size_t report_length = 0;
    char* report = read_file_data(report_path, &report_length);
    if (report != NULL && report_length > 0)
    {
        fwrite(report, 1, report_length, stdout);
        fflush(stdout);
    }
    free(report);
    if (status != 0)
    {
        fputs("::error title=Nightly full-cycle observer::A closed cycle is incomplete or its evidence is unavailable; "
              "inspect the retained report and exact attempts.\n", stdout);
    }
    }
    return final_status;
}

static void collection_abort(int status)
{
    char message[256];
    format_text(message, sizeof(message), "Collection aborted (status %d); uncollected evidence is unavailable.", status);
    unavailable("collector", message);
    (void)finish_report();
    exit(2);
}

static bool copy_file_preserve(const char* source, const char* destination)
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

static bool valid_bound_syntax(const char* text)
{
    bool valid = text[0] != 0 && strlen(text) <= 12;
    if (valid && text[0] == '0')
    {
        valid = text[1] == 0;
    }
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static long long parse_bound(const char* name, long long fallback)
{
    long long result = fallback;
    const char* value = getenv(name);
    if (value != NULL && value[0] != 0)
    {
        if (!valid_bound_syntax(value))
        {
            fputs("nightly-observe: invalid collection bound\n", stderr);
            exit(2);
        }
        result = strtoll(value, NULL, 10);
    }
    return result;
}

static bool valid_since_date_syntax(const char* value)
{
    bool valid = strlen(value) == 10 && value[4] == '-' && value[7] == '-';
    for (size_t i = 0; valid && i < 10; i += 1)
    {
        if (i == 4 || i == 7)
        {
            continue;
        }
        valid = value[i] >= '0' && value[i] <= '9';
    }
    valid = valid && value[0] == '2' && value[1] == '0';
    return valid;
}

static bool resolve_source_root(void)
{
    char cwd[PATH_MAX];
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    const char* candidates[2] = { getcwd(cwd, sizeof(cwd)) ? cwd : NULL, configured };
    bool found = false;
    for (int i = 0; i < 2 && !found; i += 1)
    {
        if (candidates[i] != NULL && candidates[i][0] != 0)
        {
            char path[PATH_MAX];
            format_text(path, sizeof(path), "%s/tools/ci/nightly.c", candidates[i]);
            if (regular_file(path))
            {
                format_text(observer_source_root, sizeof(observer_source_root), "%s", candidates[i]);
                found = true;
            }
        }
    }
    return found;
}

int main(int argc, char** argv)
{
    if (argc != 2 || argv[1][0] == 0)
    {
        fail_message("usage: nightly-observe NEW_OUTPUT_DIRECTORY");
    }
    const char* repository = getenv("GITHUB_REPOSITORY");
    if (repository == NULL || strcmp(repository, "buster14a/buster") != 0)
    {
        exit(1);
    }
    format_text(repository_name, sizeof(repository_name), "%s", repository);
    if (!make_directories(argv[1]) || realpath(argv[1], output_directory) == NULL)
    {
        fprintf(stderr, "nightly-observe: cannot prepare output directory %s\n", argv[1]);
        exit(1);
    }
    static const char* const subdirectories[] = { "raw", "attempts", "records", "workers" };
    for (size_t i = 0; i < sizeof(subdirectories) / sizeof(subdirectories[0]); i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", output_directory, subdirectories[i]);
        if (mkdir(path, 0777) != 0)
        {
            exit(1);
        }
    }
    format_text(tool_path, sizeof(tool_path), "%s/nightly", output_directory);
    const char* test_tool = getenv("NIGHTLY_OBSERVE_TEST_TOOL");
    if (test_tool != NULL && test_tool[0] != 0)
    {
        if (!copy_file_preserve(test_tool, tool_path))
        {
            exit(1);
        }
    }
    else
    {
        if (!resolve_source_root())
        {
            fputs("nightly-observe: cannot find tools/ci/nightly.c\n", stderr);
            exit(1);
        }
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s/tools/ci/nightly.c", observer_source_root);
        char* compile_args[] = {
            "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            source, "-o", tool_path, NULL
        };
        int compile_status = run_argv(compile_args, NULL, NULL, NULL, NULL);
        if (compile_status != 0)
        {
            exit(compile_status);
        }
    }
    const char* gh_setting = getenv("NIGHTLY_OBSERVE_GH");
    format_text(gh_command, sizeof(gh_command), "%s", gh_setting != NULL && gh_setting[0] != 0 ? gh_setting : "gh");
    const char* since_setting = getenv("NIGHTLY_OBSERVE_SINCE");
    format_text(since_date, sizeof(since_date), "%s", since_setting != NULL && since_setting[0] != 0 ? since_setting : "2026-11-07");
    const char* now_setting = getenv("NIGHTLY_OBSERVE_NOW");
    if (now_setting != NULL && now_setting[0] != 0)
    {
        if (!valid_bound_syntax(now_setting))
        {
            fputs("nightly-observe: invalid collection bound\n", stderr);
            exit(2);
        }
        snapshot_seconds = strtoll(now_setting, NULL, 10);
    }
    else
    {
        char* date_args[] = { "date", "-u", "+%s", NULL };
        int date_status = 1;
        char* now_text = capture_trimmed(date_args, NULL, NULL, &date_status);
        if (date_status != 0 || now_text == NULL)
        {
            free(now_text);
            exit(2);
        }
        snapshot_seconds = strtoll(now_text, NULL, 10);
        free(now_text);
    }
    request_limit = parse_bound("NIGHTLY_OBSERVE_MAX_REQUESTS", 2000);
    time_limit = parse_bound("NIGHTLY_OBSERVE_MAX_SECONDS", 720);
    page_limit = parse_bound("NIGHTLY_OBSERVE_MAX_PAGES", 10);
    attempt_limit = parse_bound("NIGHTLY_OBSERVE_MAX_ATTEMPTS", 100);
    bool range_ok = request_limit >= 1 && request_limit <= 10000 && time_limit >= 1 && time_limit <= 840 &&
                    page_limit >= 1 && page_limit <= 10 && attempt_limit >= 1 && attempt_limit <= 100;
    if (!range_ok)
    {
        fputs("nightly-observe: collection bound out of range\n", stderr);
        exit(2);
    }
    bool date_syntax = valid_since_date_syntax(since_date);
    if (date_syntax)
    {
        char* date_args[] = { "date", "-u", "-d", since_date, "+%F", NULL };
        int date_status = 1;
        char* checked = capture_trimmed(date_args, NULL, NULL, &date_status);
        date_syntax = date_status == 0 && checked != NULL && strcmp(checked, since_date) == 0;
        free(checked);
    }
    if (!date_syntax)
    {
        fputs("nightly-observe: invalid first calendar date\n", stderr);
        exit(2);
    }
    started_seconds = monotonic_seconds();
    char ledger_path[PATH_MAX];
    char observations_path[PATH_MAX];
    char notes_path[PATH_MAX];
    char requests_path[PATH_MAX];
    char snapshot_jsonl[PATH_MAX];
    char snapshot_tsv[PATH_MAX];
    format_text(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", output_directory);
    format_text(observations_path, sizeof(observations_path), "%s/observations.tsv", output_directory);
    format_text(notes_path, sizeof(notes_path), "%s/notes.tsv", output_directory);
    format_text(requests_path, sizeof(requests_path), "%s/requests.tsv", output_directory);
    format_text(snapshot_jsonl, sizeof(snapshot_jsonl), "%s/snapshot-runs.jsonl", output_directory);
    format_text(snapshot_tsv, sizeof(snapshot_tsv), "%s/snapshot-runs.tsv", output_directory);
    collection_complete = true;
    format_text(ledger_status, sizeof(ledger_status), "missing");
    ledger_published = 0;
    ledger_fetched = snapshot_seconds;
    write_text(ledger_path, "# buster-nightly-ledger 3\n", false);
    truncate_file(observations_path);
    truncate_file(notes_path);
    truncate_file(requests_path);
    truncate_file(snapshot_jsonl);
    truncate_file(snapshot_tsv);
    write_json_initial();
    load_ledger();
    ledger_fetched = snapshot_seconds + elapsed_seconds();
    load_runs();
    size_t snapshot_length = 0;
    char* snapshot_data = read_file_data(snapshot_tsv, &snapshot_length);
    if (snapshot_data != NULL)
    {
        size_t offset = 0;
        while (offset < snapshot_length)
        {
            size_t end = offset;
            while (end < snapshot_length && snapshot_data[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char run_text[64];
                size_t run_length = end - offset;
                if (run_length < sizeof(run_text))
                {
                    memcpy(run_text, snapshot_data + offset, run_length);
                    run_text[run_length] = 0;
                    if (requests_made >= request_limit || elapsed_seconds() >= time_limit)
                    {
                        unavailable("attempts", "Attempt collection budget exhausted.");
                        break;
                    }
                    load_attempts(run_text);
                }
            }
            offset = end < snapshot_length ? end + 1 : end;
        }
    }
    free(snapshot_data);
    new_admissions();
    int result = finish_report();
    return result;
}
