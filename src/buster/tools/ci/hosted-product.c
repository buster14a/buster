// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A hosted correctness row's compiler, built once for the row's shards (#2032; docs/ci.md, "Shared row products"):
// build, ownership, pack, install and toolchain-digest over the explicit vector target.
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
#include <sys/utsname.h>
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

#define BUSTER_PRODUCT_NAME_LIMIT 128
#define BUSTER_PRODUCT_PATH_LIMIT 4096
#define BUSTER_PRODUCT_FORMAT "buster-hosted-product 1"
#define BUSTER_PRODUCT_OWNERSHIP_HEADING "== Check unity fixture ownership without rebuilding"

typedef struct ProductText ProductText;
struct ProductText
{
    char* data;
    size_t length;
};

typedef struct TreeEntries TreeEntries;
struct TreeEntries
{
    char** files;
    size_t file_count;
    size_t file_capacity;
    char** links;
    size_t link_count;
    size_t link_capacity;
};

typedef struct PathStack PathStack;
struct PathStack
{
    char** items;
    size_t count;
    size_t capacity;
};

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

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("hosted-product: path or command too long\n", stderr);
        exit(1);
    }
}

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("::error title=Shared compiler product::", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void summary(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-product: ", stdout);
    vprintf(format, arguments);
    fputc('\n', stdout);
    fflush(stdout);
    va_end(arguments);
    const char* target = getenv("GITHUB_STEP_SUMMARY");
    if (target != NULL && target[0] != 0)
    {
        FILE* file = fopen(target, "a");
        if (file != NULL)
        {
            fputs("- ", file);
            va_list copy;
            va_start(copy, format);
            vfprintf(file, format, copy);
            va_end(copy);
            fputc('\n', file);
            fclose(file);
        }
    }
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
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

static bool executable_file(const char* path)
{
    return access(path, X_OK) == 0;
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

static bool move_file(const char* source, const char* destination)
{
    bool ok = rename(source, destination) == 0;
    if (!ok && errno == EXDEV)
    {
        ok = copy_file(source, destination) && unlink(source) == 0;
    }
    return ok;
}

static int run_process(char** arguments, const char* cwd, const char* stdin_path, const char* stdout_path, const char* stderr_path)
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
        result = wait_child(child);
    }
    return result;
}

static int run_simple(char** arguments)
{
    return run_process(arguments, NULL, NULL, NULL, NULL);
}

static char* capture_command(char** arguments, const char* cwd, const char* stdin_path, int stderr_mode, int* status_out, size_t* length_out)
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

static void trim_newlines(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
        text[*length] = 0;
    }
}

static char* capture_line(char** arguments, int* status_out)
{
    int status = 1;
    size_t length = 0;
    char* output = capture_command(arguments, NULL, NULL, 1, &status, &length);
    if (output != NULL)
    {
        trim_newlines(output, &length);
        char* newline = strchr(output, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return output;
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

static bool string_list_append(char*** items, size_t* count, size_t* capacity, const char* text)
{
    bool ok = true;
    if (*count == *capacity)
    {
        size_t next = *capacity == 0 ? 16 : *capacity * 2;
        char** grown = realloc(*items, next * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            *items = grown;
            *capacity = next;
        }
    }
    if (ok)
    {
        (*items)[*count] = strdup(text);
        ok = (*items)[*count] != NULL;
        if (ok)
        {
            *count += 1;
        }
    }
    return ok;
}

static void free_string_list(char** items, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(items[i]);
    }
    free(items);
}

static int compare_strings(const void* left, const void* right)
{
    const char* const* a = left;
    const char* const* b = right;
    return strcmp(*a, *b);
}

static void sort_strings(char** items, size_t count)
{
    qsort(items, count, sizeof(char*), compare_strings);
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
            free_string_list(lines, count);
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

static bool sort_file_lines(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_file_data(source, &length);
    bool ok = data != NULL;
    size_t count = 0;
    char** lines = ok ? split_lines(data, length, &count) : NULL;
    if (ok)
    {
        sort_strings(lines, count);
        ok = write_lines(destination, lines, count);
    }
    free_string_list(lines, count);
    free(data);
    return ok;
}

static bool stack_push(PathStack* stack, const char* path)
{
    bool ok = string_list_append(&stack->items, &stack->count, &stack->capacity, path);
    return ok;
}

static bool stack_pop(PathStack* stack, char** out)
{
    bool ok = stack->count > 0;
    if (ok)
    {
        stack->count -= 1;
        *out = stack->items[stack->count];
        stack->items[stack->count] = NULL;
    }
    return ok;
}

static void free_stack(PathStack* stack)
{
    free_string_list(stack->items, stack->count);
    stack->items = NULL;
    stack->count = 0;
    stack->capacity = 0;
}

static char* dot_relative_path(const char* root, const char* full)
{
    size_t root_length = strlen(root);
    while (root_length > 1 && root[root_length - 1] == '/')
    {
        root_length -= 1;
    }
    const char* remainder = full + root_length;
    while (*remainder == '/')
    {
        remainder += 1;
    }
    return format_alloc("./%s", remainder);
}

static bool collect_tree(const char* root, TreeEntries* entries, bool reject_special)
{
    bool ok = true;
    PathStack stack = { 0 };
    ok = stack_push(&stack, root);
    while (ok && stack.count > 0)
    {
        char* current = NULL;
        if (!stack_pop(&stack, &current))
        {
            ok = false;
        }
        if (ok)
        {
            struct stat info;
            ok = lstat(current, &info) == 0;
            if (ok && S_ISDIR(info.st_mode))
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
            else if (ok && S_ISLNK(info.st_mode))
            {
                char target[PATH_MAX];
                ssize_t length = readlink(current, target, sizeof(target) - 1);
                ok = length >= 0;
                if (ok)
                {
                    target[length] = 0;
                    char* relative = dot_relative_path(root, current);
                    char* line = relative != NULL ? format_alloc("link\t%s\t%s", relative, target) : NULL;
                    ok = line != NULL && string_list_append(&entries->links, &entries->link_count, &entries->link_capacity, line);
                    free(line);
                    free(relative);
                }
            }
            else if (ok && S_ISREG(info.st_mode))
            {
                char* relative = dot_relative_path(root, current);
                ok = relative != NULL && string_list_append(&entries->files, &entries->file_count, &entries->file_capacity, relative);
                free(relative);
            }
            else if (ok && reject_special)
            {
                fprintf(stderr, "hosted-product: %s has entries that are neither files, links nor directories\n", root);
                ok = false;
            }
            free(current);
        }
    }
    free_stack(&stack);
    return ok;
}

static void free_tree_entries(TreeEntries* entries)
{
    free_string_list(entries->files, entries->file_count);
    free_string_list(entries->links, entries->link_count);
    entries->files = NULL;
    entries->links = NULL;
    entries->file_count = 0;
    entries->link_count = 0;
    entries->file_capacity = 0;
    entries->link_capacity = 0;
}

static bool hash_paths_parallel(const char* root, char** relative_paths, size_t count, char hashes[][65])
{
    bool ok = true;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    size_t workers = count > 16 && online > 1 ? (size_t)online : 1;
    if (workers > count)
    {
        workers = count;
    }
    if (workers > 64)
    {
        workers = 64;
    }
    if (workers <= 1)
    {
        for (size_t i = 0; ok && i < count; i += 1)
        {
            char full[PATH_MAX];
            format_text(full, sizeof(full), "%s/%s", root, relative_paths[i][0] == '.' && relative_paths[i][1] == '/' ? relative_paths[i] + 2 : relative_paths[i]);
            ok = sha256_file(full, hashes[i]);
        }
    }
    else
    {
        int descriptors[64];
        bool ready = true;
        for (size_t i = 0; i < workers && ready; i += 1)
        {
            char temporary[] = "/tmp/hosted-product-hashes.XXXXXX";
            descriptors[i] = mkstemp(temporary);
            ready = descriptors[i] >= 0;
            if (ready)
            {
                (void)unlink(temporary);
            }
        }
        size_t starts[65];
        size_t ends[65];
        for (size_t i = 0; i < workers; i += 1)
        {
            starts[i] = count * i / workers;
            ends[i] = count * (i + 1) / workers;
        }
        pid_t children[64];
        for (size_t i = 0; ready && i < workers; i += 1)
        {
            pid_t child = fork();
            if (child == 0)
            {
                bool worker_ok = true;
                for (size_t index = starts[i]; worker_ok && index < ends[i]; index += 1)
                {
                    char full[PATH_MAX];
                    format_text(full, sizeof(full), "%s/%s", root, relative_paths[index][0] == '.' && relative_paths[index][1] == '/' ? relative_paths[index] + 2 : relative_paths[index]);
                    char hex[65];
                    worker_ok = sha256_file(full, hex);
                    if (worker_ok)
                    {
                        char record[65];
                        memcpy(record, hex, 64);
                        record[64] = '\n';
                        size_t offset = 0;
                        while (worker_ok && offset < 65)
                        {
                            ssize_t written = write(descriptors[i], record + offset, 65 - offset);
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
                                worker_ok = false;
                            }
                        }
                    }
                }
                _exit(worker_ok ? 0 : 1);
            }
            children[i] = child;
            ready = child >= 0;
        }
        for (size_t i = 0; ready && i < workers; i += 1)
        {
            int status = wait_child(children[i]);
            if (status != 0)
            {
                ok = false;
            }
        }
        for (size_t i = 0; i < workers && ready; i += 1)
        {
            (void)lseek(descriptors[i], 0, SEEK_SET);
            size_t expected = (ends[i] - starts[i]) * 65;
            char* buffer = malloc(expected + 1);
            bool read_ok = buffer != NULL;
            size_t got = 0;
            while (read_ok && got < expected)
            {
                ssize_t count_read = read(descriptors[i], buffer + got, expected - got);
                if (count_read > 0)
                {
                    got += (size_t)count_read;
                }
                else if (count_read < 0 && errno == EINTR)
                {
                    continue;
                }
                else
                {
                    read_ok = false;
                }
            }
            if (read_ok && got == expected && ok)
            {
                for (size_t index = starts[i]; index < ends[i]; index += 1)
                {
                    memcpy(hashes[index], buffer + (index - starts[i]) * 65, 64);
                    hashes[index][64] = 0;
                }
            }
            else if (got != expected)
            {
                ok = false;
            }
            free(buffer);
        }
        for (size_t i = 0; i < workers && ready; i += 1)
        {
            close(descriptors[i]);
        }
        if (!ready)
        {
            ok = false;
        }
    }
    return ok;
}

static bool tree_digest(const char* root, char hex[65])
{
    TreeEntries entries = { 0 };
    bool ok = collect_tree(root, &entries, true);
    if (ok)
    {
        sort_strings(entries.links, entries.link_count);
        sort_strings(entries.files, entries.file_count);
        char (*hashes)[65] = calloc(entries.file_count == 0 ? 1 : entries.file_count, 65);
        ok = hashes != NULL && hash_paths_parallel(root, entries.files, entries.file_count, hashes);
        if (ok)
        {
            PerfSha256 hash = perf_sha256_start();
            for (size_t i = 0; ok && i < entries.link_count; i += 1)
            {
                char* line = format_alloc("%s\n", entries.links[i]);
                ok = line != NULL && perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)line, .size = strlen(line) });
                free(line);
            }
            for (size_t i = 0; ok && i < entries.file_count; i += 1)
            {
                char* line = format_alloc("%s  %s\n", hashes[i], entries.files[i]);
                ok = line != NULL && perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)line, .size = strlen(line) });
                free(line);
            }
            if (ok)
            {
                perf_sha256_finish(&hash, hex);
            }
        }
        free(hashes);
    }
    free_tree_entries(&entries);
    return ok;
}

