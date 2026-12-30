// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Capture under the runner lock; validate and compare the sealed record on a hosted runner.
// This never selects a prepared binary for production measurements.
//   zen5-qualify capture BUNDLE OUTPUT
//   zen5-qualify report OUTPUT
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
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

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

#define BUSTER_QUALIFY_CASES 3

typedef struct NameList NameList;
struct NameList
{
    char** items;
    size_t count;
    size_t capacity;
};

typedef struct PathStack PathStack;
struct PathStack
{
    char** items;
    size_t count;
    size_t capacity;
};

static const char* const qualify_cases[BUSTER_QUALIFY_CASES] = { "link", "invalid", "run" };
static const char* const producer_fields[] = {
    "configuration", "flags", "target", "link-inputs", "generated-inputs.sha256", "cmake-cache", "sources", "source"
};
static const char* const reference_fields[] = {
    "configuration", "flags", "target", "sources", "source"
};

static char repo_root[PATH_MAX];
static char work_directory[PATH_MAX];
static char capture_directory[PATH_MAX];
static char build_budget_tool[PATH_MAX];
static int sides_count;
static char* side_names[2];
static volatile sig_atomic_t caught_signal;
static volatile sig_atomic_t active_group;
static int finish_status;
static pid_t active_child;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("zen5-qualify: path or command too long\n", stderr);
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

