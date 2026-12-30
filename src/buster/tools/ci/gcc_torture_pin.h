// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The pin and tree checks of GCC 13.2.0's gcc.c-torture/execute slice (#5637), shared by fetch-pinned.c (which fetches
// and verifies the archive) and gcc-torture.c (which refuses a run on a tree other than this one). The suite is external
// GPL-3.0-or-later validation input: it is fetched into a destination, never committed, and its licence texts stay in
// licenses/ beside the extracted tests.
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "suite_hash.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BUSTER_GCC_TORTURE_VERSION "13.2.0"
// The peeled commit of GCC's releases/gcc-13.2.0 tag (the tag object is 13fb0413b5cc8ae50b074f9d83dea2c801863783).
#define BUSTER_GCC_TORTURE_REVISION "c891d8dc23e1a46ad9f3e757d09e57b500d40044"
#define BUSTER_GCC_TORTURE_ARCHIVE_SHA256 "e275e76442a6067341a27f04c5c6b83d8613144004c0413528863dc6b5c743da"
#define BUSTER_GCC_TORTURE_URL "https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz"
#define BUSTER_GCC_TORTURE_PROGRAMS 1680u
// SHA-256 over every regular file below the extracted execute directory, sorted by relative path: path, a zero byte,
// the file's own SHA-256 in lowercase hex, and a newline.
#define BUSTER_GCC_TORTURE_EXECUTE_SHA256 "6364120bd943e12e7a3029a5fd7c80270e3a5c13e7dc58f43a99baacfd1e5946"
// The same over every regular file below the fetch destination, which adds gcc.dg/'s three included sources and the
// two licence texts.
#define BUSTER_GCC_TORTURE_TREE_SHA256 "7ff7bcf816b89d71290d25e34a9ebaf1c91846bf15ed6ddf5ce809bf3de833a0"

typedef struct GccTortureFiles GccTortureFiles;
struct GccTortureFiles
{
    char** items;
    size_t count;
    size_t capacity;
};

static inline bool gcc_torture_files_add(GccTortureFiles* files, const char* path)
{
    bool ok = true;
    if (files->count == files->capacity)
    {
        const size_t capacity = files->capacity != 0 ? files->capacity * 2 : 256;
        char** grown = realloc(files->items, capacity * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            files->items = grown;
            files->capacity = capacity;
        }
    }
    if (ok)
    {
        files->items[files->count] = strdup(path);
        ok = files->items[files->count] != NULL;
        if (ok)
        {
            files->count += 1;
        }
    }
    return ok;
}

static inline void gcc_torture_files_clear(GccTortureFiles* files)
{
    for (size_t i = 0; i < files->count; i += 1)
    {
        free(files->items[i]);
    }
    free(files->items);
    *files = (GccTortureFiles){ 0 };
}

// Every regular file below ROOT, relative to it, in bytewise path order; a symbolic link or other entry is refused.
static inline bool gcc_torture_list_files(const char* root, GccTortureFiles* files)
{
    GccTortureFiles directories = { 0 };
    bool ok = gcc_torture_files_add(&directories, "");
    while (ok && directories.count != 0)
    {
        char* relative = directories.items[directories.count - 1];
        directories.count -= 1;
        char full[PATH_MAX];
        const int length = relative[0] == 0 ? snprintf(full, sizeof(full), "%s", root)
                                             : snprintf(full, sizeof(full), "%s/%s", root, relative);
        DIR* directory = length > 0 && (size_t)length < sizeof(full) ? opendir(full) : NULL;
        ok = directory != NULL;
        errno = 0;
        for (struct dirent* entry = directory != NULL ? readdir(directory) : NULL; ok && entry != NULL; entry = readdir(directory))
        {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            {
                continue;
            }
            char child[PATH_MAX];
            const int child_length = relative[0] == 0 ? snprintf(child, sizeof(child), "%s", entry->d_name)
                                                      : snprintf(child, sizeof(child), "%s/%s", relative, entry->d_name);
            char child_full[PATH_MAX];
            const int full_length = child_length > 0 && (size_t)child_length < sizeof(child)
                                        ? snprintf(child_full, sizeof(child_full), "%s/%s", root, child)
                                        : -1;
            struct stat info;
            ok = full_length > 0 && (size_t)full_length < sizeof(child_full) && lstat(child_full, &info) == 0;
            if (ok && S_ISDIR(info.st_mode))
            {
                ok = gcc_torture_files_add(&directories, child);
            }
            else if (ok && S_ISREG(info.st_mode))
            {
                ok = gcc_torture_files_add(files, child);
            }
            else if (ok)
            {
                fprintf(stderr, "gcc-torture: %s is neither a regular file nor a directory\n", child_full);
                ok = false;
            }
        }
        if (directory != NULL && errno != 0)
        {
            ok = false;
        }
        if (directory != NULL)
        {
            closedir(directory);
        }
        free(relative);
    }
    for (size_t i = 0; i < directories.count; i += 1)
    {
        free(directories.items[i]);
    }
    free(directories.items);
    if (!ok)
    {
        gcc_torture_files_clear(files);
        fprintf(stderr, "gcc-torture: can't list %s\n", root);
    }
    return ok;
}

