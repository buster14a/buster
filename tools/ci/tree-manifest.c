// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Write and check the content manifest of a staged compiler tree: every regular file's SHA-256 and every symbolic
// link's target. Hashing runs in parallel through xargs and sha256sum, preserving the on-disk manifest format.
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
#include <unistd.h>

#define BUSTER_TREE_MANIFEST_PATH 4096

typedef struct TreeText TreeText;
struct TreeText
{
    char* data;
    size_t length;
    size_t capacity;
};

typedef struct TreeLines TreeLines;
struct TreeLines
{
    char** items;
    size_t count;
    size_t capacity;
};

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_list copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
        }
    }
    va_end(copy);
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
        fputs("tree-manifest: path or command too long\n", stderr);
        exit(1);
    }
}

static bool text_append(TreeText* text, const char* data, size_t length)
{
    bool ok = length <= SIZE_MAX - text->length - 1;
    if (ok && text->length + length + 1 > text->capacity)
    {
        size_t capacity = text->capacity == 0 ? 4096 : text->capacity;
        while (capacity < text->length + length + 1)
        {
            capacity *= 2;
        }
        char* grown = realloc(text->data, capacity);
        ok = grown != NULL;
        if (ok)
        {
            text->data = grown;
            text->capacity = capacity;
        }
    }
    if (ok)
    {
        if (length > 0)
        {
            memcpy(text->data + text->length, data, length);
        }
        text->length += length;
        text->data[text->length] = 0;
    }
    return ok;
}

static bool lines_push(TreeLines* lines, char* item)
{
    bool ok = item != NULL;
    if (ok && lines->count == lines->capacity)
    {
        size_t capacity = lines->capacity == 0 ? 64 : lines->capacity * 2;
        char** grown = realloc(lines->items, capacity * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            lines->items = grown;
            lines->capacity = capacity;
        }
    }
    if (ok)
    {
        lines->items[lines->count++] = item;
    }
    else
    {
        free(item);
    }
    return ok;
}

static void lines_free(TreeLines* lines)
{
    for (size_t i = 0; i < lines->count; i += 1)
    {
        free(lines->items[i]);
    }
    free(lines->items);
    lines->items = NULL;
    lines->count = 0;
    lines->capacity = 0;
}

static int compare_lines(const void* left, const void* right)
{
    const char* a = *(const char* const*)left;
    const char* b = *(const char* const*)right;
    return strcmp(a, b);
}

static int compare_hashes(const void* left, const void* right)
{
    const char* a = *(const char* const*)left;
    const char* b = *(const char* const*)right;
    const char* key_a = strlen(a) > 66 ? a + 66 : a;
    const char* key_b = strlen(b) > 66 ? b + 66 : b;
    return strcmp(key_a, key_b);
}

static bool manifest_marker(const char* relative)
{
    bool marker = strcmp(relative, "./.manifest") == 0 || strcmp(relative, "./.complete") == 0 ||
                  strcmp(relative, "./.correctness-complete") == 0 || strcmp(relative, "./.manifest-complete") == 0;
    return marker;
}

static bool scan_directory(const char* full_directory, const char* relative_directory, TreeLines* entries, bool* unsupported)
{
    DIR* handle = opendir(full_directory);
    bool ok = handle != NULL;
    if (ok)
    {
        errno = 0;
        struct dirent* entry = readdir(handle);
        while (entry != NULL && ok && !*unsupported)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char* full = format_alloc("%s/%s", full_directory, entry->d_name);
                char* relative = format_alloc("%s/%s", relative_directory, entry->d_name);
                struct stat info;
                ok = full != NULL && relative != NULL && lstat(full, &info) == 0;
                if (ok)
                {
                    if (S_ISDIR(info.st_mode))
                    {
                        ok = scan_directory(full, relative, entries, unsupported);
                    }
                    else if (S_ISREG(info.st_mode))
                    {
                        if (!manifest_marker(relative))
                        {
                            char* line = format_alloc("file\t%s", relative);
                            ok = lines_push(entries, line);
                        }
                    }
                    else if (S_ISLNK(info.st_mode))
                    {
                        char target[PATH_MAX];
                        ssize_t length = readlink(full, target, sizeof(target) - 1);
                        ok = length >= 0;
                        if (ok)
                        {
                            target[length] = 0;
                            char* line = format_alloc("link\t%s\t%s", relative, target);
                            ok = lines_push(entries, line);
                        }
                    }
                    else
                    {
                        *unsupported = true;
                    }
                }
                free(full);
                free(relative);
            }
            if (ok && !*unsupported)
            {
                errno = 0;
                entry = readdir(handle);
                if (entry == NULL && errno != 0)
                {
                    ok = false;
                }
            }
        }
        closedir(handle);
    }
    return ok;
}