static long long monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool timed_tree_digest(const char* root, char hex[65])
{
    long long start = monotonic_ms();
    bool ok = tree_digest(root, hex);
    long long elapsed = monotonic_ms() - start;
    const char* base = strrchr(root, '/');
    base = base != NULL ? base + 1 : root;
    fprintf(stderr, "hosted-product: tree_digest %s took %lld ms\n", base, elapsed);
    return ok;
}

static bool find_program(const char* name, char* out, size_t capacity)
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
            if (written > 0 && (size_t)written < sizeof(candidate) && access(candidate, X_OK) == 0)
            {
                format_text(out, capacity, "%s", candidate);
                found = true;
            }
            if (colon == NULL)
            {
                break;
            }
            at = colon + 1;
        }
    }
    return found;
}

static bool toolchain_root(char* root, size_t capacity)
{
    char clang[PATH_MAX];
    bool ok = find_program("clang", clang, sizeof(clang));
    char resolved[PATH_MAX];
    if (ok)
    {
        ok = realpath(clang, resolved) != NULL;
    }
    char candidate[PATH_MAX];
    if (ok)
    {
        char directory[PATH_MAX];
        format_text(directory, sizeof(directory), "%s", resolved);
        char* slash = strrchr(directory, '/');
        ok = slash != NULL;
        if (ok)
        {
            *slash = 0;
            format_text(candidate, sizeof(candidate), "%s/../..", directory);
            ok = realpath(candidate, resolved) != NULL;
        }
    }
    if (ok)
    {
        char lock[PATH_MAX];
        format_text(lock, sizeof(lock), "%s/hosted-tools.lock", resolved);
        struct stat info;
        ok = stat(lock, &info) == 0 && S_ISREG(info.st_mode);
        if (ok)
        {
            format_text(root, capacity, "%s", resolved);
        }
        else
        {
            die("the clang on PATH (%s) is not the hosted toolchain's installation", resolved);
        }
    }
    else
    {
        die("clang isn't on PATH");
    }
    return ok;
}

static void portable(void)
{
    const char* arch = getenv("BUSTER_HOST_ARCH");
    if (arch == NULL || arch[0] == 0)
    {
        arch = "native";
    }
    if (strcmp(arch, "vector") == 0)
    {
        const char* probe = getenv("BUSTER_VECTOR_PROBE");
        if (probe == NULL || probe[0] == 0 || access(probe, X_OK) != 0)
        {
            die("a vector product needs this runner's probe (BUSTER_VECTOR_PROBE), which the vector row's draw builds: '%s'",
                probe != NULL ? probe : "");
        }
        char* arguments[] = { (char*)probe, NULL };
        int status = 1;
        size_t length = 0;
        char* answers = capture_command(arguments, NULL, NULL, 2, &status, &length);
        trim_newlines(answers != NULL ? answers : (char*)"", &length);
        bool qualifies = status == 0 && answers != NULL && length > 0;
        size_t offset = 0;
        while (qualifies && offset < length)
        {
            size_t end = offset;
            while (end < length && answers[end] != '\n')
            {
                end += 1;
            }
            size_t line_length = end - offset;
            bool ends_yes = line_length >= 4 && memcmp(answers + end - 4, "\tyes", 4) == 0;
            if (!ends_yes)
            {
                qualifies = false;
            }
            offset = end + 1;
        }
        if (!qualifies)
        {
            if (answers != NULL && length > 0)
            {
                fwrite(answers, 1, length, stderr);
                fputc('\n', stderr);
            }
            else if (answers != NULL)
            {
                fputc('\n', stderr);
            }
            free(answers);
            die("this runner's CPU doesn't run the vector target (its probe: status %d), so it can't run or pack a vector product", status);
        }
        free(answers);
    }
    else
    {
        die("only the explicit vector target is shared between runners; BUSTER_HOST_ARCH=%s is built on each item's own runner (#2032, #2924)",
            arch);
    }
}

