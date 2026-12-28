// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The vector row's draws (#2033; docs/ci.md, "The vector row"): probe verdicts, collector assignments by rank,
// candidates' items, shared configuration products, the verdict's wait and its report.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <regex.h>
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

#define BUSTER_DRAW_ITEMS 64
#define BUSTER_DRAW_CONFIGS 16
#define BUSTER_DRAW_LINE 4096

typedef struct StringVec StringVec;
struct StringVec
{
    char** items;
    size_t count;
    size_t capacity;
};

typedef struct ProbeFact ProbeFact;
struct ProbeFact
{
    char* candidate;
    long long candidate_number;
    bool qualified;
    int model_class;
    long long median_ns;
};

static char attempt_text[32];
static long long attempt_number;
static char draw_row[64];
static char row_arch[32];
static char prefix_text[512];
static char row_text[1024];
static char product_prefix[512];
static char optimization_text[128];
static char* configurations[BUSTER_DRAW_CONFIGS];
static size_t configuration_count;
static char* every_items[BUSTER_DRAW_ITEMS];
static size_t every_count;
static char* items[BUSTER_DRAW_ITEMS];
static size_t item_count;
static long long poll_value;
static long long poll_limit_value;
static long long pause_value;
static long long collect_limit_value;
static long long take_limit_value;
static long long product_limit_value;
static long long product_poll_value;
static long long served_poll_value;
static long long served_limit_value;
static long long levels_value;
static long long rest_budget;
static long long rest_reserve = 100;
static bool rest_ledgered;
static char rest_command_text[64];
static char rest_directory[PATH_MAX];
static char rest_ledger_path[PATH_MAX];
static char rest_state_path[PATH_MAX];
static char source_root[PATH_MAX];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("vector-draw: path or command too long\n", stderr);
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

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("::error title=Vector draw::", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void raw_error(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("vector-draw: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void summary_to(FILE* stream, const char* format, va_list arguments)
{
    fputs("vector-draw: ", stream);
    vfprintf(stream, format, arguments);
    fputc('\n', stream);
    fflush(stream);
}

static void summary_to_text(const char* format, va_list arguments)
{
    const char* target = getenv("GITHUB_STEP_SUMMARY");
    if (target != NULL && target[0] != 0)
    {
        FILE* file = fopen(target, "a");
        if (file != NULL)
        {
            fputs("- ", file);
            vfprintf(file, format, arguments);
            fputc('\n', file);
            fclose(file);
        }
    }
}

static void summary(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    summary_to(stdout, format, arguments);
    va_end(arguments);
    va_list copy;
    va_start(copy, format);
    summary_to_text(format, copy);
    va_end(copy);
}

static void summary_stderr(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    summary_to(stderr, format, arguments);
    va_end(arguments);
    va_list copy;
    va_start(copy, format);
    summary_to_text(format, copy);
    va_end(copy);
}

static long long monotonic_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec;
}

static const char* require_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        raw_error("%s is required", name);
    }
    return value;
}

static long long env_number(const char* name, long long fallback)
{
    const char* value = getenv(name);
    long long result = fallback;
    if (value != NULL && value[0] != 0)
    {
        result = strtoll(value, NULL, 10);
    }
    return result;
}

static void string_vec_append(StringVec* vec, const char* text)
{
    if (vec->count == vec->capacity)
    {
        size_t next = vec->capacity == 0 ? 16 : vec->capacity * 2;
        char** grown = realloc(vec->items, next * sizeof(char*));
        if (grown == NULL)
        {
            die("out of memory");
        }
        vec->items = grown;
        vec->capacity = next;
    }
    vec->items[vec->count++] = strdup(text);
}

static void string_vec_free(StringVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->items[i]);
    }
    free(vec->items);
    vec->items = NULL;
    vec->count = 0;
    vec->capacity = 0;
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

static char* capture_with_input(char** arguments, const char* input, size_t input_length, int stderr_mode, int* status_out)
{
    int output_pipe[2];
    int input_descriptor = -1;
    char* data = NULL;
    int status = 1;
    if (input != NULL)
    {
        input_descriptor = (int)memfd_create("vector-draw-input", MFD_CLOEXEC);
        if (input_descriptor >= 0)
        {
            size_t offset = 0;
            while (offset < input_length)
            {
                ssize_t written = write(input_descriptor, input + offset, input_length - offset);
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
                    close(input_descriptor);
                    input_descriptor = -1;
                    break;
                }
            }
            if (input_descriptor >= 0 && lseek(input_descriptor, 0, SEEK_SET) != 0)
            {
                close(input_descriptor);
                input_descriptor = -1;
            }
        }
    }
    bool ok = (input == NULL || input_descriptor >= 0) && pipe(output_pipe) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(output_pipe[0]);
        bool child_ok = dup2(output_pipe[1], STDOUT_FILENO) >= 0;
        close(output_pipe[1]);
        if (child_ok && input_descriptor >= 0)
        {
            child_ok = dup2(input_descriptor, STDIN_FILENO) >= 0;
            close(input_descriptor);
        }
        if (child_ok && stderr_mode == 1)
        {
            int descriptor = open("/dev/null", O_WRONLY);
            child_ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        else if (child_ok && stderr_mode == 2)
        {
            child_ok = dup2(STDOUT_FILENO, STDERR_FILENO) >= 0;
        }
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (input_descriptor >= 0)
    {
        close(input_descriptor);
    }
    if (child > 0)
    {
        close(output_pipe[1]);
        size_t capacity = 4096;
        size_t length = 0;
        data = malloc(capacity + 1);
        bool read_ok = data != NULL;
        while (read_ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity + 1);
                read_ok = grown != NULL;
                if (read_ok)
                {
                    data = grown;
                }
            }
            if (read_ok)
            {
                ssize_t got = read(output_pipe[0], data + length, capacity - length);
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
        if (read_ok)
        {
            data[length] = 0;
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                data[--length] = 0;
            }
        }
        else
        {
            free(data);
            data = NULL;
        }
        status = wait_for(child);
        close(output_pipe[0]);
    }
    else if (ok)
    {
        close(output_pipe[0]);
        close(output_pipe[1]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return data;
}

static int run_command(char** arguments, const char* stdin_path, const char* stdout_path, bool append, int stderr_mode)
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

static StringVec split_lines_copy(const char* text)
{
    StringVec vec = { 0 };
    size_t length = text == NULL ? 0 : strlen(text);
    size_t offset = 0;
    while (offset <= length)
    {
        size_t end = offset;
        while (end < length && text[end] != '\n')
        {
            end += 1;
        }
        if (end > offset || offset < length)
        {
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), text + offset);
                if (line != NULL)
                {
                    string_vec_append(&vec, line);
                }
                free(line);
            }
        }
        if (end >= length)
        {
            break;
        }
        offset = end + 1;
    }
    return vec;
}

static StringVec split_lines_all(const char* text)
{
    StringVec vec = { 0 };
    size_t length = text == NULL ? 0 : strlen(text);
    size_t offset = 0;
    while (offset < length)
    {
        size_t end = offset;
        while (end < length && text[end] != '\n')
        {
            end += 1;
        }
        char* line = format_alloc("%.*s", (int)(end - offset), text + offset);
        if (line != NULL)
        {
            string_vec_append(&vec, line);
        }
        free(line);
        offset = end < length ? end + 1 : length;
    }
    return vec;
}

static bool all_digits(const char* text)
{
    bool valid = text[0] != 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static bool positive_digits(const char* text)
{
    bool valid = text[0] >= '1' && text[0] <= '9';
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= '0' && text[i] <= '9';
    }
    return valid;
}

static bool all_lowercase(const char* text)
{
    bool valid = text[0] != 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = text[i] >= 'a' && text[i] <= 'z';
    }
    return valid;
}

static size_t item_prefix_length(const char* item)
{
    size_t length = 0;
    while (item[length] >= 'a' && item[length] <= 'z')
    {
        length += 1;
    }
    return length;
}

static const char* item_shard_text(const char* item)
{
    return item + item_prefix_length(item);
}

static char* item_configuration(const char* item)
{
    char* result = format_alloc("%s", "");
    for (size_t i = 0; i < configuration_count && result[0] == 0; i += 1)
    {
        if (item[0] != 0 && configurations[i][0] == item[0])
        {
            free(result);
            result = format_alloc("%s", configurations[i]);
        }
    }
    return result;
}

static long long item_shards(const char* item)
{
    long long count = 0;
    const size_t prefix = item_prefix_length(item);
    for (size_t i = 0; i < item_count; i += 1)
    {
        if (item_prefix_length(items[i]) == prefix && strncmp(items[i], item, prefix) == 0)
        {
            count += 1;
        }
    }
    return count;
}

static char* join_strings(char* const* strings, size_t count, const char* separator)
{
    char* result = format_alloc("%s", "");
    for (size_t i = 0; i < count; i += 1)
    {
        char* next = format_alloc("%s%s%s", result, i == 0 ? "" : separator, strings[i]);
        free(result);
        result = next;
    }
    return result != NULL ? result : format_alloc("%s", "");
}

static void parse_words_env(const char* value, char** out, size_t* count, size_t maximum)
{
    const char* at = value;
    *count = 0;
    while (*at != 0 && *count < maximum)
    {
        while (*at == ' ' || *at == '\t' || *at == '\n')
        {
            at += 1;
        }
        if (*at == 0)
        {
            break;
        }
        const char* start = at;
        while (*at != 0 && *at != ' ' && *at != '\t' && *at != '\n')
        {
            at += 1;
        }
        out[*count] = format_alloc("%.*s", (int)(at - start), start);
        *count += 1;
    }
}

typedef struct Pair Pair;
struct Pair
{
    char* item;
    char* candidate;
};

typedef struct PairVec PairVec;
struct PairVec
{
    Pair* entries;
    size_t count;
    size_t capacity;
};

typedef struct RankedFact RankedFact;
struct RankedFact
{
    int group;
    int model_class;
    char* candidate;
    long long candidate_number;
    long long median_ns;
};

typedef struct RankedVec RankedVec;
struct RankedVec
{
    RankedFact* entries;
    size_t count;
    size_t capacity;
};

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

static bool directory_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool write_text(const char* path, const char* text, bool append)
{
    return write_data(path, text, strlen(text), append);
}

static void copy_file_to_stream(const char* path, FILE* stream)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    if (data != NULL)
    {
        fwrite(data, 1, length, stream);
        free(data);
    }
    fflush(stream);
}

static char* join_string_vec(const StringVec* vec, const char* separator)
{
    return join_strings(vec->items, vec->count, separator);
}

static void string_vec_clear(StringVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->items[i]);
    }
    vec->count = 0;
}

static void pair_vec_append(PairVec* vec, const char* item, const char* candidate)
{
    if (vec->count == vec->capacity)
    {
        size_t next = vec->capacity == 0 ? 8 : vec->capacity * 2;
        Pair* grown = realloc(vec->entries, next * sizeof(Pair));
        if (grown == NULL)
        {
            die("out of memory");
        }
        vec->entries = grown;
        vec->capacity = next;
    }
    vec->entries[vec->count].item = strdup(item);
    vec->entries[vec->count].candidate = strdup(candidate);
    vec->count += 1;
}

static void pair_vec_free(PairVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->entries[i].item);
        free(vec->entries[i].candidate);
    }
    free(vec->entries);
    vec->entries = NULL;
    vec->count = 0;
    vec->capacity = 0;
}

static void ranked_vec_append(RankedVec* vec, const RankedFact* fact)
{
    if (vec->count == vec->capacity)
    {
        size_t next = vec->capacity == 0 ? 8 : vec->capacity * 2;
        RankedFact* grown = realloc(vec->entries, next * sizeof(RankedFact));
        if (grown == NULL)
        {
            die("out of memory");
        }
        vec->entries = grown;
        vec->capacity = next;
    }
    vec->entries[vec->count] = *fact;
    vec->entries[vec->count].candidate = strdup(fact->candidate);
    vec->count += 1;
}

static void ranked_vec_free(RankedVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->entries[i].candidate);
    }
    free(vec->entries);
    vec->entries = NULL;
    vec->count = 0;
    vec->capacity = 0;
}

static bool line_in_list(const StringVec* vec, const char* line)
{
    bool found = false;
    for (size_t i = 0; i < vec->count && !found; i += 1)
    {
        found = strcmp(vec->items[i], line) == 0;
    }
    return found;
}