static inline int gcc_torture_file_compare(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static inline bool gcc_torture_hash_file(SuiteHash* outer, const char* root, const char* relative)
{
    char full[PATH_MAX];
    const int length = snprintf(full, sizeof(full), "%s/%s", root, relative);
    int descriptor = length > 0 && (size_t)length < sizeof(full) ? open(full, O_RDONLY) : -1;
    bool ok = descriptor >= 0;
    SuiteHash inner;
    suite_hash_begin(&inner);
    unsigned char block[65536];
    bool reading = ok;
    while (reading)
    {
        const ssize_t got = read(descriptor, block, sizeof(block));
        if (got > 0)
        {
            suite_hash_add(&inner, block, (size_t)got);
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
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    if (ok)
    {
        char hex[65];
        suite_hash_end(&inner, hex);
        static const char zero = 0;
        suite_hash_add(outer, relative, strlen(relative));
        suite_hash_add(outer, &zero, 1);
        suite_hash_add(outer, hex, 64);
        const char newline = '\n';
        suite_hash_add(outer, &newline, 1);
    }
    return ok;
}

// The sorted path-and-content digest of all regular files below ROOT.
static inline bool gcc_torture_tree_digest(const char* root, char hex[65])
{
    GccTortureFiles files = { 0 };
    bool ok = gcc_torture_list_files(root, &files);
    if (ok)
    {
        qsort(files.items, files.count, sizeof(files.items[0]), gcc_torture_file_compare);
        SuiteHash hash;
        suite_hash_begin(&hash);
        for (size_t i = 0; ok && i < files.count; i += 1)
        {
            ok = gcc_torture_hash_file(&hash, root, files.items[i]);
        }
        if (ok)
        {
            suite_hash_end(&hash, hex);
        }
    }
    gcc_torture_files_clear(&files);
    return ok;
}

static inline bool gcc_torture_count_c(const char* directory, size_t* count)
{
    DIR* stream = opendir(directory);
    bool ok = stream != NULL;
    size_t found = 0;
    errno = 0;
    for (struct dirent* entry = stream != NULL ? readdir(stream) : NULL; ok && entry != NULL; entry = readdir(stream))
    {
        const size_t length = strlen(entry->d_name);
        if (length >= 2 && strcmp(entry->d_name + length - 2, ".c") == 0)
        {
            char path[PATH_MAX];
            const int written = snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
            struct stat info;
            ok = written > 0 && (size_t)written < sizeof(path) && lstat(path, &info) == 0 && S_ISREG(info.st_mode);
            found += ok ? 1u : 0u;
        }
    }
    if (stream != NULL && errno != 0)
    {
        ok = false;
    }
    if (stream != NULL)
    {
        closedir(stream);
    }
    if (ok)
    {
        *count = found;
    }
    return ok;
}

static inline bool gcc_torture_count_programs(const char* execute, size_t* count)
{
    char ieee[PATH_MAX];
    const int length = snprintf(ieee, sizeof(ieee), "%s/ieee", execute);
    size_t root = 0;
    size_t nested = 0;
    bool ok = length > 0 && (size_t)length < sizeof(ieee) && gcc_torture_count_c(execute, &root) && gcc_torture_count_c(ieee, &nested);
    if (ok)
    {
        *count = root + nested;
    }
    return ok;
}

// Whether EXECUTE is the pinned 1,680-program slice, as an unmodified extraction of the archive.
static inline bool gcc_torture_verify_execute(const char* execute, bool quiet)
{
    size_t count = 0;
    char digest[65];
    bool ok = gcc_torture_count_programs(execute, &count) && count == BUSTER_GCC_TORTURE_PROGRAMS &&
              gcc_torture_tree_digest(execute, digest) && strcmp(digest, BUSTER_GCC_TORTURE_EXECUTE_SHA256) == 0;
    if (!ok && !quiet)
    {
        fprintf(stderr, "gcc-torture: %s is not the pinned GCC %s execute slice (%zu programs)\n", execute,
                BUSTER_GCC_TORTURE_VERSION, count);
    }
    return ok;
}

// Whether DEST is a complete extraction made by fetch-pinned gcc-torture: execute slice, included gcc.dg sources and
// licence texts, all and only the archive's files.
static inline bool gcc_torture_verify_tree(const char* destination, bool quiet)
{
    GccTortureFiles files = { 0 };
    bool ok = gcc_torture_list_files(destination, &files);
    if (ok)
    {
        size_t kept = 0;
        for (size_t i = 0; i < files.count; i += 1)
        {
            if (strcmp(files.items[i], "PIN") == 0)
            {
                free(files.items[i]);
            }
            else
            {
                files.items[kept++] = files.items[i];
            }
        }
        files.count = kept;
        qsort(files.items, files.count, sizeof(files.items[0]), gcc_torture_file_compare);
        SuiteHash hash;
        suite_hash_begin(&hash);
        for (size_t i = 0; ok && i < files.count; i += 1)
        {
            ok = gcc_torture_hash_file(&hash, destination, files.items[i]);
        }
        char digest[65] = { 0 };
        if (ok)
        {
            suite_hash_end(&hash, digest);
        }
        ok = ok && strcmp(digest, BUSTER_GCC_TORTURE_TREE_SHA256) == 0;
    }
    gcc_torture_files_clear(&files);
    char execute[PATH_MAX];
    const int length = snprintf(execute, sizeof(execute), "%s/gcc.c-torture/execute", destination);
    ok = ok && length > 0 && (size_t)length < sizeof(execute) && gcc_torture_verify_execute(execute, quiet);
    if (!ok && !quiet)
    {
        fprintf(stderr, "gcc-torture: %s is not the pinned GCC %s extraction\n", destination, BUSTER_GCC_TORTURE_VERSION);
    }
    return ok;
}