static char* cpu_model(void)
{
    size_t length = 0;
    char* data = read_file_data("/proc/cpuinfo", &length);
    char* result = NULL;
    size_t offset = 0;
    while (result == NULL && data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        const char* marker = "model name";
        size_t marker_length = strlen(marker);
        if (end - offset >= marker_length && memcmp(data + offset, marker, marker_length) == 0)
        {
            size_t at = offset + marker_length;
            while (at < end && (data[at] == ' ' || data[at] == '\t'))
            {
                at += 1;
            }
            if (at < end && data[at] == ':')
            {
                at += 1;
                while (at < end && (data[at] == ' ' || data[at] == '\t'))
                {
                    at += 1;
                }
                result = format_alloc("%.*s", (int)(end - at), data + at);
            }
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    return result != NULL ? result : format_alloc("%s", "unknown");
}

static long long cpu_count(void)
{
    long count = sysconf(_SC_NPROCESSORS_ONLN);
    return count > 0 ? count : 1;
}

static void identity(const char* product, const char* out)
{
    if (!make_directories(out))
    {
        die("can't make identity directory %s", out);
    }
    char* git_diff[] = { "git", "diff", "--quiet", "HEAD", "--", NULL };
    if (run_simple(git_diff) != 0)
    {
        die("the checkout's tracked files differ from its commit");
    }
    int status = 1;
    char* revision = capture_line((char*[]){ "git", "rev-parse", "HEAD", NULL }, &status);
    if (status != 0 || revision == NULL)
    {
        free(revision);
        die("can't read HEAD's revision");
    }
    char* tree = capture_line((char*[]){ "git", "rev-parse", "HEAD^{tree}", NULL }, &status);
    if (status != 0 || tree == NULL)
    {
        free(revision);
        free(tree);
        die("can't read HEAD's tree");
    }
    size_t flags_length = 0;
    int flags_status = 1;
    char* flags_output = capture_command((char*[]){ "./build.sh", "print-host-flags", NULL }, NULL, NULL, 0, &flags_status, &flags_length);
    bool flags_ok = flags_status == 0 && flags_output != NULL;
    char** host_flags = NULL;
    size_t flag_count = 0;
    size_t flag_capacity = 0;
    if (flags_ok)
    {
        size_t offset = 0;
        while (flags_ok && offset < flags_length)
        {
            size_t end = offset;
            while (end < flags_length && flags_output[end] != 0)
            {
                end += 1;
            }
            bool trailing = end == flags_length && end > offset;
            if (end > offset || !trailing)
            {
                char* flag = format_alloc("%.*s", (int)(end - offset), flags_output + offset);
                flags_ok = flag != NULL && string_list_append(&host_flags, &flag_count, &flag_capacity, flag);
                free(flag);
            }
            offset = end < flags_length ? end + 1 : end;
            if (end == flags_length)
            {
                break;
            }
        }
    }
    if (!flags_ok || flag_count == 0)
    {
        free(flags_output);
        free(revision);
        free(tree);
        die("build.sh gave no host target's flags");
    }
    char* joined_flags = format_alloc("");
    for (size_t i = 0; i < flag_count; i += 1)
    {
        char* next = format_alloc("%s%s%s", joined_flags, i == 0 ? "" : " ", host_flags[i]);
        free(joined_flags);
        joined_flags = next;
    }
    char root[PATH_MAX];
    (void)toolchain_root(root, sizeof(root));
    char toolchain[65];
    if (!timed_tree_digest(root, toolchain))
    {
        die("can't digest the hosted toolchain");
    }
    const char* repository = getenv("GITHUB_REPOSITORY_ID");
    const char* run = getenv("GITHUB_RUN_ID");
    if (repository == NULL || repository[0] == 0 || run == NULL || run[0] == 0)
    {
        die("GITHUB_REPOSITORY_ID and GITHUB_RUN_ID are required");
    }
    const char* arch = getenv("BUSTER_HOST_ARCH");
    if (arch == NULL || arch[0] == 0)
    {
        arch = "native";
    }
    const char* sanitizer = getenv("BUSTER_SANITIZER");
    if (sanitizer == NULL || sanitizer[0] == 0)
    {
        sanitizer = "none";
    }
    const char* optimization = getenv("BUSTER_SANITIZER_OPTIMIZATION");
    if (optimization == NULL || optimization[0] == 0)
    {
        optimization = "3";
    }
    char* summary_text = format_alloc(
        "format\t%s\nrepository\t%s\nrun\t%s\nrevision\t%s\ntree\t%s\nrow\t%s %s O%s\nhost-flags\t%s\ntoolchain\t%s\n",
        BUSTER_PRODUCT_FORMAT, repository, run, revision, tree, arch, sanitizer, optimization, joined_flags, toolchain);
    char summary_path[PATH_MAX];
    format_text(summary_path, sizeof(summary_path), "%s/summary", out);
    if (summary_text == NULL || !write_data(summary_path, summary_text, strlen(summary_text), false))
    {
        free(summary_text);
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("can't write the product identity");
    }
    free(summary_text);
    char log_path[PATH_MAX];
    format_text(log_path, sizeof(log_path), "%s/.configure.log", out);
    char* configure[] = { "./build.sh", "configure", NULL };
    if (run_process(configure, NULL, NULL, NULL, log_path) != 0)
    {
        size_t log_length = 0;
        char* log_data = read_file_data(log_path, &log_length);
        if (log_data != NULL)
        {
            fwrite(log_data, 1, log_length, stderr);
        }
        free(log_data);
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("build.sh couldn't configure this row's tree");
    }
    (void)unlink(log_path);
    char* target_path = capture_line((char*[]){ "./build.sh", "print-output", "--config", "Release", NULL }, &status);
    if (status != 0 || target_path == NULL)
    {
        free(target_path);
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("build.sh didn't print Release's output");
    }
    char* slash = strrchr(target_path, '/');
    if (slash != NULL)
    {
        *slash = 0;
        slash = strrchr(target_path, '/');
        if (slash != NULL)
        {
            *slash = 0;
        }
    }
    char stamp[PATH_MAX];
    format_text(stamp, sizeof(stamp), "%s/build.sh.configuration", target_path);
    char configuration_path[PATH_MAX];
    format_text(configuration_path, sizeof(configuration_path), "%s/configuration", out);
    if (!copy_file(stamp, configuration_path))
    {
        free(target_path);
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("can't copy the configuration record");
    }
    free(target_path);
    const char* commands[][3] = {
        { "print-compile-flags", "--config", "compile-flags" },
        { "print-sanitizer-flags", "Release", "sanitizer-flags" },
        { "print-sources", "Release", "sources" },
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i += 1)
    {
        char* arguments_with_config[] = { "./build.sh", (char*)commands[i][0], "--config", "Release", NULL };
        char* arguments_plain[] = { "./build.sh", (char*)commands[i][0], NULL };
        char** arguments = i == 0 ? arguments_with_config : arguments_plain;
        size_t length = 0;
        char* output = capture_command(arguments, NULL, NULL, 0, &status, &length);
        bool ok = status == 0 && output != NULL;
        char* converted = ok ? malloc(length + 1) : NULL;
        ok = ok && converted != NULL;
        if (ok)
        {
            for (size_t j = 0; j < length; j += 1)
            {
                converted[j] = output[j] == 0 ? '\n' : output[j];
            }
            converted[length] = 0;
            char path[PATH_MAX];
            format_text(path, sizeof(path), "%s/%s", out, commands[i][2]);
            ok = write_data(path, converted, length, false);
        }
        free(converted);
        free(output);
        if (!ok)
        {
            free(joined_flags);
            free_string_list(host_flags, flag_count);
            free(flags_output);
            free(revision);
            free(tree);
            die("build.sh didn't describe its %s", commands[i][2]);
        }
    }
    char target_macros_path[PATH_MAX];
    char target_path_out[PATH_MAX];
    format_text(target_macros_path, sizeof(target_macros_path), "%s/.target", out);
    format_text(target_path_out, sizeof(target_path_out), "%s/target", out);
    size_t argument_count = 7 + flag_count + 20;
    char** clang_arguments = calloc(argument_count, sizeof(char*));
    size_t index = 0;
    if (clang_arguments != NULL)
    {
        clang_arguments[index++] = "clang";
        for (size_t i = 0; i < flag_count; i += 1)
        {
            clang_arguments[index++] = host_flags[i];
        }
        clang_arguments[index++] = "-Isrc";
        clang_arguments[index++] = "-dM";
        clang_arguments[index++] = "-E";
        clang_arguments[index++] = "-include";
        clang_arguments[index++] = "src/buster/isa.h";
        clang_arguments[index++] = "-x";
        clang_arguments[index++] = "c";
        clang_arguments[index++] = "/dev/null";
        clang_arguments[index] = NULL;
    }
    bool macros_ok = clang_arguments != NULL &&
                     run_process(clang_arguments, NULL, NULL, target_macros_path, NULL) == 0;
    free(clang_arguments);
    if (!macros_ok)
    {
        die("isa.h refuses the %s target (%s)", arch, joined_flags);
    }
    if (!sort_file_lines(target_macros_path, target_path_out))
    {
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("can't sort the target's macros");
    }
    (void)unlink(target_macros_path);
    if (strcmp(arch, "vector") == 0)
    {
        const char* probe = getenv("BUSTER_VECTOR_PROBE");
        if (probe == NULL || probe[0] == 0)
        {
            die("a vector product needs this runner's probe");
        }
        char probe_path[PATH_MAX];
        format_text(probe_path, sizeof(probe_path), "%s/probe", out);
        char* probe_arguments[] = { (char*)probe, NULL };
        if (run_process(probe_arguments, NULL, NULL, probe_path, NULL) != 0)
        {
            free(joined_flags);
            free_string_list(host_flags, flag_count);
            free(flags_output);
            free(revision);
            free(tree);
            die("the vector probe failed");
        }
    }
    char libraries_path[PATH_MAX];
    format_text(libraries_path, sizeof(libraries_path), "%s/libraries", out);
    if (!write_data(libraries_path, "", 0, false))
    {
        die("can't create the libraries record");
    }
    char bin_directory[PATH_MAX];
    format_text(bin_directory, sizeof(bin_directory), "%s/bin", product);
    DIR* directory = opendir(bin_directory);
    bool libraries_ok = directory != NULL;
    if (directory != NULL)
    {
        char** names = NULL;
        size_t name_count = 0;
        size_t name_capacity = 0;
        struct dirent* entry = NULL;
        while (libraries_ok && (entry = readdir(directory)) != NULL)
        {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            {
                continue;
            }
            libraries_ok = string_list_append(&names, &name_count, &name_capacity, entry->d_name);
        }
        closedir(directory);
        sort_strings(names, name_count);
        for (size_t i = 0; libraries_ok && i < name_count; i += 1)
        {
            char executable[PATH_MAX];
            format_text(executable, sizeof(executable), "%s/%s", bin_directory, names[i]);
            char* header = format_alloc("%s:\n", names[i]);
            libraries_ok = header != NULL && write_data(libraries_path, header, strlen(header), true);
            free(header);
            int ldd_status = 1;
            size_t ldd_length = 0;
            char* ldd_output = libraries_ok
                                   ? capture_command((char*[]){ "ldd", executable, NULL }, NULL, NULL, 2, &ldd_status, &ldd_length)
                                   : NULL;
            if (ldd_output != NULL)
            {
                size_t ldd_lines = 0;
                char** lines = split_lines(ldd_output, ldd_length, &ldd_lines);
                for (size_t j = 0; j < ldd_lines; j += 1)
                {
                    size_t line_length = strlen(lines[j]);
                    if (line_length > 6 && lines[j][line_length - 1] == ')')
                    {
                        char* marker = NULL;
                        for (char* search = lines[j]; (search = strstr(search, " (0x")) != NULL; search += 1)
                        {
                            marker = search;
                        }
                        if (marker != NULL)
                        {
                            bool digits = false;
                            bool valid = true;
                            for (const char* at = marker + 4; *at != ')' && *at != 0; at += 1)
                            {
                                if (!isxdigit((unsigned char)*at))
                                {
                                    valid = false;
                                }
                                digits = true;
                            }
                            if (valid && digits && *marker == ' ' && strcmp(marker + (strlen(marker) - 1), ")") == 0)
                            {
                                *marker = 0;
                            }
                        }
                    }
                    if (!write_data(libraries_path, lines[j], strlen(lines[j]), true) ||
                        !write_data(libraries_path, "\n", 1, true))
                    {
                        libraries_ok = false;
                    }
                }
                free_string_list(lines, ldd_lines);
            }
            free(ldd_output);
        }
        free_string_list(names, name_count);
    }
    if (!libraries_ok)
    {
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("can't record the product's libraries");
    }
    size_t libraries_length = 0;
    char* libraries = read_file_data(libraries_path, &libraries_length);
    bool has_not_found = libraries != NULL && strstr(libraries, "not found") != NULL;
    if (has_not_found)
    {
        fwrite(libraries, 1, libraries_length, stderr);
        free(libraries);
        free(joined_flags);
        free_string_list(host_flags, flag_count);
        free(flags_output);
        free(revision);
        free(tree);
        die("a product's executable needs a library this runner doesn't have");
    }
    free(libraries);
    free(joined_flags);
    free_string_list(host_flags, flag_count);
    free(flags_output);
    free(revision);
    free(tree);
}

static void provenance(const char* out)
{
    if (!make_directories(out))
    {
        die("can't make provenance directory %s", out);
    }
    char host_path[PATH_MAX];
    char environment_path[PATH_MAX];
    char packages_path[PATH_MAX];
    format_text(host_path, sizeof(host_path), "%s/host", out);
    format_text(environment_path, sizeof(environment_path), "%s/environment", out);
    format_text(packages_path, sizeof(packages_path), "%s/packages", out);
    const char* runner = getenv("RUNNER_NAME");
    if (runner == NULL || runner[0] == 0)
    {
        runner = "unknown";
    }
    char* cpu = cpu_model();
    const char* kernel = "unknown";
    struct utsname system_info;
    if (uname(&system_info) == 0)
    {
        kernel = system_info.release;
    }
    char* host_text = format_alloc("runner\t%s\ncpu\t%s\ncpus\t%lld\nkernel\t%s\n", runner, cpu, cpu_count(), kernel);
    bool ok = host_text != NULL && write_data(host_path, host_text, strlen(host_text), false);
    free(host_text);
    free(cpu);
    const char* image_os = getenv("ImageOS");
    const char* image_version = getenv("ImageVersion");
    if (image_os == NULL || image_os[0] == 0)
    {
        image_os = "unknown";
    }
    if (image_version == NULL || image_version[0] == 0)
    {
        image_version = "unknown";
    }
    int status = 1;
    char* libc = capture_line((char*[]){ "getconf", "GNU_LIBC_VERSION", NULL }, &status);
    if (libc == NULL)
    {
        libc = format_alloc("%s", "unknown");
    }
    char* environment_text = format_alloc("image\t%s %s\nlibc\t%s\n", image_os, image_version, libc);
    ok = ok && environment_text != NULL && write_data(environment_path, environment_text, strlen(environment_text), false);
    free(environment_text);
    free(libc);
    char* query_arguments[] = {
        "dpkg-query", "-W", "-f", "${Package} ${Version}\n",
        "libc6", "libc6-dev", "linux-libc-dev", "binutils", "gcc", "g++", "libstdc++6",
        "libzstd-dev", "libxml2-dev", "zlib1g-dev", NULL
    };
    int query_status = 1;
    size_t query_length = 0;
    char* query_output = capture_command(query_arguments, NULL, NULL, 1, &query_status, &query_length);
    (void)query_status;
    size_t line_count = 0;
    char** lines = query_output != NULL ? split_lines(query_output, query_length, &line_count) : NULL;
    sort_strings(lines, line_count);
    ok = ok && write_lines(packages_path, lines, line_count);
    free_string_list(lines, line_count);
    free(query_output);
    if (!ok)
    {
        die("can't write the provenance record");
    }
}

static bool count_executables(const char* directory, size_t* count_out)
{
    DIR* dir = opendir(directory);
    bool ok = dir != NULL;
    size_t count = 0;
    if (dir != NULL)
    {
        struct dirent* entry = NULL;
        while (ok && (entry = readdir(dir)) != NULL)
        {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            {
                continue;
            }
            char path[PATH_MAX];
            format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
            struct stat info;
            if (lstat(path, &info) == 0 && S_ISREG(info.st_mode) && access(path, X_OK) == 0)
            {
                count += 1;
            }
        }
        closedir(dir);
    }
    if (count_out != NULL)
    {
        *count_out = count;
    }
    return ok;
}

static void build_products(void)
{
    const char* runner_temp = getenv("RUNNER_TEMP");
    const char* github_env = getenv("GITHUB_ENV");
    if (runner_temp == NULL || runner_temp[0] == 0 || github_env == NULL || github_env[0] == 0)
    {
        die("RUNNER_TEMP and GITHUB_ENV are required");
    }
    char* cpu = cpu_model();
    printf("Building on: %s, %lld CPUs\n", cpu, cpu_count());
    fflush(stdout);
    free(cpu);
    char jobs[64];
    format_text(jobs, sizeof(jobs), "%lld", cpu_count());
    char* build_arguments[] = { "./build.sh", "--config", "Release", "--jobs", jobs, NULL };
    int status = run_simple(build_arguments);
    if (status != 0)
    {
        exit(status);
    }
    int output_status = 1;
    char* compiler = capture_line((char*[]){ "./build.sh", "print-output", "--config", "Release", NULL }, &output_status);
    if (output_status != 0 || compiler == NULL || !executable_file(compiler))
    {
        free(compiler);
        die("the build didn't produce its compiler");
    }
    struct stat compiler_info;
    struct stat published_info;
    if (stat(compiler, &compiler_info) != 0 || stat("build/compiler", &published_info) != 0 ||
        compiler_info.st_dev != published_info.st_dev || compiler_info.st_ino != published_info.st_ino)
    {
        free(compiler);
        die("build/compiler isn't the build's compiler");
    }
    char compiler_dir[PATH_MAX];
    format_text(compiler_dir, sizeof(compiler_dir), "%s", compiler);
    char* compiler_slash = strrchr(compiler_dir, '/');
    if (compiler_slash == NULL)
    {
        free(compiler);
        die("build/compiler has no directory");
    }
    *compiler_slash = 0;
    char buster_ld[PATH_MAX];
    format_text(buster_ld, sizeof(buster_ld), "%s/buster-ld", compiler_dir);
    struct stat linker_info;
    struct stat published_linker_info;
    if (stat(buster_ld, &linker_info) != 0 || stat("build/buster-ld", &published_linker_info) != 0 ||
        linker_info.st_dev != published_linker_info.st_dev || linker_info.st_ino != published_linker_info.st_ino)
    {
        free(compiler);
        die("build/buster-ld isn't the build's buster-ld");
    }
    size_t executable_count = 0;
    if (!count_executables("build", &executable_count) || executable_count != 2)
    {
        free(compiler);
        die("build/ holds other executables");
    }
    char* environment_line = format_alloc("BUSTER_COMPILER=%s\n", compiler);
    if (environment_line == NULL || !write_data(github_env, environment_line, strlen(environment_line), true))
    {
        free(environment_line);
        free(compiler);
        die("can't export BUSTER_COMPILER");
    }
    free(environment_line);
    free(compiler);
    char* clang_version[] = { "clang", "--version", NULL };
    if (run_simple(clang_version) != 0)
    {
        exit(1);
    }
    char* llvm_config[] = { "llvm-config", "--version", NULL };
    if (run_simple(llvm_config) != 0)
    {
        exit(1);
    }
}

static void ownership(void)
{
    const char* runner_temp = getenv("RUNNER_TEMP");
    const char* compiler = getenv("BUSTER_COMPILER");
    if (runner_temp == NULL || runner_temp[0] == 0 || compiler == NULL || compiler[0] == 0)
    {
        die("RUNNER_TEMP and BUSTER_COMPILER are required");
    }
    char list_path[PATH_MAX];
    char report_path[PATH_MAX];
    char record_path[PATH_MAX];
    format_text(list_path, sizeof(list_path), "%s/product-ownership.tests", runner_temp);
    format_text(report_path, sizeof(report_path), "%s/product-ownership.report", runner_temp);
    format_text(record_path, sizeof(record_path), "%s/product-ownership", runner_temp);
    (void)unlink(record_path);
    size_t source_length = 0;
    char* source = read_file_data("src/buster/tools/ci/correctness.tests", &source_length);
    if (source == NULL)
    {
        die("can't read src/buster/tools/ci/correctness.tests");
    }
    size_t line_count = 0;
    char** lines = split_lines(source, source_length, &line_count);
    free(source);
    size_t offset = 0;
    bool selected = false;
    int descriptor = open(list_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = descriptor >= 0;
    while (ok && offset < line_count)
    {
        const char* line = lines[offset];
        if (strncmp(line, "== ", 3) == 0)
        {
            selected = strcmp(line, BUSTER_PRODUCT_OWNERSHIP_HEADING) == 0;
        }
        if (selected)
        {
            size_t length = strlen(line);
            ok = write(descriptor, line, length) == (ssize_t)length && write(descriptor, "\n", 1) == 1;
        }
        offset += 1;
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    free_string_list(lines, line_count);
    if (!ok)
    {
        die("can't write the ownership inventory");
    }
    size_t listed_length = 0;
    char* listed = read_file_data(list_path, &listed_length);
    size_t heading_count = 0;
    if (listed != NULL)
    {
        size_t at = 0;
        while (at < listed_length)
        {
            size_t end = at;
            while (end < listed_length && listed[end] != '\n')
            {
                end += 1;
            }
            if (end - at >= 3 && memcmp(listed + at, "== ", 3) == 0)
            {
                heading_count += 1;
            }
            at = end < listed_length ? end + 1 : end;
        }
    }
    free(listed);
    if (heading_count != 1)
    {
        die("the inventory has no heading '%s'", BUSTER_PRODUCT_OWNERSHIP_HEADING);
    }
    if (unsetenv("BUSTER_PRODUCT") != 0)
    {
        die("can't unset BUSTER_PRODUCT");
    }
    char* arguments[] = { (char*)compiler, "parallel", "--github", "--timeout", "600", NULL };
    int status = 1;
    size_t report_length = 0;
    char* report = capture_command(arguments, NULL, list_path, 2, &status, &report_length);
    if (report != NULL)
    {
        fwrite(report, 1, report_length, stdout);
        fflush(stdout);
        if (!write_data(report_path, report, report_length, false))
        {
            free(report);
            die("can't write the ownership report");
        }
    }
    if (status != 0)
    {
        free(report);
        die("the ownership check failed on the build's tree");
    }
    const char* marker = ": 1 passed, 0 failed, 0 skipped, 0 not started";
    bool passed = false;
    char* matching = NULL;
    if (report != NULL)
    {
        size_t report_lines = 0;
        char** report_parts = split_lines(report, report_length, &report_lines);
        for (size_t i = 0; i < report_lines; i += 1)
        {
            if (!passed && strstr(report_parts[i], marker) != NULL)
            {
                matching = strdup(report_parts[i]);
                passed = matching != NULL;
            }
        }
        free_string_list(report_parts, report_lines);
    }
    free(report);
    if (!passed)
    {
        free(matching);
        die("the ownership check didn't pass on the build's tree");
    }
    const char* heading_text = BUSTER_PRODUCT_OWNERSHIP_HEADING;
    char* record = format_alloc("passed\n%s\n%s\n", heading_text + 3, matching);
    bool wrote = record != NULL && write_data(record_path, record, strlen(record), false);
    free(record);
    free(matching);
    if (!wrote)
    {
        die("can't write the ownership record");
    }
}

static bool write_tree_hash_list(const char* root, const char* output)
{
    TreeEntries entries = { 0 };
    bool ok = collect_tree(root, &entries, true);
    if (ok)
    {
        sort_strings(entries.files, entries.file_count);
        char (*hashes)[65] = calloc(entries.file_count == 0 ? 1 : entries.file_count, 65);
        ok = hashes != NULL && hash_paths_parallel(root, entries.files, entries.file_count, hashes);
        if (ok)
        {
            int descriptor = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            ok = descriptor >= 0;
            for (size_t i = 0; ok && i < entries.file_count; i += 1)
            {
                char* line = format_alloc("%s  %s\n", hashes[i], entries.files[i]);
                ok = line != NULL && write(descriptor, line, strlen(line)) == (ssize_t)strlen(line);
                free(line);
            }
            if (descriptor >= 0)
            {
                ok = close(descriptor) == 0 && ok;
            }
        }
        free(hashes);
    }
    free_tree_entries(&entries);
    return ok;
}

static bool write_archive(const char* staging, const char* output)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t tar_child = -1;
    pid_t zstd_child = -1;
    if (ok)
    {
        tar_child = fork();
        if (tar_child == 0)
        {
            close(descriptors[0]);
            if (dup2(descriptors[1], STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            close(descriptors[1]);
            char* arguments[] = {
                "tar", "--sort=name", "--owner=0", "--group=0", "--numeric-owner", "--mtime=@0",
                "--format=gnu", "-C", (char*)staging, "-cf", "-", "product", NULL
            };
            execvp(arguments[0], arguments);
            _exit(127);
        }
        zstd_child = fork();
        if (zstd_child == 0)
        {
            close(descriptors[1]);
            if (dup2(descriptors[0], STDIN_FILENO) < 0)
            {
                _exit(127);
            }
            close(descriptors[0]);
            char* arguments[] = { "zstd", "-q", "-T0", "-3", "-o", (char*)output, NULL };
            execvp(arguments[0], arguments);
            _exit(127);
        }
        close(descriptors[0]);
        close(descriptors[1]);
        ok = tar_child >= 0 && zstd_child >= 0;
        int tar_status = tar_child >= 0 ? wait_child(tar_child) : 1;
        int zstd_status = zstd_child >= 0 ? wait_child(zstd_child) : 1;
        ok = ok && tar_status == 0 && zstd_status == 0;
    }
    return ok;
}

static void remove_directory_tree(const char* path)
{
    char* arguments[] = { "rm", "-rf", "--", (char*)path, NULL };
    (void)run_simple(arguments);
}

static void pack_product(const char* output_argument)
{
    const char* runner_temp = getenv("RUNNER_TEMP");
    const char* github_output = getenv("GITHUB_OUTPUT");
    const char* github_env = getenv("GITHUB_ENV");
    const char* compiler = getenv("BUSTER_COMPILER");
    if (runner_temp == NULL || runner_temp[0] == 0 || github_output == NULL || github_output[0] == 0 ||
        github_env == NULL || github_env[0] == 0 || compiler == NULL || compiler[0] == 0)
    {
        die("RUNNER_TEMP, GITHUB_OUTPUT, GITHUB_ENV and BUSTER_COMPILER are required");
    }
    portable();
    char ownership_record[PATH_MAX];
    format_text(ownership_record, sizeof(ownership_record), "%s/product-ownership", runner_temp);
    if (!regular_file(ownership_record))
    {
        die("the ownership check hasn't passed on this build's tree");
    }
    if (!make_directories(output_argument))
    {
        die("can't make the product's directory");
    }
    char output[PATH_MAX];
    if (realpath(output_argument, output) == NULL)
    {
        die("can't resolve the product's directory");
    }
    char archive_path[PATH_MAX];
    format_text(archive_path, sizeof(archive_path), "%s/product.tar.zst", output);
    struct stat archive_info;
    if (lstat(archive_path, &archive_info) == 0)
    {
        die("%s already holds a product", output);
    }
    char staging[PATH_MAX];
    format_text(staging, sizeof(staging), "%s/staging.XXXXXX", output);
    if (mkdtemp(staging) == NULL)
    {
        die("can't make the product's staging directory");
    }
    char product[PATH_MAX];
    char compiler_directory[PATH_MAX];
    char compiler_target[PATH_MAX];
    format_text(product, sizeof(product), "%s/product", staging);
    format_text(compiler_directory, sizeof(compiler_directory), "%s/bin", product);
    format_text(compiler_target, sizeof(compiler_target), "%s/compiler", compiler_directory);
    bool ok = make_directories(compiler_directory) && copy_file(compiler, compiler_target) && chmod(compiler_target, 0755) == 0;
    char compiler_dir[PATH_MAX];
    char linker_source[PATH_MAX];
    char linker_target[PATH_MAX];
    format_text(compiler_dir, sizeof(compiler_dir), "%s", compiler);
    char* compiler_slash = strrchr(compiler_dir, '/');
    if (compiler_slash != NULL)
    {
        *compiler_slash = 0;
        format_text(linker_source, sizeof(linker_source), "%s/buster-ld", compiler_dir);
        format_text(linker_target, sizeof(linker_target), "%s/buster-ld", compiler_directory);
        ok = ok && copy_file(linker_source, linker_target) && chmod(linker_target, 0755) == 0;
    }
    else
    {
        ok = false;
    }
    char commands_source[PATH_MAX];
    char commands_target[PATH_MAX];
    format_text(commands_source, sizeof(commands_source), "build/compile_commands.json");
    format_text(commands_target, sizeof(commands_target), "%s/compile_commands.json", product);
    ok = ok && copy_file(commands_source, commands_target);
    if (!ok)
    {
        die("can't stage the product's files");
    }
    char identity_directory[PATH_MAX];
    char provenance_directory[PATH_MAX];
    char ownership_target[PATH_MAX];
    format_text(identity_directory, sizeof(identity_directory), "%s/identity", product);
    format_text(provenance_directory, sizeof(provenance_directory), "%s/provenance", product);
    format_text(ownership_target, sizeof(ownership_target), "%s/ownership", provenance_directory);
    identity(product, identity_directory);
    provenance(provenance_directory);
    if (!copy_file(ownership_record, ownership_target))
    {
        die("can't copy the ownership record into the product");
    }
    char record_path[PATH_MAX];
    format_text(record_path, sizeof(record_path), "%s/record", output);
    if (lstat(record_path, &archive_info) == 0)
    {
        die("%s already holds a product's record", output);
    }
    if (!make_directories(record_path))
    {
        die("can't make the product's record directory");
    }
    char* copy_arguments[] = { "cp", "-R", "--", identity_directory, provenance_directory, record_path, NULL };
    if (run_simple(copy_arguments) != 0)
    {
        die("can't copy the product's record");
    }
    char files_list_source[PATH_MAX];
    char files_list_target[PATH_MAX];
    format_text(files_list_source, sizeof(files_list_source), "%s/files.sha256", staging);
    format_text(files_list_target, sizeof(files_list_target), "%s/files.sha256", product);
    if (!write_tree_hash_list(product, files_list_source) || rename(files_list_source, files_list_target) != 0)
    {
        die("can't list the product's files");
    }
    int du_status = 1;
    size_t du_length = 0;
    char* du_text = capture_command((char*[]){ "du", "-sb", product, NULL }, NULL, NULL, 0, &du_status, &du_length);
    long long unpacked = 0;
    if (du_text != NULL)
    {
        unpacked = strtoll(du_text, NULL, 10);
    }
    free(du_text);
    DIR* bin_dir = opendir(compiler_directory);
    if (bin_dir != NULL)
    {
        char** names = NULL;
        size_t name_count = 0;
        size_t name_capacity = 0;
        struct dirent* entry = NULL;
        while ((entry = readdir(bin_dir)) != NULL)
        {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            {
                continue;
            }
            if (!string_list_append(&names, &name_count, &name_capacity, entry->d_name))
            {
                break;
            }
        }
        closedir(bin_dir);
        sort_strings(names, name_count);
        for (size_t i = 0; i < name_count; i += 1)
        {
            char file[PATH_MAX];
            format_text(file, sizeof(file), "%s/%s", compiler_directory, names[i]);
            struct stat info;
            if (stat(file, &info) == 0)
            {
                summary("%s: %lld bytes", names[i], (long long)info.st_size);
            }
        }
        free_string_list(names, name_count);
    }
    if (!write_archive(staging, archive_path))
    {
        die("can't pack the product");
    }
    remove_directory_tree(staging);
    char digest[65];
    if (!sha256_file(archive_path, digest))
    {
        die("can't hash the product archive");
    }
    struct stat archive_stats;
    if (stat(archive_path, &archive_stats) != 0)
    {
        die("can't size the product archive");
    }
    char* output_text = format_alloc("digest=%s\nbytes=%lld\n", digest, (long long)archive_stats.st_size);
    char* environment_text = format_alloc("BUSTER_PRODUCT=%s\n", record_path);
    if (output_text == NULL || environment_text == NULL ||
        !write_data(github_output, output_text, strlen(output_text), true) ||
        !write_data(github_env, environment_text, strlen(environment_text), true))
    {
        free(output_text);
        free(environment_text);
        die("can't export the product's digest and record");
    }
    free(output_text);
    free(environment_text);
    summary("packed product.tar.zst: %lld bytes (%lld unpacked), SHA-256 %s, in %lld s",
            (long long)archive_stats.st_size, unpacked, digest, 0LL);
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

static bool list_contains_not_found_or_outside(const char* text, size_t length, bool check_entries, bool check_names)
{
    bool valid = true;
    size_t offset = 0;
    while (valid && offset < length)
    {
        size_t end = offset;
        while (end < length && text[end] != '\n')
        {
            end += 1;
        }
        size_t line_length = end - offset;
        const char* line = text + offset;
        if (check_entries && (line_length == 0 || (line[0] != '-' && line[0] != 'd')))
        {
            valid = false;
        }
        if (check_names)
        {
            bool prefix = (line_length >= 7 && memcmp(line, "product", 7) == 0) &&
                          (line_length == 7 || line[7] == '/');
            if (!prefix)
            {
                valid = false;
            }
            size_t component = 0;
            for (size_t i = 0; valid && i <= line_length; i += 1)
            {
                if (i == line_length || line[i] == '/')
                {
                    if (i - component == 2 && line[component] == '.' && line[component + 1] == '.')
                    {
                        valid = false;
                    }
                    component = i + 1;
                }
            }
        }
        offset = end < length ? end + 1 : end;
    }
    return valid;
}

static int count_tree_entries(const char* directory, char** summary_out)
{
    size_t total = 0;
    char* listed = format_alloc("");
    PathStack stack = { 0 };
    bool ok = stack_push(&stack, directory);
    while (ok && stack.count > 0)
    {
        char* current = NULL;
        ok = stack_pop(&stack, &current);
        if (ok)
        {
            DIR* dir = opendir(current);
            ok = dir != NULL;
            if (dir != NULL)
            {
                struct dirent* entry = NULL;
                while (ok && (entry = readdir(dir)) != NULL)
                {
                    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                    {
                        continue;
                    }
                    char* child = format_alloc("%s/%s", current, entry->d_name);
                    ok = child != NULL;
                    if (ok)
                    {
                        total += 1;
                        if (total <= 5 && listed != NULL)
                        {
                            char* next = format_alloc("%s%s ", listed, child);
                            free(listed);
                            listed = next;
                        }
                        struct stat info;
                        if (lstat(child, &info) == 0 && S_ISDIR(info.st_mode))
                        {
                            ok = stack_push(&stack, child);
                        }
                    }
                    free(child);
                }
                closedir(dir);
            }
            free(current);
        }
    }
    free_stack(&stack);
    if (!ok)
    {
        free(listed);
        listed = NULL;
    }
    if (summary_out != NULL)
    {
        *summary_out = listed;
    }
    return (int)(total <= INT_MAX ? total : INT_MAX);
}

static bool compare_tree_hash_listing(const char* product)
{
    TreeEntries entries = { 0 };
    bool ok = collect_tree(product, &entries, true);
    if (ok)
    {
        sort_strings(entries.files, entries.file_count);
        char* actual = format_alloc("");
        ok = actual != NULL;
        for (size_t i = 0; ok && i < entries.file_count; i += 1)
        {
            if (strcmp(entries.files[i], "./files.sha256") == 0)
            {
                continue;
            }
            char* next = format_alloc("%s%s\n", actual, entries.files[i]);
            free(actual);
            actual = next;
            ok = actual != NULL;
        }
        char listing_path[PATH_MAX];
        format_text(listing_path, sizeof(listing_path), "%s/files.sha256", product);
        size_t listing_length = 0;
        char* listing = ok ? read_file_data(listing_path, &listing_length) : NULL;
        ok = ok && listing != NULL;
        if (ok)
        {
            size_t line_count = 0;
            char** lines = split_lines(listing, listing_length, &line_count);
            char* expected = format_alloc("");
            bool built = expected != NULL;
            for (size_t i = 0; built && i < line_count; i += 1)
            {
                const char* line = lines[i];
                size_t line_length = strlen(line);
                const char* rest = line;
                if (line_length >= 66 && line[64] == ' ' && line[65] == ' ')
                {
                    char hash[65];
                    memcpy(hash, line, 64);
                    hash[64] = 0;
                    bool hex = valid_hex64(hash);
                    if (hex)
                    {
                        rest = line + 66;
                    }
                }
                char* next = format_alloc("%s%s\n", expected, rest);
                free(expected);
                expected = next;
                built = expected != NULL;
            }
            free_string_list(lines, line_count);
            ok = built && strcmp(actual, expected) == 0;
            free(expected);
        }
        free(listing);
        free(actual);
    }
    free_tree_entries(&entries);
    return ok;
}

static void print_notice_difference(const char* product, const char* here, const char* file, const char* staging)
{
    char left[PATH_MAX];
    char right[PATH_MAX];
    char difference[PATH_MAX];
    format_text(left, sizeof(left), "%s/provenance/%s", product, file);
    format_text(right, sizeof(right), "%s/%s", here, file);
    format_text(difference, sizeof(difference), "%s/provenance-%s", staging, file);
    char* arguments[] = { "diff", left, right, NULL };
    int status = 1;
    size_t length = 0;
    char* output = capture_command(arguments, NULL, NULL, 0, &status, &length);
    bool ok = output != NULL && write_data(difference, output, length, false);
    if (ok && status != 0)
    {
        printf("::notice title=Shared compiler product::the producer's runner differs from this one (%s; reported, not compared):\n",
               file);
        if (output != NULL)
        {
            fwrite(output, 1, length, stdout);
            fflush(stdout);
        }
    }
    free(output);
}

static void install_product(const char* download, const char* digest)
{
    const char* runner_temp = getenv("RUNNER_TEMP");
    const char* github_env = getenv("GITHUB_ENV");
    if (runner_temp == NULL || runner_temp[0] == 0 || github_env == NULL || github_env[0] == 0)
    {
        die("RUNNER_TEMP and GITHUB_ENV are required");
    }
    portable();
    if (!valid_hex64(digest))
    {
        die("the producer gave no SHA-256 for this row's product: '%s'", digest);
    }
    char* listing_summary = NULL;
    int entry_count = count_tree_entries(download, &listing_summary);
    char archive_path[PATH_MAX];
    format_text(archive_path, sizeof(archive_path), "%s/product.tar.zst", download);
    if (entry_count != 1 || !regular_file(archive_path))
    {
        die("the downloaded artifact isn't product.tar.zst alone: %s", listing_summary != NULL ? listing_summary : "");
    }
    free(listing_summary);
    char actual[65];
    if (!sha256_file(archive_path, actual))
    {
        die("can't hash the downloaded product");
    }
    if (strcmp(actual, digest) != 0)
    {
        die("the downloaded product's SHA-256 is %s, its producer's %s", actual, digest);
    }
    char* tar_verbose[] = { "tar", "--zstd", "-tvf", archive_path, NULL };
    int tar_status = 1;
    size_t tar_length = 0;
    char* tar_listing = capture_command(tar_verbose, NULL, NULL, 0, &tar_status, &tar_length);
    if (tar_status != 0 || !list_contains_not_found_or_outside(tar_listing, tar_length, true, false))
    {
        free(tar_listing);
        die("the product holds entries that are neither files nor directories");
    }
    free(tar_listing);
    char* tar_names[] = { "tar", "--zstd", "-tf", archive_path, NULL };
    int names_status = 1;
    size_t names_length = 0;
    char* names = capture_command(tar_names, NULL, NULL, 0, &names_status, &names_length);
    if (names_status != 0 || !list_contains_not_found_or_outside(names, names_length, false, true))
    {
        free(names);
        die("the product holds paths outside product/");
    }
    free(names);
    char staging[PATH_MAX];
    format_text(staging, sizeof(staging), "%s/compiler-product.XXXXXX", runner_temp);
    if (mkdtemp(staging) == NULL)
    {
        die("can't make the product's extraction directory");
    }
    char* extract[] = { "tar", "--zstd", "-xf", archive_path, "-C", staging, "--no-same-owner", NULL };
    if (run_simple(extract) != 0)
    {
        die("the product isn't a readable archive");
    }
    char product[PATH_MAX];
    char files_list[PATH_MAX];
    char compiler_path[PATH_MAX];
    format_text(product, sizeof(product), "%s/product", staging);
    format_text(files_list, sizeof(files_list), "%s/files.sha256", product);
    format_text(compiler_path, sizeof(compiler_path), "%s/bin/compiler", product);
    if (!regular_file(files_list))
    {
        die("the product has no list of its files");
    }
    if (!compare_tree_hash_listing(product))
    {
        die("the product's files aren't the ones it lists");
    }
    char* check_arguments[] = { "sha256sum", "--check", "--strict", "--quiet", "files.sha256", NULL };
    if (run_process(check_arguments, product, NULL, NULL, NULL) != 0)
    {
        die("a product file's SHA-256 differs from its list");
    }
    if (access(compiler_path, X_OK) != 0)
    {
        die("the product lacks its compiler");
    }
    char linker_path[PATH_MAX];
    format_text(linker_path, sizeof(linker_path), "%s/bin/buster-ld", product);
    if (access(linker_path, X_OK) != 0)
    {
        die("the product lacks its buster-ld");
    }
    char expected_directory[PATH_MAX];
    format_text(expected_directory, sizeof(expected_directory), "%s/expected", staging);
    identity(product, expected_directory);
    char product_identity[PATH_MAX];
    format_text(product_identity, sizeof(product_identity), "%s/identity", product);
    char difference_path[PATH_MAX];
    format_text(difference_path, sizeof(difference_path), "%s/difference", staging);
    char* diff_arguments[] = { "diff", "-r", product_identity, expected_directory, NULL };
    int diff_status = 1;
    size_t diff_length = 0;
    char* diff_output = capture_command(diff_arguments, NULL, NULL, 0, &diff_status, &diff_length);
    bool wrote_diff = diff_output != NULL && write_data(difference_path, diff_output, diff_length, false);
    if (!wrote_diff || diff_status != 0)
    {
        free(diff_output);
        die("this row's product was built for another configuration than this shard's (the difference is above)");
    }
    free(diff_output);
    char here[PATH_MAX];
    format_text(here, sizeof(here), "%s/here", staging);
    provenance(here);
    print_notice_difference(product, here, "environment", staging);
    print_notice_difference(product, here, "packages", staging);
    char* compiler_arguments[] = { compiler_path, "--help", NULL };
    if (run_process(compiler_arguments, NULL, NULL, "/dev/null", NULL) != 0)
    {
        die("the product's compiler doesn't run on this runner");
    }
    if (!make_directories("build"))
    {
        die("can't make build/");
    }
    struct stat compiler_info;
    if (lstat("build/compiler", &compiler_info) == 0)
    {
        die("build/compiler already exists");
    }
    if (lstat("build/buster-ld", &compiler_info) == 0)
    {
        die("build/buster-ld already exists");
    }
    char compile_commands_source[PATH_MAX];
    format_text(compile_commands_source, sizeof(compile_commands_source), "%s/compile_commands.json", product);
    if (!move_file(compiler_path, "build/compiler") ||
        !move_file(linker_path, "build/buster-ld") ||
        !move_file(compile_commands_source, "build/compile_commands.json"))
    {
        die("can't install the product's files");
    }
    size_t executable_count = 0;
    if (!count_executables("build", &executable_count) || executable_count != 2)
    {
        die("build/ holds other executables");
    }
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL)
    {
        die("can't read the checkout's directory");
    }
    char* env_text = format_alloc("BUSTER_COMPILER=%s/build/compiler\nBUSTER_PRODUCT=%s\n", cwd, product);
    if (env_text == NULL || !write_data(github_env, env_text, strlen(env_text), true))
    {
        free(env_text);
        die("can't export the installed product");
    }
    free(env_text);
    char host_path[PATH_MAX];
    format_text(host_path, sizeof(host_path), "%s/provenance/host", product);
    size_t host_length = 0;
    char* host = read_file_data(host_path, &host_length);
    if (host != NULL)
    {
        size_t host_lines = 0;
        char** lines = split_lines(host, host_length, &host_lines);
        for (size_t i = 0; i < host_lines; i += 1)
        {
            if (strncmp(lines[i], "cpu\t", 4) == 0)
            {
                printf("producer cpu: %s\n", lines[i] + 4);
            }
        }
        fflush(stdout);
        free_string_list(lines, host_lines);
    }
    free(host);
    struct stat archive_info;
    if (stat(archive_path, &archive_info) != 0)
    {
        die("can't size the product archive");
    }
    summary("verified and installed product.tar.zst (%lld bytes, SHA-256 %s) in %lld s",
            (long long)archive_info.st_size, digest, 0LL);
}

int main(int argc, char** argv)
{
    const char* launcher = getenv("BUSTER_QUEUE_OBJECT_LAUNCHER");
    if (setenv("BUSTER_CI_OBJECT_LAUNCHER", launcher != NULL ? launcher : "", 1) != 0)
    {
        die("can't set BUSTER_CI_OBJECT_LAUNCHER");
    }
    const char* command = argc >= 2 ? argv[1] : "";
    if (strcmp(command, "toolchain-digest") == 0 && argc == 2)
    {
        char root[PATH_MAX];
        (void)toolchain_root(root, sizeof(root));
        char digest[65];
        if (!tree_digest(root, digest))
        {
            exit(1);
        }
        printf("%s\n", digest);
    }
    else if (strcmp(command, "build") == 0 && argc == 2)
    {
        build_products();
    }
    else if (strcmp(command, "ownership") == 0 && argc == 2)
    {
        ownership();
    }
    else if (strcmp(command, "pack") == 0 && argc == 3)
    {
        pack_product(argv[2]);
    }
    else if (strcmp(command, "install") == 0 && argc == 4)
    {
        install_product(argv[2], argv[3]);
    }
    else
    {
        fputs("usage: hosted-product build | ownership | pack DIRECTORY | install DIRECTORY DIGEST | toolchain-digest\n", stderr);
        exit(2);
    }
    return 0;
}