static void quit(int status)
{
    finish_status = status;
    exit(status);
}

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("zen5-qualify: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    quit(1);
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static long long monotonic_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec;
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

static bool copy_file(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_data(source, &length);
    bool ok = data != NULL && write_data(destination, data, length, false);
    free(data);
    return ok;
}

static bool same_file(const char* left, const char* right)
{
    struct stat a;
    struct stat b;
    return stat(left, &a) == 0 && stat(right, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

static bool same_bytes(const char* left, const char* right)
{
    size_t left_length = 0;
    size_t right_length = 0;
    char* a = read_file_data(left, &left_length);
    char* b = read_file_data(right, &right_length);
    bool same = a != NULL && b != NULL && left_length == right_length &&
                (left_length == 0 || memcmp(a, b, left_length) == 0);
    free(a);
    free(b);
    return same;
}

static bool nonempty(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static bool sha256_file(const char* path, char hex[65])
{
    FILE* file = fopen(path, "rb");
    bool ok = file != NULL;
    PerfSha256 hash = perf_sha256_start();
    if (ok)
    {
        unsigned char* buffer = malloc(1 << 20);
        ok = buffer != NULL;
        while (ok)
        {
            size_t got = fread(buffer, 1, 1 << 20, file);
            if (got > 0)
            {
                ok = perf_sha256_add(&hash, (PerfBytes){ .data = buffer, .size = got });
            }
            if (got == 0)
            {
                if (ferror(file))
                {
                    ok = false;
                }
                break;
            }
        }
        free(buffer);
        fclose(file);
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    return ok;
}

static bool string_list_append(NameList* list, const char* text)
{
    bool ok = true;
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
        char** grown = realloc(list->items, next * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            list->items = grown;
            list->capacity = next;
        }
    }
    if (ok)
    {
        list->items[list->count] = strdup(text);
        ok = list->items[list->count] != NULL;
        if (ok)
        {
            list->count += 1;
        }
    }
    return ok;
}

static void free_list(NameList* list)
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

static int compare_strings(const void* left, const void* right)
{
    const char* const* a = left;
    const char* const* b = right;
    return strcmp(*a, *b);
}

static void sort_list(NameList* list)
{
    qsort(list->items, list->count, sizeof(char*), compare_strings);
}

static char** split_lines(const char* data, size_t length, size_t* count_out)
{
    char** lines = NULL;
    size_t count = 0;
    size_t capacity = 0;
    size_t offset = 0;
    while (offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t line_length = end - offset;
        char* line = malloc(line_length + 1);
        bool ok = line != NULL;
        if (ok)
        {
            memcpy(line, data + offset, line_length);
            line[line_length] = 0;
            if (count == capacity)
            {
                size_t next = capacity == 0 ? 16 : capacity * 2;
                char** grown = realloc(lines, next * sizeof(char*));
                ok = grown != NULL;
                if (ok)
                {
                    lines = grown;
                    capacity = next;
                }
            }
            if (ok)
            {
                lines[count] = line;
                count += 1;
            }
            else
            {
                free(line);
            }
        }
        if (!ok)
        {
            for (size_t i = 0; i < count; i += 1)
            {
                free(lines[i]);
            }
            free(lines);
            lines = NULL;
            count = 0;
            break;
        }
        offset = end < length ? end + 1 : end;
    }
    if (count_out != NULL)
    {
        *count_out = count;
    }
    return lines;
}

static void free_lines(char** lines, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(lines[i]);
    }
    free(lines);
}

static bool write_lines(const char* path, char** lines, size_t count)
{
    int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = descriptor >= 0;
    for (size_t i = 0; ok && i < count; i += 1)
    {
        size_t length = strlen(lines[i]);
        size_t offset = 0;
        while (ok && offset < length)
        {
            ssize_t written = write(descriptor, lines[i] + offset, length - offset);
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
            ok = write(descriptor, "\n", 1) == 1;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static bool sort_lines_into(const char* source_data, size_t source_length, const char* destination)
{
    size_t count = 0;
    char** lines = split_lines(source_data, source_length, &count);
    bool ok = source_data != NULL;
    if (ok)
    {
        qsort(lines, count, sizeof(char*), compare_strings);
        ok = write_lines(destination, lines, count);
    }
    free_lines(lines, count);
    return ok;
}

static bool field_value(const char* path, const char* key, char* out, size_t capacity)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    bool found = false;
    bool duplicate = false;
    if (data != NULL)
    {
        size_t count = 0;
        char** lines = split_lines(data, length, &count);
        for (size_t i = 0; i < count; i += 1)
        {
            char* tab = strchr(lines[i], '\t');
            if (tab != NULL && strchr(tab + 1, '\t') == NULL && (size_t)(tab - lines[i]) == strlen(key) &&
                memcmp(lines[i], key, (size_t)(tab - lines[i])) == 0)
            {
                if (found)
                {
                    duplicate = true;
                }
                format_text(out, capacity, "%s", tab + 1);
                found = true;
            }
        }
        free_lines(lines, count);
    }
    free(data);
    return found && !duplicate;
}

static void require_field(const char* path, const char* key, char* out, size_t capacity)
{
    if (!field_value(path, key, out, capacity))
    {
        fail("missing or duplicate %s in %s", key, path);
    }
}

static int child_status(pid_t child)
{
    int raw = 0;
    pid_t waited = -1;
    bool done = false;
    while (!done)
    {
        waited = waitpid(child, &raw, 0);
        if (waited == child)
        {
            done = true;
        }
        else if (waited < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            done = true;
        }
    }
    if (active_child == child)
    {
        active_child = 0;
    }
    if (caught_signal != 0)
    {
        active_group = 0;
        quit(128 + caught_signal);
    }
    int result = 1;
    if (waited == child)
    {
        result = status_code(raw);
    }
    return result;
}

static int run_command(char** arguments, const char* cwd, const char* stdout_path, const char* stderr_path)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_path != NULL)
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
        active_child = child;
        result = child_status(child);
    }
    return result;
}

static int run_quiet(char** arguments, const char* cwd)
{
    return run_command(arguments, cwd, NULL, NULL);
}

static char* capture_command(char** arguments, const char* cwd, int stderr_mode, int* status_out, size_t* length_out)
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
            if (ok && stderr_mode == 1)
            {
                int descriptor = open("/dev/null", O_WRONLY);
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
        close(descriptors[1]);
        if (child > 0)
        {
            active_child = child;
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
            status = child_status(child);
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

static void trim_newlines(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
        text[*length] = 0;
    }
}

static char* capture_line(char** arguments, const char* cwd, int* status_out)
{
    int status = 1;
    size_t length = 0;
    char* output = capture_command(arguments, cwd, 0, &status, &length);
    if (output != NULL)
    {
        trim_newlines(output, &length);
        char* newline = strchr(output, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
    }
    *status_out = status;
    return output;
}

static void compile_tool(const char* source_name, const char* output)
{
    char source[PATH_MAX];
    char include_path[PATH_MAX];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/%s", repo_root, source_name);
    format_text(include_path, sizeof(include_path), "-I%s/src", repo_root);
    char* arguments[16];
    size_t count = 0;
    arguments[count++] = "cc";
    arguments[count++] = "-std=c17";
    arguments[count++] = "-O2";
    arguments[count++] = "-Wall";
    arguments[count++] = "-Wextra";
    arguments[count++] = "-Werror";
    if (strcmp(source_name, "zen5-capabilities.c") == 0)
    {
        arguments[count++] = include_path;
    }
    arguments[count++] = "-march=x86-64";
    arguments[count++] = "-mtune=generic";
    arguments[count++] = source;
    arguments[count++] = "-o";
    arguments[count++] = (char*)output;
    arguments[count] = NULL;
    int status = run_quiet(arguments, NULL);
    if (status != 0)
    {
        quit(status);
    }
}

static void add_side(const char* side)
{
    if (sides_count < 2)
    {
        side_names[sides_count] = strdup(side);
        sides_count += 1;
    }
}

static void shape(const char* output)
{
    char identity[PATH_MAX];
    char base[256];
    format_text(identity, sizeof(identity), "%s/identity.tsv", output);
    require_field(identity, "base", base, sizeof(base));
    sides_count = 0;
    add_side("head");
    if (strcmp(base, "none") != 0)
    {
        add_side("base");
    }
}

static void expected_names(NameList* names, bool sealed)
{
    static const char* const bases[] = {
        "identity.tsv", "state.tsv", "capabilities.tsv", "preparation.tsv", "verification.tsv",
        "native-costs.tsv", "results.tsv", "binaries.tsv", "producer-records/sysroot-packages.tsv"
    };
    for (size_t i = 0; i < sizeof(bases) / sizeof(bases[0]); i += 1)
    {
        (void)string_list_append(names, bases[i]);
    }
    if (sealed)
    {
        (void)string_list_append(names, "files.sha256");
    }
    for (int s = 0; s < sides_count; s += 1)
    {
        const char* side = side_names[s];
        for (size_t i = 0; i < sizeof(producer_fields) / sizeof(producer_fields[0]); i += 1)
        {
            char* name = format_alloc("producer-records/%s-%s", side, producer_fields[i]);
            (void)string_list_append(names, name);
            free(name);
        }
        for (size_t i = 0; i < sizeof(reference_fields) / sizeof(reference_fields[0]); i += 1)
        {
            char* name = format_alloc("reference-%s-%s", side, reference_fields[i]);
            (void)string_list_append(names, name);
            free(name);
        }
        static const char* const supervisor_suffixes[] = { "stdout", "stderr", "supervisor.log" };
        for (size_t i = 0; i < sizeof(supervisor_suffixes) / sizeof(supervisor_suffixes[0]); i += 1)
        {
            char* name = format_alloc("start-%s.%s", side, supervisor_suffixes[i]);
            (void)string_list_append(names, name);
            free(name);
        }
        static const char* const products[] = { "reference", "prepared" };
        for (size_t p = 0; p < sizeof(products) / sizeof(products[0]); p += 1)
        {
            char* program = format_alloc("%s/%s/program", side, products[p]);
            (void)string_list_append(names, program);
            free(program);
            for (size_t c = 0; c < BUSTER_QUALIFY_CASES; c += 1)
            {
                for (size_t i = 0; i < sizeof(supervisor_suffixes) / sizeof(supervisor_suffixes[0]); i += 1)
                {
                    char* name = format_alloc("%s/%s/%s.%s", side, products[p], qualify_cases[c], supervisor_suffixes[i]);
                    (void)string_list_append(names, name);
                    free(name);
                }
            }
        }
    }
}

static bool stack_push(PathStack* stack, const char* path)
{
    bool ok = true;
    if (stack->count == stack->capacity)
    {
        size_t next = stack->capacity == 0 ? 16 : stack->capacity * 2;
        char** grown = realloc(stack->items, next * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            stack->items = grown;
            stack->capacity = next;
        }
    }
    if (ok)
    {
        stack->items[stack->count] = strdup(path);
        ok = stack->items[stack->count] != NULL;
        if (ok)
        {
            stack->count += 1;
        }
    }
    return ok;
}

static void free_stack(PathStack* stack)
{
    for (size_t i = 0; i < stack->count; i += 1)
    {
        free(stack->items[i]);
    }
    free(stack->items);
    stack->items = NULL;
    stack->count = 0;
    stack->capacity = 0;
}

static bool collect_tree(const char* root, NameList* files, NameList* directories, bool* special)
{
    bool ok = true;
    PathStack stack = { 0 };
    ok = stack_push(&stack, root);
    size_t root_length = strlen(root);
    while (root_length > 1 && root[root_length - 1] == '/')
    {
        root_length -= 1;
    }
    while (ok && stack.count > 0)
    {
        stack.count -= 1;
        char* current = stack.items[stack.count];
        stack.items[stack.count] = NULL;
        struct stat info;
        ok = lstat(current, &info) == 0;
        if (ok)
        {
            const char* relative = current + root_length;
            while (*relative == '/')
            {
                relative += 1;
            }
            if (S_ISDIR(info.st_mode))
            {
                if (relative[0] != 0 && directories != NULL)
                {
                    ok = string_list_append(directories, relative);
                }
                if (ok)
                {
                    DIR* directory = opendir(current);
                    ok = directory != NULL;
                    if (ok)
                    {
                        struct dirent* entry = NULL;
                        while (ok && (entry = readdir(directory)) != NULL)
                        {
                            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                            {
                                continue;
                            }
                            char* child = format_alloc("%s/%s", current, entry->d_name);
                            ok = child != NULL && stack_push(&stack, child);
                            free(child);
                        }
                        closedir(directory);
                    }
                }
            }
            else if (S_ISREG(info.st_mode))
            {
                if (files != NULL)
                {
                    ok = string_list_append(files, relative);
                }
            }
            else if (special != NULL)
            {
                *special = true;
            }
        }
        free(current);
    }
    free_stack(&stack);
    return ok;
}

static bool lists_equal(NameList* left, NameList* right)
{
    sort_list(left);
    sort_list(right);
    bool equal = left->count == right->count;
    for (size_t i = 0; equal && i < left->count; i += 1)
    {
        equal = strcmp(left->items[i], right->items[i]) == 0;
    }
    return equal;
}

static void inventory(const char* output, bool sealed)
{
    NameList expected = { 0 };
    expected_names(&expected, sealed);
    NameList actual_files = { 0 };
    NameList actual_dirs = { 0 };
    bool special = false;
    if (!collect_tree(output, &actual_files, &actual_dirs, &special) || special)
    {
        fail("capture contains a link or special file");
    }
    if (!lists_equal(&expected, &actual_files))
    {
        fail("missing or extra capture file");
    }
    NameList expected_dirs = { 0 };
    for (size_t i = 0; i < expected.count; i += 1)
    {
        char* copy = strdup(expected.items[i]);
        char* slash = copy != NULL ? strrchr(copy, '/') : NULL;
        while (slash != NULL)
        {
            *slash = 0;
            bool exists = false;
            for (size_t j = 0; j < expected_dirs.count && !exists; j += 1)
            {
                exists = strcmp(expected_dirs.items[j], copy) == 0;
            }
            if (!exists)
            {
                (void)string_list_append(&expected_dirs, copy);
            }
            slash = strrchr(copy, '/');
        }
        free(copy);
    }
    if (!lists_equal(&expected_dirs, &actual_dirs))
    {
        fail("missing or extra capture directory");
    }
    free_list(&expected);
    free_list(&actual_files);
    free_list(&actual_dirs);
    free_list(&expected_dirs);
}

static char* manifest_text(const char* output)
{
    NameList names = { 0 };
    expected_names(&names, false);
    sort_list(&names);
    char* text = format_alloc("");
    bool ok = text != NULL;
    for (size_t i = 0; ok && i < names.count; i += 1)
    {
        char path[PATH_MAX];
        char hex[65];
        format_text(path, sizeof(path), "%s/%s", output, names.items[i]);
        ok = sha256_file(path, hex);
        if (ok)
        {
            char* next = format_alloc("%s%s  %s\n", text, hex, names.items[i]);
            free(text);
            text = next;
            ok = text != NULL;
        }
    }
    free_list(&names);
    if (!ok)
    {
        fail("can't manifest the capture");
    }
    return text;
}

static char* expected_results_text(void)
{
    char* text = format_alloc("side\tproduct\tcase\tstatus\n");
    static const int statuses[BUSTER_QUALIFY_CASES] = { 0, 1, 0 };
    for (int s = 0; text != NULL && s < sides_count; s += 1)
    {
        static const char* const products[] = { "reference", "prepared" };
        for (size_t p = 0; p < 2 && text != NULL; p += 1)
        {
            for (size_t c = 0; c < BUSTER_QUALIFY_CASES && text != NULL; c += 1)
            {
                char* next = format_alloc("%s%s\t%s\t%s\t%d\n", text, side_names[s], products[p], qualify_cases[c], statuses[c]);
                free(text);
                text = next;
            }
        }
    }
    return text;
}

static bool valid_hex64(const char* value)
{
    bool valid = strlen(value) == 64;
    for (size_t i = 0; valid && i < 64; i += 1)
    {
        valid = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
    }
    return valid;
}

static bool valid_capability_name(const char* value)
{
    bool valid = value[0] != 0;
    for (size_t i = 0; valid && value[i] != 0; i += 1)
    {
        char c = value[i];
        valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '/' || c == '-';
    }
    return valid;
}

static void validate_capabilities(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    bool valid = data != NULL;
    size_t count = 0;
    char** lines = valid ? split_lines(data, length, &count) : NULL;
    valid = valid && count == 71;
    char** seen = calloc(count == 0 ? 1 : count, sizeof(char*));
    size_t seen_count = 0;
    valid = valid && seen != NULL;
    for (size_t i = 0; valid && i < count; i += 1)
    {
        char* tab = strchr(lines[i], '\t');
        valid = tab != NULL && strchr(tab + 1, '\t') == NULL && strcmp(tab + 1, "yes") == 0;
        char* name = valid ? strndup(lines[i], (size_t)(tab - lines[i])) : NULL;
        valid = valid && name != NULL && valid_capability_name(name);
        for (size_t j = 0; valid && j < seen_count; j += 1)
        {
            valid = strcmp(seen[j], name) != 0;
        }
        if (valid)
        {
            seen[seen_count] = name;
            seen_count += 1;
        }
        else
        {
            free(name);
        }
    }
    for (size_t i = 0; i < seen_count; i += 1)
    {
        free(seen[i]);
    }
    free(seen);
    free_lines(lines, count);
    free(data);
    if (!valid)
    {
        fail("incomplete CPU/OS admission result");
    }
}

static bool valid_digits(const char* text)
{
    bool valid = text[0] != 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        valid = isdigit((unsigned char)text[i]) != 0;
    }
    return valid;
}

static void validate_costs(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    bool valid = data != NULL;
    size_t count = 0;
    char** lines = valid ? split_lines(data, length, &count) : NULL;
    valid = valid && count == 3;
    if (valid)
    {
        char* tab1 = strchr(lines[0], '\t');
        char* tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
        valid = tab1 != NULL && tab2 == NULL && strncmp(lines[0], "native_qualification_seconds\t", 29) == 0 &&
                valid_digits(tab1 + 1);
        tab1 = strchr(lines[1], '\t');
        tab2 = tab1 != NULL ? strchr(tab1 + 1, '\t') : NULL;
        valid = valid && tab1 != NULL && tab2 == NULL &&
                strncmp(lines[1], "reference_preparation_seconds\t", 30) == 0 &&
                (strcmp(tab1 + 1, "unknown") == 0 || valid_digits(tab1 + 1));
        valid = valid && strcmp(lines[2], "lock_occupation_seconds\tunknown") == 0;
    }
    free_lines(lines, count);
    free(data);
    if (!valid)
    {
        fail("invalid native cost record");
    }
}

static void validate_records(const char* output)
{
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/results.tsv", output);
    char* expected = expected_results_text();
    size_t actual_length = 0;
    char* actual = read_file_data(path, &actual_length);
    if (expected == NULL || actual == NULL || strlen(expected) != actual_length || memcmp(expected, actual, actual_length) != 0)
    {
        free(expected);
        free(actual);
        fail("missing, extra, duplicate or unsuccessful command result");
    }
    free(expected);
    free(actual);
    format_text(path, sizeof(path), "%s/binaries.tsv", output);
    size_t binaries_length = 0;
    char* binaries_data = read_file_data(path, &binaries_length);
    bool ok = binaries_data != NULL;
    size_t binary_count = 0;
    char** binary_lines = ok ? split_lines(binaries_data, binaries_length, &binary_count) : NULL;
    free(binaries_data);
    size_t expected_binary_count = 1 + (size_t)sides_count * 2;
    ok = ok && binary_count == expected_binary_count;
    if (ok)
    {
        ok = strcmp(binary_lines[0], "side\tproduct\tinput_sha256\texecutable_sha256") == 0;
    }
    size_t index = 1;
    for (int s = 0; ok && s < sides_count; s += 1)
    {
        static const char* const products[] = { "reference", "prepared" };
        for (size_t p = 0; ok && p < 2; p += 1)
        {
            char expected_key[64];
            format_text(expected_key, sizeof(expected_key), "%s\t%s\t", side_names[s], products[p]);
            const char* line = binary_lines[index++];
            ok = strncmp(line, expected_key, strlen(expected_key)) == 0;
            if (ok)
            {
                const char* first = line + strlen(expected_key);
                const char* tab = strchr(first, '\t');
                char input[65] = { 0 };
                char executable[65] = { 0 };
                ok = tab != NULL && strchr(tab + 1, '\t') == NULL && (size_t)(tab - first) == 64 &&
                     strlen(tab + 1) == 64;
                if (ok)
                {
                    memcpy(input, first, 64);
                    memcpy(executable, tab + 1, 64);
                    ok = valid_hex64(input) && valid_hex64(executable);
                }
                if (ok && p == 0)
                {
                    ok = strcmp(input, executable) == 0;
                }
            }
        }
    }
    free_lines(binary_lines, binary_count);
    if (!ok)
    {
        fail("invalid binary identity");
    }
    format_text(path, sizeof(path), "%s/capabilities.tsv", output);
    validate_capabilities(path);
    for (int s = 0; s < sides_count; s += 1)
    {
        const char* side = side_names[s];
        for (size_t i = 0; i < sizeof(producer_fields) / sizeof(producer_fields[0]); i += 1)
        {
            char metadata[PATH_MAX];
            format_text(metadata, sizeof(metadata), "%s/producer-records/%s-%s", output, side, producer_fields[i]);
            if (!nonempty(metadata))
            {
                fail("empty producer metadata");
            }
        }
        for (size_t i = 0; i < sizeof(reference_fields) / sizeof(reference_fields[0]); i += 1)
        {
            char metadata[PATH_MAX];
            format_text(metadata, sizeof(metadata), "%s/reference-%s-%s", output, side, reference_fields[i]);
            if (!nonempty(metadata))
            {
                fail("empty reference metadata");
            }
        }
        char identity_key[32];
        char tree_key[32];
        char side_value[256];
        char tree_value[256];
        format_text(identity_key, sizeof(identity_key), "%s", side);
        format_text(tree_key, sizeof(tree_key), "%s_tree", side);
        format_text(path, sizeof(path), "%s/identity.tsv", output);
        require_field(path, identity_key, side_value, sizeof(side_value));
        require_field(path, tree_key, tree_value, sizeof(tree_value));
        char* expected_source = format_alloc("%s\n%s\n", side_value, tree_value);
        char source_path[PATH_MAX];
        format_text(source_path, sizeof(source_path), "%s/reference-%s-source", output, side);
        size_t source_length = 0;
        char* source_data = read_file_data(source_path, &source_length);
        if (expected_source == NULL || source_data == NULL || source_length != strlen(expected_source) ||
            memcmp(expected_source, source_data, source_length) != 0)
        {
            free(expected_source);
            free(source_data);
            fail("reference source differs from bundle identity");
        }
        format_text(source_path, sizeof(source_path), "%s/producer-records/%s-source", output, side);
        free(source_data);
        source_data = read_file_data(source_path, &source_length);
        if (source_data == NULL || source_length != strlen(expected_source) ||
            memcmp(expected_source, source_data, source_length) != 0)
        {
            free(expected_source);
            free(source_data);
            fail("producer source differs from bundle identity");
        }
        free(expected_source);
        free(source_data);
        char log_path[PATH_MAX];
        format_text(log_path, sizeof(log_path), "%s/start-%s.supervisor.log", output, side);
        if (!nonempty(log_path))
        {
            fail("empty first-run supervision record");
        }
        static const char* const products[] = { "reference", "prepared" };
        for (size_t p = 0; p < 2; p += 1)
        {
            char program[PATH_MAX];
            format_text(program, sizeof(program), "%s/%s/%s/program", output, side, products[p]);
            if (!nonempty(program))
            {
                fail("empty linked executable");
            }
            for (size_t c = 0; c < BUSTER_QUALIFY_CASES; c += 1)
            {
                char supervisor[PATH_MAX];
                format_text(supervisor, sizeof(supervisor), "%s/%s/%s/%s.supervisor.log", output, side, products[p], qualify_cases[c]);
                if (!nonempty(supervisor))
                {
                    fail("empty command supervision record");
                }
            }
        }
    }
    format_text(path, sizeof(path), "%s/native-costs.tsv", output);
    validate_costs(path);
}

static void supervise(const char* prefix, int seconds, char** command, int* status_out)
{
    char budget[PATH_MAX];
    format_text(budget, sizeof(budget), "%s/build-budget", work_directory);
    char seconds_text[32];
    format_text(seconds_text, sizeof(seconds_text), "%d", seconds);
    char* arguments[64] = { 0 };
    size_t index = 0;
    arguments[index++] = budget;
    arguments[index++] = "single";
    arguments[index++] = "bash";
    arguments[index++] = "-c";
    arguments[index++] =
        "prefix=$1; seconds=$2; shift 2\n"
        "export BUSTER_EXIT_HELPER=0\n"
        "exec timeout --kill-after=5s \"${seconds}s\" \"$@\" > \"$prefix.stdout\" 2> \"$prefix.stderr\"\n";
    arguments[index++] = "bash";
    arguments[index++] = (char*)prefix;
    arguments[index++] = seconds_text;
    for (size_t i = 0; command[i] != NULL && index + 1 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
    {
        arguments[index++] = command[i];
    }
    arguments[index] = NULL;
    char log_path[PATH_MAX];
    format_text(log_path, sizeof(log_path), "%s.supervisor.log", prefix);
    pid_t child = fork();
    int status = 1;
    if (child == 0)
    {
        (void)setpgid(0, 0);
        int descriptor = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        bool ok = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
        if (descriptor >= 0)
        {
            close(descriptor);
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        (void)setpgid(child, child);
        active_child = child;
        active_group = child;
        status = child_status(child);
        active_group = 0;
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
}

static void capture_case(const char* directory, const char* side, const char* product, const char* name, char** command)
{
    char prefix[PATH_MAX];
    format_text(prefix, sizeof(prefix), "%s/%s", directory, name);
    int status = 1;
    supervise(prefix, 30, command, &status);
    char results[PATH_MAX];
    char line[512];
    format_text(results, sizeof(results), "%s/results.tsv", capture_directory);
    format_text(line, sizeof(line), "%s\t%s\t%s\t%d\n", side, product, name, status);
    if (!write_data(results, line, strlen(line), true))
    {
        fail("can't record command result");
    }
    int expected = strcmp(name, "invalid") == 0 ? 1 : 0;
    if (status != expected)
    {
        fail("%s/%s/%s returned %d, expected %d", side, product, name, status, expected);
    }
}

static void capture_bundle(const char* bundle_argument, const char* output_argument)
{
    const char* runner_temp = getenv("RUNNER_TEMP");
    const char* compiler_env = getenv("BUSTER_COMPILER");
    const char* builds_env = getenv("BUSTER_BENCHMARK_BUILDS");
    if (runner_temp == NULL || runner_temp[0] == 0 || compiler_env == NULL || compiler_env[0] == 0 ||
        builds_env == NULL || builds_env[0] == 0)
    {
        quit(1);
    }
    struct stat existing;
    if (lstat(output_argument, &existing) == 0)
    {
        fail("capture destination already exists");
    }
    if (!make_directories(output_argument))
    {
        fail("can't create capture output");
    }
    char output[PATH_MAX];
    if (realpath(output_argument, output) == NULL)
    {
        fail("can't resolve capture output");
    }
    format_text(capture_directory, sizeof(capture_directory), "%s", output);
    char* state_partial = format_alloc("%s/state.tsv", output);
    const char* partial_text = "format\tbuster-zen5-qualification-v3\nstatus\tpartial\n";
    if (state_partial == NULL || !write_data(state_partial, partial_text, strlen(partial_text), false))
    {
        free(state_partial);
        fail("can't write partial state");
    }
    free(state_partial);
    format_text(work_directory, sizeof(work_directory), "%s/zen5-qualification.XXXXXX", runner_temp);
    if (mkdtemp(work_directory) == NULL)
    {
        fail("can't create qualification work directory");
    }
    long long started = monotonic_seconds();
    char current[PATH_MAX];
    format_text(current, sizeof(current), "%s", compiler_env);
    char builds[PATH_MAX];
    format_text(builds, sizeof(builds), "%s", builds_env);
    char bundle[PATH_MAX];
    if (realpath(bundle_argument, bundle) == NULL)
    {
        fail("can't resolve bundle");
    }
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/capabilities", work_directory);
    compile_tool("zen5-capabilities.c", path);
    char* capability_arguments[] = { path, NULL };
    char capabilities_out[PATH_MAX];
    format_text(capabilities_out, sizeof(capabilities_out), "%s/capabilities.tsv", output);
    if (run_command(capability_arguments, NULL, capabilities_out, NULL) != 0)
    {
        fail("capability admission failed");
    }
    format_text(path, sizeof(path), "%s/measurement-bundle", work_directory);
    compile_tool("measurement-bundle.c", path);
    char identity_source[PATH_MAX];
    format_text(identity_source, sizeof(identity_source), "%s/identity.tsv", bundle);
    char* verify_arguments[] = { path, "verify", bundle, identity_source, NULL };
    if (run_quiet(verify_arguments, NULL) != 0)
    {
        fail("bundle verification failed");
    }
    format_text(path, sizeof(path), "%s/build-budget", work_directory);
    compile_tool("build-budget.c", path);
    format_text(build_budget_tool, sizeof(build_budget_tool), "%s", path);
    char preparation_source[PATH_MAX];
    char preparation_target[PATH_MAX];
    char verification_source[PATH_MAX];
    char verification_target[PATH_MAX];
    char identity_target[PATH_MAX];
    format_text(preparation_source, sizeof(preparation_source), "%s/records/preparation.tsv", bundle);
    format_text(preparation_target, sizeof(preparation_target), "%s/preparation.tsv", output);
    format_text(verification_source, sizeof(verification_source), "%s.verification.tsv", bundle);
    format_text(verification_target, sizeof(verification_target), "%s/verification.tsv", output);
    format_text(identity_target, sizeof(identity_target), "%s/identity.tsv", output);
    if (!copy_file(identity_source, identity_target) || !copy_file(preparation_source, preparation_target) ||
        !copy_file(verification_source, verification_target))
    {
        fail("can't copy bundle records");
    }
    shape(output);
    char producer_records[PATH_MAX];
    format_text(producer_records, sizeof(producer_records), "%s/producer-records", output);
    if (!make_directories(producer_records))
    {
        fail("can't create producer records");
    }
    char sysroot_source[PATH_MAX];
    char sysroot_target[PATH_MAX];
    format_text(sysroot_source, sizeof(sysroot_source), "%s/records/sysroot-packages.tsv", bundle);
    format_text(sysroot_target, sizeof(sysroot_target), "%s/sysroot-packages.tsv", producer_records);
    (void)copy_file(sysroot_source, sysroot_target);
    for (int s = 0; s < sides_count; s += 1)
    {
        for (size_t i = 0; i < sizeof(producer_fields) / sizeof(producer_fields[0]); i += 1)
        {
            char source[PATH_MAX];
            char target[PATH_MAX];
            format_text(source, sizeof(source), "%s/records/%s-%s", bundle, side_names[s], producer_fields[i]);
            format_text(target, sizeof(target), "%s/%s-%s", producer_records, side_names[s], producer_fields[i]);
            (void)copy_file(source, target);
        }
    }
    char program_object[PATH_MAX];
    char invalid_object[PATH_MAX];
    format_text(program_object, sizeof(program_object), "%s/program.o", work_directory);
    format_text(invalid_object, sizeof(invalid_object), "%s/invalid.o", work_directory);
    char assembler_source[PATH_MAX];
    char invalid_source[PATH_MAX];
    format_text(assembler_source, sizeof(assembler_source), "%s/src/samples/tools/ci/zen5-bundle/program.s", repo_root);
    format_text(invalid_source, sizeof(invalid_source), "%s/src/samples/tools/ci/zen5-bundle/invalid.s", repo_root);
    char* assembler_arguments[] = { "clang", "-c", assembler_source, "-o", program_object, NULL };
    if (run_quiet(assembler_arguments, NULL) != 0)
    {
        fail("can't assemble the bundle's program");
    }
    char* invalid_arguments[] = { "clang", "-c", invalid_source, "-o", invalid_object, NULL };
    if (run_quiet(invalid_arguments, NULL) != 0)
    {
        fail("can't assemble the bundle's invalid program");
    }
    char results_path[PATH_MAX];
    char binaries_path[PATH_MAX];
    format_text(results_path, sizeof(results_path), "%s/results.tsv", output);
    format_text(binaries_path, sizeof(binaries_path), "%s/binaries.tsv", output);
    const char* results_header = "side\tproduct\tcase\tstatus\n";
    const char* binaries_header = "side\tproduct\tinput_sha256\texecutable_sha256\n";
    if (!write_data(results_path, results_header, strlen(results_header), false) ||
        !write_data(binaries_path, binaries_header, strlen(binaries_header), false))
    {
        fail("can't create result tables");
    }
    for (int s = 0; s < sides_count; s += 1)
    {
        char side_path[PATH_MAX];
        char binary[PATH_MAX];
        char input_hash[PATH_MAX];
        char hex[65];
        format_text(side_path, sizeof(side_path), "%s/%s", bundle, side_names[s]);
        char* copy_side[] = { "cp", "-R", "--", side_path, work_directory, NULL };
        if (run_quiet(copy_side, NULL) != 0)
        {
            fail("can't copy bundle side");
        }
        format_text(binary, sizeof(binary), "%s/%s/build/compiler", work_directory, side_names[s]);
        format_text(input_hash, sizeof(input_hash), "%s/input-%s.sha256", work_directory, side_names[s]);
        if (!sha256_file(binary, hex) || !write_data(input_hash, format_alloc("%s\n", hex), 65, false))
        {
            fail("can't hash the bundle side's compiler");
        }
        char start_prefix[PATH_MAX];
        format_text(start_prefix, sizeof(start_prefix), "%s/start-%s", output, side_names[s]);
        char* start_arguments[] = { binary, "--help", NULL };
        int start_status = 1;
        supervise(start_prefix, 30, start_arguments, &start_status);
        if (start_status != 0)
        {
            fail("the first run of %s failed", side_names[s]);
        }
    }
    for (int s = 0; s < sides_count; s += 1)
    {
        const char* side = side_names[s];
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s", repo_root);
        if (strcmp(side, "base") == 0)
        {
            format_text(source, sizeof(source), "%s/base", builds);
        }
        char* diff_arguments[] = { "git", "-C", source, "diff", "--quiet", "HEAD", "--", NULL };
        if (run_quiet(diff_arguments, NULL) != 0)
        {
            fail("reference tree differs from its commit");
        }
        char reference_source[PATH_MAX];
        format_text(reference_source, sizeof(reference_source), "%s/reference-%s-source", output, side);
        char* rev_arguments[] = { "git", "-C", source, "rev-parse", "HEAD", "HEAD^{tree}", NULL };
        int rev_status = 1;
        size_t revisions_length = 0;
        char* revisions_stdout = capture_command(rev_arguments, NULL, 0, &rev_status, &revisions_length);
        if (rev_status != 0 || revisions_stdout == NULL || !write_data(reference_source, revisions_stdout, revisions_length, false))
        {
            free(revisions_stdout);
            fail("can't record reference revisions");
        }
        free(revisions_stdout);
        char identity_path[PATH_MAX];
        format_text(identity_path, sizeof(identity_path), "%s/identity.tsv", output);
        char identity_side[256];
        char identity_tree[256];
        char key_side[32];
        char key_tree[32];
        format_text(key_side, sizeof(key_side), "%s", side);
        format_text(key_tree, sizeof(key_tree), "%s_tree", side);
        require_field(identity_path, key_side, identity_side, sizeof(identity_side));
        require_field(identity_path, key_tree, identity_tree, sizeof(identity_tree));
        char* expected_source = format_alloc("%s\n%s\n", identity_side, identity_tree);
        size_t recorded_length = 0;
        char* recorded = read_file_data(reference_source, &recorded_length);
        if (expected_source == NULL || recorded == NULL || recorded_length != strlen(expected_source) ||
            memcmp(recorded, expected_source, recorded_length) != 0)
        {
            free(recorded);
            free(expected_source);
            fail("reference revision does not match the bundle");
        }
        free(recorded);
        free(expected_source);
        char* build_output = capture_line((char*[]){ "./build.sh", "print-output", "--config", "Release", NULL }, source, &rev_status);
        if (rev_status != 0 || build_output == NULL)
        {
            free(build_output);
            fail("can't find reference output");
        }
        char* slash = strrchr(build_output, '/');
        if (slash != NULL)
        {
            *slash = 0;
            slash = strrchr(build_output, '/');
            if (slash != NULL)
            {
                *slash = 0;
            }
        }
        char stamp[PATH_MAX];
        char configuration_target[PATH_MAX];
        format_text(stamp, sizeof(stamp), "%s/build.sh.configuration", build_output);
        format_text(configuration_target, sizeof(configuration_target), "%s/reference-%s-configuration", output, side);
        if (!copy_file(stamp, configuration_target))
        {
            free(build_output);
            fail("can't copy reference configuration");
        }
        free(build_output);
        char* flags_arguments[] = { "./build.sh", "print-compile-flags", "--config", "Release", NULL };
        int flags_status = 1;
        size_t flags_length = 0;
        char* flags_data = capture_command(flags_arguments, source, 0, &flags_status, &flags_length);
        char* flags_target = format_alloc("%s/reference-%s-flags", output, side);
        if (flags_status != 0 || flags_data == NULL)
        {
            free(flags_data);
            free(flags_target);
            fail("can't record reference flags");
        }
        for (size_t i = 0; i < flags_length; i += 1)
        {
            if (flags_data[i] == 0)
            {
                flags_data[i] = '\n';
            }
        }
        if (!write_data(flags_target, flags_data, flags_length, false))
        {
            free(flags_data);
            free(flags_target);
            fail("can't write reference flags");
        }
        free(flags_data);
        char* source_arguments[] = { "./build.sh", "print-sources", NULL };
        int source_status = 1;
        size_t source_length = 0;
        char* source_data = capture_command(source_arguments, source, 0, &source_status, &source_length);
        if (source_status != 0 || source_data == NULL)
        {
            free(source_data);
            free(flags_target);
            fail("can't record reference sources");
        }
        for (size_t i = 0; i < source_length; i += 1)
        {
            if (source_data[i] == 0)
            {
                source_data[i] = '\n';
            }
        }
        char* source_target = format_alloc("%s/reference-%s-sources", output, side);
        if (!write_data(source_target, source_data, source_length, false))
        {
            free(source_data);
            free(source_target);
            free(flags_target);
            fail("can't write reference sources");
        }
        free(source_data);
        free(flags_target);
        free(source_target);
        char* target_arguments[] = {
            "bash", "-c",
            "set -euo pipefail; mapfile -d '' -t host_flags < <(./build.sh print-host-flags); test \"${#host_flags[@]}\" -gt 0; "
            "clang \"${host_flags[@]}\" -dM -E -x c /dev/null", NULL
        };
        int target_status = 1;
        size_t target_length = 0;
        char* target_data = capture_command(target_arguments, source, 0, &target_status, &target_length);
        char* target_target = format_alloc("%s/reference-%s-target", output, side);
        if (target_status != 0 || target_data == NULL || !sort_lines_into(target_data, target_length, target_target))
        {
            free(target_data);
            free(target_target);
            fail("can't record reference target");
        }
        free(target_data);
        free(target_target);
        char reference[PATH_MAX];
        format_text(reference, sizeof(reference), "%s", current);
        char shared_compiler[PATH_MAX];
        format_text(shared_compiler, sizeof(shared_compiler), "%s/build/compiler", source);
        if (strcmp(side, "base") == 0)
        {
            format_text(reference, sizeof(reference), "%s", shared_compiler);
        }
        if (!same_file(reference, shared_compiler))
        {
            fail("reference binary is not the tree's build/compiler");
        }
        static const char* const products[] = { "reference", "prepared" };
        for (size_t p = 0; p < 2; p += 1)
        {
            char compiler[PATH_MAX];
            char before[65];
            if (p == 0)
            {
                format_text(compiler, sizeof(compiler), "%s", reference);
                if (!sha256_file(compiler, before))
                {
                    fail("can't hash reference compiler");
                }
            }
            else
            {
                format_text(compiler, sizeof(compiler), "%s/%s/build/compiler", work_directory, side);
                char input_hash[PATH_MAX];
                format_text(input_hash, sizeof(input_hash), "%s/input-%s.sha256", work_directory, side);
                size_t hash_length = 0;
                char* hash_text = read_file_data(input_hash, &hash_length);
                if (hash_text == NULL || hash_length < 64)
                {
                    free(hash_text);
                    fail("can't read side input hash");
                }
                memcpy(before, hash_text, 64);
                before[64] = 0;
                free(hash_text);
            }
            char after[65];
            if (!sha256_file(compiler, after))
            {
                fail("can't hash product compiler");
            }
            char binary_line[512];
            format_text(binary_line, sizeof(binary_line), "%s\t%s\t%s\t%s\n", side, products[p], before, after);
            if (!write_data(binaries_path, binary_line, strlen(binary_line), true))
            {
                fail("can't record binary identity");
            }
            char directory[PATH_MAX];
            format_text(directory, sizeof(directory), "%s/%s/%s", output, side, products[p]);
            if (!make_directories(directory))
            {
                fail("can't create product capture directory");
            }
            char program_target[PATH_MAX];
            format_text(program_target, sizeof(program_target), "%s/program", directory);
            if (unlink(program_object) != 0 && errno != ENOENT)
            {
                fail("can't clear program object output");
            }
            if (unlink(invalid_object) != 0 && errno != ENOENT)
            {
                fail("can't clear invalid object output");
            }
            char link_output[PATH_MAX];
            format_text(link_output, sizeof(link_output), "%s/program", work_directory);
            char* link_command[] = { compiler, "link-foreign", "-static", "-e", "_start", "-o", link_output, program_object, NULL };
            capture_case(directory, side, products[p], "link", link_command);
            if (!copy_file(link_output, program_target))
            {
                fail("can't keep linked program");
            }
            char invalid_output[PATH_MAX];
            format_text(invalid_output, sizeof(invalid_output), "%s/invalid", work_directory);
            char* invalid_command[] = { compiler, "link-foreign", "-static", "-e", "_start", "-o", invalid_output, invalid_object, NULL };
            capture_case(directory, side, products[p], "invalid", invalid_command);
            char* run_command_arguments[] = { link_output, NULL };
            capture_case(directory, side, products[p], "run", run_command_arguments);
        }
    }
    const char* preparation_seconds = getenv("BUSTER_REFERENCE_PREPARATION_SECONDS");
    if (preparation_seconds == NULL || preparation_seconds[0] == 0)
    {
        preparation_seconds = "unknown";
    }
    char costs[PATH_MAX];
    format_text(costs, sizeof(costs), "%s/native-costs.tsv", output);
    char* costs_text = format_alloc(
        "native_qualification_seconds\t%lld\nreference_preparation_seconds\t%s\nlock_occupation_seconds\tunknown\n",
        monotonic_seconds() - started, preparation_seconds);
    if (costs_text == NULL || !write_data(costs, costs_text, strlen(costs_text), false))
    {
        free(costs_text);
        fail("can't write native costs");
    }
    free(costs_text);
    inventory(output, false);
    validate_records(output);
    if (!remove_tree(work_directory))
    {
        fail("can't clean qualification work directory");
    }
    work_directory[0] = 0;
    char state_path[PATH_MAX];
    format_text(state_path, sizeof(state_path), "%s/state.tsv", output);
    const char* complete_text = "format\tbuster-zen5-qualification-v3\nstatus\tcomplete\n";
    if (!write_data(state_path, complete_text, strlen(complete_text), false))
    {
        fail("can't write complete state");
    }
    char* manifest = manifest_text(output);
    char manifest_path[PATH_MAX];
    format_text(manifest_path, sizeof(manifest_path), "%s/files.sha256", output);
    if (!write_data(manifest_path, manifest, strlen(manifest), false))
    {
        free(manifest);
        fail("can't write capture manifest");
    }
    free(manifest);
    char digest[65];
    const char* github_output = getenv("GITHUB_OUTPUT");
    if (!sha256_file(manifest_path, digest) || github_output == NULL || github_output[0] == 0)
    {
        fail("can't publish capture digest");
    }
    char output_line[100];
    format_text(output_line, sizeof(output_line), "capture_digest=%s\n", digest);
    if (!write_data(github_output, output_line, strlen(output_line), true))
    {
        fail("can't append capture digest");
    }
    capture_directory[0] = 0;
}

static void report_capture(const char* output_argument)
{
    const char* digest = getenv("BUSTER_QUALIFICATION_DIGEST");
    if (digest == NULL || !valid_hex64(digest))
    {
        fail("independent successful capture digest is required");
    }
    char output[PATH_MAX];
    if (realpath(output_argument, output) == NULL)
    {
        fail("can't resolve capture directory");
    }
    char seal_path[PATH_MAX];
    format_text(seal_path, sizeof(seal_path), "%s/files.sha256", output);
    struct stat seal_info;
    if (lstat(seal_path, &seal_info) != 0 || !S_ISREG(seal_info.st_mode))
    {
        fail("capture seal is missing");
    }
    char digest_check[65];
    if (!sha256_file(seal_path, digest_check) || strcmp(digest_check, digest) != 0)
    {
        fail("capture seal differs from successful job output");
    }
    const char* runner_temp = getenv("RUNNER_TEMP");
    if (runner_temp == NULL || runner_temp[0] == 0)
    {
        runner_temp = getenv("TMPDIR");
    }
    if (runner_temp == NULL || runner_temp[0] == 0)
    {
        runner_temp = "/tmp";
    }
    format_text(work_directory, sizeof(work_directory), "%s/zen5-report.XXXXXX", runner_temp);
    if (mkdtemp(work_directory) == NULL)
    {
        fail("can't create report work directory");
    }
    char tool[PATH_MAX];
    format_text(tool, sizeof(tool), "%s/measurement-bundle", work_directory);
    compile_tool("measurement-bundle.c", tool);
    char identity_path[PATH_MAX];
    format_text(identity_path, sizeof(identity_path), "%s/identity.tsv", output);
    char* verify_arguments[] = { tool, "verify-identity", identity_path, NULL };
    int verify_status = run_quiet(verify_arguments, NULL);
    if (verify_status != 0)
    {
        quit(verify_status);
    }
    shape(output);
    inventory(output, true);
    char* manifest = manifest_text(output);
    size_t seal_length = 0;
    char* seal = read_file_data(seal_path, &seal_length);
    if (manifest == NULL || seal == NULL || seal_length != strlen(manifest) || memcmp(manifest, seal, seal_length) != 0)
    {
        free(manifest);
        free(seal);
        fail("capture contents do not match the independent seal");
    }
    free(manifest);
    free(seal);
    char* complete_line = format_alloc("format\tbuster-zen5-qualification-v3\nstatus\tcomplete\n");
    size_t state_length = 0;
    char* state = read_file_data(format_alloc("%s/state.tsv", output), &state_length);
    if (complete_line == NULL || state == NULL || state_length != strlen(complete_line) ||
        memcmp(state, complete_line, state_length) != 0)
    {
        free(complete_line);
        free(state);
        fail("incomplete qualification capture");
    }
    free(complete_line);
    free(state);
    validate_records(output);
    char review[PATH_MAX];
    format_text(review, sizeof(review), "%s.report", output);
    struct stat review_info;
    if (lstat(review, &review_info) == 0 && S_ISLNK(review_info.st_mode))
    {
        fail("review destination is a link");
    }
    if (!make_directories(review))
    {
        fail("can't create review directory");
    }
    int status = 0;
    static const char* const products[] = { "reference", "prepared" };
    for (int s = 0; s < sides_count; s += 1)
    {
        const char* side = side_names[s];
        for (size_t c = 0; c < BUSTER_QUALIFY_CASES; c += 1)
        {
            static const char* const suffixes[] = { "stdout", "stderr" };
            for (size_t x = 0; x < 2; x += 1)
            {
                char reference[PATH_MAX];
                char prepared[PATH_MAX];
                format_text(reference, sizeof(reference), "%s/%s/%s/%s.%s", output, side, products[0], qualify_cases[c], suffixes[x]);
                format_text(prepared, sizeof(prepared), "%s/%s/%s/%s.%s", output, side, products[1], qualify_cases[c], suffixes[x]);
                if (!same_bytes(reference, prepared))
                {
                    printf("difference\t%s/%s.%s\n", side, qualify_cases[c], suffixes[x]);
                    status = 1;
                }
            }
        }
        char reference_program[PATH_MAX];
        char prepared_program[PATH_MAX];
        format_text(reference_program, sizeof(reference_program), "%s/%s/reference/program", output, side);
        format_text(prepared_program, sizeof(prepared_program), "%s/%s/prepared/program", output, side);
        if (!same_bytes(reference_program, prepared_program))
        {
            printf("difference\t%s/program\n", side);
            status = 1;
        }
        static const char* const diff_fields[] = { "flags", "target" };
        for (size_t d = 0; d < 2; d += 1)
        {
            char reference_path[PATH_MAX];
            char producer_path[PATH_MAX];
            char diff_path[PATH_MAX];
            format_text(reference_path, sizeof(reference_path), "%s/reference-%s-%s", output, side, diff_fields[d]);
            format_text(producer_path, sizeof(producer_path), "%s/producer-records/%s-%s", output, side, diff_fields[d]);
            format_text(diff_path, sizeof(diff_path), "%s/%s-%s.diff", review, side, diff_fields[d]);
            char* diff_arguments[] = { "diff", "-u", reference_path, producer_path, NULL };
            int diff_status = run_command(diff_arguments, NULL, diff_path, NULL);
            if (diff_status != 0 && diff_status != 1)
            {
                quit(diff_status);
            }
        }
    }
    fflush(stdout);
    printf("capture_verified\t1\nbehavior_equivalent\t%s\nproduction_switch\tnot-authorized-by-this-report\n",
           status == 0 ? "1" : "0");
    char preparation[PATH_MAX];
    char verification[PATH_MAX];
    char costs[PATH_MAX];
    format_text(preparation, sizeof(preparation), "%s/preparation.tsv", output);
    format_text(verification, sizeof(verification), "%s/verification.tsv", output);
    format_text(costs, sizeof(costs), "%s/native-costs.tsv", output);
    size_t length = 0;
    char* data = read_file_data(preparation, &length);
    if (data != NULL)
    {
        fwrite(data, 1, length, stdout);
    }
    free(data);
    data = read_file_data(verification, &length);
    if (data != NULL)
    {
        fwrite(data, 1, length, stdout);
    }
    free(data);
    data = read_file_data(costs, &length);
    if (data != NULL)
    {
        fwrite(data, 1, length, stdout);
    }
    free(data);
    fflush(stdout);
    if (!remove_tree(work_directory))
    {
        fail("can't clean report work directory");
    }
    work_directory[0] = 0;
    if (status != 0)
    {
        quit(status);
    }
}

static void handle_signal(int number)
{
    caught_signal = number;
    pid_t group = (pid_t)active_group;
    if (group > 0)
    {
        (void)kill(-group, SIGTERM);
    }
}

static void cleanup_all(void)
{
    if (work_directory[0] != 0)
    {
        (void)remove_tree(work_directory);
        work_directory[0] = 0;
    }
    if (finish_status != 0 && capture_directory[0] != 0)
    {
        char state[PATH_MAX];
        format_text(state, sizeof(state), "%s/state.tsv", capture_directory);
        const char* partial_text = "format\tbuster-zen5-qualification-v3\nstatus\tpartial\n";
        (void)write_data(state, partial_text, strlen(partial_text), false);
        char seal[PATH_MAX];
        format_text(seal, sizeof(seal), "%s/files.sha256", capture_directory);
        (void)unlink(seal);
    }
}

static void resolve_root(void)
{
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    char candidate[PATH_MAX];
    bool found = false;
    if (configured != NULL && configured[0] != 0)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/zen5-capabilities.c", configured);
        if (regular_file(candidate))
        {
            format_text(repo_root, sizeof(repo_root), "%s", configured);
            found = true;
        }
    }
    if (!found)
    {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) != NULL)
        {
            format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/zen5-capabilities.c", cwd);
            if (regular_file(candidate))
            {
                format_text(repo_root, sizeof(repo_root), "%s", cwd);
                found = true;
            }
        }
    }
    if (!found)
    {
        fail("can't find the source tree; run from the checkout or set BUSTER_SOURCE_ROOT");
    }
}

int main(int argc, char** argv)
{
    resolve_root();
    struct sigaction action = { 0 };
    action.sa_handler = handle_signal;
    (void)sigemptyset(&action.sa_mask);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
    (void)atexit(cleanup_all);
    int result = 2;
    const char* command = argc >= 2 ? argv[1] : "";
    if (strcmp(command, "capture") == 0 && argc == 4)
    {
        capture_bundle(argv[2], argv[3]);
        result = 0;
    }
    else if (strcmp(command, "report") == 0 && argc == 3)
    {
        report_capture(argv[2]);
        result = 0;
    }
    else
    {
        fputs("usage: zen5-qualify capture BUNDLE OUTPUT | report OUTPUT\n", stderr);
        result = 2;
    }
    finish_status = result;
    return result;
}