static bool line_starts_with(const char* line, const char* prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

static char* field_value(const char* path, const char* key)
{
    char* result = format_alloc("%s", "");
    size_t length = 0;
    char* data = read_file_data(path, &length);
    if (data != NULL)
    {
        size_t key_length = strlen(key);
        StringVec lines = split_lines_copy(data);
        for (size_t i = 0; i < lines.count && result[0] == 0; i += 1)
        {
            if (strncmp(lines.items[i], key, key_length) == 0 && lines.items[i][key_length] == '\t')
            {
                free(result);
                result = format_alloc("%s", lines.items[i] + key_length + 1);
            }
        }
        string_vec_free(&lines);
        free(data);
    }
    return result;
}

static void append_ledger_summary(void)
{
    char* data = read_file_data(rest_state_path, NULL);
    long long count = 0;
    long long remaining = -1;
    long long reset = 0;
    if (data != NULL)
    {
        (void)sscanf(data, "%lld %lld %lld", &count, &remaining, &reset);
        free(data);
    }
    summary_stderr("REST %s: %lld/%lld requests; last shared remaining=%lld, reset=%lld", rest_command_text, count, rest_budget, remaining, reset);
}

static void rest_summary(void)
{
    append_ledger_summary();
}

static bool rest_get(const char* endpoint, char** body_out)
{
    char state_buffer[256];
    char* state_data = read_file_data(rest_state_path, NULL);
    long long count = 0;
    long long remaining = -1;
    long long reset = 0;
    if (state_data != NULL)
    {
        (void)sscanf(state_data, "%lld %lld %lld", &count, &remaining, &reset);
        free(state_data);
    }
    long long now = (long long)time(NULL);
    bool allowed = true;
    bool result = true;
    if (count >= rest_budget)
    {
        fprintf(stderr, "vector-draw: REST allowance exhausted (%lld requests); no further job reads.\n", rest_budget);
        allowed = false;
    }
    else if (remaining >= 0 && remaining <= rest_reserve && now < reset)
    {
        fprintf(stderr, "vector-draw: preserving the REST reserve (%lld remaining, reset %lld).\n", remaining, reset);
        allowed = false;
    }
    if (body_out != NULL)
    {
        *body_out = NULL;
    }
    if (allowed)
    {
        count += 1;
        format_text(state_buffer, sizeof(state_buffer), "%lld 0 9223372036854775807\n", count);
        (void)write_text(rest_state_path, state_buffer, false);
        char template[PATH_MAX];
        format_text(template, sizeof(template), "%s/.response.XXXXXX", rest_directory);
        int descriptor = mkstemp(template);
        if (descriptor >= 0)
        {
            close(descriptor);
        }
        char* arguments[] = {
            "gh", "api", "--include", "-H", "Accept: application/vnd.github+json", (char*)endpoint, NULL
        };
        int gh_status = descriptor >= 0 ? run_command(arguments, NULL, template, false, 0) : 1;
        char* raw = read_file_data(template, NULL);
        unlink(template);
        char* status = format_alloc("%s", "");
        char* remaining_text = format_alloc("%s", "");
        char* reset_text = format_alloc("%s", "");
        char* body = format_alloc("%s", "");
        if (raw != NULL)
        {
            StringVec lines = split_lines_all(raw);
            bool in_body = false;
            bool status_found = false;
            bool remaining_found = false;
            bool reset_found = false;
            size_t body_count = 0;
            StringVec body_lines = { 0 };
            for (size_t i = 0; i < lines.count; i += 1)
            {
                char* line = lines.items[i];
                size_t line_length = strlen(line);
                if (line_length > 0 && line[line_length - 1] == '\r')
                {
                    line[line_length - 1] = 0;
                }
                if (in_body)
                {
                    string_vec_append(&body_lines, line);
                    continue;
                }
                if (line[0] == 0)
                {
                    in_body = true;
                    continue;
                }
                if (!status_found && line_starts_with(line, "HTTP/"))
                {
                    char* space = strchr(line, ' ');
                    while (space != NULL && *space == ' ')
                    {
                        space += 1;
                    }
                    if (space != NULL)
                    {
                        size_t token_length = strcspn(space, " \t");
                        free(status);
                        status = format_alloc("%.*s", (int)token_length, space);
                        status_found = true;
                    }
                }
                char* colon = strchr(line, ':');
                if (colon != NULL)
                {
                    size_t name_length = (size_t)(colon - line + 1);
                    char name[128];
                    if (name_length < sizeof(name))
                    {
                        for (size_t j = 0; j < name_length; j += 1)
                        {
                            name[j] = (char)tolower((unsigned char)line[j]);
                        }
                        name[name_length] = 0;
                        char* value = colon + 1;
                        while (*value == ' ' || *value == '\t')
                        {
                            value += 1;
                        }
                        size_t value_length = strlen(value);
                        if (strcmp(name, "x-ratelimit-remaining:") == 0 && !remaining_found)
                        {
                            free(remaining_text);
                            remaining_text = format_alloc("%.*s", (int)value_length, value);
                            remaining_found = true;
                        }
                        else if (strcmp(name, "x-ratelimit-reset:") == 0 && !reset_found)
                        {
                            free(reset_text);
                            reset_text = format_alloc("%.*s", (int)value_length, value);
                            reset_found = true;
                        }
                    }
                }
            }
            body_count = body_lines.count;
            if (body_count > 0)
            {
                free(body);
                body = join_string_vec(&body_lines, "\n");
            }
            string_vec_free(&body_lines);
            string_vec_free(&lines);
            free(raw);
        }
        char* ledger_line = format_alloc("%lld\t%s\t%s\t%s\t%s\n", count,
            status[0] != 0 ? status : "unknown",
            remaining_text[0] != 0 ? remaining_text : "unknown",
            reset_text[0] != 0 ? reset_text : "unknown", endpoint);
        (void)write_text(rest_ledger_path, ledger_line, true);
        free(ledger_line);
        bool headers_valid = all_digits(remaining_text) && all_digits(reset_text);
        if (headers_valid)
        {
            format_text(state_buffer, sizeof(state_buffer), "%lld %s %s\n", count, remaining_text, reset_text);
            (void)write_text(rest_state_path, state_buffer, false);
        }
        else
        {
            result = false;
            fputs("vector-draw: REST response lacks valid quota headers; refusing further reads.\n", stderr);
        }
        bool status_ok = strlen(status) == 3 && status[0] == '2' && isdigit((unsigned char)status[1]) && isdigit((unsigned char)status[2]);
        if (gh_status != 0 || !status_ok)
        {
            result = false;
        }
        if (result && body_out != NULL)
        {
            *body_out = body;
            body = NULL;
        }
        free(body);
        free(status);
        free(remaining_text);
        free(reset_text);
    }
    else
    {
        result = false;
    }
    return result;
}

static void resolve_source_root(void)
{
    char path[PATH_MAX];
    ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length > 0)
    {
        path[length] = 0;
        char* slash = strrchr(path, '/');
        if (slash != NULL)
        {
            *slash = 0;
        }
        format_text(source_root, sizeof(source_root), "%s", path);
    }
    else
    {
        format_text(source_root, sizeof(source_root), "%s", ".");
    }
}

static char* locate_probe_source(void)
{
    char* result = format_alloc("%s", "");
    const char* override = getenv("BUSTER_VECTOR_PROBE_SOURCE");
    if (override != NULL && override[0] != 0)
    {
        free(result);
        result = format_alloc("%s", override);
    }
    else
    {
        char candidate[PATH_MAX];
        format_text(candidate, sizeof(candidate), "%s/vector-probe.c", source_root);
        if (regular_file(candidate))
        {
            free(result);
            result = format_alloc("%s", candidate);
        }
        else
        {
            format_text(candidate, sizeof(candidate), "%s/../src/buster/tools/ci/vector-probe.c", source_root);
            if (regular_file(candidate))
            {
                free(result);
                result = format_alloc("%s", candidate);
            }
            else if (regular_file("src/buster/tools/ci/vector-probe.c"))
            {
                free(result);
                result = format_alloc("%s", "src/buster/tools/ci/vector-probe.c");
            }
            else if (regular_file(".vector-draw-script/src/buster/tools/ci/vector-probe.c"))
            {
                free(result);
                result = format_alloc("%s", ".vector-draw-script/src/buster/tools/ci/vector-probe.c");
            }
        }
    }
    return result;
}

static bool artifact_names(char** out)
{
    const char* node = require_env("VECTOR_ARTIFACT_NODE");
    const char* helper = require_env("VECTOR_ARTIFACT_HELPER");
    char* arguments[] = { (char*)node, (char*)helper, "list", NULL };
    int status = 1;
    char* result = capture_with_input(arguments, NULL, 0, 0, &status);
    if (status != 0)
    {
        free(result);
        result = NULL;
    }
    if (out != NULL)
    {
        *out = result;
    }
    return status == 0;
}

static bool artifact_find(const char* name, char** out)
{
    const char* node = require_env("VECTOR_ARTIFACT_NODE");
    const char* helper = require_env("VECTOR_ARTIFACT_HELPER");
    char* arguments[] = { (char*)node, (char*)helper, "find", (char*)name, NULL };
    int status = 1;
    char* result = capture_with_input(arguments, NULL, 0, 0, &status);
    if (status != 0)
    {
        free(result);
        result = NULL;
    }
    if (out != NULL)
    {
        *out = result;
    }
    return status == 0;
}

typedef struct FactVec FactVec;
struct FactVec
{
    ProbeFact* entries;
    size_t count;
    size_t capacity;
};

static void fact_vec_free(FactVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->entries[i].candidate);
    }
    free(vec->entries);
    vec->entries = NULL;
    vec->count = 0;
    vec->capacity = 0;
}

static void fact_vec_append(FactVec* vec, const ProbeFact* fact)
{
    if (vec->count == vec->capacity)
    {
        size_t next = vec->capacity == 0 ? 8 : vec->capacity * 2;
        ProbeFact* grown = realloc(vec->entries, next * sizeof(ProbeFact));
        if (grown == NULL)
        {
            die("out of memory");
        }
        vec->entries = grown;
        vec->capacity = next;
    }
    vec->entries[vec->count] = *fact;
    vec->entries[vec->count].candidate = strdup(fact->candidate);
    vec->count += 1;
}

static int compare_facts(const void* left, const void* right)
{
    const ProbeFact* first = left;
    const ProbeFact* second = right;
    long long difference = first->candidate_number - second->candidate_number;
    int result = difference < 0 ? -1 : difference > 0 ? 1 : 0;
    return result;
}

static int compare_ranked(const void* left, const void* right)
{
    const RankedFact* first = left;
    const RankedFact* second = right;
    int result = 0;
    if (first->group != second->group)
    {
        result = first->group < second->group ? -1 : 1;
    }
    else if (first->model_class != second->model_class)
    {
        result = first->model_class < second->model_class ? -1 : 1;
    }
    else if (first->candidate_number != second->candidate_number)
    {
        result = first->candidate_number < second->candidate_number ? -1 : 1;
    }
    return result;
}

static bool jq_status(char** arguments, const char* input, char** output)
{
    int status = 1;
    char* result = capture_with_input(arguments, input, input == NULL ? 0 : strlen(input), 0, &status);
    if (output != NULL)
    {
        *output = result;
    }
    else
    {
        free(result);
    }
    return status == 0;
}