static bool collect_entries(const char* directory, TreeLines* entries, bool* unsupported)
{
    bool ok = scan_directory(directory, ".", entries, unsupported);
    if (ok && !*unsupported)
    {
        qsort(entries->items, entries->count, sizeof(char*), compare_lines);
    }
    return ok;
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_redirected(char** arguments, const char* cwd, int stdin_fd, int stdout_fd)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (cwd != NULL && chdir(cwd) != 0)
        {
            ok = false;
        }
        if (ok && stdin_fd >= 0 && dup2(stdin_fd, STDIN_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && stdout_fd >= 0 && dup2(stdout_fd, STDOUT_FILENO) < 0)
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

static bool read_fd_text(int descriptor, TreeText* text)
{
    bool ok = lseek(descriptor, 0, SEEK_SET) >= 0;
    char block[65536];
    bool reading = ok;
    while (reading)
    {
        ssize_t got = read(descriptor, block, sizeof(block));
        if (got > 0)
        {
            ok = text_append(text, block, (size_t)got);
            reading = ok;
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
    return ok;
}

static bool read_path_text(const char* path, TreeText* text)
{
    int descriptor = open(path, O_RDONLY);
    bool ok = descriptor >= 0;
    if (ok)
    {
        ok = read_fd_text(descriptor, text);
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static int create_temporary(char* path)
{
    int descriptor = mkstemp(path);
    return descriptor;
}

static bool write_entries_file(const char* directory, const TreeLines* entries, char* scratch, size_t scratch_size)
{
    char input_path[] = "/tmp/tree-manifest-input.XXXXXX";
    char output_path[] = "/tmp/tree-manifest-output.XXXXXX";
    int input = create_temporary(input_path);
    int output = create_temporary(output_path);
    bool ok = input >= 0 && output >= 0;
    if (ok)
    {
        for (size_t i = 0; ok && i < entries->count; i += 1)
        {
            if (strncmp(entries->items[i], "file\t", 5) == 0)
            {
                const char* path = entries->items[i] + 5;
                size_t length = strlen(path) + 1;
                ssize_t written = write(input, path, length);
                ok = written == (ssize_t)length;
            }
        }
        ok = ok && lseek(input, 0, SEEK_SET) >= 0;
    }
    if (ok)
    {
        char* arguments[] = { "xargs", "-0", "-r", "-n", "64", "-P", "8", "sha256sum", NULL };
        ok = run_redirected(arguments, directory, input, output) == 0;
    }
    TreeText text = { 0 };
    if (ok)
    {
        ok = read_fd_text(output, &text);
    }
    TreeLines hashes = { 0 };
    if (ok)
    {
        size_t start = 0;
        for (size_t at = 0; ok && at <= text.length; at += 1)
        {
            if (at == text.length || text.data[at] == '\n')
            {
                size_t length = at - start;
                if (length > 0)
                {
                    char* line = malloc(length + 1);
                    ok = line != NULL;
                    if (ok)
                    {
                        memcpy(line, text.data + start, length);
                        line[length] = 0;
                        ok = lines_push(&hashes, line);
                    }
                }
                start = at + 1;
            }
        }
    }
    if (ok)
    {
        qsort(hashes.items, hashes.count, sizeof(char*), compare_hashes);
        format_text(scratch, scratch_size, "%s/.manifest", directory);
        {
            FILE* file = fopen(scratch, "wb");
            ok = file != NULL;
            if (ok)
            {
                for (size_t i = 0; ok && i < entries->count; i += 1)
                {
                    ok = fputs(entries->items[i], file) >= 0 && fputc('\n', file) != EOF;
                }
                for (size_t i = 0; ok && i < hashes.count; i += 1)
                {
                    ok = fputs(hashes.items[i], file) >= 0 && fputc('\n', file) != EOF;
                }
                ok = fclose(file) == 0 && ok;
            }
        }
    }
    lines_free(&hashes);
    free(text.data);
    if (input >= 0)
    {
        close(input);
    }
    if (output >= 0)
    {
        close(output);
    }
    if (input >= 0)
    {
        (void)unlink(input_path);
    }
    if (output >= 0)
    {
        (void)unlink(output_path);
    }
    return ok;
}

static size_t manifest_hash_count(const TreeLines* entries)
{
    size_t count = 0;
    for (size_t i = 0; i < entries->count; i += 1)
    {
        if (strncmp(entries->items[i], "file\t", 5) == 0)
        {
            count += 1;
        }
    }
    return count;
}

static bool entry_line_selected(const char* line, size_t length)
{
    bool selected = (length >= 5 && strncmp(line, "file\t", 5) == 0) ||
                    (length >= 5 && strncmp(line, "link\t", 5) == 0);
    return selected;
}

static bool check_manifest(const char* directory, const TreeLines* entries)
{
    char manifest_path[BUSTER_TREE_MANIFEST_PATH];
    format_text(manifest_path, sizeof(manifest_path), "%s/.manifest", directory);
    struct stat info;
    bool ok = stat(manifest_path, &info) == 0 && S_ISREG(info.st_mode);
    TreeText manifest = { 0 };
    if (ok)
    {
        ok = read_path_text(manifest_path, &manifest);
    }
    TreeText entry_lines = { 0 };
    TreeText hash_lines = { 0 };
    if (ok)
    {
        size_t start = 0;
        for (size_t at = 0; ok && at <= manifest.length; at += 1)
        {
            if (at == manifest.length || manifest.data[at] == '\n')
            {
                size_t length = at - start;
                bool entry = entry_line_selected(manifest.data + start, length);
                TreeText* target = entry ? &entry_lines : &hash_lines;
                if (length > 0)
                {
                    ok = text_append(target, manifest.data + start, length);
                }
                if (ok && (length > 0 || entry))
                {
                    ok = text_append(target, "\n", 1);
                }
                start = at + 1;
            }
        }
    }
    bool entries_match = ok;
    if (ok)
    {
        size_t expected = 0;
        for (size_t i = 0; i < entries->count; i += 1)
        {
            expected += strlen(entries->items[i]) + 1;
        }
        entries_match = expected == entry_lines.length;
        if (entries_match)
        {
            size_t offset = 0;
            for (size_t i = 0; entries_match && i < entries->count; i += 1)
            {
                size_t length = strlen(entries->items[i]);
                entries_match = offset + length < entry_lines.length &&
                                memcmp(entry_lines.data + offset, entries->items[i], length) == 0 &&
                                entry_lines.data[offset + length] == '\n';
                offset += length + 1;
            }
        }
        if (!entries_match)
        {
            fprintf(stderr, "tree-manifest: %s's files or links differ from its manifest\n", directory);
        }
    }
    bool contents_match = ok && entries_match;
    if (contents_match)
    {
        size_t expected_hashes = manifest_hash_count(entries);
        size_t count = 0;
        if (hash_lines.length > 0)
        {
            for (size_t at = 0; at < hash_lines.length; at += 1)
            {
                if (hash_lines.data[at] == '\n')
                {
                    count += 1;
                }
            }
        }
        contents_match = count == expected_hashes;
    }
    if (contents_match)
    {
        char input_path[] = "/tmp/tree-manifest-check.XXXXXX";
        int input = create_temporary(input_path);
        contents_match = input >= 0;
        if (contents_match)
        {
            size_t offset = 0;
            while (contents_match && offset < hash_lines.length)
            {
                ssize_t written = write(input, hash_lines.data + offset, hash_lines.length - offset);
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
                    contents_match = false;
                }
            }
            if (contents_match)
            {
                contents_match = lseek(input, 0, SEEK_SET) >= 0;
            }
        }
        if (contents_match)
        {
            char* arguments[] = { "sha256sum", "--check", "--status", "--strict", NULL };
            contents_match = run_redirected(arguments, directory, input, -1) == 0;
        }
        if (input >= 0)
        {
            close(input);
            (void)unlink(input_path);
        }
        if (!contents_match)
        {
            fprintf(stderr, "tree-manifest: %s's contents differ from its manifest\n", directory);
        }
    }
    free(entry_lines.data);
    free(hash_lines.data);
    free(manifest.data);
    return ok && entries_match && contents_match;
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc != 3)
    {
        fputs("usage: tree-manifest write|check DIRECTORY\n", stderr);
        result = 2;
    }
    else if (strcmp(argv[1], "write") != 0 && strcmp(argv[1], "check") != 0)
    {
        fputs("usage: tree-manifest write|check DIRECTORY\n", stderr);
        result = 2;
    }
    else
    {
        TreeLines entries = { 0 };
        bool unsupported = false;
        bool ok = collect_entries(argv[2], &entries, &unsupported);
        if (unsupported)
        {
            fputs("tree-manifest: the tree has entries that are neither files nor links\n", stderr);
            ok = false;
        }
        if (ok)
        {
            if (strcmp(argv[1], "write") == 0)
            {
                char manifest_path[BUSTER_TREE_MANIFEST_PATH];
                format_text(manifest_path, sizeof(manifest_path), "%s/.manifest", argv[2]);
                ok = write_entries_file(argv[2], &entries, manifest_path, sizeof(manifest_path));
            }
            else
            {
                ok = check_manifest(argv[2], &entries);
            }
        }
        lines_free(&entries);
        if (!ok)
        {
            result = 1;
        }
    }
    return result;
}