static bool jobs_snapshot(char** out)
{
    bool ok = true;
    long long total = -1;
    long long page = 1;
    char* combined = format_alloc("%s", "[]");
    const char* repository = getenv("GITHUB_REPOSITORY");
    const char* run_id = getenv("GITHUB_RUN_ID");
    if (repository == NULL || repository[0] == 0 || run_id == NULL || run_id[0] == 0)
    {
        raw_error("GITHUB_REPOSITORY and GITHUB_RUN_ID are required");
    }
    const char* validation = "(.total_count | type == \"number\") and (.total_count >= 0) and (.total_count == (.total_count | floor)) and (.jobs | type == \"array\") and (.jobs | length <= 100) and all(.jobs[]; (.id | type == \"number\") and (.id > 0) and (.id == (.id | floor)) and (.name | type == \"string\") and (.name | length > 0) and (.name | test(\"[\\\\r\\\\n\\\\t]\") | not) and (.status | type == \"string\") and (.status | IN(\"queued\", \"waiting\", \"pending\", \"requested\", \"in_progress\", \"completed\")) and (.run_attempt | type == \"number\") and (.run_attempt >= 1) and (.run_attempt <= $attempt) and (.run_attempt == (.run_attempt | floor)) and (.conclusion == null or (.conclusion | type == \"string\")) and ((.started_at == null and .status != \"completed\") or ((.started_at | type == \"string\") and (.started_at | test(\"^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9:]{8}Z$\")))))";
    while (ok)
    {
        char endpoint[PATH_MAX];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/attempts/%s/jobs?per_page=100&page=%lld", repository, run_id, attempt_text, page);
        char* response = NULL;
        if (!rest_get(endpoint, &response))
        {
            ok = false;
        }
        else
        {
            char* validate_args[] = { "jq", "-e", "--argjson", "attempt", attempt_text, (char*)validation, NULL };
            char* ignored = NULL;
            bool valid = jq_status(validate_args, response, &ignored);
            free(ignored);
            ok = valid;
            if (ok)
            {
                char* expected_args[] = { "jq", "-r", ".total_count", NULL };
                char* expected_text = NULL;
                if (!jq_status(expected_args, response, &expected_text))
                {
                    ok = false;
                }
                else
                {
                    long long expected = strtoll(expected_text, NULL, 10);
                    free(expected_text);
                    if (total >= 0 && total != expected)
                    {
                        ok = false;
                    }
                    else
                    {
                        total = expected;
                        char* size_args[] = { "jq", "-r", ".jobs | length", NULL };
                        char* size_text = NULL;
                        if (!jq_status(size_args, response, &size_text))
                        {
                            ok = false;
                        }
                        else
                        {
                            long long size = strtoll(size_text, NULL, 10);
                            free(size_text);
                            char* combined_input = format_alloc("%s\n%s\n", combined, response);
                            char* combine_args[] = { "jq", "-cs", ".[0] + .[1].jobs", NULL };
                            char* next_combined = NULL;
                            if (!jq_status(combine_args, combined_input, &next_combined))
                            {
                                ok = false;
                            }
                            else
                            {
                                free(combined);
                                combined = next_combined;
                            }
                            free(combined_input);
                            if (ok)
                            {
                                char* length_args[] = { "jq", "-r", "length", NULL };
                                char* length_text = NULL;
                                if (!jq_status(length_args, combined, &length_text))
                                {
                                    ok = false;
                                }
                                else
                                {
                                    long long length = strtoll(length_text, NULL, 10);
                                    free(length_text);
                                    if (length == total)
                                    {
                                        break;
                                    }
                                    else if (size == 100 && length < total)
                                    {
                                        page += 1;
                                    }
                                    else
                                    {
                                        ok = false;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            free(response);
        }
    }
    if (ok)
    {
        char* unique_args[] = { "jq", "-e", "length == (map(.id) | unique | length)", NULL };
        char* ignored = NULL;
        bool unique_ok = jq_status(unique_args, combined, &ignored);
        free(ignored);
        ok = unique_ok;
    }
    if (ok && out != NULL)
    {
        char* compact_args[] = { "jq", "-c", "{jobs: .}", NULL };
        char* output = NULL;
        if (!jq_status(compact_args, combined, &output))
        {
            ok = false;
        }
        else
        {
            *out = output;
        }
    }
    free(combined);
    return ok;
}

static bool parse_assignment_suffix(const char* suffix, PairVec* pairs)
{
    bool valid = true;
    const char* at = suffix;
    while (valid && *at != 0)
    {
        if (*at != '-')
        {
            valid = false;
        }
        else
        {
            at += 1;
            if (*at < 'a' || *at > 'z')
            {
                valid = false;
            }
            else
            {
                const char* item_start = at;
                at += 1;
                while (*at >= 'a' && *at <= 'z')
                {
                    at += 1;
                }
                if (!isdigit((unsigned char)*at))
                {
                    valid = false;
                }
                else
                {
                    while (isdigit((unsigned char)*at))
                    {
                        at += 1;
                    }
                    const char* item_end = at;
                    if (*at != 'x')
                    {
                        valid = false;
                    }
                    else
                    {
                        at += 1;
                        const char* candidate_start = at;
                        if (!isdigit((unsigned char)*at))
                        {
                            valid = false;
                        }
                        else
                        {
                            while (isdigit((unsigned char)*at))
                            {
                                at += 1;
                            }
                            if (pairs != NULL)
                            {
                                char* item = format_alloc("%.*s", (int)(item_end - item_start), item_start);
                                char* candidate = format_alloc("%.*s", (int)(at - candidate_start), candidate_start);
                                pair_vec_append(pairs, item, candidate);
                                free(item);
                                free(candidate);
                            }
                        }
                    }
                }
            }
        }
    }
    return valid;
}

static bool assignment(const char* names_text, const char* at_text, const char* level_text, PairVec* out)
{
    char* base = format_alloc("%s-%s-assign-%s", prefix_text, at_text, level_text);
    StringVec lines = split_lines_copy(names_text);
    char* found = NULL;
    long long matches = 0;
    for (size_t i = 0; i < lines.count; i += 1)
    {
        const char* line = lines.items[i];
        bool match = line_starts_with(line, base);
        if (match)
        {
            const char* suffix = line + strlen(base);
            PairVec check = { 0 };
            match = parse_assignment_suffix(suffix, &check);
            pair_vec_free(&check);
            if (match)
            {
                matches += 1;
                if (found == NULL)
                {
                    found = format_alloc("%s", line);
                }
            }
        }
    }
    if (matches > 1)
    {
        die("attempt %s has %lld assignments of draw %s", at_text, matches, level_text);
    }
    if (found != NULL && out != NULL)
    {
        (void)parse_assignment_suffix(found + strlen(base), out);
    }
    bool result = found != NULL;
    free(found);
    free(base);
    string_vec_free(&lines);
    return result;
}

static long long assigning_attempt(const char* names_text)
{
    long long latest = 0;
    StringVec lines = split_lines_copy(names_text);
    size_t prefix_length = strlen(prefix_text);
    for (size_t i = 0; i < lines.count; i += 1)
    {
        const char* line = lines.items[i];
        if (line[prefix_length] == '-' && line_starts_with(line, prefix_text))
        {
            const char* rest = line + prefix_length + 1;
            const char* at_start = rest;
            while (*rest != 0 && *rest != '-')
            {
                rest += 1;
            }
            char* at = format_alloc("%.*s", (int)(rest - at_start), at_start);
            bool digits = all_digits(at);
            if (digits && strstr(line + prefix_length + 1, "-assign-1") != NULL)
            {
                long long value = strtoll(at, NULL, 10);
                if (value > latest && value <= attempt_number)
                {
                    latest = value;
                }
            }
            free(at);
        }
    }
    string_vec_free(&lines);
    return latest;
}

static bool timestamp_valid(const char* text)
{
    bool valid = strlen(text) == 20 && text[4] == '-' && text[7] == '-' && text[10] == 'T' && text[19] == 'Z';
    for (size_t i = 0; valid && i < strlen(text); i += 1)
    {
        if (i == 4 || i == 7 || i == 10 || i == 19)
        {
            continue;
        }
        if (i == 13)
        {
            valid = text[i] == ':';
        }
        else if (i == 16)
        {
            valid = text[i] == ':';
        }
        else
        {
            valid = isdigit((unsigned char)text[i]) != 0;
        }
    }
    return valid;
}

static bool attempt_jobs(char** out)
{
    bool ok = true;
    char* start = format_alloc("%s", "0");
    if (attempt_number > 1)
    {
        const char* repository = getenv("GITHUB_REPOSITORY");
        const char* run_id = getenv("GITHUB_RUN_ID");
        if (repository == NULL || repository[0] == 0 || run_id == NULL || run_id[0] == 0)
        {
            raw_error("GITHUB_REPOSITORY and GITHUB_RUN_ID are required");
        }
        char endpoint[PATH_MAX];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/attempts/%s", repository, run_id, attempt_text);
        char* response = NULL;
        if (!rest_get(endpoint, &response))
        {
            ok = false;
        }
        else
        {
            char* args[] = { "jq", "-r", ".run_started_at", NULL };
            char* value = NULL;
            if (!jq_status(args, response, &value))
            {
                ok = false;
            }
            else if (!timestamp_valid(value))
            {
                ok = false;
            }
            else
            {
                free(start);
                start = format_alloc("%s", value);
            }
            free(value);
            free(response);
        }
    }
    char* snapshot = NULL;
    if (ok && !jobs_snapshot(&snapshot))
    {
        ok = false;
    }
    if (ok)
    {
        const char* program = ".jobs[] | \"\\(if (.started_at // \"9\") >= $start then .run_attempt else \"earlier\" end)\\t\\(.status)\\t\\(if (.conclusion // \"\") == \"\" then \"none\" else .conclusion end)\\t\\(.name)\"";
        char* args[] = { "jq", "-r", "--arg", "start", start, (char*)program, NULL };
        char* output = NULL;
        if (!jq_status(args, snapshot, &output))
        {
            ok = false;
        }
        else if (out != NULL)
        {
            *out = output;
            output = NULL;
        }
        free(output);
    }
    free(snapshot);
    free(start);
    return ok;
}

static int collector_runs(const char* level_text)
{
    int result = 0;
    if (attempt_number > 1)
    {
        char* jobs = NULL;
        if (!attempt_jobs(&jobs))
        {
            result = 2;
        }
        else
        {
            char* target = format_alloc("Vector draw %s's assignment %s", level_text, row_text);
            StringVec lines = split_lines_copy(jobs);
            StringVec found = { 0 };
            for (size_t i = 0; i < lines.count; i += 1)
            {
                const char* line = lines.items[i];
                const char* last_tab = strrchr(line, '\t');
                const char* name = last_tab != NULL ? last_tab + 1 : line;
                size_t name_length = strlen(name);
                size_t target_length = strlen(target);
                bool exact = strcmp(name, target) == 0;
                bool suffix = name_length >= target_length + 3 && strcmp(name + name_length - target_length, target) == 0 &&
                    strncmp(name + name_length - target_length - 3, " / ", 3) == 0;
                if (exact || suffix)
                {
                    const char* first_tab = strchr(line, '\t');
                    int field_length = first_tab != NULL ? (int)(first_tab - line) : 0;
                    char* run_attempt = format_alloc("%.*s", field_length, line);
                    string_vec_append(&found, run_attempt);
                    free(run_attempt);
                }
            }
            if (found.count != 1)
            {
                result = 2;
            }
            else if (strcmp(found.items[0], attempt_text) == 0)
            {
                result = 0;
            }
            else if (strcmp(found.items[0], "earlier") == 0)
            {
                result = 1;
            }
            else
            {
                result = 2;
            }
            string_vec_free(&found);
            string_vec_free(&lines);
            free(target);
            free(jobs);
        }
    }
    return result;
}

static bool ended_candidates(const char* level_text, StringVec* out)
{
    bool ok = true;
    char* snapshot = NULL;
    if (!jobs_snapshot(&snapshot))
    {
        ok = false;
    }
    else
    {
        char* args[] = { "jq", "-r", ".jobs[] | select(.status == \"completed\") | .name", NULL };
        char* names = NULL;
        if (!jq_status(args, snapshot, &names))
        {
            ok = false;
        }
        else
        {
            char* marker = format_alloc("Vector draw %s, candidate ", level_text);
            StringVec lines = split_lines_copy(names);
            for (size_t i = 0; i < lines.count; i += 1)
            {
                const char* line = lines.items[i];
                const char* at = line;
                while (*at != 0)
                {
                    const char* hit = strstr(at, marker);
                    if (hit == NULL)
                    {
                        break;
                    }
                    const char* digits = hit + strlen(marker);
                    const char* end = digits;
                    while (isdigit((unsigned char)*end))
                    {
                        end += 1;
                    }
                    if (end > digits && end[0] == ' ' && strcmp(end + 1, row_text) == 0)
                    {
                        char* number = format_alloc("%.*s", (int)(end - digits), digits);
                        string_vec_append(out, number);
                        free(number);
                    }
                    at = hit + 1;
                }
            }
            string_vec_free(&lines);
            free(marker);
            free(names);
        }
        free(snapshot);
    }
    return ok;
}

static long long probe_median_value(const char* verdict)
{
    long long result = 0;
    size_t length = strlen(verdict);
    bool timed = length >= 5 && strncmp(verdict, "yes", 3) == 0 && verdict[3] >= '1' && verdict[3] <= '9' &&
        verdict[4] == '-' && length >= 6 && verdict[5] == 't';
    if (timed)
    {
        const char* digits = verdict + 6;
        bool valid = digits[0] >= '1' && digits[0] <= '9' && strlen(digits) <= 10;
        for (size_t i = 0; valid && digits[i] != 0; i += 1)
        {
            valid = isdigit((unsigned char)digits[i]) != 0;
        }
        if (valid)
        {
            long long value = strtoll(digits, NULL, 10);
            if (value <= 2000000000LL)
            {
                result = value;
            }
        }
    }
    return result;
}

static void probe_facts(const char* names_text, const char* level_text, FactVec* out)
{
    char* head = format_alloc("%s-%s-probe-%s-", prefix_text, attempt_text, level_text);
    StringVec lines = split_lines_copy(names_text);
    for (size_t i = 0; i < lines.count; i += 1)
    {
        const char* line = lines.items[i];
        if (line_starts_with(line, head))
        {
            const char* rest = line + strlen(head);
            const char* end = rest;
            while (isdigit((unsigned char)*end))
            {
                end += 1;
            }
            if (end > rest && *end == '-')
            {
                const char* verdict = end + 1;
                bool valid = strcmp(verdict, "no") == 0 || strcmp(verdict, "yes") == 0 ||
                    (strncmp(verdict, "yes", 3) == 0 && verdict[3] >= '1' && verdict[3] <= '9' &&
                     (verdict[4] == 0 || (verdict[4] == '-' && verdict[5] == 't')));
                if (valid)
                {
                    char* candidate = format_alloc("%.*s", (int)(end - rest), rest);
                    bool qualified = strcmp(verdict, "no") != 0;
                    int model = (strncmp(verdict, "yes", 3) == 0 && verdict[3] >= '1' && verdict[3] <= '9') ? verdict[3] - '0' : 9;
                    long long median = probe_median_value(verdict);
                    size_t found_index = out->count;
                    for (size_t j = 0; j < out->count; j += 1)
                    {
                        if (strcmp(out->entries[j].candidate, candidate) == 0)
                        {
                            found_index = j;
                        }
                    }
                    if (found_index < out->count)
                    {
                        ProbeFact* fact = &out->entries[found_index];
                        fact->qualified = fact->qualified && qualified;
                        if (model > fact->model_class)
                        {
                            fact->model_class = model;
                        }
                        if (median != fact->median_ns)
                        {
                            fact->median_ns = 0;
                        }
                    }
                    else
                    {
                        ProbeFact fact = { 0 };
                        fact.candidate = candidate;
                        fact.candidate_number = strtoll(candidate, NULL, 10);
                        fact.qualified = qualified;
                        fact.model_class = model;
                        fact.median_ns = median;
                        fact_vec_append(out, &fact);
                    }
                    free(candidate);
                }
            }
        }
    }
    qsort(out->entries, out->count, sizeof(ProbeFact), compare_facts);
    string_vec_free(&lines);
    free(head);
}

static void sleep_seconds(long long seconds)
{
    char text[32];
    format_text(text, sizeof(text), "%lld", seconds < 0 ? 0 : seconds);
    char* arguments[] = { "sleep", text, NULL };
    int status = run_command(arguments, NULL, NULL, false, 0);
    (void)status;
}

static void next_pause(bool failed)
{
    if (!failed)
    {
        pause_value = poll_value;
    }
    else
    {
        pause_value *= 2;
        if (pause_value > poll_limit_value)
        {
            pause_value = poll_limit_value;
        }
        if (pause_value < poll_value)
        {
            pause_value = poll_value;
        }
    }
}

static long long next_delay(long long* early, size_t* early_count, long long fallback)
{
    long long result = fallback;
    if (*early_count > 0)
    {
        result = early[0];
        for (size_t i = 1; i < *early_count; i += 1)
        {
            early[i - 1] = early[i];
        }
        *early_count -= 1;
    }
    return result;
}

static bool is_single_level(const char* text)
{
    return strlen(text) == 1 && text[0] >= '1' && text[0] <= '9';
}

static long long count_unique_numbers(const FactVec* facts, const StringVec* ended)
{
    size_t capacity = facts->count + ended->count + 1;
    long long* numbers = malloc(capacity * sizeof(long long));
    size_t count = 0;
    for (size_t i = 0; i < facts->count; i += 1)
    {
        numbers[count++] = facts->entries[i].candidate_number;
    }
    for (size_t i = 0; i < ended->count; i += 1)
    {
        if (ended->items[i][0] != 0 && all_digits(ended->items[i]))
        {
            numbers[count++] = strtoll(ended->items[i], NULL, 10);
        }
    }
    for (size_t i = 0; i < count; i += 1)
    {
        for (size_t j = i + 1; j < count; j += 1)
        {
            if (numbers[j] < numbers[i])
            {
                long long swap = numbers[i];
                numbers[i] = numbers[j];
                numbers[j] = swap;
            }
        }
    }
    size_t unique = 0;
    for (size_t i = 0; i < count; i += 1)
    {
        if (i == 0 || numbers[i] != numbers[i - 1])
        {
            unique += 1;
        }
    }
    free(numbers);
    return (long long)unique;
}

static void assign_command(const char* level_text, const char* candidates_text, const char* next_text)
{
    if (!is_single_level(level_text) || !all_digits(candidates_text) || !all_digits(next_text))
    {
        die("assign: bad arguments: %s %s %s", level_text, candidates_text, next_text);
    }
    long long level = strtoll(level_text, NULL, 10);
    long long candidates = strtoll(candidates_text, NULL, 10);
    long long next = strtoll(next_text, NULL, 10);
    if (level == 1 && candidates < 3 * (long long)item_count)
    {
        char* item_list = join_strings(items, item_count, " ");
        die("the first draw has %s candidates for %zu items: at least 3 per item (%s)", candidates_text, item_count, item_list);
    }
    const char* output_path = require_env("GITHUB_OUTPUT");
    const char* temp_directory = require_env("RUNNER_TEMP");
    long long start = monotonic_seconds();
    long long polls = 0;
    bool jobs_read = false;
    StringVec ended = { 0 };
    long long early[5];
    size_t early_count = 0;
    if (poll_value >= 15)
    {
        early[0] = 3;
        early[1] = 3;
        early[2] = 5;
        early[3] = 5;
        early[4] = 10;
        early_count = 5;
    }
    if (level == 1)
    {
        const char* repository = getenv("GITHUB_REPOSITORY");
        const char* run_id = getenv("GITHUB_RUN_ID");
        if (repository == NULL || repository[0] == 0 || run_id == NULL || run_id[0] == 0)
        {
            raw_error("GITHUB_REPOSITORY and GITHUB_RUN_ID are required");
        }
        char endpoint[PATH_MAX];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/attempts/%s", repository, run_id, attempt_text);
        char* ignored = NULL;
        (void)rest_get(endpoint, &ignored);
        free(ignored);
    }
    StringVec qualified = { 0 };
    StringVec missing = { 0 };
    RankedVec ranked = { 0 };
    PairVec pairs = { 0 };
    long long fastest = 0;
    long long decided = 0;
    char* final_name = NULL;
    while (true)
    {
        polls += 1;
        char* names = NULL;
        if (artifact_names(&names))
        {
            next_pause(false);
        }
        else
        {
            early_count = 0;
            next_pause(true);
            long long elapsed = monotonic_seconds() - start;
            if (!(elapsed < collect_limit_value))
            {
                die("draw %s: no complete artifact listing before the deadline; no assignment published", level_text);
            }
            sleep_seconds(pause_value);
            free(names);
            continue;
        }
        StringVec taken = { 0 };
        bool complete = true;
        for (long long k = 1; k < level; k += 1)
        {
            char level_k[32];
            format_text(level_k, sizeof(level_k), "%lld", k);
            PairVec level_pairs = { 0 };
            if (assignment(names, attempt_text, level_k, &level_pairs))
            {
                for (size_t p = 0; p < level_pairs.count; p += 1)
                {
                    string_vec_append(&taken, level_pairs.entries[p].item);
                }
            }
            else
            {
                complete = false;
            }
            pair_vec_free(&level_pairs);
        }
        if (!complete)
        {
            long long elapsed = monotonic_seconds() - start;
            if (!(elapsed < collect_limit_value))
            {
                die("draw %s: an earlier assignment is missing or ambiguous; no assignment published", level_text);
            }
            long long delay = next_delay(early, &early_count, pause_value);
            sleep_seconds(delay);
            string_vec_free(&taken);
            free(names);
            continue;
        }
        string_vec_clear(&missing);
        for (size_t i = 0; i < item_count; i += 1)
        {
            if (!line_in_list(&taken, items[i]))
            {
                string_vec_append(&missing, items[i]);
            }
        }
        FactVec facts = { 0 };
        probe_facts(names, level_text, &facts);
        fastest = 0;
        for (size_t i = 0; i < facts.count; i += 1)
        {
            if (facts.entries[i].qualified && facts.entries[i].median_ns > 0 &&
                (fastest == 0 || facts.entries[i].median_ns < fastest))
            {
                fastest = facts.entries[i].median_ns;
            }
        }
        ranked_vec_free(&ranked);
        ranked = (RankedVec){ 0 };
        for (size_t i = 0; i < facts.count; i += 1)
        {
            if (facts.entries[i].qualified)
            {
                RankedFact fact = { 0 };
                fact.median_ns = facts.entries[i].median_ns;
                fact.group = fact.median_ns == 0 ? 2 : fact.median_ns > 2 * fastest ? 1 : 0;
                fact.model_class = facts.entries[i].model_class;
                fact.candidate = facts.entries[i].candidate;
                fact.candidate_number = facts.entries[i].candidate_number;
                ranked_vec_append(&ranked, &fact);
            }
        }
        qsort(ranked.entries, ranked.count, sizeof(RankedFact), compare_ranked);
        string_vec_clear(&qualified);
        for (size_t i = 0; i < ranked.count; i += 1)
        {
            string_vec_append(&qualified, ranked.entries[i].candidate);
        }
        decided = (long long)facts.count;
        bool stop = qualified.count >= missing.count || decided >= candidates;
        if (!stop)
        {
            if (!jobs_read)
            {
                string_vec_clear(&ended);
                if (!ended_candidates(level_text, &ended))
                {
                    string_vec_clear(&ended);
                }
                jobs_read = true;
            }
            decided = count_unique_numbers(&facts, &ended);
            if (decided >= candidates)
            {
                stop = true;
            }
            else
            {
                long long elapsed = monotonic_seconds() - start;
                if (elapsed >= collect_limit_value)
                {
                    printf("::warning title=Vector draw::Draw %s: %lld of %s candidates decided in %lld s; assigning what qualified.\n",
                        level_text, decided, candidates_text, elapsed);
                    stop = true;
                }
            }
        }
        if (stop)
        {
            fact_vec_free(&facts);
            string_vec_free(&taken);
            free(names);
            break;
        }
        long long delay = next_delay(early, &early_count, pause_value);
        sleep_seconds(delay);
        fact_vec_free(&facts);
        string_vec_free(&taken);
        free(names);
    }
    pair_vec_free(&pairs);
    pairs = (PairVec){ 0 };
    for (size_t i = 0; i < missing.count && i < qualified.count; i += 1)
    {
        pair_vec_append(&pairs, missing.items[i], qualified.items[i]);
    }
    final_name = format_alloc("%s-%s-assign-%s", prefix_text, attempt_text, level_text);
    for (size_t i = 0; i < pairs.count; i += 1)
    {
        char* extended = format_alloc("%s-%sx%s", final_name, pairs.entries[i].item, pairs.entries[i].candidate);
        free(final_name);
        final_name = extended;
    }
    long long count = ((long long)missing.count - (long long)pairs.count) * next;
    StringVec candidate_list = { 0 };
    for (long long i = 1; i <= count; i += 1)
    {
        char number[32];
        format_text(number, sizeof(number), "%lld", i);
        string_vec_append(&candidate_list, number);
    }
    char* list_text = join_string_vec(&candidate_list, ", ");
    char* output_text = format_alloc("name=%s\ncount=%lld\ncandidates=[%s]\n", final_name, count, list_text);
    (void)write_text(output_path, output_text, true);
    char* qualified_text = join_string_vec(&qualified, " ");
    char* missing_text = join_string_vec(&missing, " ");
    char* assignment_text = format_alloc("level\t%s\ncandidates\t%s\ndecided\t%lld\nqualified\t%s\nmissing\t%s\nprobe_fastest_ns\t%lld\n",
        level_text, candidates_text, decided,
        qualified.count == 0 ? "none" : qualified_text,
        missing.count == 0 ? "none" : missing_text, fastest);
    char* assignment_path = format_alloc("%s/vector-assignment", temp_directory);
    (void)write_text(assignment_path, assignment_text, false);
    FILE* assignment_file = fopen(assignment_path, "a");
    if (assignment_file != NULL)
    {
        for (size_t i = 0; i < ranked.count; i += 1)
        {
            const char* group = ranked.entries[i].group == 0 ? "normal" : ranked.entries[i].group == 1 ? "degraded" : "unknown";
            fprintf(assignment_file, "probe_rank\tcandidate %s class %d median_ns %lld %s\n",
                ranked.entries[i].candidate, ranked.entries[i].model_class, ranked.entries[i].median_ns, group);
        }
        for (size_t i = 0; i < pairs.count; i += 1)
        {
            fprintf(assignment_file, "item %s\tcandidate %s\n", pairs.entries[i].item, pairs.entries[i].candidate);
        }
        fclose(assignment_file);
    }
    StringVec pair_labels = { 0 };
    for (size_t i = 0; i < pairs.count; i += 1)
    {
        char* label = format_alloc("%sx%s", pairs.entries[i].item, pairs.entries[i].candidate);
        string_vec_append(&pair_labels, label);
        free(label);
    }
    char* pair_text = join_string_vec(&pair_labels, " ");
    summary("draw %s: %lld of %s candidates decided in %lld s (%lld polls); qualified: %s; assigned: %s; next draw: %lld candidates",
        level_text, decided, candidates_text, monotonic_seconds() - start, polls,
        qualified.count == 0 ? "none" : qualified_text,
        pairs.count == 0 ? "none" : pair_text, count);
    string_vec_free(&pair_labels);
    free(pair_text);
    free(assignment_text);
    free(assignment_path);
    free(output_text);
    free(list_text);
    free(qualified_text);
    free(missing_text);
    free(final_name);
    string_vec_free(&candidate_list);
    pair_vec_free(&pairs);
    ranked_vec_free(&ranked);
    string_vec_free(&qualified);
    string_vec_free(&missing);
    string_vec_free(&ended);
}

static char* vector_speed_class(const char* cpu)
{
    char* result = format_alloc("%s", "3");
    if (strstr(cpu, "EPYC 9V45") != NULL)
    {
        free(result);
        result = format_alloc("%s", "1");
    }
    else if (strstr(cpu, "EPYC 9V74") != NULL || strstr(cpu, "Xeon(R) 6973P") != NULL)
    {
        free(result);
        result = format_alloc("%s", "2");
    }
    return result;
}

static void take_command(const char* level_text, const char* candidate_text, const char* verdict, const char* record)
{
    if (!is_single_level(level_text) || !positive_digits(candidate_text))
    {
        die("take: bad arguments: %s %s %s %s", level_text, candidate_text, verdict, record);
    }
    if (!regular_file(record))
    {
        die("take: no record %s", record);
    }
    int collector = collector_runs(level_text);
    if (collector == 2)
    {
        die("cannot establish whether draw %s's collector reran within the REST allowance/reserve; refusing an earlier assignment", level_text);
    }
    char* item = format_alloc("%s", "");
    char* decision = format_alloc("%s", "");
    if (strcmp(verdict, "qualified") != 0 && attempt_number == 1)
    {
        free(decision);
        decision = format_alloc("%s", "redraw: the CPU does not qualify");
    }
    else if (collector == 0)
    {
        if (strcmp(verdict, "qualified") != 0)
        {
            free(decision);
            decision = format_alloc("%s", "redraw: the CPU does not qualify");
        }
        else
        {
            long long early[5];
            size_t early_count = 0;
            long long short_delay = poll_value / 3;
            if (attempt_number == 1 && strcmp(level_text, "1") == 0)
            {
                if (poll_value >= 15)
                {
                    early[0] = 3;
                    early[1] = 3;
                    early[2] = 5;
                    early[3] = 5;
                    early[4] = 10;
                    early_count = 5;
                }
                else if (short_delay > 0)
                {
                    early[0] = short_delay;
                    early[1] = poll_value - short_delay;
                    early[2] = short_delay;
                    early[3] = poll_value - short_delay;
                    early_count = 4;
                }
            }
            bool found_assignment = false;
            char* found_item = format_alloc("%s", "");
            long long start = monotonic_seconds();
            while (!found_assignment && (monotonic_seconds() - start) < take_limit_value)
            {
                char* names = NULL;
                if (artifact_names(&names))
                {
                    next_pause(false);
                }
                else
                {
                    early_count = 0;
                    next_pause(true);
                }
                PairVec pairs = { 0 };
                bool got = names != NULL && assignment(names, attempt_text, level_text, &pairs);
                if (got)
                {
                    found_assignment = true;
                    for (size_t i = 0; i < pairs.count && found_item[0] == 0; i += 1)
                    {
                        if (strcmp(pairs.entries[i].candidate, candidate_text) == 0)
                        {
                            free(found_item);
                            found_item = format_alloc("%s", pairs.entries[i].item);
                        }
                    }
                }
                else
                {
                    long long delay = next_delay(early, &early_count, pause_value);
                    sleep_seconds(delay);
                }
                pair_vec_free(&pairs);
                free(names);
            }
            if (found_item[0] != 0)
            {
                free(item);
                item = format_alloc("%s", found_item);
                free(decision);
                decision = format_alloc("took %s", item);
            }
            else if (found_assignment)
            {
                free(decision);
                decision = format_alloc("%s", "redraw: candidates of a higher rank took the items");
            }
            else
            {
                printf("::warning title=Vector draw::Draw %s: no assignment in %lld s; ending as a redraw.\n", level_text, take_limit_value);
                free(decision);
                decision = format_alloc("%s", "redraw: no assignment came");
            }
            free(found_item);
        }
    }
    else
    {
        char* names = NULL;
        if (!artifact_names(&names))
        {
            die("the run's artifacts couldn't be listed");
        }
        bool held_found = false;
        char* held_at = format_alloc("%s", "");
        char* held_item = format_alloc("%s", "");
        long long at = attempt_number - 1;
        while (!held_found && at >= 1)
        {
            char at_text[32];
            format_text(at_text, sizeof(at_text), "%lld", at);
            PairVec pairs = { 0 };
            if (assignment(names, at_text, level_text, &pairs))
            {
                held_found = true;
                free(held_at);
                held_at = format_alloc("%s", at_text);
                for (size_t i = 0; i < pairs.count && held_item[0] == 0; i += 1)
                {
                    if (strcmp(pairs.entries[i].candidate, candidate_text) == 0)
                    {
                        free(held_item);
                        held_item = format_alloc("%s", pairs.entries[i].item);
                    }
                }
            }
            pair_vec_free(&pairs);
            at -= 1;
        }
        if (!held_found || held_item[0] == 0)
        {
            free(item);
            item = format_alloc("%s", "");
            free(decision);
            decision = format_alloc("%s", "redraw: it held no item");
        }
        else if (strcmp(verdict, "qualified") == 0)
        {
            free(item);
            item = format_alloc("%s", held_item);
            free(decision);
            decision = format_alloc("took %s again (assigned in attempt %s)", item, held_at);
        }
        else
        {
            free(item);
            item = format_alloc("%s", held_item);
            char* failed_line = format_alloc("decision\tfailed: its rerun of item %s drew a CPU that does not qualify\n", item);
            (void)write_text(record, failed_line, true);
            free(failed_line);
            char* cpu = field_value(record, "cpu");
            die("Candidate %s of draw %s holds item %s (assigned in attempt %s), and its rerun drew a CPU that doesn't qualify (%s). No test failed: rerun the failed jobs to draw again.",
                candidate_text, level_text, item, held_at, cpu);
        }
        free(held_at);
        free(held_item);
        free(names);
    }
    char* decision_line = format_alloc("decision\t%s\n", decision);
    (void)write_text(record, decision_line, true);
    free(decision_line);
    if (item[0] != 0)
    {
        char* configuration = item_configuration(item);
        const char* shard_text = item_shard_text(item);
        long long shards = item_shards(item);
        if (configuration[0] == 0 || !all_digits(shard_text) || strtoll(shard_text, NULL, 10) > shards)
        {
            die("item %s is none of the row's: %s", item, join_strings(items, item_count, " "));
        }
        const char* environment_path = require_env("GITHUB_ENV");
        long long shard_number = strtoll(shard_text, NULL, 10);
        bool builder = shard_number == 1 && strcmp(row_arch, "vector") == 0;
        char* environment_text = format_alloc("BUSTER_VECTOR_ITEM=%s\n%s=%s\nBUSTER_SHARD=%s\nBUSTER_VECTOR_SHARDS=%lld\nBUSTER_VECTOR_BUILDER=%d\n",
            item, strcmp(row_arch, "job") != 0 ? "BUSTER_SANITIZER" : "BUSTER_DRAW_CONFIGURATION", configuration,
            shard_text, shards, builder ? 1 : 0);
        (void)write_text(environment_path, environment_text, true);
        free(environment_text);
        printf("Vector item %s: %s, shard %s of %lld\n", item, configuration, shard_text, shards);
        free(configuration);
    }
    summary("draw %s, candidate %s: %s", level_text, candidate_text, decision);
    free(decision);
    free(item);
}

static char* find_cpu_model(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    char* result = format_alloc("%s", "");
    if (data != NULL)
    {
        StringVec lines = split_lines_all(data);
        bool found = false;
        for (size_t i = 0; i < lines.count && !found; i += 1)
        {
            const char* line = lines.items[i];
            if (strncmp(line, "model name", 10) == 0)
            {
                const char* at = line + 10;
                while (*at == ' ' || *at == '\t')
                {
                    at += 1;
                }
                if (*at == ':')
                {
                    at += 1;
                    while (*at == ' ' || *at == '\t')
                    {
                        at += 1;
                    }
                    size_t value_length = strlen(at);
                    while (value_length > 0 && at[value_length - 1] == '\r')
                    {
                        value_length -= 1;
                    }
                    free(result);
                    result = format_alloc("%.*s", (int)value_length, at);
                    found = true;
                }
            }
        }
        string_vec_free(&lines);
        free(data);
    }
    return result;
}

static char* probe_missing_features(const char* features_path)
{
    size_t length = 0;
    char* data = read_file_data(features_path, &length);
    StringVec missing = { 0 };
    if (data != NULL)
    {
        StringVec lines = split_lines_all(data);
        for (size_t i = 0; i < lines.count; i += 1)
        {
            char* line = lines.items[i];
            size_t line_length = strlen(line);
            if (line_length > 0 && line[line_length - 1] == '\r')
            {
                line[line_length - 1] = 0;
            }
            char* first_tab = strchr(line, '\t');
            if (first_tab != NULL && strchr(first_tab + 1, '\t') == NULL && strcmp(first_tab + 1, "no") == 0)
            {
                string_vec_append(&missing, format_alloc("%.*s", (int)(first_tab - line), line));
            }
        }
        string_vec_free(&lines);
        free(data);
    }
    char* result = join_string_vec(&missing, " ");
    string_vec_free(&missing);
    return result;
}

static bool parse_speed_ns(const char* path, char** out)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    char* result = format_alloc("%s", "");
    bool valid = true;
    if (data != NULL)
    {
        StringVec lines = split_lines_all(data);
        long long count = 0;
        char* chosen = NULL;
        for (size_t i = 0; i < lines.count; i += 1)
        {
            char* line = lines.items[i];
            size_t line_length = strlen(line);
            if (line_length > 0 && line[line_length - 1] == '\r')
            {
                line[line_length - 1] = 0;
            }
            char* first_tab = strchr(line, '\t');
            if (first_tab == NULL)
            {
                if (strcmp(line, "speed_ns") == 0)
                {
                    count += 1;
                }
                continue;
            }
            size_t key_length = (size_t)(first_tab - line);
            if (key_length == 8 && strncmp(line, "speed_ns", 8) == 0)
            {
                count += 1;
                const char* value = first_tab + 1;
                bool value_valid = value[0] >= '1' && value[0] <= '9' && strchr(value, '\t') == NULL && strlen(value) <= 10;
                for (size_t j = 0; value_valid && value[j] != 0; j += 1)
                {
                    value_valid = isdigit((unsigned char)value[j]) != 0;
                }
                if (value_valid && strtoll(value, NULL, 10) <= 2000000000LL)
                {
                    free(chosen);
                    chosen = format_alloc("%s", value);
                }
            }
        }
        if (count == 1 && chosen != NULL)
        {
            free(result);
            result = format_alloc("%s", chosen);
        }
        free(chosen);
        string_vec_free(&lines);
        free(data);
    }
    else
    {
        valid = false;
    }
    if (out != NULL)
    {
        *out = result;
    }
    else
    {
        free(result);
    }
    return valid;
}

static void probe_command(const char* level_text, const char* candidate_text)
{
    if (!is_single_level(level_text) || !positive_digits(candidate_text))
    {
        die("probe: bad arguments: %s %s", level_text, candidate_text);
    }
    const char* output_path = require_env("GITHUB_OUTPUT");
    const char* environment_path = require_env("GITHUB_ENV");
    const char* temp_directory = require_env("RUNNER_TEMP");
    char* draw = format_alloc("%s/vector-draw", temp_directory);
    (void)make_directories(draw);
    char* source = locate_probe_source();
    char* probe_path = format_alloc("%s/probe", draw);
    char* features_path = format_alloc("%s/features", draw);
    char* speed_path = format_alloc("%s/speed", draw);
    char* record_path = format_alloc("%s/record", draw);
    char* compile_arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-march=x86-64-v4", "-maes", "-mgfni", "-mvaes", "-mavx512vbmi", "-mavx512vbmi2", "-mavx512vpopcntdq", "-mavx512bitalg", "-mavx512vnni", source, "-o", probe_path, NULL
    };
    int compile_status = run_command(compile_arguments, NULL, NULL, false, 0);
    if (compile_status != 0)
    {
        exit(compile_status);
    }
    int status = 0;
    char* probe_program[] = { probe_path, NULL };
    status = run_command(probe_program, NULL, features_path, false, 2);
    copy_file_to_stream(features_path, stdout);
    char* missing = probe_missing_features(features_path);
    char* verdict = format_alloc("%s", "qualified");
    if (status != 0)
    {
        free(verdict);
        verdict = format_alloc("unqualified (status %d)", status);
        if (missing[0] == 0)
        {
            free(missing);
            missing = format_alloc("%s", "unknown: the probe stopped");
        }
    }
    const char* cpuinfo = getenv("VECTOR_DRAW_CPUINFO");
    if (cpuinfo == NULL || cpuinfo[0] == 0)
    {
        cpuinfo = "/proc/cpuinfo";
    }
    char* cpu = find_cpu_model(cpuinfo);
    char* speed = vector_speed_class(cpu);
    char* speed_status = format_alloc("%s", "skipped");
    char* speed_ns = format_alloc("%s", "");
    (void)write_text(speed_path, "", false);
    if (status == 0)
    {
        free(speed_status);
        speed_status = format_alloc("%s", "0");
        char* timeout_arguments[] = { "timeout", "--kill-after=1s", "3s", probe_path, "--speed", NULL };
        int speed_status_code = run_command(timeout_arguments, NULL, speed_path, false, 2);
        copy_file_to_stream(speed_path, stdout);
        char* speed_status_text = format_alloc("%d", speed_status_code);
        free(speed_status);
        speed_status = speed_status_text;
        if (speed_status_code == 0)
        {
            char* parsed = NULL;
            (void)parse_speed_ns(speed_path, &parsed);
            free(speed_ns);
            speed_ns = parsed != NULL ? parsed : format_alloc("%s", "");
        }
        if (speed_ns[0] != 0)
        {
            char* extended = format_alloc("%s-t%s", speed, speed_ns);
            free(speed);
            speed = extended;
        }
    }
    char* nproc_arguments[] = { "nproc", NULL };
    int nproc_status = 0;
    char* nproc_text = capture_with_input(nproc_arguments, NULL, 0, 0, &nproc_status);
    if (nproc_text == NULL)
    {
        nproc_text = format_alloc("%s", "");
    }
    char* runner_name = getenv("RUNNER_NAME");
    if (runner_name == NULL)
    {
        runner_name = "";
    }
    FILE* record = fopen(record_path, "w");
    if (record != NULL)
    {
        fprintf(record, "level\t%s\ncandidate\t%s\nrunner\t%s\ncpu\t%s\ncpus\t%s\nprobe\t%s\nmissing\t%s\nspeed\t%s\nspeed_status\t%s\n",
            level_text, candidate_text, runner_name, cpu, nproc_text, verdict, missing[0] != 0 ? missing : "none", speed, speed_status);
        size_t speed_length = 0;
        char* speed_data = read_file_data(speed_path, &speed_length);
        if (speed_data != NULL)
        {
            StringVec lines = split_lines_all(speed_data);
            for (size_t i = 0; i < lines.count; i += 1)
            {
                const char* line = lines.items[i];
                const char* tab = strchr(line, '\t');
                if (tab != NULL)
                {
                    size_t key_length = (size_t)(tab - line);
                    char* key = format_alloc("%.*s", (int)key_length, line);
                    bool match = strcmp(key, "speed_sample_1_ns") == 0 || strcmp(key, "speed_sample_2_ns") == 0 ||
                        strcmp(key, "speed_sample_3_ns") == 0 || strcmp(key, "speed_rounds") == 0 || strcmp(key, "speed_checksum") == 0;
                    if (match)
                    {
                        size_t line_length = strlen(line);
                        while (line_length > 0 && line[line_length - 1] == '\r')
                        {
                            line_length -= 1;
                        }
                        fprintf(record, "%.*s\n", (int)line_length, line);
                    }
                    free(key);
                }
            }
            string_vec_free(&lines);
            free(speed_data);
        }
        fprintf(record, "speed_ns\t%s\n", speed_ns[0] != 0 ? speed_ns : "unknown");
        fclose(record);
    }
    summary("draw %s, candidate %s: %s, %s, speed %s (measurement status %s)", level_text, candidate_text, cpu, verdict, speed, speed_status);
    char* verdict_word = format_alloc("%s", verdict);
    char* space = strchr(verdict_word, ' ');
    if (space != NULL)
    {
        *space = 0;
    }
    char* output_text = format_alloc("verdict=%s\nspeed=%s\nprefix=%s-%s\nproduct=%s-%s\n",
        verdict_word, speed, prefix_text, attempt_text, product_prefix, attempt_text);
    (void)write_text(output_path, output_text, true);
    char* environment_text = format_alloc("BUSTER_VECTOR_PROBE=%s\n", probe_path);
    (void)write_text(environment_path, environment_text, true);
    free(environment_text);
    free(output_text);
    free(verdict_word);
    free(nproc_text);
    free(speed_status);
    free(speed_ns);
    free(speed);
    free(cpu);
    free(missing);
    free(verdict);
    free(record_path);
    free(speed_path);
    free(features_path);
    free(probe_path);
    free(source);
    free(draw);
}

static int compare_strings_ascending(const void* left, const void* right)
{
    const char* const* first = left;
    const char* const* second = right;
    int result = strcmp(*first, *second);
    return result;
}

static StringVec directory_entries_sorted(const char* path)
{
    StringVec names = { 0 };
    DIR* directory = opendir(path);
    if (directory != NULL)
    {
        struct dirent* entry = readdir(directory);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                string_vec_append(&names, entry->d_name);
            }
            entry = readdir(directory);
        }
        closedir(directory);
        qsort(names.items, names.count, sizeof(char*), compare_strings_ascending);
    }
    return names;
}

static bool is_job_name(const char* name, const char* job)
{
    size_t name_length = strlen(name);
    size_t job_length = strlen(job);
    bool result = strcmp(name, job) == 0;
    if (!result && name_length >= job_length + 3 && strcmp(name + name_length - job_length, job) == 0 &&
        strncmp(name + name_length - job_length - 3, " / ", 3) == 0)
    {
        result = true;
    }
    return result;
}

static void collect_job_matches(const char* jobs_text, const char* job, bool with_attempt, StringVec* out)
{
    StringVec lines = split_lines_copy(jobs_text);
    for (size_t i = 0; i < lines.count; i += 1)
    {
        char* line = lines.items[i];
        char* first_tab = strchr(line, '\t');
        if (first_tab != NULL)
        {
            char* second_tab = strchr(first_tab + 1, '\t');
            char* third_tab = second_tab != NULL ? strchr(second_tab + 1, '\t') : NULL;
            if (third_tab != NULL)
            {
                const char* name = third_tab + 1;
                if (is_job_name(name, job))
                {
                    if (with_attempt)
                    {
                        *first_tab = 0;
                        *second_tab = 0;
                        *third_tab = 0;
                        char* text = format_alloc("%s %s %s", line, first_tab + 1, second_tab + 1);
                        string_vec_append(out, text);
                        free(text);
                    }
                    else
                    {
                        *second_tab = 0;
                        *third_tab = 0;
                        char* text = format_alloc("%s %s", first_tab + 1, second_tab + 1);
                        string_vec_append(out, text);
                        free(text);
                    }
                }
            }
        }
    }
    string_vec_free(&lines);
}

static bool product_name_matches(const char* line, const char* configuration, long long attempt_number)
{
    char* head = format_alloc("%s-%lld-%s-", product_prefix, attempt_number, configuration);
    size_t head_length = strlen(head);
    bool result = strncmp(line, head, head_length) == 0 && strlen(line) == head_length + 64;
    for (size_t i = 0; result && i < 64; i += 1)
    {
        char c = line[head_length + i];
        result = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    free(head);
    return result;
}

static bool product_any_name_matches(const char* line, const char* configuration, long long* attempt_out)
{
    char* head = format_alloc("%s-", product_prefix);
    size_t head_length = strlen(head);
    bool result = false;
    if (strncmp(line, head, head_length) == 0)
    {
        const char* at = line + head_length;
        const char* digits = at;
        while (isdigit((unsigned char)*at))
        {
            at += 1;
        }
        if (at > digits && *at == '-')
        {
            at += 1;
            size_t config_length = strlen(configuration);
            if (strncmp(at, configuration, config_length) == 0 && at[config_length] == '-')
            {
                long long value = strtoll(digits, NULL, 10);
                result = product_name_matches(line, configuration, value);
                if (result && attempt_out != NULL)
                {
                    *attempt_out = value;
                }
            }
        }
    }
    free(head);
    return result;
}

static void served(const char* name, const char* configuration)
{
    long long start = monotonic_seconds();
    long long lookups = 0;
    bool done = false;
    while (!done)
    {
        lookups += 1;
        char* found = NULL;
        bool got = artifact_find(name, &found);
        bool found_nonempty = got && found != NULL && found[0] != 0;
        free(found);
        if (found_nonempty)
        {
            if (lookups != 1)
            {
                summary("the download's lookup served %s's product after %lld s (%lld lookups)", configuration, monotonic_seconds() - start, lookups);
            }
            done = true;
        }
        else
        {
            long long elapsed = monotonic_seconds() - start;
            if (elapsed >= served_limit_value)
            {
                die("the run's artifacts list %s, but the download's lookup of it found none in %lld s (%lld lookups)", name, served_limit_value, lookups);
            }
            sleep_seconds(served_poll_value);
        }
    }
}

static bool names_contains_exact(const StringVec* lines, const char* text)
{
    bool found = false;
    for (size_t i = 0; i < lines->count && !found; i += 1)
    {
        found = strcmp(lines->items[i], text) == 0;
    }
    return found;
}

static void parse_space_fields(const char* line, char** fields, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        fields[i] = format_alloc("%s", "");
    }
    const char* at = line;
    for (size_t i = 0; i < count; i += 1)
    {
        while (*at == ' ' || *at == '\t')
        {
            at += 1;
        }
        const char* start = at;
        while (*at != 0 && *at != ' ' && *at != '\t')
        {
            at += 1;
        }
        free(fields[i]);
        fields[i] = format_alloc("%.*s", (int)(at - start), start);
    }
}

static void product_command(const char* configuration)
{
    bool valid_config = false;
    if (configuration != NULL && configuration[0] != 0)
    {
        char* first_item = format_alloc("%c1", configuration[0]);
        char* matched = item_configuration(first_item);
        valid_config = strcmp(matched, configuration) == 0;
        free(matched);
        free(first_item);
    }
    if (!valid_config)
    {
        char* config_list = join_strings(configurations, configuration_count, " ");
        die("product: no configuration %s in %s", configuration == NULL ? "" : configuration, config_list);
    }
    char* builder = format_alloc("%c1", configuration[0]);
    const char* output_path = require_env("GITHUB_OUTPUT");
    long long start = monotonic_seconds();
    long long polls = 0;
    bool jobs_read = false;
    bool identity_set = false;
    char* identity_holder = format_alloc("%s", "");
    char* run_attempt = format_alloc("%s", "1");
    char* status = format_alloc("%s", "unknown");
    char* conclusion = format_alloc("%s", "unknown");
    bool finished = false;
    while (!finished)
    {
        polls += 1;
        char* names = NULL;
        if (artifact_names(&names))
        {
            next_pause(false);
        }
        else
        {
            next_pause(true);
            long long elapsed = monotonic_seconds() - start;
            if (elapsed >= product_limit_value)
            {
                die("no complete artifact listing for %s's product before the deadline", configuration);
            }
            sleep_seconds(pause_value > product_poll_value ? pause_value : product_poll_value);
            free(names);
            continue;
        }
        long long latest = assigning_attempt(names);
        char latest_text[32];
        format_text(latest_text, sizeof(latest_text), "%lld", latest);
        char* holder_level = format_alloc("%s", "");
        char* holder_candidate = format_alloc("%s", "");
        for (long long level = 1; level <= levels_value && holder_level[0] == 0; level += 1)
        {
            char level_text[32];
            format_text(level_text, sizeof(level_text), "%lld", level);
            PairVec pairs = { 0 };
            if (assignment(names, latest_text, level_text, &pairs))
            {
                for (size_t i = 0; i < pairs.count && holder_level[0] == 0; i += 1)
                {
                    if (strcmp(pairs.entries[i].item, builder) == 0)
                    {
                        free(holder_level);
                        holder_level = format_alloc("%s", level_text);
                        free(holder_candidate);
                        holder_candidate = format_alloc("%s", pairs.entries[i].candidate);
                    }
                }
            }
            pair_vec_free(&pairs);
        }
        if (holder_level[0] != 0)
        {
            char* job = format_alloc("Vector draw %s, candidate %s %s", holder_level, holder_candidate, row_text);
            bool handled = false;
            if (attempt_number > 1)
            {
                char* identity_key = format_alloc("%s %s %s", latest_text, holder_level, holder_candidate);
                if (!identity_set || strcmp(identity_holder, identity_key) != 0)
                {
                    char* jobs = NULL;
                    if (!attempt_jobs(&jobs))
                    {
                        die("cannot establish %s's builder attempt within the REST allowance/reserve; refusing an earlier product", configuration);
                    }
                    StringVec matches = { 0 };
                    collect_job_matches(jobs, job, true, &matches);
                    if (matches.count != 1)
                    {
                        die("cannot identify exactly one builder of %s in this attempt's jobs", configuration);
                    }
                    char* fields[3];
                    parse_space_fields(matches.items[0], fields, 3);
                    char* listed_attempt = fields[0];
                    if (strcmp(listed_attempt, attempt_text) != 0 && strcmp(listed_attempt, "earlier") != 0)
                    {
                        die("invalid builder attempt %s", listed_attempt);
                    }
                    free(run_attempt);
                    run_attempt = listed_attempt;
                    free(status);
                    status = fields[1];
                    free(conclusion);
                    conclusion = fields[2];
                    free(identity_holder);
                    identity_holder = identity_key;
                    identity_key = NULL;
                    identity_set = true;
                    string_vec_free(&matches);
                    free(jobs);
                    free(job);
                    free(names);
                    free(holder_level);
                    free(holder_candidate);
                    free(identity_key);
                    continue;
                }
                free(identity_key);
            }
            long long selected_attempt = 0;
            if (strcmp(run_attempt, "earlier") == 0)
            {
                StringVec lines = split_lines_copy(names);
                for (size_t i = 0; i < lines.count; i += 1)
                {
                    long long found_attempt = 0;
                    if (product_any_name_matches(lines.items[i], configuration, &found_attempt))
                    {
                        if (found_attempt < attempt_number && found_attempt > selected_attempt)
                        {
                            selected_attempt = found_attempt;
                        }
                    }
                }
                string_vec_free(&lines);
            }
            else
            {
                selected_attempt = strtoll(run_attempt, NULL, 10);
            }
            StringVec product_names = { 0 };
            StringVec name_lines = split_lines_copy(names);
            for (size_t i = 0; i < name_lines.count; i += 1)
            {
                if (product_name_matches(name_lines.items[i], configuration, selected_attempt))
                {
                    string_vec_append(&product_names, name_lines.items[i]);
                }
            }
            string_vec_free(&name_lines);
            if (product_names.count > 1)
            {
                char* product_list = join_string_vec(&product_names, " ");
                die("attempt %lld has %zu products of %s: %s ", selected_attempt, product_names.count, configuration, product_list);
            }
            if (selected_attempt > 0 && product_names.count == 1)
            {
                const char* product_name = product_names.items[0];
                served(product_name, configuration);
                const char* digest = strrchr(product_name, '-');
                digest = digest != NULL ? digest + 1 : product_name;
                char* output_text = format_alloc("name=%s\ndigest=%s\n", product_name, digest);
                (void)write_text(output_path, output_text, true);
                free(output_text);
                summary("the product of %s: %s, built by draw %s's candidate %s in attempt %lld, after %lld s (%lld polls)",
                    configuration, product_name, holder_level, holder_candidate, selected_attempt,
                    monotonic_seconds() - start, polls);
                finished = true;
                handled = true;
            }
            if (!finished)
            {
                char* ended_name = format_alloc("%s-%lld-builder-%s-ended", prefix_text, selected_attempt, configuration);
                bool ended = false;
                StringVec all_names = split_lines_copy(names);
                ended = names_contains_exact(&all_names, ended_name);
                string_vec_free(&all_names);
                free(ended_name);
                if (ended)
                {
                    free(status);
                    status = format_alloc("%s", "completed");
                    free(conclusion);
                    conclusion = format_alloc("%s", "publication finished");
                }
                if (strcmp(status, "completed") == 0)
                {
                    die("The holder of item %s (draw %s, candidate %s) ended (%s) in attempt %lld without publishing %s's product, which this item installs: see its job. Rerun the failed jobs: it reruns first.",
                        builder, holder_level, holder_candidate, conclusion, selected_attempt, configuration);
                }
                if (attempt_number == 1 && !jobs_read)
                {
                    jobs_read = true;
                    char* jobs = NULL;
                    if (attempt_jobs(&jobs))
                    {
                        StringVec matches = { 0 };
                        collect_job_matches(jobs, job, false, &matches);
                        if (matches.count == 1)
                        {
                            char* fields[2];
                            parse_space_fields(matches.items[0], fields, 2);
                            free(status);
                            status = fields[0];
                            free(conclusion);
                            conclusion = fields[1];
                        }
                        string_vec_free(&matches);
                    }
                    free(jobs);
                    handled = true;
                }
            }
            string_vec_free(&product_names);
            free(job);
            if (handled && !finished)
            {
                free(names);
                free(holder_level);
                free(holder_candidate);
                continue;
            }
        }
        else if (latest > 0)
        {
            PairVec last_pairs = { 0 };
            char levels_text[32];
            format_text(levels_text, sizeof(levels_text), "%lld", levels_value);
            if (assignment(names, latest_text, levels_text, &last_pairs))
            {
                die("No candidate holds item %s, which builds %s's product: its last draw assigned it to none. No test failed: re-run all jobs to draw again.",
                    builder, configuration);
            }
            pair_vec_free(&last_pairs);
        }
        if (!finished)
        {
            long long elapsed = monotonic_seconds() - start;
            if (elapsed >= product_limit_value)
            {
                char* holder_text = holder_level[0] != 0 ? format_alloc("%s %s", holder_level, holder_candidate) : format_alloc("%s", "not yet assigned");
                die("no product of %s in %lld s (its builder: item %s, %s)", configuration, product_limit_value, builder, holder_text);
            }
            sleep_seconds(product_poll_value);
        }
        free(names);
        free(holder_level);
        free(holder_candidate);
    }
    free(identity_holder);
    free(run_attempt);
    free(status);
    free(conclusion);
    free(builder);
}

static bool path_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static bool validate_ledger(const char* path, long long* requests_out)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    bool valid = data != NULL && length > 0;
    StringVec lines = { 0 };
    if (valid)
    {
        lines = split_lines_all(data);
        valid = lines.count >= 1 && strcmp(lines.items[0], "request\tstatus\tremaining\treset\tendpoint") == 0;
        for (size_t i = 1; valid && i < lines.count; i += 1)
        {
            char* line = lines.items[i];
            int tabs = 0;
            for (const char* at = line; *at != 0; at += 1)
            {
                if (*at == '\t')
                {
                    tabs += 1;
                }
            }
            if (tabs != 4)
            {
                valid = false;
            }
            else
            {
                char* first_tab = strchr(line, '\t');
                char* first_field = format_alloc("%.*s", (int)(first_tab - line), line);
                bool field_ok = all_digits(first_field) && strtoll(first_field, NULL, 10) == (long long)i;
                free(first_field);
                if (!field_ok)
                {
                    valid = false;
                }
            }
        }
        if (valid && requests_out != NULL)
        {
            *requests_out = (long long)lines.count - 1;
        }
    }
    string_vec_free(&lines);
    free(data);
    return valid;
}

static char* ledger_field_at(const char* path, size_t line_number, size_t column)
{
    char* result = format_alloc("%s", "");
    size_t length = 0;
    char* data = read_file_data(path, &length);
    if (data != NULL)
    {
        StringVec lines = split_lines_all(data);
        if (line_number >= 1 && line_number <= lines.count)
        {
            char* line = lines.items[line_number - 1];
            size_t line_length = strlen(line);
            if (line_length > 0 && line[line_length - 1] == '\r')
            {
                line[line_length - 1] = 0;
            }
            char* at = line;
            size_t current = 1;
            while (current < column)
            {
                char* tab = strchr(at, '\t');
                if (tab == NULL)
                {
                    at = NULL;
                    current = column;
                }
                else
                {
                    at = tab + 1;
                    current += 1;
                }
            }
            if (at != NULL)
            {
                char* end = strchr(at, '\t');
                free(result);
                int field_length = end != NULL ? (int)(end - at) : (int)strlen(at);
                result = format_alloc("%.*s", field_length, at);
            }
        }
        string_vec_free(&lines);
        free(data);
    }
    return result;
}

static void write_ledger_row(const char* path, FILE* stream, long long* total)
{
    long long requests = 0;
    if (!validate_ledger(path, &requests))
    {
        die("invalid REST ledger: %s", path);
    }
    *total += requests;
    const char* slash = strrchr(path, '/');
    const char* file = slash != NULL ? slash + 1 : path;
    const char* directory_start = NULL;
    if (slash != NULL)
    {
        directory_start = slash;
        while (directory_start > path && directory_start[-1] != '/')
        {
            directory_start -= 1;
        }
    }
    int directory_length = slash != NULL && directory_start != NULL ? (int)(slash - directory_start) : 0;
    fprintf(stream, "| %.*s/%s | %lld |\n", directory_length, directory_start != NULL ? directory_start : "", file, requests);
}

static void recover_rest_report(const char* records, FILE* stream)
{
    long long bound = 10 + 2 * ((long long)item_count - (long long)configuration_count);
    long long total = 0;
    long long missing = 0;
    fprintf(stream, "\n### Repository REST requests (attempt %s)\n\n", attempt_text);
    fprintf(stream, "| Caller | Requests |\n| --- | ---: |\n");
    char* rest_prefix = format_alloc("%s-%s-rest-", prefix_text, attempt_text);
    StringVec entries = directory_entries_sorted(records);
    for (size_t i = 0; i < entries.count; i += 1)
    {
        if (line_starts_with(entries.items[i], rest_prefix))
        {
            char* directory = format_alloc("%s/%s", records, entries.items[i]);
            if (directory_exists(directory))
            {
                StringVec files = directory_entries_sorted(directory);
                for (size_t j = 0; j < files.count; j += 1)
                {
                    size_t file_length = strlen(files.items[j]);
                    if (file_length > 4 && strcmp(files.items[j] + file_length - 4, ".tsv") == 0)
                    {
                        char* ledger = format_alloc("%s/%s", directory, files.items[j]);
                        if (regular_file(ledger))
                        {
                            write_ledger_row(ledger, stream, &total);
                        }
                        free(ledger);
                    }
                }
                string_vec_free(&files);
            }
            free(directory);
        }
    }
    if (regular_file(rest_ledger_path))
    {
        write_ledger_row(rest_ledger_path, stream, &total);
    }
    string_vec_free(&entries);
    char* draw_prefix = format_alloc("%s-%s-draw-", prefix_text, attempt_text);
    char* assign_prefix = format_alloc("%s-%s-assign-", prefix_text, attempt_text);
    char* rest_draw_prefix = format_alloc("%s-%s-rest-draw-", prefix_text, attempt_text);
    char* rest_collect_prefix = format_alloc("%s-%s-rest-collect-", prefix_text, attempt_text);
    for (int pass = 0; pass < 2; pass += 1)
    {
        const char* source_prefix = pass == 0 ? draw_prefix : assign_prefix;
        StringVec names = directory_entries_sorted(records);
        for (size_t i = 0; i < names.count; i += 1)
        {
            if (line_starts_with(names.items[i], source_prefix))
            {
                char* directory = format_alloc("%s/%s", records, names.items[i]);
                if (directory_exists(directory))
                {
                    const char* suffix = names.items[i] + strlen(source_prefix);
                    char* relative = NULL;
                    if (pass == 0)
                    {
                        relative = format_alloc("%s%s/take.tsv", rest_draw_prefix, suffix);
                    }
                    else
                    {
                        char* level = format_alloc("%s", suffix);
                        char* dash = strchr(level, '-');
                        if (dash != NULL)
                        {
                            *dash = 0;
                        }
                        relative = format_alloc("%s%s/assign.tsv", rest_collect_prefix, level);
                        free(level);
                    }
                    char* expected = format_alloc("%s/%s", records, relative);
                    if (!regular_file(expected))
                    {
                        fprintf(stream, "\nMissing request ledger: `%s`.\n", relative);
                        missing += 1;
                    }
                    free(expected);
                    free(relative);
                }
                free(directory);
            }
        }
        string_vec_free(&names);
    }
    char* evidence_prefix = format_alloc("%s-%s-evidence-", prefix_text, attempt_text);
    entries = directory_entries_sorted(records);
    for (size_t i = 0; i < entries.count; i += 1)
    {
        if (line_starts_with(entries.items[i], evidence_prefix))
        {
            char* directory = format_alloc("%s/%s", records, entries.items[i]);
            if (directory_exists(directory))
            {
                char* record_path = format_alloc("%s/record", directory);
                if (regular_file(record_path))
                {
                    char* product = field_value(record_path, "product");
                    if (strncmp(product, "installed ", 10) == 0)
                    {
                        char* level = field_value(record_path, "level");
                        char* candidate = field_value(record_path, "candidate");
                        char* relative = format_alloc("%s%s-%s/product.tsv", rest_draw_prefix, level, candidate);
                        char* expected = format_alloc("%s/%s", records, relative);
                        if (!regular_file(expected))
                        {
                            fprintf(stream, "\nMissing product request ledger: `%s`.\n", relative);
                            missing += 1;
                        }
                        free(expected);
                        free(relative);
                        free(level);
                        free(candidate);
                    }
                    free(product);
                }
                free(record_path);
            }
            free(directory);
        }
    }
    string_vec_free(&entries);
    char* collect_one = format_alloc("%s1/assign.tsv", rest_collect_prefix);
    char* first_ledger = format_alloc("%s/%s", records, collect_one);
    char* before = format_alloc("%s", "");
    char* first_reset = format_alloc("%s", "");
    if (regular_file(first_ledger))
    {
        free(before);
        before = ledger_field_at(first_ledger, 2, 3);
        free(first_reset);
        first_reset = ledger_field_at(first_ledger, 2, 4);
    }
    free(first_ledger);
    free(collect_one);
    char* after = ledger_field_at(rest_ledger_path, 2, 3);
    char* last_reset = ledger_field_at(rest_ledger_path, 2, 4);
    fprintf(stream, "\nCounted **%lld REST requests** from this attempt. ", total);
    if (attempt_number == 1)
    {
        fprintf(stream, "Hard first-attempt ceiling: **%lld** (%lld at 30 runs/hour).\n", bound, 30 * bound);
    }
    else
    {
        fprintf(stream, "Rerun identity reads have a separate limit of six per command (seven for collector 1 including its sample).\n");
    }
    fprintf(stream, "\nShared quota remaining: %s before / %s after; reset epochs: %s / %s.\n",
        before[0] != 0 ? before : "unavailable", after[0] != 0 ? after : "unavailable",
        first_reset[0] != 0 ? first_reset : "unavailable", last_reset[0] != 0 ? last_reset : "unavailable");
    if (all_digits(before) && all_digits(after) && strcmp(first_reset, last_reset) == 0)
    {
        long long delta = strtoll(before, NULL, 10) - strtoll(after, NULL, 10);
        fprintf(stream, "Observed shared-quota delta: %lld. This includes concurrent workflows and excludes the first sample itself.\n", delta);
    }
    else
    {
        fprintf(stream, "No comparable header delta: a sample is unavailable or the quota window changed.\n");
    }
    fflush(stream);
    if (missing != 0)
    {
        die("REST accounting is incomplete: %lld request ledgers are missing", missing);
    }
    if (attempt_number == 1 && total > bound)
    {
        die("REST request ceiling exceeded: %lld > %lld", total, bound);
    }
    free(rest_prefix);
    free(draw_prefix);
    free(assign_prefix);
    free(rest_draw_prefix);
    free(rest_collect_prefix);
    free(evidence_prefix);
    free(before);
    free(after);
    free(first_reset);
    free(last_reset);
}

static void unlisted_ledgers(const char* names_text, StringVec* out)
{
    StringVec names = split_lines_copy(names_text);
    char* draw_prefix = format_alloc("%s-%s-draw-", prefix_text, attempt_text);
    char* assign_prefix = format_alloc("%s-%s-assign-", prefix_text, attempt_text);
    char* rest_draw_prefix = format_alloc("%s-%s-rest-draw-", prefix_text, attempt_text);
    char* rest_collect_prefix = format_alloc("%s-%s-rest-collect-", prefix_text, attempt_text);
    for (size_t i = 0; i < names.count; i += 1)
    {
        const char* name = names.items[i];
        char* ledger = NULL;
        if (line_starts_with(name, draw_prefix))
        {
            ledger = format_alloc("%s%s", rest_draw_prefix, name + strlen(draw_prefix));
        }
        else if (line_starts_with(name, assign_prefix))
        {
            char* level = format_alloc("%s", name + strlen(assign_prefix));
            char* dash = strchr(level, '-');
            if (dash != NULL)
            {
                *dash = 0;
            }
            ledger = format_alloc("%s%s", rest_collect_prefix, level);
            free(level);
        }
        if (ledger != NULL)
        {
            if (!line_in_list(&names, ledger))
            {
                string_vec_append(out, ledger);
            }
            free(ledger);
        }
    }
    free(draw_prefix);
    free(assign_prefix);
    free(rest_draw_prefix);
    free(rest_collect_prefix);
    string_vec_free(&names);
}

static void settle_command(void)
{
    long long start = monotonic_seconds();
    long long listings = 0;
    bool done = false;
    while (!done)
    {
        listings += 1;
        char* names = NULL;
        bool listed = artifact_names(&names);
        next_pause(!listed);
        StringVec missing = { 0 };
        if (listed)
        {
            unlisted_ledgers(names, &missing);
            if (missing.count == 0)
            {
                if (listings != 1)
                {
                    summary("the run's listing named every request ledger the verdict requires after %lld s (%lld listings)", monotonic_seconds() - start, listings);
                }
                done = true;
            }
        }
        long long elapsed = monotonic_seconds() - start;
        if (!done && elapsed >= served_limit_value)
        {
            if (!listed)
            {
                printf("::warning title=Vector draw::no listing of the run's artifacts succeeded at the end of %lld s (%lld listings); the verdict reads what its download finds\n",
                    served_limit_value, listings);
            }
            else
            {
                char* missing_text = join_string_vec(&missing, " ");
                printf("::warning title=Vector draw::after %lld s (%lld listings), the run's listing still lacks %s; the verdict reads what its download finds\n",
                    served_limit_value, listings, missing_text);
                free(missing_text);
            }
            done = true;
        }
        string_vec_free(&missing);
        free(names);
        if (!done)
        {
            sleep_seconds(listed ? served_poll_value : pause_value);
        }
    }
}

typedef struct VerdictRow VerdictRow;
struct VerdictRow
{
    long long attempt_number;
    long long level_number;
    long long candidate_number;
    char* attempt_text;
    char* level_text;
    char* candidate_text;
    char* cpu;
    char* probe;
    char* decision;
};

typedef struct VerdictRowVec VerdictRowVec;
struct VerdictRowVec
{
    VerdictRow* entries;
    size_t count;
    size_t capacity;
};

static int compare_verdict_rows(const void* left, const void* right)
{
    const VerdictRow* first = left;
    const VerdictRow* second = right;
    int result = 0;
    if (first->attempt_number != second->attempt_number)
    {
        result = first->attempt_number < second->attempt_number ? -1 : 1;
    }
    else if (first->level_number != second->level_number)
    {
        result = first->level_number < second->level_number ? -1 : 1;
    }
    else if (first->candidate_number != second->candidate_number)
    {
        result = first->candidate_number < second->candidate_number ? -1 : 1;
    }
    return result;
}

static void verdict_row_vec_free(VerdictRowVec* vec)
{
    for (size_t i = 0; i < vec->count; i += 1)
    {
        free(vec->entries[i].attempt_text);
        free(vec->entries[i].level_text);
        free(vec->entries[i].candidate_text);
        free(vec->entries[i].cpu);
        free(vec->entries[i].probe);
        free(vec->entries[i].decision);
    }
    free(vec->entries);
    vec->entries = NULL;
    vec->count = 0;
    vec->capacity = 0;
}

static void verdict_row_append(VerdictRowVec* vec, const VerdictRow* row)
{
    if (vec->count == vec->capacity)
    {
        size_t next = vec->capacity == 0 ? 8 : vec->capacity * 2;
        VerdictRow* grown = realloc(vec->entries, next * sizeof(VerdictRow));
        if (grown == NULL)
        {
            die("out of memory");
        }
        vec->entries = grown;
        vec->capacity = next;
    }
    vec->entries[vec->count] = *row;
    vec->entries[vec->count].attempt_text = strdup(row->attempt_text);
    vec->entries[vec->count].level_text = strdup(row->level_text);
    vec->entries[vec->count].candidate_text = strdup(row->candidate_text);
    vec->entries[vec->count].cpu = strdup(row->cpu);
    vec->entries[vec->count].probe = strdup(row->probe);
    vec->entries[vec->count].decision = strdup(row->decision);
    vec->count += 1;
}

static bool product_prefix_matches(const char* product, const char* prefix)
{
    size_t prefix_length = strlen(prefix);
    bool ok = strncmp(product, prefix, prefix_length) == 0 && product[prefix_length] == ' ' && strlen(product) == prefix_length + 1 + 64;
    for (size_t i = 0; ok && i < 64; i += 1)
    {
        char c = product[prefix_length + 1 + i];
        ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return ok;
}

static bool verdict_command(const char* records)
{
    if (!directory_exists(records))
    {
        die("verdict: no directory %s", records);
    }
    const char* repository = getenv("GITHUB_REPOSITORY");
    const char* run_id = getenv("GITHUB_RUN_ID");
    if (repository != NULL && repository[0] != 0 && run_id != NULL && run_id[0] != 0)
    {
        char endpoint[PATH_MAX];
        format_text(endpoint, sizeof(endpoint), "repos/%s/actions/runs/%s/attempts/%s", repository, run_id, attempt_text);
        char* ignored = NULL;
        (void)rest_get(endpoint, &ignored);
        free(ignored);
    }
    StringVec entries = directory_entries_sorted(records);
    char* names_text = join_string_vec(&entries, "\n");
    long long latest = assigning_attempt(names_text);
    char* latest_text = format_alloc("%lld", latest);
    StringVec holder_lines = { 0 };
    if (latest > 0)
    {
        for (long long level = 1; level <= 9; level += 1)
        {
            char level_text[32];
            format_text(level_text, sizeof(level_text), "%lld", level);
            PairVec pairs = { 0 };
            if (assignment(names_text, latest_text, level_text, &pairs))
            {
                for (size_t i = 0; i < pairs.count; i += 1)
                {
                    char* line = format_alloc("%s %s %s", pairs.entries[i].item, pairs.entries[i].candidate, level_text);
                    string_vec_append(&holder_lines, line);
                    free(line);
                }
            }
            pair_vec_free(&pairs);
        }
    }
    const char* temp_directory = getenv("RUNNER_TEMP");
    if (temp_directory == NULL || temp_directory[0] == 0)
    {
        temp_directory = "/tmp";
    }
    char* report_path = format_alloc("%s/vector-verdict.md", temp_directory);
    FILE* report = fopen(report_path, "w");
    if (report == NULL)
    {
        die("verdict: cannot write %s", report_path);
    }
    fprintf(report, "## Vector row %s, attempt %s\n\n", row_text, attempt_text);
    fprintf(report, "Assignments from attempt %s.\n\n", latest_text);
    fprintf(report, "| Attempt | Draw | Candidate | CPU | Probe | Decision |\n| ---: | ---: | ---: | --- | --- | --- |\n");
    VerdictRowVec rows = { 0 };
    char* draw_pattern = format_alloc("%s-", prefix_text);
    for (size_t i = 0; i < entries.count; i += 1)
    {
        const char* dirname = entries.items[i];
        if (line_starts_with(dirname, draw_pattern) && strstr(dirname + strlen(draw_pattern), "-draw-") != NULL)
        {
            char* record_path = format_alloc("%s/%s/record", records, dirname);
            if (path_exists(record_path))
            {
                const char* at_start = dirname + strlen(draw_pattern);
                const char* dash = strchr(at_start, '-');
                char* at_text_candidate = dash != NULL ? format_alloc("%.*s", (int)(dash - at_start), at_start) : format_alloc("%s", at_start);
                if (all_digits(at_text_candidate))
                {
                    long long at_value = strtoll(at_text_candidate, NULL, 10);
                    if (at_value >= latest)
                    {
                        VerdictRow row = { 0 };
                        row.attempt_number = at_value;
                        row.attempt_text = at_text_candidate;
                        row.level_text = field_value(record_path, "level");
                        row.candidate_text = field_value(record_path, "candidate");
                        row.cpu = field_value(record_path, "cpu");
                        row.probe = field_value(record_path, "probe");
                        row.decision = field_value(record_path, "decision");
                        row.level_number = strtoll(row.level_text, NULL, 10);
                        row.candidate_number = strtoll(row.candidate_text, NULL, 10);
                        verdict_row_append(&rows, &row);
                        free(row.attempt_text);
                        free(row.level_text);
                        free(row.candidate_text);
                        free(row.cpu);
                        free(row.probe);
                        free(row.decision);
                    }
                    else
                    {
                        free(at_text_candidate);
                    }
                }
                else
                {
                    free(at_text_candidate);
                }
            }
            free(record_path);
        }
    }
    qsort(rows.entries, rows.count, sizeof(VerdictRow), compare_verdict_rows);
    for (size_t i = 0; i < rows.count; i += 1)
    {
        fprintf(report, "| %s | %s | %s | %s | %s | %s |\n",
            rows.entries[i].attempt_text, rows.entries[i].level_text, rows.entries[i].candidate_text,
            rows.entries[i].cpu, rows.entries[i].probe, rows.entries[i].decision);
    }
    verdict_row_vec_free(&rows);
    recover_rest_report(records, report);
    fflush(report);
    fprintf(report, "\n### Item results\n\n");
    fprintf(report, "| Item | Configuration | Shard | Draw | Candidate | Attempt | CPU | Product | Result |\n");
    fprintf(report, "| --- | --- | ---: | ---: | ---: | ---: | --- | --- | --- |\n");
    StringVec failed = { 0 };
    StringVec incomplete = { 0 };
    for (size_t i = 0; i < item_count; i += 1)
    {
        const char* item = items[i];
        char* configuration = item_configuration(item);
        const char* shard_text = item_shard_text(item);
        long long match_count = 0;
        char* holder_level = format_alloc("%s", "");
        char* holder_candidate = format_alloc("%s", "");
        for (size_t h = 0; h < holder_lines.count; h += 1)
        {
            char* holder_copy = format_alloc("%s", holder_lines.items[h]);
            char* first_space = strchr(holder_copy, ' ');
            char* second_space = first_space != NULL ? strchr(first_space + 1, ' ') : NULL;
            if (second_space != NULL)
            {
                *first_space = 0;
                *second_space = 0;
                if (strcmp(holder_copy, item) == 0)
                {
                    match_count += 1;
                    if (match_count == 1)
                    {
                        free(holder_candidate);
                        holder_candidate = format_alloc("%s", first_space + 1);
                        free(holder_level);
                        holder_level = format_alloc("%s", second_space + 1);
                    }
                }
            }
            free(holder_copy);
        }
        if (match_count == 0)
        {
            string_vec_append(&incomplete, item);
            fprintf(report, "| %s | %s | %s | | | | | | no qualifying CPU drawn |\n", item, configuration, shard_text);
        }
        else if (match_count != 1)
        {
            string_vec_append(&failed, item);
            fprintf(report, "| %s | %s | %s | | | | | | assigned %lld times |\n", item, configuration, shard_text, match_count);
        }
        else
        {
            const char* built = (strcmp(shard_text, "1") != 0 && strcmp(row_arch, "vector") == 0) ? "installed" : "built";
            long long passing = 0;
            long long evidence_at = 0;
            char* evidence_cpu = format_alloc("%s", "");
            char* evidence_product = format_alloc("%s", "");
            char* decision_prefix = format_alloc("took %s", item);
            for (long long at = latest; at <= attempt_number; at += 1)
            {
                char* record_path = format_alloc("%s/%s-%lld-evidence-%s/record", records, prefix_text, at, item);
                if (path_exists(record_path))
                {
                    char* level_value = field_value(record_path, "level");
                    char* candidate_value = field_value(record_path, "candidate");
                    char* probe_value = field_value(record_path, "probe");
                    char* suite_value = field_value(record_path, "suite");
                    char* item_value = field_value(record_path, "item");
                    char* configuration_value = field_value(record_path, "configuration");
                    char* shard_value = field_value(record_path, "shard");
                    char* decision = field_value(record_path, "decision");
                    bool match = strcmp(level_value, holder_level) == 0 && strcmp(candidate_value, holder_candidate) == 0 &&
                        strcmp(probe_value, "qualified") == 0 && strcmp(suite_value, "passed") == 0 &&
                        strcmp(item_value, item) == 0 && strcmp(configuration_value, configuration) == 0 &&
                        strcmp(shard_value, shard_text) == 0 && line_starts_with(decision, decision_prefix);
                    if (match && strcmp(row_arch, "job") != 0)
                    {
                        char* host_vector = field_value(record_path, "host-vector");
                        char* target = field_value(record_path, "target");
                        char* cpu = field_value(record_path, "cpu");
                        char* kernels = field_value(record_path, "kernels");
                        char* product = field_value(record_path, "product");
                        match = strcmp(host_vector, "1") == 0 && target[0] != 0 && cpu[0] != 0 &&
                            strcmp(kernels, "test-link: passed") == 0 && product_prefix_matches(product, built);
                        free(host_vector);
                        free(target);
                        free(cpu);
                        free(kernels);
                        free(product);
                    }
                    if (match)
                    {
                        passing += 1;
                        evidence_at = at;
                        free(evidence_cpu);
                        evidence_cpu = field_value(record_path, "cpu");
                        free(evidence_product);
                        evidence_product = field_value(record_path, "product");
                    }
                    free(level_value);
                    free(candidate_value);
                    free(probe_value);
                    free(suite_value);
                    free(item_value);
                    free(configuration_value);
                    free(shard_value);
                    free(decision);
                }
                free(record_path);
            }
            if (passing == 1)
            {
                char* product_text = evidence_product[0] != 0 ? format_alloc("%s", evidence_product) : format_alloc("%s", "none -");
                char* space = strchr(product_text, ' ');
                const char* product_first = product_text;
                const char* product_rest = product_text;
                if (space != NULL)
                {
                    *space = 0;
                    product_rest = space + 1;
                }
                fprintf(report, "| %s | %s | %s | %s | %s | %lld | %s | %s %.12s | passed |\n",
                    item, configuration, shard_text, holder_level, holder_candidate, evidence_at,
                    evidence_cpu[0] != 0 ? evidence_cpu : "", product_first, product_rest);
                free(product_text);
            }
            else
            {
                string_vec_append(&failed, item);
                fprintf(report, "| %s | %s | %s | %s | %s | | | | %lld passing executions |\n",
                    item, configuration, shard_text, holder_level, holder_candidate, passing);
            }
            free(decision_prefix);
            free(evidence_cpu);
            free(evidence_product);
        }
        free(holder_level);
        free(holder_candidate);
        free(configuration);
    }
    fclose(report);
    copy_file_to_stream(report_path, stdout);
    const char* summary_path = getenv("GITHUB_STEP_SUMMARY");
    if (summary_path != NULL && summary_path[0] != 0)
    {
        FILE* summary_file = fopen(summary_path, "a");
        if (summary_file != NULL)
        {
            copy_file_to_stream(report_path, summary_file);
            fclose(summary_file);
        }
    }
    if (failed.count != 0)
    {
        char* failed_text = join_string_vec(&failed, " ");
        printf("::error title=Vector row::Item(s) %s have no single passing, complete execution by their holder: see its jobs.\n", failed_text);
        free(failed_text);
    }
    if (incomplete.count != 0)
    {
        char* incomplete_text = join_string_vec(&incomplete, " ");
        printf("::error title=Vector row incomplete::incomplete: no qualifying CPU drawn for item(s) %s. No test failed: re-run all jobs to draw again.\n", incomplete_text);
        free(incomplete_text);
    }
    bool success = failed.count == 0 && incomplete.count == 0;
    string_vec_free(&failed);
    string_vec_free(&incomplete);
    string_vec_free(&holder_lines);
    string_vec_free(&entries);
    free(draw_pattern);
    free(latest_text);
    free(names_text);
    free(report_path);
    return success;
}

static void init_configuration(void)
{
    const char* attempt = require_env("GITHUB_RUN_ATTEMPT");
    format_text(attempt_text, sizeof(attempt_text), "%s", attempt);
    attempt_number = strtoll(attempt_text, NULL, 10);
    const char* draw_row_value = getenv("BUSTER_DRAW_ROW");
    if (draw_row_value != NULL && draw_row_value[0] != 0)
    {
        format_text(draw_row, sizeof(draw_row), "%s", draw_row_value);
        if (strcmp(draw_row, "regressions") == 0)
        {
            configurations[0] = format_alloc("%s", "regressions");
            configuration_count = 1;
            every_items[0] = format_alloc("%s", "r1");
            every_items[1] = format_alloc("%s", "r2");
            every_items[2] = format_alloc("%s", "r3");
            every_count = 3;
        }
        else if (strcmp(draw_row, "fuzz") == 0)
        {
            configurations[0] = format_alloc("%s", "fuzz");
            configuration_count = 1;
            every_items[0] = format_alloc("%s", "fl1");
            every_items[1] = format_alloc("%s", "fw1");
            every_count = 2;
        }
        else if (strcmp(draw_row, "wavefront") == 0)
        {
            const char* draw_configurations = getenv("BUSTER_DRAW_CONFIGURATIONS");
            if (draw_configurations == NULL || draw_configurations[0] == 0 || strcmp(draw_configurations, "wavefront") == 0)
            {
                configurations[0] = format_alloc("%s", "wavefront");
                configuration_count = 1;
            }
            else if (strcmp(draw_configurations, "wavefront memory thread") == 0)
            {
                configurations[0] = format_alloc("%s", "wavefront");
                configurations[1] = format_alloc("%s", "memory");
                configurations[2] = format_alloc("%s", "thread");
                configuration_count = 3;
            }
            else
            {
                fprintf(stderr, "vector-draw: the wavefront row has no configurations %s\n", draw_configurations);
                exit(1);
            }
            // The first ones get the faster runners. On a merge-queue candidate w1 takes longest and then w3.
            every_items[0] = format_alloc("%s", "w1");
            every_items[1] = format_alloc("%s", "w3");
            every_items[2] = format_alloc("%s", "w2");
            every_items[3] = format_alloc("%s", "m1");
            every_items[4] = format_alloc("%s", "t1");
            every_count = 5;
        }
        else
        {
            fprintf(stderr, "vector-draw: BUSTER_DRAW_ROW=%s is no drawn job\n", draw_row);
            exit(1);
        }
        format_text(row_arch, sizeof(row_arch), "%s", "job");
        format_text(prefix_text, sizeof(prefix_text), "%s", draw_row);
        format_text(row_text, sizeof(row_text), "(%s)", draw_row);
        optimization_text[0] = 0;
    }
    else
    {
        const char* optimization = require_env("BUSTER_SANITIZER_OPTIMIZATION");
        format_text(optimization_text, sizeof(optimization_text), "%s", optimization);
        const char* host_arch = getenv("BUSTER_HOST_ARCH");
        if (host_arch == NULL || host_arch[0] == 0)
        {
            host_arch = "vector";
        }
        if (strcmp(host_arch, "vector") != 0 && strcmp(host_arch, "native") != 0)
        {
            fprintf(stderr, "vector-draw: BUSTER_HOST_ARCH=%s draws no row\n", host_arch);
            exit(1);
        }
        format_text(row_arch, sizeof(row_arch), "%s", host_arch);
        format_text(prefix_text, sizeof(prefix_text), "%s-O%s", row_arch, optimization_text);
        const char* configuration_list = require_env("BUSTER_VECTOR_CONFIGURATIONS");
        parse_words_env(configuration_list, configurations, &configuration_count, BUSTER_DRAW_CONFIGS);
        const char* item_list = require_env("BUSTER_VECTOR_ITEMS");
        parse_words_env(item_list, every_items, &every_count, BUSTER_DRAW_ITEMS);
        char* joined_configs = join_strings(configurations, configuration_count, " ");
        format_text(row_text, sizeof(row_text), "(Clang 23, %s, O%s)", joined_configs, optimization_text);
        free(joined_configs);
    }
    format_text(product_prefix, sizeof(product_prefix), "vector-product-O%s", optimization_text[0] != 0 ? optimization_text : "");
    poll_value = env_number("VECTOR_DRAW_POLL", 15);
    poll_limit_value = env_number("VECTOR_DRAW_POLL_LIMIT", 60);
    pause_value = poll_value;
    collect_limit_value = env_number("VECTOR_DRAW_COLLECT_LIMIT", 1500);
    take_limit_value = env_number("VECTOR_DRAW_TAKE_LIMIT", 1800);
    product_limit_value = env_number("VECTOR_DRAW_PRODUCT_LIMIT", 5400);
    product_poll_value = env_number("VECTOR_DRAW_PRODUCT_POLL", 4);
    served_poll_value = env_number("VECTOR_DRAW_SERVED_POLL", 2);
    served_limit_value = env_number("VECTOR_DRAW_SERVED_LIMIT", 180);
    levels_value = env_number("VECTOR_DRAW_LEVELS", 4);
    char* initials = format_alloc("%s", "");
    for (size_t i = 0; i < configuration_count; i += 1)
    {
        if (!all_lowercase(configurations[i]))
        {
            die("a configuration that isn't a name: '%s'", configurations[i]);
        }
        char first = configurations[i][0];
        if (strchr(initials, first) != NULL)
        {
            char* joined = join_strings(configurations, configuration_count, " ");
            die("two configurations with the initial %c: %s", first, joined);
        }
        char* grown = format_alloc("%s%c", initials, first);
        free(initials);
        initials = grown;
    }
    free(initials);
    for (size_t i = 0; i < every_count; i += 1)
    {
        const char* item = every_items[i];
        const size_t prefix = item_prefix_length(item);
        bool valid = prefix >= 1u && item[prefix] >= '1' && item[prefix] <= '9';
        for (size_t j = prefix; valid && item[j] != 0; j += 1)
        {
            valid = isdigit((unsigned char)item[j]) != 0;
        }
        if (!valid)
        {
            die("an item that isn't a configuration's initial and a shard: '%s'", item);
        }
        char* configuration = item_configuration(item);
        if (configuration[0] != 0)
        {
            items[item_count++] = format_alloc("%s", item);
        }
        free(configuration);
    }
    if (item_count == 0)
    {
        char* joined_configs = join_strings(configurations, configuration_count, " ");
        char* joined_items = join_strings(every_items, every_count, " ");
        die("no item of the configurations %s in '%s'", joined_configs, joined_items);
    }
    bool checked[BUSTER_DRAW_ITEMS] = { false };
    for (size_t i = 0; i < item_count; i += 1)
    {
        if (!checked[i])
        {
            const char* item = items[i];
            const size_t prefix = item_prefix_length(item);
            char* configuration = item_configuration(item);
            long long count = 0;
            for (size_t j = 0; j < item_count; j += 1)
            {
                if (item_prefix_length(items[j]) == prefix && strncmp(items[j], item, prefix) == 0)
                {
                    checked[j] = true;
                    count += 1;
                }
            }
            for (long long shard = 1; shard <= count; shard += 1)
            {
                char* wanted = format_alloc("%.*s%lld", (int)prefix, item, shard);
                long long matches = 0;
                for (size_t j = 0; j < item_count; j += 1)
                {
                    if (strcmp(items[j], wanted) == 0)
                    {
                        matches += 1;
                    }
                }
                free(wanted);
                if (matches != 1)
                {
                    char* joined_items = join_strings(items, item_count, " ");
                    die("the items of %s aren't its shards 1 to %lld, each once: %s", configuration, count, joined_items);
                }
            }
            free(configuration);
        }
    }
}

static void init_rest(int argc, char** argv)
{
    if (argc >= 2 && argv[1][0] != 0)
    {
        format_text(rest_command_text, sizeof(rest_command_text), "%s", argv[1]);
    }
    else
    {
        format_text(rest_command_text, sizeof(rest_command_text), "%s", "invalid");
    }
    const char* temp_directory = require_env("RUNNER_TEMP");
    format_text(rest_directory, sizeof(rest_directory), "%s/vector-rest", temp_directory);
    if (!make_directories(rest_directory))
    {
        raw_error("cannot create %s", rest_directory);
    }
    format_text(rest_ledger_path, sizeof(rest_ledger_path), "%s/%s.tsv", rest_directory, rest_command_text);
    format_text(rest_state_path, sizeof(rest_state_path), "%s/.%s-state", rest_directory, rest_command_text);
    rest_budget = 2;
    if (attempt_number > 1)
    {
        rest_budget = 6;
    }
    if (strcmp(rest_command_text, "take") == 0 && attempt_number == 1)
    {
        rest_budget = 0;
    }
    if (strcmp(rest_command_text, "assign") == 0 && argc > 2 && strcmp(argv[2], "1") == 0)
    {
        rest_budget += 1;
    }
    if (strcmp(rest_command_text, "verdict") == 0)
    {
        rest_budget = 1;
    }
    rest_ledgered = strcmp(rest_command_text, "probe") != 0 && strcmp(rest_command_text, "settle") != 0;
    rest_reserve = 100;
    if (rest_ledgered)
    {
        (void)write_text(rest_ledger_path, "request\tstatus\tremaining\treset\tendpoint\n", false);
        (void)write_text(rest_state_path, "0 -1 0\n", false);
        (void)atexit(rest_summary);
    }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    resolve_source_root();
    init_configuration();
    init_rest(argc, argv);
    int result = 0;
    const char* command = argc >= 2 ? argv[1] : "";
    if (strcmp(command, "probe") == 0)
    {
        if (argc != 4)
        {
            fputs("usage: vector-draw probe LEVEL CANDIDATE\n", stderr);
            result = 2;
        }
        else
        {
            probe_command(argv[2], argv[3]);
        }
    }
    else if (strcmp(command, "assign") == 0)
    {
        if (argc != 5)
        {
            fputs("usage: vector-draw assign LEVEL CANDIDATES NEXT\n", stderr);
            result = 2;
        }
        else
        {
            assign_command(argv[2], argv[3], argv[4]);
        }
    }
    else if (strcmp(command, "take") == 0)
    {
        if (argc != 6)
        {
            fputs("usage: vector-draw take LEVEL CANDIDATE VERDICT RECORD\n", stderr);
            result = 2;
        }
        else
        {
            take_command(argv[2], argv[3], argv[4], argv[5]);
        }
    }
    else if (strcmp(command, "product") == 0)
    {
        if (argc != 3)
        {
            fputs("usage: vector-draw product CONFIGURATION\n", stderr);
            result = 2;
        }
        else
        {
            product_command(argv[2]);
        }
    }
    else if (strcmp(command, "settle") == 0)
    {
        if (argc != 2)
        {
            fputs("usage: vector-draw settle\n", stderr);
            result = 2;
        }
        else
        {
            settle_command();
        }
    }
    else if (strcmp(command, "verdict") == 0)
    {
        if (argc != 3)
        {
            fputs("usage: vector-draw verdict RECORDS\n", stderr);
            result = 2;
        }
        else if (!verdict_command(argv[2]))
        {
            result = 1;
        }
    }
    else
    {
        fputs("usage: vector-draw probe LEVEL CANDIDATE | assign LEVEL CANDIDATES NEXT | take LEVEL CANDIDATE VERDICT RECORD | product CONFIGURATION | settle | verdict RECORDS\n", stderr);
        result = 2;
    }
    return result;
}
