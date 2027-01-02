// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Reusable opt-in execution harness for Bend's pinned C workloads across Clang, buster-cc and buster-opt (#7183).
// Keeps hand-written C and Bend-generated C in separate groups, pins the external Bend revision, inputs, flags,
// expected outputs and resource limits in a manifest (src/buster/tools/ci/bend-exec.tsv), verifies SHA-256 digests
// before compiling, records optimizer fallbacks, unsupported extensions, refusals, timeouts, wrong outputs,
// execution failures, build failures, unrun rows and harness errors separately, and verifies the complete table.
//
//   bend-exec fetch --manifest FILE --dest DIR [--cache DIR]
//   bend-exec verify-checkout --manifest FILE --bend-dir DIR [--suite NAME] [--group NAME]
//   bend-exec run --manifest FILE --bend-dir DIR --output FILE [options]
//   bend-exec verify RESULTS.tsv --manifest FILE [options]
//   bend-exec --self-test
//
// Layout: utilities and hashing; manifest; external checkout fetch/verify; process runner; Bend C emission and
// optimizer/diagnostic classification; runner and reports; TSV verifier; self-test; CLI and main.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#pragma GCC diagnostic pop

#define BUSTER_BEND_MANIFEST_MAGIC "# buster-exec-manifest-v1"
#define BUSTER_BEND_CAPTURE_LIMIT (UINT32_C(1) << 20)
#define BUSTER_BEND_DIAG_LIMIT 320
#define BUSTER_BEND_OUTPUT_PREVIEW 160
#define BUSTER_BEND_MAX_JOBS 16
#define BUSTER_BEND_RESULT_COLS 23
#define BUSTER_BEND_MANIFEST_COLS 20
#define BUSTER_BEND_RESULT_HEADER                                                                                    \
    "case_id\tworkload\tgroup\tsuite\tcompiler\tcompiler_kind\trequested_path\tactual_path\tfp_contract\t"           \
    "variation\tparallel_contract\tclass\toutcome\tstage\texpect_exit\tactual_exit\texpect_output\tactual_output\t"  \
    "opt_fns\tfallback_fns\tfallback_detail\tdiag\tcommand\n"

// --- Utilities ---

static void fatalf(const char* format, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void fatalf(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("bend-exec: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

static void* xmalloc(size_t size)
{
    void* memory = malloc(size != 0 ? size : 1);
    if (memory == NULL)
    {
        fatalf("out of memory");
    }
    return memory;
}

static void* xcalloc(size_t count, size_t size)
{
    void* memory = calloc(count != 0 ? count : 1, size != 0 ? size : 1);
    if (memory == NULL)
    {
        fatalf("out of memory");
    }
    return memory;
}

static void* xrealloc(void* memory, size_t size)
{
    void* grown = realloc(memory, size != 0 ? size : 1);
    if (grown == NULL)
    {
        fatalf("out of memory");
    }
    return grown;
}

static char* xstrdup(const char* text)
{
    char* copy = strdup(text != NULL ? text : "");
    if (copy == NULL)
    {
        fatalf("out of memory");
    }
    return copy;
}

static char* format_alloc(const char* format, ...) __attribute__((format(printf, 1, 2)));
static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fatalf("out of memory");
    }
    return text;
}

typedef struct StringList StringList;
struct StringList
{
    char** items;
    size_t count;
    size_t capacity;
};

static void string_list_add(StringList* list, const char* text)
{
    if (list->count == list->capacity)
    {
        const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 16;
        list->items = xrealloc(list->items, capacity * sizeof(char*));
        list->capacity = capacity;
    }
    list->items[list->count] = xstrdup(text);
    list->count += 1;
}

static void string_list_clear(StringList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    *list = (StringList){ 0 };
}

static bool string_list_contains(const StringList* list, const char* text)
{
    bool found = false;
    for (size_t i = 0; i < list->count && !found; i += 1)
    {
        found = strcmp(list->items[i], text) == 0;
    }
    return found;
}

static void string_list_split_spaces(StringList* list, const char* text)
{
    if (text != NULL && strcmp(text, "-") != 0)
    {
        const char* p = text;
        while (*p != 0)
        {
            while (*p == ' ' || *p == '\t')
            {
                p += 1;
            }
            const char* start = p;
            while (*p != 0 && *p != ' ' && *p != '\t')
            {
                p += 1;
            }
            if (p > start)
            {
                char* token = xmalloc((size_t)(p - start) + 1);
                memcpy(token, start, (size_t)(p - start));
                token[p - start] = 0;
                if (list->count == list->capacity)
                {
                    const size_t capacity = list->capacity != 0 ? list->capacity * 2 : 16;
                    list->items = xrealloc(list->items, capacity * sizeof(char*));
                    list->capacity = capacity;
                }
                list->items[list->count] = token;
                list->count += 1;
            }
        }
    }
}

typedef struct Buffer Buffer;
struct Buffer
{
    char* data;
    size_t length;
    size_t capacity;
};

static void buffer_reserve(Buffer* buffer, size_t extra)
{
    if (extra > SIZE_MAX - buffer->length - 1)
    {
        fatalf("buffer overflow");
    }
    const size_t needed = buffer->length + extra + 1;
    if (needed > buffer->capacity)
    {
        size_t capacity = buffer->capacity != 0 ? buffer->capacity : 256;
        while (capacity < needed)
        {
            capacity = capacity > SIZE_MAX / 2 ? needed : capacity * 2;
        }
        buffer->data = xrealloc(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    if (buffer->data == NULL)
    {
        buffer->data = xmalloc(1);
        buffer->capacity = 1;
    }
    buffer->data[buffer->length] = 0;
}

static void buffer_append(Buffer* buffer, const char* bytes, size_t length)
{
    buffer_reserve(buffer, length);
    if (length != 0)
    {
        memcpy(buffer->data + buffer->length, bytes, length);
        buffer->length += length;
    }
    buffer->data[buffer->length] = 0;
}

static void buffer_append_text(Buffer* buffer, const char* text)
{
    buffer_append(buffer, text, strlen(text));
}

static void buffer_append_format(Buffer* buffer, const char* format, ...) __attribute__((format(printf, 2, 3)));
static void buffer_append_format(Buffer* buffer, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fatalf("out of memory");
    }
    buffer_append(buffer, text, (size_t)length);
    free(text);
}

static void buffer_clear(Buffer* buffer)
{
    free(buffer->data);
    *buffer = (Buffer){ 0 };
}

static char* read_file_text(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* text = NULL;
    if (file != NULL)
    {
        Buffer buffer = { 0 };
        unsigned char block[65536];
        bool limit_hit = false;
        bool done = false;
        while (!limit_hit && !done)
        {
            const size_t got = fread(block, 1, sizeof(block), file);
            if (got != 0)
            {
                if (buffer.length + got > (size_t)BUSTER_BEND_CAPTURE_LIMIT * 8)
                {
                    limit_hit = true;
                }
                else
                {
                    buffer_append(&buffer, (const char*)block, got);
                }
            }
            if (got < sizeof(block))
            {
                done = true;
            }
        }
        if (!limit_hit && ferror(file) == 0 && feof(file) != 0)
        {
            if (buffer.data == NULL)
            {
                buffer_reserve(&buffer, 0);
            }
            text = buffer.data;
            if (length_out != NULL)
            {
                *length_out = buffer.length;
            }
        }
        else
        {
            free(buffer.data);
        }
        fclose(file);
    }
    return text;
}

static bool write_file_text(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL && (length == 0 || fwrite(data, 1, length, file) == length);
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool make_directory(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = path != NULL && path[0] != 0 && strlen(path) < sizeof(buffer);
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

static int remove_tree_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    const int result = remove(path) == 0 || errno == ENOENT ? 0 : -1;
    return result;
}

static bool remove_tree(const char* path)
{
    struct stat info;
    bool removed = lstat(path, &info) != 0 && errno == ENOENT;
    if (!removed)
    {
        removed = nftw(path, remove_tree_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return removed;
}

static bool is_hex_sha256(const char* text)
{
    bool ok = text != NULL && strlen(text) == 64;
    for (size_t i = 0; ok && i < 64; i += 1)
    {
        const char c = text[i];
        ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return ok;
}

static bool is_hex_commit(const char* text)
{
    bool ok = text != NULL && strlen(text) == 40;
    for (size_t i = 0; ok && i < 40; i += 1)
    {
        const char c = text[i];
        ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return ok;
}

static bool is_safe_relative_path(const char* path)
{
    bool ok = path != NULL && path[0] != 0 && path[0] != '/';
    const char* p = path != NULL ? path : "";
    while (ok && *p != 0)
    {
        const char* slash = strchr(p, '/');
        const size_t len = slash != NULL ? (size_t)(slash - p) : strlen(p);
        if (len == 0 || (len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.'))
        {
            ok = false;
        }
        p = slash != NULL ? slash + 1 : p + len;
    }
    return ok;
}

static bool parse_int_strict(const char* text, int* out)
{
    bool ok = text != NULL && text[0] != 0;
    long value = 0;
    if (ok)
    {
        char* end = NULL;
        errno = 0;
        value = strtol(text, &end, 10);
        ok = errno == 0 && end != text && *end == 0 && value >= INT_MIN && value <= INT_MAX;
    }
    if (ok)
    {
        *out = (int)value;
    }
    return ok;
}

static bool parse_u64_strict(const char* text, uint64_t* out)
{
    bool ok = text != NULL && text[0] >= '0' && text[0] <= '9';
    unsigned long long value = 0;
    if (ok)
    {
        char* end = NULL;
        errno = 0;
        value = strtoull(text, &end, 10);
        ok = errno == 0 && end != text && *end == 0;
    }
    if (ok)
    {
        *out = (uint64_t)value;
    }
    return ok;
}

static bool hash_regular_file(const char* path, bool allow_symlink, char hex[65])
{
    struct stat info;
    const int stat_rc = allow_symlink ? stat(path, &info) : lstat(path, &info);
    bool ok = stat_rc == 0 && S_ISREG(info.st_mode);
    int fd = ok ? open(path, O_RDONLY | (allow_symlink ? 0 : O_NOFOLLOW)) : -1;
    ok = fd >= 0;
    PerfSha256 hash = perf_sha256_start();
    unsigned char block[65536];
    bool reading = ok;
    while (reading)
    {
        const ssize_t got = read(fd, block, sizeof(block));
        if (got > 0)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = block, .size = (size_t)got }) && ok;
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
    if (fd >= 0)
    {
        ok = close(fd) == 0 && ok;
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    else
    {
        hex[0] = 0;
    }
    return ok;
}

static uint64_t monotonic_ms(void)
{
    struct timespec now = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static char* sanitize_tsv_field(const char* text, size_t max_len)
{
    Buffer buffer = { 0 };
    if (text != NULL)
    {
        const char* p = text;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        {
            p += 1;
        }
        bool prev_space = false;
        while (*p != 0 && buffer.length < max_len)
        {
            const unsigned char c = (unsigned char)*p;
            if (c == '\t' || c == '\r' || c == '\n')
            {
                if (!prev_space && buffer.length != 0)
                {
                    buffer_append(&buffer, " ", 1);
                    prev_space = true;
                }
            }
            else if (c < 0x20 || c == 0x7f)
            {
                char escaped[8];
                snprintf(escaped, sizeof(escaped), "\\x%02x", c);
                buffer_append_text(&buffer, escaped);
                prev_space = false;
            }
            else
            {
                const char ch = (char)c;
                buffer_append(&buffer, &ch, 1);
                prev_space = (c == ' ');
            }
            p += 1;
        }
        while (buffer.length > 0 && buffer.data[buffer.length - 1] == ' ')
        {
            buffer.length -= 1;
            buffer.data[buffer.length] = 0;
        }
    }
    if (buffer.length == 0)
    {
        buffer_clear(&buffer);
        buffer_append_text(&buffer, "-");
    }
    return buffer.data;
}

static char* format_argv_command(char* const argv[])
{
    Buffer buffer = { 0 };
    for (size_t i = 0; argv != NULL && argv[i] != NULL; i += 1)
    {
        if (i != 0)
        {
            buffer_append(&buffer, " ", 1);
        }
        const char* arg = argv[i];
        bool needs_quote = arg[0] == 0;
        for (const char* p = arg; !needs_quote && *p != 0; p += 1)
        {
            const unsigned char c = (unsigned char)*p;
            const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                              c == '/' || c == '.' || c == '-' || c == '_' || c == '=' || c == '+' || c == ':' ||
                              c == ',';
            needs_quote = !safe;
        }
        if (!needs_quote)
        {
            buffer_append_text(&buffer, arg);
        }
        else
        {
            buffer_append(&buffer, "'", 1);
            for (const char* p = arg; *p != 0; p += 1)
            {
                if (*p == '\'')
                {
                    buffer_append_text(&buffer, "'\\''");
                }
                else if ((unsigned char)*p >= 0x20 && (unsigned char)*p != 0x7f)
                {
                    buffer_append(&buffer, p, 1);
                }
                else
                {
                    char escaped[8];
                    snprintf(escaped, sizeof(escaped), "\\x%02x", (unsigned char)*p);
                    buffer_append_text(&buffer, escaped);
                }
            }
            buffer_append(&buffer, "'", 1);
        }
    }
    char* cleaned = sanitize_tsv_field(buffer.data, 1024);
    buffer_clear(&buffer);
    return cleaned;
}

static bool text_contains_icase(const char* haystack, const char* needle)
{
    bool found = false;
    if (haystack != NULL && needle != NULL && needle[0] != 0)
    {
        const size_t nlen = strlen(needle);
        for (const char* p = haystack; *p != 0 && !found; p += 1)
        {
            size_t j = 0;
            while (j < nlen && p[j] != 0 &&
                   tolower((unsigned char)p[j]) == tolower((unsigned char)needle[j]))
            {
                j += 1;
            }
            found = j == nlen;
        }
    }
    return found;
}

static char* first_meaningful_line(const char* text)
{
    char* result = NULL;
    if (text != NULL)
    {
        const char* p = text;
        while (*p != 0 && result == NULL)
        {
            const char* nl = strchr(p, '\n');
            const size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            size_t start = 0;
            while (start < len && (p[start] == ' ' || p[start] == '\t' || p[start] == '\r'))
            {
                start += 1;
            }
            size_t end = len;
            while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t' || p[end - 1] == '\r'))
            {
                end -= 1;
            }
            if (end > start)
            {
                char* slice = xmalloc(end - start + 1);
                memcpy(slice, p + start, end - start);
                slice[end - start] = 0;
                result = sanitize_tsv_field(slice, BUSTER_BEND_DIAG_LIMIT);
                free(slice);
            }
            p = nl != NULL ? nl + 1 : p + len;
        }
    }
    if (result == NULL)
    {
        result = xstrdup("-");
    }
    return result;
}

static char* first_matching_line(const char* text, const char* needle)
{
    char* result = NULL;
    if (text != NULL && needle != NULL)
    {
        const char* p = text;
        while (*p != 0 && result == NULL)
        {
            const char* nl = strchr(p, '\n');
            const size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            char* slice = xmalloc(len + 1);
            memcpy(slice, p, len);
            slice[len] = 0;
            if (text_contains_icase(slice, needle))
            {
                result = sanitize_tsv_field(slice, BUSTER_BEND_DIAG_LIMIT);
            }
            free(slice);
            p = nl != NULL ? nl + 1 : p + len;
        }
    }
    return result;
}

static size_t split_tsv_line(char* line, char** fields, size_t max_fields)
{
    size_t count = 0;
    char* cursor = line;
    bool more = true;
    while (more && count < max_fields)
    {
        fields[count] = cursor;
        count += 1;
        char* tab = strchr(cursor, '\t');
        if (tab != NULL)
        {
            *tab = 0;
            cursor = tab + 1;
        }
        else
        {
            more = false;
        }
    }
    if (more)
    {
        count = max_fields + 1;
    }
    return count;
}

static bool ends_with_text(const char* text, const char* suffix)
{
    const size_t tlen = strlen(text);
    const size_t slen = strlen(suffix);
    return tlen >= slen && memcmp(text + (tlen - slen), suffix, slen) == 0;
}

static bool valid_requested_path(const char* path)
{
    return path != NULL && path[0] != 0 && strcmp(path, "-") != 0 && strcmp(path, "none") != 0 &&
           !ends_with_text(path, "-fallback-O0");
}

// Resolves a relative path against the caller's working directory so child processes that chdir() into a case work
// directory still find relative drivers, linkers, generators, checkouts and work directories. Bare command names
// without '/' (such as "clang", "node" or "bun") are preserved for PATH lookup when PRESERVE_BARE_COMMAND is true.
static char* resolve_path_from_cwd(const char* path, bool preserve_bare_command, bool canonicalize_dir)
{
    char* resolved = NULL;
    if (path == NULL || path[0] == 0)
    {
        resolved = xstrdup("");
    }
    else if (path[0] == '/')
    {
        char real_buf[PATH_MAX];
        if (canonicalize_dir && realpath(path, real_buf) != NULL)
        {
            resolved = xstrdup(real_buf);
        }
        else
        {
            resolved = xstrdup(path);
        }
    }
    else if (preserve_bare_command && strchr(path, '/') == NULL)
    {
        resolved = xstrdup(path);
    }
    else
    {
        char real_buf[PATH_MAX];
        if (canonicalize_dir && realpath(path, real_buf) != NULL)
        {
            resolved = xstrdup(real_buf);
        }
        else
        {
            const char* rel = path;
            while (strncmp(rel, "./", 2) == 0)
            {
                rel += 2;
            }
            char cwd_buf[PATH_MAX];
            if (getcwd(cwd_buf, sizeof(cwd_buf)) != NULL)
            {
                if (rel[0] == 0 || strcmp(rel, ".") == 0)
                {
                    resolved = xstrdup(cwd_buf);
                }
                else if (cwd_buf[0] == '/' && cwd_buf[1] == 0)
                {
                    resolved = format_alloc("/%s", rel);
                }
                else
                {
                    resolved = format_alloc("%s/%s", cwd_buf, rel);
                }
            }
            else
            {
                resolved = xstrdup(path);
            }
        }
    }
    return resolved;
}

// --- Manifest ---

typedef struct PinFile PinFile;
struct PinFile
{
    char* role;
    char* relpath;
    char sha256[65];
};

typedef struct ManifestCase ManifestCase;
struct ManifestCase
{
    char* case_id;
    char* workload;
    char* group;
    char* suite;
    char* source_path;
    char source_sha256[65];
    char generated_sha256[65];
    bool has_generated_sha256;
    char* input_args;
    char* compile_flags;
    char* link_flags;
    char* fp_contract;
    char* variation;
    int expect_exit;
    char* expect_stdout;
    char* extensions;
    int compile_timeout_s;
    int run_timeout_s;
    uint64_t stack_kib;
    uint64_t fsize_mib;
    char* parallel_contract;
};

typedef struct Manifest Manifest;
struct Manifest
{
    char* path;
    char manifest_sha256[65];
    char* source_repo;
    char* source_revision;
    char* source_license;
    PinFile* pin_files;
    size_t pin_file_count;
    size_t pin_file_capacity;
    ManifestCase* cases;
    size_t case_count;
    size_t case_capacity;
};

static void manifest_clear(Manifest* manifest)
{
    free(manifest->path);
    free(manifest->source_repo);
    free(manifest->source_revision);
    free(manifest->source_license);
    for (size_t i = 0; i < manifest->pin_file_count; i += 1)
    {
        free(manifest->pin_files[i].role);
        free(manifest->pin_files[i].relpath);
    }
    free(manifest->pin_files);
    for (size_t i = 0; i < manifest->case_count; i += 1)
    {
        ManifestCase* c = &manifest->cases[i];
        free(c->case_id);
        free(c->workload);
        free(c->group);
        free(c->suite);
        free(c->source_path);
        free(c->input_args);
        free(c->compile_flags);
        free(c->link_flags);
        free(c->fp_contract);
        free(c->variation);
        free(c->expect_stdout);
        free(c->extensions);
        free(c->parallel_contract);
    }
    free(manifest->cases);
    *manifest = (Manifest){ 0 };
}

static bool manifest_has_case_id(const Manifest* manifest, const char* case_id)
{
    bool found = false;
    for (size_t i = 0; i < manifest->case_count && !found; i += 1)
    {
        found = strcmp(manifest->cases[i].case_id, case_id) == 0;
    }
    return found;
}

static const ManifestCase* manifest_find_case(const Manifest* manifest, const char* case_id)
{
    const ManifestCase* found = NULL;
    for (size_t i = 0; i < manifest->case_count && found == NULL; i += 1)
    {
        if (strcmp(manifest->cases[i].case_id, case_id) == 0)
        {
            found = &manifest->cases[i];
        }
    }
    return found;
}

static bool manifest_parse_case_line(Manifest* manifest, char* line, size_t line_no)
{
    char* fields[BUSTER_BEND_MANIFEST_COLS + 1];
    const size_t n = split_tsv_line(line, fields, BUSTER_BEND_MANIFEST_COLS);
    bool ok = n == BUSTER_BEND_MANIFEST_COLS;
    if (!ok)
    {
        fprintf(stderr, "bend-exec: %s:%zu: expected %d tab-separated columns\n", manifest->path, line_no,
                BUSTER_BEND_MANIFEST_COLS);
    }
    ManifestCase item = { 0 };
    if (ok)
    {
        const bool valid_group = strcmp(fields[2], "handwritten") == 0 || strcmp(fields[2], "generated") == 0;
        const bool valid_fp = strcmp(fields[10], "none") == 0 || strcmp(fields[10], "off") == 0;
        const bool valid_var = strcmp(fields[11], "exact") == 0;
        const bool generated = strcmp(fields[2], "generated") == 0;
        const bool gen_hash_ok = generated ? is_hex_sha256(fields[6])
                                           : (strcmp(fields[6], "-") == 0 || is_hex_sha256(fields[6]));
        ok = fields[0][0] != 0 && fields[1][0] != 0 && valid_group && fields[3][0] != 0 &&
             is_safe_relative_path(fields[4]) && is_hex_sha256(fields[5]) && gen_hash_ok && valid_fp && valid_var &&
             parse_int_strict(fields[12], &item.expect_exit) && parse_int_strict(fields[15], &item.compile_timeout_s) &&
             parse_int_strict(fields[16], &item.run_timeout_s) && parse_u64_strict(fields[17], &item.stack_kib) &&
             parse_u64_strict(fields[18], &item.fsize_mib) && item.compile_timeout_s > 0 && item.run_timeout_s > 0 &&
             item.stack_kib > 0 && item.fsize_mib > 0 && fields[19][0] != 0 &&
             !manifest_has_case_id(manifest, fields[0]);
        if (!ok)
        {
            fprintf(stderr, "bend-exec: %s:%zu: invalid or duplicate manifest case '%s'\n", manifest->path, line_no,
                    fields[0]);
        }
    }
    if (ok)
    {
        item.case_id = xstrdup(fields[0]);
        item.workload = xstrdup(fields[1]);
        item.group = xstrdup(fields[2]);
        item.suite = xstrdup(fields[3]);
        item.source_path = xstrdup(fields[4]);
        memcpy(item.source_sha256, fields[5], 65);
        if (strcmp(fields[6], "-") != 0)
        {
            memcpy(item.generated_sha256, fields[6], 65);
            item.has_generated_sha256 = true;
        }
        else
        {
            strcpy(item.generated_sha256, "-");
        }
        item.input_args = xstrdup(fields[7]);
        item.compile_flags = xstrdup(fields[8]);
        item.link_flags = xstrdup(fields[9]);
        item.fp_contract = xstrdup(fields[10]);
        item.variation = xstrdup(fields[11]);
        item.expect_stdout = xstrdup(fields[13]);
        item.extensions = xstrdup(fields[14]);
        item.parallel_contract = xstrdup(fields[19]);
        if (manifest->case_count == manifest->case_capacity)
        {
            const size_t cap = manifest->case_capacity != 0 ? manifest->case_capacity * 2 : 32;
            manifest->cases = xrealloc(manifest->cases, cap * sizeof(ManifestCase));
            manifest->case_capacity = cap;
        }
        manifest->cases[manifest->case_count] = item;
        manifest->case_count += 1;
    }
    return ok;
}

static bool manifest_load(const char* path, Manifest* manifest)
{
    *manifest = (Manifest){ 0 };
    manifest->path = xstrdup(path);
    size_t length = 0;
    char* text = read_file_text(path, &length);
    bool ok = text != NULL && hash_regular_file(path, true, manifest->manifest_sha256);
    if (!ok)
    {
        fprintf(stderr, "bend-exec: can't read manifest %s\n", path);
    }
    bool saw_magic = false;
    bool saw_header = false;
    size_t line_no = 0;
    char* cursor = text;
    while (ok && cursor != NULL && *cursor != 0)
    {
        line_no += 1;
        char* nl = strchr(cursor, '\n');
        if (nl != NULL)
        {
            *nl = 0;
        }
        size_t len = strlen(cursor);
        if (len > 0 && cursor[len - 1] == '\r')
        {
            cursor[len - 1] = 0;
            len -= 1;
        }
        if (line_no == 1)
        {
            saw_magic = strcmp(cursor, BUSTER_BEND_MANIFEST_MAGIC) == 0;
            ok = saw_magic;
            if (!ok)
            {
                fprintf(stderr, "bend-exec: %s: first line must be '%s'\n", path, BUSTER_BEND_MANIFEST_MAGIC);
            }
        }
        else if (len == 0 || cursor[0] == '#')
        {
            // Comment or blank line.
        }
        else if (!saw_header && strncmp(cursor, "meta\t", 5) == 0)
        {
            char* fields[4];
            const size_t n = split_tsv_line(cursor, fields, 3);
            ok = n == 3 && fields[1][0] != 0 && fields[2][0] != 0;
            if (ok && strcmp(fields[1], "source_repo") == 0)
            {
                free(manifest->source_repo);
                manifest->source_repo = xstrdup(fields[2]);
            }
            else if (ok && strcmp(fields[1], "source_revision") == 0)
            {
                free(manifest->source_revision);
                manifest->source_revision = xstrdup(fields[2]);
            }
            else if (ok && strcmp(fields[1], "source_license") == 0)
            {
                free(manifest->source_license);
                manifest->source_license = xstrdup(fields[2]);
            }
            else
            {
                fprintf(stderr, "bend-exec: %s:%zu: invalid meta line\n", path, line_no);
                ok = false;
            }
        }
        else if (!saw_header && strncmp(cursor, "pin_file\t", 9) == 0)
        {
            char* fields[5];
            const size_t n = split_tsv_line(cursor, fields, 4);
            ok = n == 4 && fields[1][0] != 0 && is_safe_relative_path(fields[2]) && is_hex_sha256(fields[3]);
            if (ok)
            {
                if (manifest->pin_file_count == manifest->pin_file_capacity)
                {
                    const size_t cap = manifest->pin_file_capacity != 0 ? manifest->pin_file_capacity * 2 : 16;
                    manifest->pin_files = xrealloc(manifest->pin_files, cap * sizeof(PinFile));
                    manifest->pin_file_capacity = cap;
                }
                PinFile pf = { .role = xstrdup(fields[1]), .relpath = xstrdup(fields[2]) };
                memcpy(pf.sha256, fields[3], 65);
                manifest->pin_files[manifest->pin_file_count] = pf;
                manifest->pin_file_count += 1;
            }
            else
            {
                fprintf(stderr, "bend-exec: %s:%zu: invalid pin_file line\n", path, line_no);
            }
        }
        else if (!saw_header && strncmp(cursor, "case_id\t", 8) == 0)
        {
            char* fields[BUSTER_BEND_MANIFEST_COLS + 1];
            const size_t n = split_tsv_line(cursor, fields, BUSTER_BEND_MANIFEST_COLS);
            ok = n == BUSTER_BEND_MANIFEST_COLS && strcmp(fields[0], "case_id") == 0 &&
                 strcmp(fields[19], "parallel_contract") == 0;
            saw_header = ok;
            if (!ok)
            {
                fprintf(stderr, "bend-exec: %s:%zu: invalid manifest column header\n", path, line_no);
            }
        }
        else if (saw_header)
        {
            ok = manifest_parse_case_line(manifest, cursor, line_no);
        }
        else
        {
            fprintf(stderr, "bend-exec: %s:%zu: unexpected line before case_id header\n", path, line_no);
            ok = false;
        }
        cursor = nl != NULL ? nl + 1 : NULL;
    }
    free(text);
    if (ok)
    {
        ok = saw_magic && saw_header && manifest->source_repo != NULL && manifest->source_revision != NULL &&
             is_hex_commit(manifest->source_revision) && manifest->source_license != NULL && manifest->case_count > 0;
        if (!ok)
        {
            fprintf(stderr, "bend-exec: %s: incomplete manifest metadata or empty case list\n", path);
        }
    }
    if (!ok)
    {
        manifest_clear(manifest);
    }
    return ok;
}

static bool case_matches_suite(const ManifestCase* c, const char* suite)
{
    const bool ok = strcmp(suite, "all") == 0 || strcmp(c->suite, suite) == 0;
    return ok;
}

static bool case_matches_group(const ManifestCase* c, const char* group)
{
    const bool ok = strcmp(group, "all") == 0 || strcmp(c->group, group) == 0;
    return ok;
}

static bool case_matches_workloads(const ManifestCase* c, const StringList* workloads)
{
    const bool ok = workloads == NULL || workloads->count == 0 || string_list_contains(workloads, c->workload);
    return ok;
}

// --- Process runner ---

typedef struct ProcessResult ProcessResult;
struct ProcessResult
{
    bool launched;
    bool timed_out;
    bool harness_error;
    bool stdout_truncated;
    bool stderr_truncated;
    char harness_detail[256];
    int exit_code;
    int signal;
    uint64_t elapsed_ms;
    char* out_data;
    size_t out_len;
    char* err_data;
    size_t err_len;
};

typedef struct ProcessExecFailure ProcessExecFailure;
struct ProcessExecFailure
{
    int stage;
    int error;
};

static void process_result_clear(ProcessResult* result)
{
    free(result->out_data);
    free(result->err_data);
    *result = (ProcessResult){ 0 };
}

static void process_close_fd(int* descriptor)
{
    if (*descriptor >= 0)
    {
        close(*descriptor);
        *descriptor = -1;
    }
}

static void process_set_harness_error(ProcessResult* result, const char* detail)
{
    if (!result->harness_error)
    {
        result->harness_error = true;
        snprintf(result->harness_detail, sizeof(result->harness_detail), "%s", detail);
    }
}

static void process_kill_group(pid_t child)
{
    (void)kill(-child, SIGKILL);
    (void)kill(child, SIGKILL);
}

static void process_reap_blocking(pid_t child, int* status, bool* harness_error)
{
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, status, 0);
    }
    while (waited < 0 && errno == EINTR);
    if (waited != child)
    {
        *harness_error = true;
        *status = 0;
    }
}

static bool command_available(const char* command)
{
    bool found = false;
    if (command != NULL && command[0] != 0)
    {
        if (strchr(command, '/') != NULL)
        {
            found = access(command, X_OK) == 0;
        }
        else
        {
            const char* path = getenv("PATH");
            const char* cursor = path != NULL ? path : "";
            while (!found)
            {
                const char* colon = strchr(cursor, ':');
                const size_t length = colon != NULL ? (size_t)(colon - cursor) : strlen(cursor);
                char candidate[PATH_MAX];
                const int written = length != 0
                                        ? snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)length, cursor, command)
                                        : snprintf(candidate, sizeof(candidate), "%s", command);
                found = written > 0 && (size_t)written < sizeof(candidate) && access(candidate, X_OK) == 0;
                if (colon == NULL)
                {
                    break;
                }
                cursor = colon + 1;
            }
        }
    }
    return found;
}

static void process_append_limited(Buffer* buffer, bool* truncated, const char* bytes, size_t length)
{
    if (buffer->length < BUSTER_BEND_CAPTURE_LIMIT)
    {
        const size_t room = BUSTER_BEND_CAPTURE_LIMIT - buffer->length;
        const size_t take = length < room ? length : room;
        buffer_append(buffer, bytes, take);
        if (take < length)
        {
            *truncated = true;
        }
    }
    else if (length != 0)
    {
        *truncated = true;
    }
}

// Runs ARGV in CWD with separate stdout and stderr capture, a single monotonic timeout covering execution and pipe
// draining, and strict RLIMIT_CORE, RLIMIT_FSIZE and RLIMIT_STACK enforcement when stack_kib/fsize_mib > 0.
static ProcessResult run_process_io(char* const argv[], const char* cwd, int timeout_ms, uint64_t stack_kib,
                                    uint64_t fsize_mib)
{
    ProcessResult result = { .exit_code = -1 };
    int out_pipe[2] = { -1, -1 };
    int err_pipe[2] = { -1, -1 };
    int exec_pipe[2] = { -1, -1 };
    const uint64_t start_ms = monotonic_ms();
    char* exec_path = (cwd != NULL && argv[0] != NULL && argv[0][0] != '/' && strchr(argv[0], '/') != NULL)
                          ? resolve_path_from_cwd(argv[0], true, false)
                          : NULL;
    const char* target = exec_path != NULL ? exec_path : argv[0];
    bool pipes_ok = pipe(exec_pipe) == 0 && fcntl(exec_pipe[1], F_SETFD, FD_CLOEXEC) == 0 && pipe(out_pipe) == 0 &&
                    pipe(err_pipe) == 0;
    const bool available = pipes_ok && target != NULL && command_available(target);
    pid_t child = available ? fork() : -1;
    if (!pipes_ok)
    {
        process_set_harness_error(&result, "can't create process pipes");
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        process_close_fd(&out_pipe[0]);
        process_close_fd(&out_pipe[1]);
        process_close_fd(&err_pipe[0]);
        process_close_fd(&err_pipe[1]);
    }
    else if (!available)
    {
        char detail[256];
        snprintf(detail, sizeof(detail), "command is not executable: %s", target != NULL ? target : "(null)");
        process_set_harness_error(&result, detail);
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        process_close_fd(&out_pipe[0]);
        process_close_fd(&out_pipe[1]);
        process_close_fd(&err_pipe[0]);
        process_close_fd(&err_pipe[1]);
    }
    else if (child == 0)
    {
        close(exec_pipe[0]);
        close(out_pipe[0]);
        close(err_pipe[0]);
        (void)setpgid(0, 0);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0)
        {
            (void)dup2(devnull, STDIN_FILENO);
            if (devnull != STDIN_FILENO)
            {
                close(devnull);
            }
        }
        (void)dup2(out_pipe[1], STDOUT_FILENO);
        (void)dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[1]);
        close(err_pipe[1]);
        struct rlimit core = { 0, 0 };
        (void)setrlimit(RLIMIT_CORE, &core);
        if (fsize_mib > 0)
        {
            const rlim_t fbytes = (rlim_t)(fsize_mib << 20);
            struct rlimit fsize = { fbytes, fbytes };
            (void)setrlimit(RLIMIT_FSIZE, &fsize);
        }
        if (stack_kib > 0)
        {
            struct rlimit stack = { 0, 0 };
            const rlim_t wanted = (rlim_t)(stack_kib << 10);
            if (getrlimit(RLIMIT_STACK, &stack) != 0)
            {
                ProcessExecFailure failure = { .stage = 2, .error = errno };
                (void)write(exec_pipe[1], &failure, sizeof(failure));
                _exit(125);
            }
            if (stack.rlim_max != RLIM_INFINITY && wanted > stack.rlim_max)
            {
                ProcessExecFailure failure = { .stage = 2, .error = EPERM };
                (void)write(exec_pipe[1], &failure, sizeof(failure));
                _exit(125);
            }
            stack.rlim_cur = wanted;
            if (setrlimit(RLIMIT_STACK, &stack) != 0)
            {
                ProcessExecFailure failure = { .stage = 2, .error = errno };
                (void)write(exec_pipe[1], &failure, sizeof(failure));
                _exit(125);
            }
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            ProcessExecFailure failure = { .stage = 0, .error = errno };
            (void)write(exec_pipe[1], &failure, sizeof(failure));
            _exit(126);
        }
        execvp(target, argv);
        ProcessExecFailure failure = { .stage = 1, .error = errno };
        (void)write(exec_pipe[1], &failure, sizeof(failure));
        _exit(127);
    }
    else if (child < 0)
    {
        process_set_harness_error(&result, "can't fork child process");
        process_close_fd(&exec_pipe[0]);
        process_close_fd(&exec_pipe[1]);
        process_close_fd(&out_pipe[0]);
        process_close_fd(&out_pipe[1]);
        process_close_fd(&err_pipe[0]);
        process_close_fd(&err_pipe[1]);
    }
    else
    {
        close(exec_pipe[1]);
        close(out_pipe[1]);
        close(err_pipe[1]);
        result.launched = true;
        int out_fd = out_pipe[0];
        int err_fd = err_pipe[0];
        Buffer out_buf = { 0 };
        Buffer err_buf = { 0 };
        const uint64_t deadline = start_ms + (uint64_t)(timeout_ms > 0 ? timeout_ms : 1000);
        int status = 0;
        bool reaped = false;
        bool wait_failed = false;
        bool finished = false;
        while (!finished)
        {
            const uint64_t now = monotonic_ms();
            if (now >= deadline)
            {
                if (!reaped)
                {
                    process_kill_group(child);
                    process_reap_blocking(child, &status, &wait_failed);
                    reaped = true;
                    result.timed_out = true;
                }
                else if (out_fd >= 0 || err_fd >= 0)
                {
                    process_kill_group(child);
                    process_set_harness_error(&result, "captured output pipe was held open after the process exited");
                }
                process_close_fd(&out_fd);
                process_close_fd(&err_fd);
                finished = true;
            }
            else
            {
                bool io_failed = false;
                struct pollfd fds[2];
                nfds_t nfds = 0;
                int out_idx = -1;
                int err_idx = -1;
                if (out_fd >= 0)
                {
                    out_idx = (int)nfds;
                    fds[nfds] = (struct pollfd){ .fd = out_fd, .events = POLLIN | POLLHUP };
                    nfds += 1;
                }
                if (err_fd >= 0)
                {
                    err_idx = (int)nfds;
                    fds[nfds] = (struct pollfd){ .fd = err_fd, .events = POLLIN | POLLHUP };
                    nfds += 1;
                }
                if (nfds > 0)
                {
                    const uint64_t remaining = deadline - now;
                    const int slice = remaining > 10 ? 10 : (int)remaining + 1;
                    const int ready = poll(fds, nfds, slice);
                    if (ready < 0 && errno != EINTR)
                    {
                        process_set_harness_error(&result, "polling process output failed");
                        io_failed = true;
                    }
                    else if (ready > 0)
                    {
                        if (out_idx >= 0 && (fds[out_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                        {
                            char block[4096];
                            const ssize_t got = read(out_fd, block, sizeof(block));
                            if (got > 0)
                            {
                                process_append_limited(&out_buf, &result.stdout_truncated, block, (size_t)got);
                            }
                            else if (got == 0)
                            {
                                process_close_fd(&out_fd);
                            }
                            else if (errno != EINTR)
                            {
                                process_set_harness_error(&result, "reading process stdout failed");
                                io_failed = true;
                            }
                        }
                        if (!io_failed && err_idx >= 0 && (fds[err_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                        {
                            char block[4096];
                            const ssize_t got = read(err_fd, block, sizeof(block));
                            if (got > 0)
                            {
                                process_append_limited(&err_buf, &result.stderr_truncated, block, (size_t)got);
                            }
                            else if (got == 0)
                            {
                                process_close_fd(&err_fd);
                            }
                            else if (errno != EINTR)
                            {
                                process_set_harness_error(&result, "reading process stderr failed");
                                io_failed = true;
                            }
                        }
                    }
                }
                if (io_failed)
                {
                    process_close_fd(&out_fd);
                    process_close_fd(&err_fd);
                    if (!reaped)
                    {
                        process_kill_group(child);
                        process_reap_blocking(child, &status, &wait_failed);
                        reaped = true;
                    }
                    finished = true;
                }
                if (!finished && !reaped)
                {
                    const pid_t waited = waitpid(child, &status, WNOHANG);
                    if (waited == child)
                    {
                        reaped = true;
                    }
                    else if (waited < 0 && errno != EINTR)
                    {
                        process_set_harness_error(&result, "waiting for child process failed");
                        status = 0;
                        wait_failed = true;
                        reaped = true;
                    }
                }
                if (!finished && reaped && out_fd < 0 && err_fd < 0)
                {
                    finished = true;
                }
                else if (!finished && nfds == 0 && !reaped)
                {
                    struct timespec pause = { .tv_sec = 0, .tv_nsec = 5000000 };
                    nanosleep(&pause, NULL);
                }
            }
        }
        process_close_fd(&out_fd);
        process_close_fd(&err_fd);
        ProcessExecFailure launch_failure = { 0, 0 };
        ssize_t launch_got = -1;
        do
        {
            launch_got = read(exec_pipe[0], &launch_failure, sizeof(launch_failure));
        }
        while (launch_got < 0 && errno == EINTR);
        close(exec_pipe[0]);
        if (launch_got == (ssize_t)sizeof(launch_failure))
        {
            char detail[256];
            if (launch_failure.stage == 0)
            {
                snprintf(detail, sizeof(detail), "can't enter working directory %s: %s", cwd != NULL ? cwd : ".",
                         strerror(launch_failure.error));
            }
            else if (launch_failure.stage == 2)
            {
                snprintf(detail, sizeof(detail), "can't enforce pinned stack limit (%llu KiB): %s",
                         (unsigned long long)stack_kib, strerror(launch_failure.error));
            }
            else
            {
                snprintf(detail, sizeof(detail), "can't execute %s: %s", target, strerror(launch_failure.error));
            }
            process_set_harness_error(&result, detail);
        }
        else if (launch_got < 0)
        {
            process_set_harness_error(&result, "reading child launch status failed");
        }
        else if (launch_got > 0)
        {
            process_set_harness_error(&result, "incomplete child launch status");
        }
        if (out_buf.data == NULL)
        {
            buffer_reserve(&out_buf, 0);
        }
        if (err_buf.data == NULL)
        {
            buffer_reserve(&err_buf, 0);
        }
        result.out_data = out_buf.data;
        result.out_len = out_buf.length;
        result.err_data = err_buf.data;
        result.err_len = err_buf.length;
        if (wait_failed)
        {
            process_set_harness_error(&result, "waitpid failed");
        }
        if (!result.timed_out && !result.harness_error)
        {
            if (WIFEXITED(status))
            {
                result.exit_code = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
                result.exit_code = -1;
                result.signal = WTERMSIG(status);
            }
            else
            {
                process_set_harness_error(&result, "child process ended without exit or signal status");
            }
        }
        if (result.timed_out || result.harness_error)
        {
            result.exit_code = -1;
        }
    }
    free(exec_path);
    result.elapsed_ms = monotonic_ms() - start_ms;
    return result;
}

// --- External Bend checkout verification and fetch ---

static bool verify_checkout_pins(const Manifest* manifest, const char* bend_dir, const char* suite, const char* group,
                                 const StringList* workloads, bool require_git_rev, bool quiet)
{
    bool ok = true;
    struct stat dir_info;
    if (stat(bend_dir, &dir_info) != 0 || !S_ISDIR(dir_info.st_mode))
    {
        if (!quiet)
        {
            fprintf(stderr, "bend-exec: Bend checkout directory does not exist: %s\n", bend_dir);
        }
        ok = false;
    }
    if (ok)
    {
        char* git_dir = format_alloc("%s/.git", bend_dir);
        struct stat git_info;
        const bool has_git = stat(git_dir, &git_info) == 0;
        free(git_dir);
        if (has_git)
        {
            char* argv[] = { "git", "-C", (char*)bend_dir, "rev-parse", "HEAD", NULL };
            ProcessResult rev = run_process_io(argv, NULL, 15000, 0, 0);
            char* head = first_meaningful_line(rev.out_data);
            if (rev.harness_error || rev.timed_out || rev.exit_code != 0 ||
                strcmp(head, manifest->source_revision) != 0)
            {
                if (!quiet)
                {
                    fprintf(stderr, "bend-exec: %s git HEAD is '%s', expected pinned revision %s\n", bend_dir, head,
                            manifest->source_revision);
                }
                ok = false;
            }
            free(head);
            process_result_clear(&rev);
        }
        else if (require_git_rev)
        {
            if (!quiet)
            {
                fprintf(stderr, "bend-exec: %s has no .git directory to verify revision %s\n", bend_dir,
                        manifest->source_revision);
            }
            ok = false;
        }
    }
    bool need_generator = false;
    for (size_t i = 0; i < manifest->case_count && !need_generator; i += 1)
    {
        const ManifestCase* c = &manifest->cases[i];
        if (case_matches_suite(c, suite) && case_matches_group(c, group) && case_matches_workloads(c, workloads) &&
            strcmp(c->group, "generated") == 0)
        {
            need_generator = true;
        }
    }
    for (size_t i = 0; ok && i < manifest->pin_file_count; i += 1)
    {
        const PinFile* pf = &manifest->pin_files[i];
        if (strcmp(pf->role, "generator") == 0 && !need_generator)
        {
            continue;
        }
        char* full = format_alloc("%s/%s", bend_dir, pf->relpath);
        char actual[65];
        if (!hash_regular_file(full, false, actual) || strcmp(actual, pf->sha256) != 0)
        {
            if (!quiet)
            {
                fprintf(stderr, "bend-exec: pinned file %s mismatch (expected %s, got %s)\n", full, pf->sha256,
                        actual[0] != 0 ? actual : "<unreadable>");
            }
            ok = false;
        }
        free(full);
    }
    size_t matched_cases = 0;
    for (size_t i = 0; ok && i < manifest->case_count; i += 1)
    {
        const ManifestCase* c = &manifest->cases[i];
        if (!case_matches_suite(c, suite) || !case_matches_group(c, group) || !case_matches_workloads(c, workloads))
        {
            continue;
        }
        matched_cases += 1;
        char* full = format_alloc("%s/%s", bend_dir, c->source_path);
        char actual[65];
        if (!hash_regular_file(full, false, actual) || strcmp(actual, c->source_sha256) != 0)
        {
            if (!quiet)
            {
                fprintf(stderr, "bend-exec: case %s source %s SHA-256 mismatch (expected %s, got %s)\n", c->case_id,
                        full, c->source_sha256, actual[0] != 0 ? actual : "<unreadable>");
            }
            ok = false;
        }
        free(full);
    }
    if (ok && matched_cases == 0)
    {
        if (!quiet)
        {
            fprintf(stderr, "bend-exec: manifest selection suite=%s group=%s matched 0 cases\n", suite, group);
        }
        ok = false;
    }
    return ok;
}

static bool git_run_checked(char* const argv[], int timeout_ms, const char* what)
{
    ProcessResult res = run_process_io(argv, NULL, timeout_ms, 0, 0);
    const bool ok = !res.harness_error && !res.timed_out && res.exit_code == 0;
    if (!ok)
    {
        char* detail = res.harness_error ? xstrdup(res.harness_detail) : first_meaningful_line(res.err_data);
        fprintf(stderr, "bend-exec: %s failed: %s\n", what, detail);
        free(detail);
    }
    process_result_clear(&res);
    return ok;
}

static bool fetch_pinned_bend(const Manifest* manifest, const char* destination, const char* cache_dir)
{
    char* dest_abs = resolve_path_from_cwd(destination, false, false);
    char* cache_abs = (cache_dir != NULL && cache_dir[0] != 0) ? resolve_path_from_cwd(cache_dir, false, false) : NULL;
    struct stat dest_info;
    bool ok = lstat(dest_abs, &dest_info) != 0 && errno == ENOENT;
    if (!ok)
    {
        fprintf(stderr, "bend-exec fetch: destination already exists: %s\n", destination);
    }
    char* parent = NULL;
    char* stage = NULL;
    if (ok)
    {
        const char* slash = strrchr(dest_abs, '/');
        if (slash != NULL && slash != dest_abs)
        {
            parent = xmalloc((size_t)(slash - dest_abs) + 1);
            memcpy(parent, dest_abs, (size_t)(slash - dest_abs));
            parent[slash - dest_abs] = 0;
        }
        else if (slash == dest_abs)
        {
            parent = xstrdup("/");
        }
        else
        {
            parent = xstrdup(".");
        }
        ok = make_directory(parent);
        if (!ok)
        {
            fprintf(stderr, "bend-exec fetch: can't create parent directory %s\n", parent);
        }
    }
    if (ok)
    {
        stage = format_alloc("%s/.bend-fetch.XXXXXX", parent);
        ok = mkdtemp(stage) != NULL;
        if (!ok)
        {
            fprintf(stderr, "bend-exec fetch: can't create temporary directory in %s\n", parent);
            free(stage);
            stage = NULL;
        }
    }
    char* fetch_source = NULL;
    int lock_fd = -1;
    if (ok && cache_abs != NULL)
    {
        ok = make_directory(cache_abs);
        char* lock_path = ok ? format_alloc("%s/bend.lock", cache_abs) : NULL;
        char* mirror = ok ? format_alloc("%s/bend.git", cache_abs) : NULL;
        if (ok)
        {
            lock_fd = open(lock_path, O_CREAT | O_RDWR, 0666);
            ok = lock_fd >= 0 && flock(lock_fd, LOCK_EX) == 0;
        }
        if (ok)
        {
            struct stat minfo;
            if (stat(mirror, &minfo) != 0)
            {
                char* init_args[] = {
                    "git", "-c", "gc.auto=0", "-c", "maintenance.auto=false", "init", "--quiet", "--bare",
                    "--template=/dev/null", mirror, NULL
                };
                ok = git_run_checked(init_args, 30000, "git init bare mirror");
            }
            if (ok)
            {
                char* rev_spec = format_alloc("%s^{commit}", manifest->source_revision);
                char* check_args[] = { "git", "--git-dir", mirror, "rev-parse", "--verify", "--quiet", rev_spec, NULL };
                ProcessResult have = run_process_io(check_args, NULL, 15000, 0, 0);
                const bool present = !have.harness_error && !have.timed_out && have.exit_code == 0;
                process_result_clear(&have);
                free(rev_spec);
                if (!present)
                {
                    char* refspec = format_alloc("%s:refs/pinned/%s", manifest->source_revision,
                                                 manifest->source_revision);
                    char* fetch_args[] = {
                        "git", "-c", "gc.auto=0", "-c", "maintenance.auto=false", "-c", "protocol.version=2",
                        "--git-dir", mirror, "fetch", "--quiet", "--depth=1", "--no-tags", manifest->source_repo,
                        refspec, NULL
                    };
                    ok = git_run_checked(fetch_args, 180000, "git fetch into cache mirror");
                    free(refspec);
                }
            }
            if (ok)
            {
                fetch_source = xstrdup(mirror);
            }
        }
        free(lock_path);
        free(mirror);
    }
    else if (ok)
    {
        fetch_source = xstrdup(manifest->source_repo);
    }
    if (ok)
    {
        char* init_args[] = {
            "git", "-c", "gc.auto=0", "-c", "maintenance.auto=false", "init", "--quiet", "--template=/dev/null",
            stage, NULL
        };
        ok = git_run_checked(init_args, 30000, "git init stage");
    }
    if (ok)
    {
        char* fetch_args[] = {
            "git", "-c", "gc.auto=0", "-c", "maintenance.auto=false", "-c", "protocol.version=2", "-C", stage,
            "fetch", "--quiet", "--depth=1", "--no-tags", fetch_source, manifest->source_revision, NULL
        };
        ok = git_run_checked(fetch_args, 180000, "git fetch pinned Bend revision");
    }
    if (ok)
    {
        char* checkout_args[] = {
            "git", "-c", "advice.detachedHead=false", "-C", stage, "checkout", "--quiet", "--detach", "FETCH_HEAD",
            NULL
        };
        ok = git_run_checked(checkout_args, 60000, "git checkout FETCH_HEAD");
    }
    if (lock_fd >= 0)
    {
        close(lock_fd);
    }
    if (ok)
    {
        ok = verify_checkout_pins(manifest, stage, "all", "all", NULL, true, false);
    }
    if (ok)
    {
        char* pin_path = format_alloc("%s/PIN", stage);
        Buffer pin_text = { 0 };
        buffer_append_format(&pin_text,
                             "source_repo=%s\nsource_revision=%s\nsource_license=%s\nmanifest_sha256=%s\ncases=%zu\n",
                             manifest->source_repo, manifest->source_revision, manifest->source_license,
                             manifest->manifest_sha256, manifest->case_count);
        ok = write_file_text(pin_path, pin_text.data, pin_text.length);
        if (!ok)
        {
            fprintf(stderr, "bend-exec fetch: can't write %s\n", pin_path);
        }
        buffer_clear(&pin_text);
        free(pin_path);
    }
    if (ok)
    {
        ok = rename(stage, dest_abs) == 0;
        if (!ok)
        {
            fprintf(stderr, "bend-exec fetch: can't rename %s to %s: %s\n", stage, dest_abs, strerror(errno));
        }
    }
    if (!ok && stage != NULL)
    {
        (void)remove_tree(stage);
    }
    free(fetch_source);
    free(stage);
    free(parent);
    free(cache_abs);
    free(dest_abs);
    return ok;
}

// --- Compiler config, result classification & optimizer record parsing ---

typedef enum ResultClass ResultClass;
enum ResultClass
{
    CLASS_PASS,
    CLASS_FALLBACK,
    CLASS_UNSUPPORTED_EXT,
    CLASS_REFUSAL,
    CLASS_TIMEOUT,
    CLASS_WRONG_OUTPUT,
    CLASS_EXEC_FAILURE,
    CLASS_BUILD_FAILURE,
    CLASS_UNRUN,
    CLASS_HARNESS_ERROR,
    CLASS_COUNT
};

static const char* const result_class_names[CLASS_COUNT] = {
    [CLASS_PASS] = "pass",
    [CLASS_FALLBACK] = "fallback",
    [CLASS_UNSUPPORTED_EXT] = "unsupported-extension",
    [CLASS_REFUSAL] = "refusal",
    [CLASS_TIMEOUT] = "timeout",
    [CLASS_WRONG_OUTPUT] = "wrong-output",
    [CLASS_EXEC_FAILURE] = "exec-failure",
    [CLASS_BUILD_FAILURE] = "build-failure",
    [CLASS_UNRUN] = "unrun",
    [CLASS_HARNESS_ERROR] = "harness-error",
};

static bool parse_result_class(const char* name, ResultClass* out)
{
    bool found = false;
    for (int i = 0; i < CLASS_COUNT && !found; i += 1)
    {
        if (strcmp(name, result_class_names[i]) == 0)
        {
            *out = (ResultClass)i;
            found = true;
        }
    }
    return found;
}

typedef struct CompilerSpec CompilerSpec;
struct CompilerSpec
{
    char* name;
    char* path;
    bool reference;
    char* requested_path;
    char* fp_off_flag;
    bool opt_verify;
    bool opt_report;
    StringList extra_args;
};

typedef struct CompilerList CompilerList;
struct CompilerList
{
    CompilerSpec* items;
    size_t count;
    size_t capacity;
};

static void compiler_list_clear(CompilerList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i].name);
        free(list->items[i].path);
        free(list->items[i].requested_path);
        free(list->items[i].fp_off_flag);
        string_list_clear(&list->items[i].extra_args);
    }
    free(list->items);
    *list = (CompilerList){ 0 };
}

static CompilerSpec* compiler_list_find(CompilerList* list, const char* name)
{
    CompilerSpec* found = NULL;
    for (size_t i = 0; i < list->count && found == NULL; i += 1)
    {
        if (strcmp(list->items[i].name, name) == 0)
        {
            found = &list->items[i];
        }
    }
    return found;
}

static CompilerSpec* compiler_list_add(CompilerList* list, const char* name, const char* path, bool reference)
{
    if (list->count == list->capacity)
    {
        const size_t cap = list->capacity != 0 ? list->capacity * 2 : 8;
        list->items = xrealloc(list->items, cap * sizeof(CompilerSpec));
        list->capacity = cap;
    }
    CompilerSpec spec = {
        .name = xstrdup(name),
        .path = xstrdup(path),
        .reference = reference,
        .requested_path = xstrdup(name),
    };
    list->items[list->count] = spec;
    list->count += 1;
    return &list->items[list->count - 1];
}

typedef struct OptRecordInfo OptRecordInfo;
struct OptRecordInfo
{
    bool parsed;
    bool verdict_pass;
    bool hash_match;
    uint64_t functions;
    uint64_t checked;
    uint64_t fallback_count;
    char detail[BUSTER_BEND_DIAG_LIMIT + 1];
    char error[256];
};

static bool json_find_u64(const char* json, const char* key, uint64_t* out)
{
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char* at = strstr(json, needle);
    bool ok = at != NULL;
    if (ok)
    {
        at += strlen(needle);
        while (*at == ' ' || *at == '\t')
        {
            at += 1;
        }
        ok = *at >= '0' && *at <= '9';
        if (ok)
        {
            char* end = NULL;
            errno = 0;
            const unsigned long long val = strtoull(at, &end, 10);
            ok = errno == 0 && end != at && (*end == ',' || *end == '}' || *end == ' ' || *end == '\n');
            if (ok)
            {
                *out = (uint64_t)val;
            }
        }
    }
    return ok;
}

static bool json_find_string(const char* json, const char* key, char* out, size_t cap)
{
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    const char* at = strstr(json, needle);
    bool ok = at != NULL && cap > 0;
    size_t len = 0;
    if (ok)
    {
        at += strlen(needle);
        while (*at != 0 && *at != '"')
        {
            char ch = *at;
            if (ch == '\\' && at[1] != 0)
            {
                at += 1;
                ch = *at;
            }
            if (len + 1 < cap)
            {
                out[len] = ch;
                len += 1;
            }
            at += 1;
        }
        ok = *at == '"';
    }
    if (cap > 0)
    {
        out[ok ? len : 0] = 0;
    }
    return ok;
}

static const char* json_find_closing_brace(const char* open_brace)
{
    const char* found = NULL;
    bool in_string = false;
    bool escaped = false;
    int depth = 0;
    for (const char* p = open_brace; p != NULL && *p != 0 && found == NULL; p += 1)
    {
        if (in_string)
        {
            if (escaped)
            {
                escaped = false;
            }
            else if (*p == '\\')
            {
                escaped = true;
            }
            else if (*p == '"')
            {
                in_string = false;
            }
        }
        else if (*p == '"')
        {
            in_string = true;
        }
        else if (*p == '{')
        {
            depth += 1;
        }
        else if (*p == '}')
        {
            depth -= 1;
            if (depth == 0)
            {
                found = p;
            }
        }
    }
    return found;
}

static bool text_contains_word_icase(const char* haystack, const char* word)
{
    bool found = false;
    if (haystack != NULL && word != NULL && word[0] != 0)
    {
        const size_t wlen = strlen(word);
        for (const char* p = haystack; *p != 0 && !found; p += 1)
        {
            size_t j = 0;
            while (j < wlen && p[j] != 0 &&
                   tolower((unsigned char)p[j]) == tolower((unsigned char)word[j]))
            {
                j += 1;
            }
            if (j == wlen)
            {
                const bool left_ok = p == haystack || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
                const bool right_ok = !(isalnum((unsigned char)p[wlen]) || p[wlen] == '_');
                found = left_ok && right_ok;
            }
        }
    }
    return found;
}

static OptRecordInfo parse_opt_verify_record(const char* record_path, const char* obj_path)
{
    OptRecordInfo info = { 0 };
    char obj_sha[65];
    const bool obj_hashed = hash_regular_file(obj_path, false, obj_sha);
    size_t len = 0;
    char* text = read_file_text(record_path, &len);
    if (!obj_hashed)
    {
        snprintf(info.error, sizeof(info.error), "can't hash compiled object %s", obj_path);
    }
    else if (text == NULL || len == 0)
    {
        snprintf(info.error, sizeof(info.error), "missing or empty --opt-verify record %s", record_path);
    }
    else
    {
        char format[64];
        char verdict[32];
        char rec_sha[80];
        const bool fmt_ok = json_find_string(text, "format", format, sizeof(format)) &&
                            strcmp(format, "buster-object-check/1") == 0;
        const bool verd_ok = json_find_string(text, "verdict", verdict, sizeof(verdict));
        const bool sha_ok = json_find_string(text, "object_sha256", rec_sha, sizeof(rec_sha));
        const bool fns_ok = json_find_u64(text, "functions", &info.functions);
        const bool chk_ok = json_find_u64(text, "checked", &info.checked);
        const char* fb_array = strstr(text, "\"fallbacks\":[");
        if (!fmt_ok || !verd_ok || !sha_ok || !fns_ok || !chk_ok || fb_array == NULL || info.checked > info.functions)
        {
            snprintf(info.error, sizeof(info.error), "malformed --opt-verify record %s", record_path);
        }
        else
        {
            info.parsed = true;
            info.verdict_pass = strcmp(verdict, "pass") == 0;
            info.hash_match = strcmp(rec_sha, obj_sha) == 0;
            if (!info.hash_match)
            {
                snprintf(info.error, sizeof(info.error), "--opt-verify object_sha256 mismatch");
            }
            uint64_t fb_sum = 0;
            char first_fn[128] = { 0 };
            char first_reason[192] = { 0 };
            const char* cursor = fb_array + strlen("\"fallbacks\":[");
            bool array_ok = true;
            while (array_ok && *cursor != 0 && *cursor != ']')
            {
                while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r' || *cursor == ',')
                {
                    cursor += 1;
                }
                if (*cursor == ']')
                {
                    break;
                }
                if (*cursor != '{')
                {
                    array_ok = false;
                }
                else
                {
                    const char* entry = cursor;
                    const char* close = json_find_closing_brace(entry);
                    if (close == NULL)
                    {
                        array_ok = false;
                    }
                    else
                    {
                        const size_t elen = (size_t)(close - entry + 1);
                        char* slice = xmalloc(elen + 1);
                        memcpy(slice, entry, elen);
                        slice[elen] = 0;
                        uint64_t count = 0;
                        if (!json_find_u64(slice, "count", &count))
                        {
                            array_ok = false;
                        }
                        else
                        {
                            fb_sum += count;
                            if (first_fn[0] == 0)
                            {
                                (void)json_find_string(slice, "first_function", first_fn, sizeof(first_fn));
                                (void)json_find_string(slice, "reason", first_reason, sizeof(first_reason));
                            }
                        }
                        free(slice);
                        cursor = close + 1;
                    }
                }
            }
            if (!array_ok || *cursor != ']')
            {
                info.parsed = false;
                snprintf(info.error, sizeof(info.error), "malformed fallbacks array in %s", record_path);
            }
            else
            {
                info.fallback_count = info.functions - info.checked;
                if (fb_sum != info.fallback_count)
                {
                    info.parsed = false;
                    snprintf(info.error, sizeof(info.error),
                             "--opt-verify fallback count mismatch (sum=%llu, functions-checked=%llu)",
                             (unsigned long long)fb_sum, (unsigned long long)info.fallback_count);
                }
                else if (info.fallback_count > 0)
                {
                    char raw[512];
                    snprintf(raw, sizeof(raw), "%llu fallback(s); first %s: %s",
                             (unsigned long long)info.fallback_count,
                             first_fn[0] != 0 ? first_fn : "<unknown>",
                             first_reason[0] != 0 ? first_reason : "<unspecified>");
                    char* clean = sanitize_tsv_field(raw, BUSTER_BEND_DIAG_LIMIT);
                    snprintf(info.detail, sizeof(info.detail), "%s", clean);
                    free(clean);
                }
                else
                {
                    strcpy(info.detail, "-");
                }
            }
        }
    }
    free(text);
    return info;
}

static uint64_t count_opt_report_fallbacks(const char* stderr_text, char* first_detail, size_t cap)
{
    uint64_t count = 0;
    if (cap > 0)
    {
        first_detail[0] = 0;
    }
    if (stderr_text != NULL)
    {
        const char* p = stderr_text;
        while (*p != 0)
        {
            const char* nl = strchr(p, '\n');
            const size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            char* line = xmalloc(len + 1);
            memcpy(line, p, len);
            line[len] = 0;
            if (strstr(line, "takes -O0's code:") != NULL || strstr(line, "1 lane (serial):") != NULL)
            {
                count += 1;
                if (cap > 0 && first_detail[0] == 0)
                {
                    char* clean = sanitize_tsv_field(line, cap - 1);
                    snprintf(first_detail, cap, "%s", clean);
                    free(clean);
                }
            }
            free(line);
            p = nl != NULL ? nl + 1 : p + len;
        }
    }
    return count;
}

static bool is_abnormal_compiler_output(const char* combined)
{
    const bool abnormal = combined == NULL || combined[0] == 0 ||
                          text_contains_icase(combined, "internal compiler error") ||
                          text_contains_icase(combined, "assertion") ||
                          text_contains_icase(combined, "segmentation fault") ||
                          text_contains_icase(combined, "out of memory") ||
                          text_contains_icase(combined, "cannot allocate memory") ||
                          text_contains_icase(combined, "fatal error: cannot open");
    return abnormal;
}

static bool is_unsupported_extension_diag(const char* combined)
{
    const bool has_error_tone = text_contains_icase(combined, "error:") ||
                                text_contains_icase(combined, "unsupported") ||
                                text_contains_icase(combined, "cannot guarantee") ||
                                text_contains_icase(combined, "not supported") ||
                                text_contains_icase(combined, "unknown attribute");
    const bool ext_hit = has_error_tone &&
                         (text_contains_word_icase(combined, "musttail") ||
                          text_contains_word_icase(combined, "preserve_none") ||
                          text_contains_word_icase(combined, "preserve_most") ||
                          text_contains_icase(combined, "#embed") ||
                          text_contains_icase(combined, "unsupported extension") ||
                          text_contains_icase(combined, "unsupported attribute") ||
                          text_contains_icase(combined, "unsupported clang"));
    return ext_hit;
}

static bool has_compiler_diagnostic(const char* combined)
{
    const bool diag = combined != NULL &&
                      (text_contains_icase(combined, "error:") || text_contains_icase(combined, "unsupported") ||
                       text_contains_icase(combined, "unknown ") || text_contains_icase(combined, "invalid ") ||
                       text_contains_icase(combined, "expected ") || text_contains_icase(combined, "undeclared") ||
                       text_contains_icase(combined, "incompatible") || text_contains_icase(combined, "refused") ||
                       text_contains_icase(combined, "reject") || text_contains_icase(combined, "cannot "));
    return diag;
}

// --- Bend C emission ---

static const char* const bend_node_emitter_js =
    "import * as fs from 'node:fs';\n"
    "import { pathToFileURL } from 'node:url';\n"
    "const bendDir = process.argv[1];\n"
    "const src = process.argv[2];\n"
    "const dst = process.argv[3];\n"
    "const Bend = await import(pathToFileURL(bendDir + '/bend.ts').href);\n"
    "const Comp = await import(pathToFileURL(bendDir + '/comp.ts').href);\n"
    "const book = Bend.book_nil();\n"
    "await Bend.book_load(book, src, '', new Map());\n"
    "Bend.book_valid(book, 0);\n"
    "fs.writeFileSync(dst, Comp.compile_book(book));\n";

typedef struct GeneratedInput GeneratedInput;
struct GeneratedInput
{
    bool ok;
    bool timed_out;
    bool harness_error;
    char* c_path;
    char* command;
    char* diag;
};

static void generated_input_clear(GeneratedInput* input)
{
    free(input->c_path);
    free(input->command);
    free(input->diag);
    *input = (GeneratedInput){ 0 };
}

static GeneratedInput prepare_generated_c(const ManifestCase* c, const char* bend_dir, const char* case_work,
                                          const char* generator_mode, bool require_pin)
{
    GeneratedInput out = { 0 };
    char* src_abs = format_alloc("%s/%s", bend_dir, c->source_path);
    char* dst_abs = format_alloc("%s/generated.c", case_work);
    char* bend2_dir = format_alloc("%s/bend2", bend_dir);
    char* main_ts = format_alloc("%s/bend2/main.ts", bend_dir);
    const char* mode = generator_mode != NULL && generator_mode[0] != 0 ? generator_mode : "auto";
    bool use_node = false;
    bool use_bun = false;
    bool use_custom = false;
    if (strcmp(mode, "auto") == 0)
    {
        if (command_available("node"))
        {
            use_node = true;
        }
        else if (command_available("bun"))
        {
            use_bun = true;
        }
    }
    else if (strcmp(mode, "node") == 0)
    {
        use_node = true;
    }
    else if (strcmp(mode, "bun") == 0)
    {
        use_bun = true;
    }
    else
    {
        use_custom = true;
    }
    if (!use_node && !use_bun && !use_custom)
    {
        out.harness_error = true;
        out.command = xstrdup("node|bun");
        out.diag = xstrdup("no Bend C generator runtime (node or bun) found on PATH");
    }
    else
    {
        char* argv_node[] = {
            "node", "--no-warnings", "--experimental-strip-types", "--input-type=module", "-e",
            (char*)bend_node_emitter_js, bend2_dir, src_abs, dst_abs, NULL
        };
        char* argv_bun[] = { "bun", main_ts, src_abs, "-o", dst_abs, NULL };
        char* argv_custom[] = { (char*)mode, src_abs, dst_abs, NULL };
        char** argv = use_node ? argv_node : use_bun ? argv_bun : argv_custom;
        if (use_node)
        {
            out.command = format_alloc("node --no-warnings --experimental-strip-types <bend2-emit> %s %s %s",
                                       bend2_dir, src_abs, dst_abs);
        }
        else
        {
            out.command = format_argv_command(argv);
        }
        (void)unlink(dst_abs);
        ProcessResult res = run_process_io(argv, case_work, c->compile_timeout_s * 1000, 0, c->fsize_mib);
        if (res.harness_error)
        {
            out.harness_error = true;
            out.diag = sanitize_tsv_field(res.harness_detail, BUSTER_BEND_DIAG_LIMIT);
        }
        else if (res.timed_out)
        {
            out.timed_out = true;
            out.diag = format_alloc("Bend C generation timed out after %ds", c->compile_timeout_s);
        }
        else if (res.exit_code != 0)
        {
            out.diag = first_meaningful_line(res.err_len != 0 ? res.err_data : res.out_data);
            if (strcmp(out.diag, "-") == 0)
            {
                free(out.diag);
                out.diag = format_alloc("Bend C generator exited with status %d", res.exit_code);
            }
        }
        else
        {
            char actual_sha[65];
            if (!hash_regular_file(dst_abs, false, actual_sha))
            {
                out.harness_error = true;
                out.diag = xstrdup("Bend C generator exited 0 without writing generated.c");
            }
            else if ((require_pin || c->has_generated_sha256) && c->has_generated_sha256 &&
                     strcmp(actual_sha, c->generated_sha256) != 0)
            {
                out.harness_error = true;
                out.diag = format_alloc("generated C SHA-256 mismatch (expected %s, got %s)", c->generated_sha256,
                                        actual_sha);
            }
            else
            {
                out.ok = true;
                out.c_path = xstrdup(dst_abs);
                out.diag = xstrdup("-");
            }
        }
        process_result_clear(&res);
    }
    free(src_abs);
    free(dst_abs);
    free(bend2_dir);
    free(main_ts);
    return out;
}

// --- Execution row & single-row runner ---

typedef struct ResultRow ResultRow;
struct ResultRow
{
    char* case_id;
    char* workload;
    char* group;
    char* suite;
    char* compiler;
    char* compiler_kind;
    char* requested_path;
    char* actual_path;
    char* fp_contract;
    char* variation;
    char* parallel_contract;
    ResultClass result_class;
    char* outcome;
    char* stage;
    int expect_exit;
    char* actual_exit;
    char* expect_output;
    char* actual_output;
    char* opt_fns;
    char* fallback_fns;
    char* fallback_detail;
    char* diag;
    char* command;
};

static void result_row_clear(ResultRow* row)
{
    free(row->case_id);
    free(row->workload);
    free(row->group);
    free(row->suite);
    free(row->compiler);
    free(row->compiler_kind);
    free(row->requested_path);
    free(row->actual_path);
    free(row->fp_contract);
    free(row->variation);
    free(row->parallel_contract);
    free(row->outcome);
    free(row->stage);
    free(row->actual_exit);
    free(row->expect_output);
    free(row->actual_output);
    free(row->opt_fns);
    free(row->fallback_fns);
    free(row->fallback_detail);
    free(row->diag);
    free(row->command);
    *row = (ResultRow){ 0 };
}

static ResultRow init_result_row(const ManifestCase* c, const CompilerSpec* comp)
{
    ResultRow row = {
        .case_id = xstrdup(c->case_id),
        .workload = xstrdup(c->workload),
        .group = xstrdup(c->group),
        .suite = xstrdup(c->suite),
        .compiler = xstrdup(comp->name),
        .compiler_kind = xstrdup(comp->reference ? "reference" : "driver"),
        .requested_path = xstrdup(comp->requested_path),
        .actual_path = xstrdup("none"),
        .fp_contract = xstrdup(c->fp_contract),
        .variation = xstrdup(c->variation),
        .parallel_contract = xstrdup(c->parallel_contract),
        .result_class = CLASS_UNRUN,
        .outcome = xstrdup("unrun:pending"),
        .stage = xstrdup("skip"),
        .expect_exit = c->expect_exit,
        .actual_exit = xstrdup("-"),
        .expect_output = sanitize_tsv_field(c->expect_stdout, BUSTER_BEND_OUTPUT_PREVIEW),
        .actual_output = xstrdup("-"),
        .opt_fns = xstrdup("-"),
        .fallback_fns = xstrdup("-"),
        .fallback_detail = xstrdup("-"),
        .diag = xstrdup("-"),
        .command = xstrdup("-"),
    };
    return row;
}

static void row_set_str(char** field, char* value)
{
    free(*field);
    *field = value;
}

static bool exact_stdout_matches(const ProcessResult* run_res, const char* expect_stdout)
{
    bool ok = !run_res->stdout_truncated;
    if (ok)
    {
        const size_t elen = strlen(expect_stdout);
        if (elen == 0)
        {
            ok = run_res->out_len == 0;
        }
        else
        {
            ok = run_res->out_len == elen + 1 && memcmp(run_res->out_data, expect_stdout, elen) == 0 &&
                 run_res->out_data[elen] == '\n';
        }
    }
    return ok;
}

static char* format_observed_stdout(const ProcessResult* run_res)
{
    char* out = NULL;
    if (run_res->out_len == 0)
    {
        out = xstrdup("<empty>");
    }
    else
    {
        Buffer preview = { 0 };
        const size_t limit = run_res->out_len < BUSTER_BEND_OUTPUT_PREVIEW ? run_res->out_len
                                                                           : BUSTER_BEND_OUTPUT_PREVIEW;
        for (size_t i = 0; i < limit; i += 1)
        {
            const unsigned char c = (unsigned char)run_res->out_data[i];
            if (i + 1 == run_res->out_len && c == '\n')
            {
                // Strip the single expected trailing newline for readable comparison.
            }
            else if (c == '\n')
            {
                buffer_append_text(&preview, "\\n");
            }
            else if (c == '\r')
            {
                buffer_append_text(&preview, "\\r");
            }
            else if (c == '\t')
            {
                buffer_append_text(&preview, "\\t");
            }
            else if (c < 0x20 || c == 0x7f)
            {
                buffer_append_format(&preview, "\\x%02x", c);
            }
            else
            {
                const char ch = (char)c;
                buffer_append(&preview, &ch, 1);
            }
        }
        if (run_res->stdout_truncated || run_res->out_len > limit)
        {
            buffer_append_text(&preview, "...");
        }
        else if (run_res->out_data[run_res->out_len - 1] != '\n')
        {
            buffer_append_text(&preview, "<no-newline>");
        }
        if (preview.length == 0)
        {
            buffer_append_text(&preview, "<newline>");
        }
        out = preview.data;
    }
    return out;
}

static ResultRow run_one_case_compiler(const ManifestCase* c, const CompilerSpec* comp, const char* c_input_path,
                                       const char* workdir, const char* linker_path)
{
    ResultRow row = init_result_row(c, comp);
    char* obj_path = format_alloc("%s/%s.o", workdir, comp->name);
    char* exe_path = format_alloc("%s/%s.exe", workdir, comp->name);
    char* rec_path = format_alloc("%s/%s.opt.jsonl", workdir, comp->name);
    (void)unlink(obj_path);
    (void)unlink(exe_path);
    (void)unlink(rec_path);

    // 1. Compile
    StringList comp_args = { 0 };
    string_list_add(&comp_args, comp->path);
    string_list_split_spaces(&comp_args, c->compile_flags);
    for (size_t i = 0; i < comp->extra_args.count; i += 1)
    {
        string_list_add(&comp_args, comp->extra_args.items[i]);
    }
    if (strcmp(c->fp_contract, "off") == 0 && comp->fp_off_flag != NULL && comp->fp_off_flag[0] != 0)
    {
        string_list_add(&comp_args, comp->fp_off_flag);
    }
    if (comp->opt_verify)
    {
        char* opt_arg = format_alloc("--opt-verify=%s", rec_path);
        string_list_add(&comp_args, opt_arg);
        free(opt_arg);
    }
    if (comp->opt_report)
    {
        string_list_add(&comp_args, "--opt-report");
    }
    string_list_add(&comp_args, "-c");
    string_list_add(&comp_args, c_input_path);
    string_list_add(&comp_args, "-o");
    string_list_add(&comp_args, obj_path);
    char** c_argv = xcalloc(comp_args.count + 1, sizeof(char*));
    for (size_t i = 0; i < comp_args.count; i += 1)
    {
        c_argv[i] = comp_args.items[i];
    }
    row_set_str(&row.stage, xstrdup("compile"));
    row_set_str(&row.command, format_argv_command(c_argv));

    ProcessResult cres = run_process_io(c_argv, workdir, c->compile_timeout_s * 1000, 0, c->fsize_mib);
    free(c_argv);
    string_list_clear(&comp_args);

    Buffer combined = { 0 };
    if (cres.err_len != 0)
    {
        buffer_append(&combined, cres.err_data, cres.err_len);
    }
    if (cres.out_len != 0)
    {
        if (combined.length != 0)
        {
            buffer_append(&combined, "\n", 1);
        }
        buffer_append(&combined, cres.out_data, cres.out_len);
    }
    if (combined.data == NULL)
    {
        buffer_reserve(&combined, 0);
    }

    uint64_t fallback_count = 0;
    bool compiled_ok = false;
    if (cres.harness_error)
    {
        row.result_class = CLASS_HARNESS_ERROR;
        row_set_str(&row.outcome, xstrdup("harness:compile"));
        row_set_str(&row.diag, sanitize_tsv_field(cres.harness_detail, BUSTER_BEND_DIAG_LIMIT));
    }
    else if (cres.timed_out)
    {
        row.result_class = CLASS_TIMEOUT;
        row_set_str(&row.outcome, xstrdup("compile:timeout"));
        row_set_str(&row.actual_exit, xstrdup("timeout"));
        row_set_str(&row.diag, format_alloc("compile exceeded %ds", c->compile_timeout_s));
    }
    else if (cres.signal != 0)
    {
        row.result_class = CLASS_BUILD_FAILURE;
        row_set_str(&row.outcome, format_alloc("compile:signal:%d", cres.signal));
        row_set_str(&row.actual_exit, format_alloc("sig:%d", cres.signal));
        row_set_str(&row.diag, first_meaningful_line(combined.data));
    }
    else if (cres.exit_code != 0)
    {
        row_set_str(&row.actual_exit, format_alloc("%d", cres.exit_code));
        char* err_line = first_matching_line(combined.data, "error:");
        if (err_line == NULL)
        {
            err_line = first_meaningful_line(combined.data);
        }
        row_set_str(&row.diag, err_line);
        if (is_abnormal_compiler_output(combined.data))
        {
            row.result_class = CLASS_BUILD_FAILURE;
            row_set_str(&row.outcome, format_alloc("compile:exit:%d", cres.exit_code));
        }
        else if (is_unsupported_extension_diag(combined.data))
        {
            row.result_class = CLASS_UNSUPPORTED_EXT;
            row_set_str(&row.outcome, xstrdup("compile:unsupported-extension"));
        }
        else if (has_compiler_diagnostic(combined.data))
        {
            row.result_class = CLASS_REFUSAL;
            row_set_str(&row.outcome, xstrdup("compile:refused"));
        }
        else
        {
            row.result_class = CLASS_BUILD_FAILURE;
            row_set_str(&row.outcome, format_alloc("compile:exit:%d", cres.exit_code));
        }
    }
    else
    {
        struct stat obj_stat;
        if (stat(obj_path, &obj_stat) != 0 || !S_ISREG(obj_stat.st_mode) || obj_stat.st_size <= 0)
        {
            row.result_class = CLASS_BUILD_FAILURE;
            row_set_str(&row.outcome, xstrdup("compile:no-object"));
            row_set_str(&row.diag, xstrdup("compiler exited 0 without producing a non-empty object"));
        }
        else
        {
            char report_first[BUSTER_BEND_DIAG_LIMIT + 1];
            const uint64_t report_fallbacks =
                comp->opt_report ? count_opt_report_fallbacks(combined.data, report_first, sizeof(report_first)) : 0;
            bool opt_ok = true;
            if (comp->opt_verify)
            {
                OptRecordInfo rec = parse_opt_verify_record(rec_path, obj_path);
                if (!rec.parsed || !rec.hash_match)
                {
                    row.result_class = CLASS_HARNESS_ERROR;
                    row_set_str(&row.outcome, xstrdup("harness:opt-record"));
                    row_set_str(&row.diag, sanitize_tsv_field(rec.error, BUSTER_BEND_DIAG_LIMIT));
                    opt_ok = false;
                }
                else if (!rec.verdict_pass)
                {
                    row.result_class = CLASS_BUILD_FAILURE;
                    row_set_str(&row.outcome, xstrdup("compile:opt-verify-fail"));
                    row_set_str(&row.diag, xstrdup("--opt-verify reported verdict=fail"));
                    opt_ok = false;
                }
                else if (comp->opt_report && report_fallbacks > 0 && rec.fallback_count == 0)
                {
                    row.result_class = CLASS_HARNESS_ERROR;
                    row_set_str(&row.outcome, xstrdup("harness:opt-record"));
                    row_set_str(&row.diag,
                                xstrdup("--opt-report reported fallback(s) not reflected in --opt-verify record"));
                    opt_ok = false;
                }
                else
                {
                    fallback_count = rec.fallback_count;
                    row_set_str(&row.opt_fns, format_alloc("%llu/%llu", (unsigned long long)rec.checked,
                                                           (unsigned long long)rec.functions));
                    row_set_str(&row.fallback_fns, format_alloc("%llu", (unsigned long long)rec.fallback_count));
                    row_set_str(&row.fallback_detail, xstrdup(rec.detail));
                }
            }
            else if (comp->opt_report)
            {
                fallback_count = report_fallbacks;
                row_set_str(&row.fallback_fns, format_alloc("%llu", (unsigned long long)fallback_count));
                if (fallback_count > 0)
                {
                    row_set_str(&row.fallback_detail,
                                format_alloc("%llu fallback(s); %s", (unsigned long long)fallback_count, report_first));
                }
            }
            if (opt_ok)
            {
                if (fallback_count > 0)
                {
                    row_set_str(&row.actual_path, format_alloc("%s-fallback-O0", comp->requested_path));
                }
                else
                {
                    row_set_str(&row.actual_path, xstrdup(comp->requested_path));
                }
                compiled_ok = true;
            }
        }
    }
    buffer_clear(&combined);
    process_result_clear(&cres);

    // 2. Link
    bool linked_ok = false;
    if (compiled_ok)
    {
        StringList link_args = { 0 };
        string_list_add(&link_args, linker_path);
        string_list_add(&link_args, "-no-pie");
        string_list_add(&link_args, obj_path);
        string_list_split_spaces(&link_args, c->link_flags);
        string_list_add(&link_args, "-o");
        string_list_add(&link_args, exe_path);
        char** l_argv = xcalloc(link_args.count + 1, sizeof(char*));
        for (size_t i = 0; i < link_args.count; i += 1)
        {
            l_argv[i] = link_args.items[i];
        }
        row_set_str(&row.stage, xstrdup("link"));
        row_set_str(&row.command, format_argv_command(l_argv));
        ProcessResult lres = run_process_io(l_argv, workdir, c->compile_timeout_s * 1000, 0, c->fsize_mib);
        free(l_argv);
        string_list_clear(&link_args);
        if (lres.harness_error)
        {
            row.result_class = CLASS_HARNESS_ERROR;
            row_set_str(&row.outcome, xstrdup("harness:link"));
            row_set_str(&row.diag, sanitize_tsv_field(lres.harness_detail, BUSTER_BEND_DIAG_LIMIT));
        }
        else if (lres.timed_out)
        {
            row.result_class = CLASS_TIMEOUT;
            row_set_str(&row.outcome, xstrdup("link:timeout"));
            row_set_str(&row.actual_exit, xstrdup("timeout"));
            row_set_str(&row.diag, format_alloc("link exceeded %ds", c->compile_timeout_s));
        }
        else if (lres.signal != 0)
        {
            row.result_class = CLASS_BUILD_FAILURE;
            row_set_str(&row.outcome, format_alloc("link:signal:%d", lres.signal));
            row_set_str(&row.actual_exit, format_alloc("sig:%d", lres.signal));
            row_set_str(&row.diag, first_meaningful_line(lres.err_data));
        }
        else if (lres.exit_code != 0)
        {
            row.result_class = CLASS_BUILD_FAILURE;
            row_set_str(&row.outcome, xstrdup("link:failed"));
            row_set_str(&row.actual_exit, format_alloc("%d", lres.exit_code));
            row_set_str(&row.diag, first_meaningful_line(lres.err_len != 0 ? lres.err_data : lres.out_data));
        }
        else
        {
            linked_ok = true;
        }
        process_result_clear(&lres);
    }

    // 3. Execute and compare exit status and exact stdout
    if (linked_ok)
    {
        StringList run_args = { 0 };
        string_list_add(&run_args, exe_path);
        string_list_split_spaces(&run_args, c->input_args);
        char** r_argv = xcalloc(run_args.count + 1, sizeof(char*));
        for (size_t i = 0; i < run_args.count; i += 1)
        {
            r_argv[i] = run_args.items[i];
        }
        row_set_str(&row.stage, xstrdup("run"));
        row_set_str(&row.command, format_argv_command(r_argv));
        ProcessResult rres = run_process_io(r_argv, workdir, c->run_timeout_s * 1000, c->stack_kib, c->fsize_mib);
        free(r_argv);
        string_list_clear(&run_args);

        if (rres.harness_error)
        {
            row.result_class = CLASS_HARNESS_ERROR;
            row_set_str(&row.outcome, xstrdup("harness:run"));
            row_set_str(&row.diag, sanitize_tsv_field(rres.harness_detail, BUSTER_BEND_DIAG_LIMIT));
        }
        else if (rres.timed_out)
        {
            row.result_class = CLASS_TIMEOUT;
            row_set_str(&row.outcome, xstrdup("run:timeout"));
            row_set_str(&row.actual_exit, xstrdup("timeout"));
            row_set_str(&row.actual_output, format_observed_stdout(&rres));
            row_set_str(&row.diag, format_alloc("execution exceeded %ds", c->run_timeout_s));
        }
        else if (rres.signal != 0)
        {
            row.result_class = CLASS_EXEC_FAILURE;
            row_set_str(&row.outcome, format_alloc("run:signal:%d", rres.signal));
            row_set_str(&row.actual_exit, format_alloc("sig:%d", rres.signal));
            row_set_str(&row.actual_output, format_observed_stdout(&rres));
            row_set_str(&row.diag, first_meaningful_line(rres.err_data));
        }
        else if (rres.exit_code != c->expect_exit)
        {
            row.result_class = CLASS_EXEC_FAILURE;
            row_set_str(&row.outcome, format_alloc("run:exit:%d", rres.exit_code));
            row_set_str(&row.actual_exit, format_alloc("%d", rres.exit_code));
            row_set_str(&row.actual_output, format_observed_stdout(&rres));
            row_set_str(&row.diag, first_meaningful_line(rres.err_data));
        }
        else
        {
            row_set_str(&row.actual_exit, format_alloc("%d", rres.exit_code));
            row_set_str(&row.actual_output, format_observed_stdout(&rres));
            if (!exact_stdout_matches(&rres, c->expect_stdout))
            {
                row.result_class = CLASS_WRONG_OUTPUT;
                row_set_str(&row.outcome, xstrdup("run:wrong-output"));
                row_set_str(&row.diag,
                            format_alloc("stdout mismatch (expected '%s', got '%s')", row.expect_output,
                                         row.actual_output));
            }
            else if (fallback_count > 0)
            {
                row.result_class = CLASS_FALLBACK;
                row_set_str(&row.outcome, xstrdup("fallback:pass"));
                row_set_str(&row.diag, xstrdup("-"));
            }
            else
            {
                row.result_class = CLASS_PASS;
                row_set_str(&row.outcome, xstrdup("pass"));
                row_set_str(&row.diag, xstrdup("-"));
            }
        }
        process_result_clear(&rres);
    }

    free(obj_path);
    free(exe_path);
    free(rec_path);
    return row;
}

// --- TSV and Markdown reporting ---

static bool write_results_tsv(const char* path, const ResultRow* rows, size_t count)
{
    Buffer buffer = { 0 };
    buffer_append_text(&buffer, BUSTER_BEND_RESULT_HEADER);
    for (size_t i = 0; i < count; i += 1)
    {
        const ResultRow* r = &rows[i];
        buffer_append_format(&buffer,
                             "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                             r->case_id, r->workload, r->group, r->suite, r->compiler, r->compiler_kind,
                             r->requested_path, r->actual_path, r->fp_contract, r->variation, r->parallel_contract,
                             result_class_names[r->result_class], r->outcome, r->stage, r->expect_exit, r->actual_exit,
                             r->expect_output, r->actual_output, r->opt_fns, r->fallback_fns, r->fallback_detail,
                             r->diag, r->command);
    }
    const bool ok = write_file_text(path, buffer.data, buffer.length);
    buffer_clear(&buffer);
    return ok;
}

static void append_group_summary(Buffer* md, const char* title, const char* group, const CompilerList* compilers,
                                 const ResultRow* rows, size_t count)
{
    size_t group_rows = 0;
    for (size_t i = 0; i < count; i += 1)
    {
        if (strcmp(rows[i].group, group) == 0)
        {
            group_rows += 1;
        }
    }
    if (group_rows > 0)
    {
        buffer_append_format(md, "### %s\n\n", title);
        buffer_append_text(md,
                           "| Compiler | Kind | pass | fallback | unsupported-ext | refusal | timeout | wrong-output | "
                           "exec-failure | build-failure | unrun | harness-error |\n"
                           "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n");
        for (size_t ci = 0; ci < compilers->count; ci += 1)
        {
            const CompilerSpec* comp = &compilers->items[ci];
            size_t counts[CLASS_COUNT] = { 0 };
            for (size_t ri = 0; ri < count; ri += 1)
            {
                if (strcmp(rows[ri].group, group) == 0 && strcmp(rows[ri].compiler, comp->name) == 0)
                {
                    counts[rows[ri].result_class] += 1;
                }
            }
            buffer_append_format(md, "| `%s` | %s | %zu | %zu | %zu | %zu | %zu | %zu | %zu | %zu | %zu | %zu |\n",
                                 comp->name, comp->reference ? "reference" : "driver", counts[CLASS_PASS],
                                 counts[CLASS_FALLBACK], counts[CLASS_UNSUPPORTED_EXT], counts[CLASS_REFUSAL],
                                 counts[CLASS_TIMEOUT], counts[CLASS_WRONG_OUTPUT], counts[CLASS_EXEC_FAILURE],
                                 counts[CLASS_BUILD_FAILURE], counts[CLASS_UNRUN], counts[CLASS_HARNESS_ERROR]);
        }
        buffer_append_text(md,
                           "\n| Case | Compiler | Path | FP | Class | Outcome | Exit | Output | Opt fns | Fallbacks | "
                           "Detail |\n"
                           "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
        for (size_t ri = 0; ri < count; ri += 1)
        {
            const ResultRow* r = &rows[ri];
            if (strcmp(r->group, group) == 0)
            {
                const char* detail = strcmp(r->diag, "-") != 0 ? r->diag : r->fallback_detail;
                buffer_append_format(md,
                                     "| `%s` | `%s` | `%s` -> `%s` | `%s` | `%s` | `%s` | `%s` (exp `%d`) | `%s` (exp "
                                     "`%s`) | `%s` | `%s` | %s |\n",
                                     r->case_id, r->compiler, r->requested_path, r->actual_path, r->fp_contract,
                                     result_class_names[r->result_class], r->outcome, r->actual_exit, r->expect_exit,
                                     r->actual_output, r->expect_output, r->opt_fns, r->fallback_fns, detail);
            }
        }
        buffer_append_text(md, "\n");
    }
}

static bool write_summary_md(const char* path, const Manifest* manifest, const char* suite, const char* group,
                             const char* mode, const CompilerList* compilers, const ResultRow* rows, size_t count)
{
    Buffer md = { 0 };
    buffer_append_format(&md,
                         "## Bend pinned C execution comparison (`suite=%s`, `group=%s`, `mode=%s`)\n\n"
                         "- Bend revision: `%s` (`%s`, license `%s`)\n"
                         "- Manifest SHA-256: `%s`\n"
                         "- Rows accounted for: `%zu`\n\n",
                         suite, group, mode, manifest->source_revision, manifest->source_repo,
                         manifest->source_license, manifest->manifest_sha256, count);
    append_group_summary(&md, "Hand-written C (`bench/runtime/*/main.c`)", "handwritten", compilers, rows, count);
    append_group_summary(&md, "Bend-generated C (emitted from `main.bend`)", "generated", compilers, rows, count);

    size_t flagged = 0;
    for (size_t i = 0; i < count; i += 1)
    {
        if (rows[i].result_class != CLASS_PASS)
        {
            flagged += 1;
        }
    }
    if (flagged > 0)
    {
        buffer_append_format(&md, "### Flagged non-pass rows (%zu)\n\n", flagged);
        for (size_t i = 0; i < count; i += 1)
        {
            const ResultRow* r = &rows[i];
            if (r->result_class != CLASS_PASS)
            {
                buffer_append_format(&md,
                                     "- `%s` (`%s`, `%s`): class=`%s`, outcome=`%s`, expect=`%d`/`%s`, "
                                     "actual=`%s`/`%s`, fallbacks=`%s` (`%s`), diag=`%s`, command=`%s`\n",
                                     r->case_id, r->workload, r->compiler, result_class_names[r->result_class],
                                     r->outcome, r->expect_exit, r->expect_output, r->actual_exit, r->actual_output,
                                     r->fallback_fns, r->fallback_detail, r->diag, r->command);
            }
        }
        buffer_append_text(&md, "\n");
    }
    const bool ok = write_file_text(path, md.data, md.length);
    buffer_clear(&md);
    return ok;
}

static void print_row_flags(const ResultRow* rows, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        const ResultRow* r = &rows[i];
        if (r->result_class != CLASS_PASS)
        {
            fprintf(stderr,
                    "bend-exec: FLAG workload=%s case=%s group=%s compiler=%s class=%s outcome=%s "
                    "expect=%d/%s actual=%s/%s opt_fns=%s fallbacks=%s diag=%s command=%s\n",
                    r->workload, r->case_id, r->group, r->compiler, result_class_names[r->result_class], r->outcome,
                    r->expect_exit, r->expect_output, r->actual_exit, r->actual_output, r->opt_fns, r->fallback_fns,
                    r->diag, r->command);
        }
    }
}

// --- TSV verifier ---

typedef struct VerifyOptions VerifyOptions;
struct VerifyOptions
{
    const char* results_path;
    const char* manifest_path;
    const char* bend_dir;
    const char* suite;
    const char* group;
    bool require_pin;
    bool account_all;
    StringList workloads;
    CompilerList compilers;
};

static bool parse_opt_fns_pair(const char* text, uint64_t* checked, uint64_t* total)
{
    bool ok = false;
    const char* slash = text != NULL ? strchr(text, '/') : NULL;
    if (slash != NULL && slash != text && slash[1] != 0)
    {
        char left[32];
        const size_t llen = (size_t)(slash - text);
        if (llen < sizeof(left))
        {
            memcpy(left, text, llen);
            left[llen] = 0;
            ok = parse_u64_strict(left, checked) && parse_u64_strict(slash + 1, total) && *checked <= *total;
        }
    }
    return ok;
}

static bool verify_row_consistency(const ManifestCase* c, const CompilerSpec* comp, char* const f[], size_t line_no)
{
    bool ok = true;
    ResultClass cls = CLASS_PASS;
    int row_expect_exit = 0;
    if (!parse_result_class(f[11], &cls))
    {
        fprintf(stderr, "bend-exec verify: line %zu: unknown class '%s'\n", line_no, f[11]);
        ok = false;
    }
    else if (strcmp(f[1], c->workload) != 0 || strcmp(f[2], c->group) != 0 || strcmp(f[3], c->suite) != 0 ||
             strcmp(f[5], comp->reference ? "reference" : "driver") != 0 || strcmp(f[8], c->fp_contract) != 0 ||
             strcmp(f[9], c->variation) != 0 || strcmp(f[10], c->parallel_contract) != 0 ||
             !parse_int_strict(f[14], &row_expect_exit) || row_expect_exit != c->expect_exit ||
             strcmp(f[16], c->expect_stdout) != 0)
    {
        fprintf(stderr, "bend-exec verify: line %zu: %s/%s metadata contradicts manifest\n", line_no, f[0], f[4]);
        ok = false;
    }
    if (ok && !valid_requested_path(f[6]))
    {
        fprintf(stderr, "bend-exec verify: line %zu: %s/%s invalid requested_path '%s'\n", line_no, f[0], f[4], f[6]);
        ok = false;
    }
    uint64_t opt_checked = 0;
    uint64_t opt_total = 0;
    bool has_opt_fns = false;
    uint64_t fb_num = 0;
    bool has_fb_num = false;
    if (ok && strcmp(f[18], "-") != 0)
    {
        has_opt_fns = parse_opt_fns_pair(f[18], &opt_checked, &opt_total);
        if (!has_opt_fns)
        {
            fprintf(stderr, "bend-exec verify: line %zu: invalid opt_fns '%s'\n", line_no, f[18]);
            ok = false;
        }
    }
    if (ok && strcmp(f[19], "-") != 0)
    {
        has_fb_num = parse_u64_strict(f[19], &fb_num);
        if (!has_fb_num)
        {
            fprintf(stderr, "bend-exec verify: line %zu: invalid fallback_fns '%s'\n", line_no, f[19]);
            ok = false;
        }
    }
    if (ok && has_opt_fns && !has_fb_num)
    {
        fprintf(stderr, "bend-exec verify: line %zu: %s/%s opt_fns %s is missing fallback_fns\n", line_no, f[0], f[4],
                f[18]);
        ok = false;
    }
    if (ok && has_opt_fns && has_fb_num && opt_checked + fb_num != opt_total)
    {
        fprintf(stderr, "bend-exec verify: line %zu: %s/%s opt_fns %s contradicts fallback_fns %s\n", line_no, f[0],
                f[4], f[18], f[19]);
        ok = false;
    }
    if (ok && cls != CLASS_UNRUN && strcmp(f[22], "-") == 0)
    {
        fprintf(stderr, "bend-exec verify: line %zu: %s/%s executed row is missing its command\n", line_no, f[0], f[4]);
        ok = false;
    }
    if (ok)
    {
        int actual_exit_num = 0;
        const bool actual_exit_is_int = parse_int_strict(f[15], &actual_exit_num);
        char* expected_fallback_path = format_alloc("%s-fallback-O0", f[6]);
        const bool has_fallbacks = has_fb_num && fb_num > 0;
        const bool pre_compile_ok = strcmp(f[7], "none") == 0 && !has_opt_fns && !has_fb_num;
        const bool post_compile_ok =
            has_fallbacks ? (strcmp(f[7], expected_fallback_path) == 0) : (strcmp(f[7], f[6]) == 0);
        if (cls == CLASS_PASS)
        {
            ok = strcmp(f[12], "pass") == 0 && strcmp(f[13], "run") == 0 && actual_exit_is_int &&
                 actual_exit_num == c->expect_exit && strcmp(f[17], c->expect_stdout) == 0 && !has_fallbacks &&
                 (!has_opt_fns || opt_checked == opt_total) && strcmp(f[7], f[6]) == 0;
        }
        else if (cls == CLASS_FALLBACK)
        {
            ok = strcmp(f[12], "fallback:pass") == 0 && strcmp(f[13], "run") == 0 && actual_exit_is_int &&
                 actual_exit_num == c->expect_exit && strcmp(f[17], c->expect_stdout) == 0 && has_fallbacks &&
                 strcmp(f[7], expected_fallback_path) == 0;
        }
        else if (cls == CLASS_UNSUPPORTED_EXT)
        {
            ok = strcmp(f[12], "compile:unsupported-extension") == 0 && strcmp(f[13], "compile") == 0 &&
                 pre_compile_ok && actual_exit_is_int && actual_exit_num != 0;
        }
        else if (cls == CLASS_REFUSAL)
        {
            ok = strcmp(f[12], "compile:refused") == 0 && strcmp(f[13], "compile") == 0 && pre_compile_ok &&
                 actual_exit_is_int && actual_exit_num != 0;
        }
        else if (cls == CLASS_TIMEOUT)
        {
            const bool gen_to =
                strcmp(f[12], "generate:timeout") == 0 && strcmp(f[13], "generate") == 0 && pre_compile_ok;
            const bool cmp_to =
                strcmp(f[12], "compile:timeout") == 0 && strcmp(f[13], "compile") == 0 && pre_compile_ok;
            const bool lnk_to = strcmp(f[12], "link:timeout") == 0 && strcmp(f[13], "link") == 0 && post_compile_ok;
            const bool run_to = strcmp(f[12], "run:timeout") == 0 && strcmp(f[13], "run") == 0 && post_compile_ok;
            ok = strcmp(f[15], "timeout") == 0 && (gen_to || cmp_to || lnk_to || run_to);
        }
        else if (cls == CLASS_WRONG_OUTPUT)
        {
            ok = strcmp(f[12], "run:wrong-output") == 0 && strcmp(f[13], "run") == 0 && actual_exit_is_int &&
                 actual_exit_num == c->expect_exit && strcmp(f[17], c->expect_stdout) != 0 && post_compile_ok;
        }
        else if (cls == CLASS_EXEC_FAILURE)
        {
            int code = 0;
            int sig_actual = 0;
            const bool exit_ok = strncmp(f[12], "run:exit:", 9) == 0 && parse_int_strict(f[12] + 9, &code) &&
                                 code != c->expect_exit && actual_exit_is_int && actual_exit_num == code;
            const bool sig_ok = strncmp(f[12], "run:signal:", 11) == 0 && parse_int_strict(f[12] + 11, &code) &&
                                code > 0 && strncmp(f[15], "sig:", 4) == 0 &&
                                parse_int_strict(f[15] + 4, &sig_actual) && sig_actual == code;
            ok = strcmp(f[13], "run") == 0 && (exit_ok || sig_ok) && post_compile_ok;
        }
        else if (cls == CLASS_BUILD_FAILURE)
        {
            int code = 0;
            int sig_actual = 0;
            const bool c_exit = strncmp(f[12], "compile:exit:", 13) == 0 && parse_int_strict(f[12] + 13, &code) &&
                                code != 0 && actual_exit_is_int && actual_exit_num == code;
            const bool c_sig = strncmp(f[12], "compile:signal:", 15) == 0 && parse_int_strict(f[12] + 15, &code) &&
                               code > 0 && strncmp(f[15], "sig:", 4) == 0 &&
                               parse_int_strict(f[15] + 4, &sig_actual) && sig_actual == code;
            const bool l_sig = strncmp(f[12], "link:signal:", 12) == 0 && parse_int_strict(f[12] + 12, &code) &&
                               code > 0 && strncmp(f[15], "sig:", 4) == 0 &&
                               parse_int_strict(f[15] + 4, &sig_actual) && sig_actual == code;
            const bool gen_fail = strcmp(f[12], "generate:failed") == 0 && strcmp(f[13], "generate") == 0 &&
                                  pre_compile_ok && strcmp(f[15], "-") == 0;
            const bool cmp_noobj = strcmp(f[12], "compile:no-object") == 0 && strcmp(f[13], "compile") == 0 &&
                                   pre_compile_ok && strcmp(f[15], "-") == 0;
            const bool cmp_optv = strcmp(f[12], "compile:opt-verify-fail") == 0 && strcmp(f[13], "compile") == 0 &&
                                  pre_compile_ok && strcmp(f[15], "-") == 0;
            const bool cmp_exit = strcmp(f[13], "compile") == 0 && pre_compile_ok && c_exit;
            const bool cmp_sig = strcmp(f[13], "compile") == 0 && pre_compile_ok && c_sig;
            const bool lnk_fail = strcmp(f[12], "link:failed") == 0 && strcmp(f[13], "link") == 0 && post_compile_ok &&
                                  actual_exit_is_int && actual_exit_num != 0;
            const bool lnk_sig = strcmp(f[13], "link") == 0 && post_compile_ok && l_sig;
            ok = gen_fail || cmp_noobj || cmp_optv || cmp_exit || cmp_sig || lnk_fail || lnk_sig;
        }
        else if (cls == CLASS_UNRUN)
        {
            ok = strncmp(f[12], "unrun:", 6) == 0 && f[12][6] != 0 && strcmp(f[13], "skip") == 0 && pre_compile_ok &&
                 strcmp(f[15], "-") == 0 && strcmp(f[17], "-") == 0;
        }
        else if (cls == CLASS_HARNESS_ERROR)
        {
            fprintf(stderr, "bend-exec verify: line %zu: %s/%s records a harness error (%s)\n", line_no, f[0], f[4],
                    f[12]);
            ok = false;
        }
        if (!ok && cls != CLASS_HARNESS_ERROR)
        {
            fprintf(stderr,
                    "bend-exec verify: line %zu: %s/%s class '%s' contradicts path/stage/outcome/exit/output/fallbacks\n",
                    line_no, f[0], f[4], f[11]);
        }
        free(expected_fallback_path);
    }
    return ok;
}

static bool verify_results_file(const VerifyOptions* options, bool quiet)
{
    Manifest manifest = { 0 };
    bool ok = manifest_load(options->manifest_path, &manifest);
    if (ok && options->require_pin)
    {
        if (options->bend_dir == NULL)
        {
            if (!quiet)
            {
                fputs("bend-exec verify: --require-pin requires --bend-dir DIR\n", stderr);
            }
            ok = false;
        }
        else
        {
            ok = verify_checkout_pins(&manifest, options->bend_dir, options->suite,
                                      options->account_all ? "all" : options->group,
                                      options->account_all ? NULL : &options->workloads, false, quiet);
        }
    }
    if (ok && options->compilers.count == 0)
    {
        if (!quiet)
        {
            fputs("bend-exec verify: needs at least one --driver or --reference compiler\n", stderr);
        }
        ok = false;
    }

    // Determine expected cases in manifest order.
    size_t* expected_cases = NULL;
    size_t expected_case_count = 0;
    if (ok)
    {
        expected_cases = xcalloc(manifest.case_count, sizeof(size_t));
        for (size_t i = 0; i < manifest.case_count; i += 1)
        {
            const ManifestCase* c = &manifest.cases[i];
            const bool in_suite = case_matches_suite(c, options->suite);
            const bool in_filter = case_matches_group(c, options->group) &&
                                   case_matches_workloads(c, &options->workloads);
            if (in_suite && (options->account_all || in_filter))
            {
                expected_cases[expected_case_count] = i;
                expected_case_count += 1;
            }
        }
        ok = expected_case_count > 0;
        if (!ok && !quiet)
        {
            fprintf(stderr, "bend-exec verify: selection suite=%s group=%s matched 0 manifest cases\n", options->suite,
                    options->group);
        }
    }

    size_t text_len = 0;
    char* text = ok ? read_file_text(options->results_path, &text_len) : NULL;
    if (ok && text == NULL)
    {
        if (!quiet)
        {
            fprintf(stderr, "bend-exec verify: can't read %s\n", options->results_path);
        }
        ok = false;
    }
    bool* seen = ok ? xcalloc(expected_case_count * options->compilers.count, sizeof(bool)) : NULL;
    size_t row_count = 0;
    if (ok)
    {
        char* cursor = text;
        size_t line_no = 0;
        while (ok && cursor != NULL && *cursor != 0)
        {
            line_no += 1;
            char* nl = strchr(cursor, '\n');
            if (nl != NULL)
            {
                *nl = 0;
            }
            if (line_no == 1)
            {
                const size_t hlen = strlen(BUSTER_BEND_RESULT_HEADER) - 1;
                if (strlen(cursor) != hlen || memcmp(cursor, BUSTER_BEND_RESULT_HEADER, hlen) != 0)
                {
                    if (!quiet)
                    {
                        fprintf(stderr, "bend-exec verify: %s: wrong TSV header\n", options->results_path);
                    }
                    ok = false;
                }
            }
            else if (cursor[0] != 0)
            {
                char* fields[BUSTER_BEND_RESULT_COLS + 1];
                const size_t n = split_tsv_line(cursor, fields, BUSTER_BEND_RESULT_COLS);
                if (n != BUSTER_BEND_RESULT_COLS)
                {
                    if (!quiet)
                    {
                        fprintf(stderr, "bend-exec verify: line %zu: expected %d columns, got %zu\n", line_no,
                                BUSTER_BEND_RESULT_COLS, n);
                    }
                    ok = false;
                }
                else
                {
                    size_t case_slot = SIZE_MAX;
                    for (size_t i = 0; i < expected_case_count && case_slot == SIZE_MAX; i += 1)
                    {
                        if (strcmp(manifest.cases[expected_cases[i]].case_id, fields[0]) == 0)
                        {
                            case_slot = i;
                        }
                    }
                    size_t comp_slot = SIZE_MAX;
                    for (size_t i = 0; i < options->compilers.count && comp_slot == SIZE_MAX; i += 1)
                    {
                        if (strcmp(options->compilers.items[i].name, fields[4]) == 0)
                        {
                            comp_slot = i;
                        }
                    }
                    if (case_slot == SIZE_MAX || comp_slot == SIZE_MAX)
                    {
                        if (!quiet)
                        {
                            fprintf(stderr, "bend-exec verify: line %zu: unexpected case/compiler %s/%s\n", line_no,
                                    fields[0], fields[4]);
                        }
                        ok = false;
                    }
                    else
                    {
                        const size_t idx = case_slot * options->compilers.count + comp_slot;
                        if (seen[idx])
                        {
                            if (!quiet)
                            {
                                fprintf(stderr, "bend-exec verify: line %zu: duplicate row for %s/%s\n", line_no,
                                        fields[0], fields[4]);
                            }
                            ok = false;
                        }
                        else
                        {
                            seen[idx] = true;
                            row_count += 1;
                            const ManifestCase* c = &manifest.cases[expected_cases[case_slot]];
                            const CompilerSpec* comp = &options->compilers.items[comp_slot];
                            ok = verify_row_consistency(c, comp, fields, line_no);
                        }
                    }
                }
            }
            cursor = nl != NULL ? nl + 1 : NULL;
        }
    }
    if (ok)
    {
        for (size_t ci = 0; ci < expected_case_count; ci += 1)
        {
            for (size_t di = 0; di < options->compilers.count; di += 1)
            {
                if (!seen[ci * options->compilers.count + di])
                {
                    if (!quiet)
                    {
                        fprintf(stderr, "bend-exec verify: missing row for case %s compiler %s\n",
                                manifest.cases[expected_cases[ci]].case_id, options->compilers.items[di].name);
                    }
                    ok = false;
                }
            }
        }
    }
    if (ok && !quiet)
    {
        printf("bend-exec verify: %zu cases, %zu compilers, %zu rows, 0 problems\n", expected_case_count,
               options->compilers.count, row_count);
    }
    free(seen);
    free(text);
    free(expected_cases);
    manifest_clear(&manifest);
    return ok;
}

// --- Full run orchestration ---

typedef struct RunConfig RunConfig;
struct RunConfig
{
    const char* manifest_path;
    const char* bend_dir;
    const char* output_path;
    const char* summary_path;
    const char* work_dir;
    const char* suite;
    const char* group;
    const char* mode;
    const char* generator;
    const char* linker;
    bool require_pin;
    bool account_all;
    StringList workloads;
    StringList skip_cases;
    CompilerList compilers;
};

static int run_suite_command(const RunConfig* config)
{
    int exit_code = 2;
    Manifest manifest = { 0 };
    bool ok = manifest_load(config->manifest_path, &manifest);
    if (ok && config->compilers.count == 0)
    {
        fputs("bend-exec: run needs at least one --reference or --driver compiler\n", stderr);
        ok = false;
    }
    if (ok)
    {
        for (size_t i = 0; ok && i < config->compilers.count; i += 1)
        {
            if (!valid_requested_path(config->compilers.items[i].requested_path))
            {
                fprintf(stderr, "bend-exec: invalid requested path '%s' for compiler '%s'\n",
                        config->compilers.items[i].requested_path, config->compilers.items[i].name);
                ok = false;
            }
        }
    }
    if (ok && strcmp(config->mode, "strict") != 0 && strcmp(config->mode, "report") != 0)
    {
        fprintf(stderr, "bend-exec: --mode must be strict or report (got '%s')\n", config->mode);
        ok = false;
    }
    char* bend_root = ok ? resolve_path_from_cwd(config->bend_dir, false, true) : NULL;
    char* linker_abs = ok ? resolve_path_from_cwd(config->linker, true, false) : NULL;
    char* generator_abs = NULL;
    if (ok)
    {
        const char* gen = config->generator != NULL ? config->generator : "auto";
        if (strcmp(gen, "auto") == 0 || strcmp(gen, "node") == 0 || strcmp(gen, "bun") == 0)
        {
            generator_abs = xstrdup(gen);
        }
        else
        {
            generator_abs = resolve_path_from_cwd(gen, true, false);
        }
    }
    if (ok && config->require_pin)
    {
        ok = verify_checkout_pins(&manifest, bend_root, config->suite, config->group, &config->workloads, false, false);
    }
    char* work_root = NULL;
    bool temp_work = false;
    if (ok)
    {
        if (config->work_dir != NULL)
        {
            ok = make_directory(config->work_dir);
            if (!ok)
            {
                fprintf(stderr, "bend-exec: can't create work directory %s\n", config->work_dir);
            }
            else
            {
                work_root = resolve_path_from_cwd(config->work_dir, false, true);
            }
        }
        else
        {
            char tmpl[] = "/tmp/bend-exec-work.XXXXXX";
            ok = mkdtemp(tmpl) != NULL;
            if (ok)
            {
                work_root = xstrdup(tmpl);
                temp_work = true;
            }
        }
    }
    size_t* planned = NULL;
    bool* planned_filtered = NULL;
    size_t planned_count = 0;
    if (ok)
    {
        planned = xcalloc(manifest.case_count, sizeof(size_t));
        planned_filtered = xcalloc(manifest.case_count, sizeof(bool));
        for (size_t i = 0; i < manifest.case_count; i += 1)
        {
            const ManifestCase* c = &manifest.cases[i];
            const bool in_suite = case_matches_suite(c, config->suite);
            const bool in_filter = case_matches_group(c, config->group) &&
                                   case_matches_workloads(c, &config->workloads);
            if (in_suite && (config->account_all || in_filter))
            {
                planned[planned_count] = i;
                planned_filtered[planned_count] = !in_filter;
                planned_count += 1;
            }
        }
        if (planned_count == 0)
        {
            fprintf(stderr, "bend-exec: selection suite=%s group=%s matched 0 manifest cases\n", config->suite,
                    config->group);
            ok = false;
        }
    }
    if (ok)
    {
        for (size_t i = 0; ok && i < config->skip_cases.count; i += 1)
        {
            if (manifest_find_case(&manifest, config->skip_cases.items[i]) == NULL)
            {
                fprintf(stderr, "bend-exec: --skip-case names unknown case '%s'\n", config->skip_cases.items[i]);
                ok = false;
            }
        }
    }
    const size_t total_rows = ok ? planned_count * config->compilers.count : 0;
    ResultRow* rows = ok ? xcalloc(total_rows, sizeof(ResultRow)) : NULL;
    size_t written_rows = 0;
    if (ok)
    {
        for (size_t pi = 0; pi < planned_count; pi += 1)
        {
            const ManifestCase* c = &manifest.cases[planned[pi]];
            const bool filtered = planned_filtered[pi];
            const bool skipped = string_list_contains(&config->skip_cases, c->case_id);
            if (filtered || skipped)
            {
                for (size_t ci = 0; ci < config->compilers.count; ci += 1)
                {
                    ResultRow row = init_result_row(c, &config->compilers.items[ci]);
                    row.result_class = CLASS_UNRUN;
                    row_set_str(&row.outcome, xstrdup(filtered ? "unrun:filtered" : "unrun:skipped"));
                    row_set_str(&row.stage, xstrdup("skip"));
                    row_set_str(&row.diag, xstrdup(filtered ? "excluded by group/workload filter"
                                                            : "skipped by --skip-case"));
                    rows[written_rows] = row;
                    written_rows += 1;
                }
                continue;
            }
            char* case_work = format_alloc("%s/%s", work_root, c->case_id);
            const bool dir_ok = make_directory(case_work);
            char* c_input = NULL;
            GeneratedInput gen = { 0 };
            bool input_ready = false;
            bool input_timed_out = false;
            bool input_harness_err = false;
            char* input_cmd = NULL;
            char* input_diag = NULL;
            if (!dir_ok)
            {
                input_harness_err = true;
                input_cmd = format_alloc("mkdir -p %s", case_work);
                input_diag = format_alloc("can't create work directory %s", case_work);
            }
            else if (strcmp(c->group, "handwritten") == 0)
            {
                c_input = format_alloc("%s/%s", bend_root, c->source_path);
                char actual_sha[65];
                if (!hash_regular_file(c_input, false, actual_sha))
                {
                    input_harness_err = true;
                    input_cmd = format_alloc("sha256 %s", c_input);
                    input_diag = format_alloc("can't read handwritten C input %s", c_input);
                }
                else if (config->require_pin && strcmp(actual_sha, c->source_sha256) != 0)
                {
                    input_harness_err = true;
                    input_cmd = format_alloc("sha256 %s", c_input);
                    input_diag = format_alloc("source SHA-256 mismatch (expected %s, got %s)", c->source_sha256,
                                              actual_sha);
                }
                else
                {
                    input_ready = true;
                }
            }
            else
            {
                gen = prepare_generated_c(c, bend_root, case_work, generator_abs, config->require_pin);
                if (gen.ok)
                {
                    c_input = xstrdup(gen.c_path);
                    input_ready = true;
                }
                else
                {
                    input_timed_out = gen.timed_out;
                    input_harness_err = gen.harness_error;
                    input_cmd = xstrdup(gen.command != NULL ? gen.command : "-");
                    input_diag = xstrdup(gen.diag != NULL ? gen.diag : "Bend C generation failed");
                }
            }

            for (size_t ci = 0; ci < config->compilers.count; ci += 1)
            {
                const CompilerSpec* comp = &config->compilers.items[ci];
                if (!input_ready)
                {
                    ResultRow row = init_result_row(c, comp);
                    row_set_str(&row.stage, xstrdup("generate"));
                    row_set_str(&row.command, xstrdup(input_cmd != NULL ? input_cmd : "-"));
                    row_set_str(&row.diag, xstrdup(input_diag != NULL ? input_diag : "-"));
                    if (input_harness_err)
                    {
                        row.result_class = CLASS_HARNESS_ERROR;
                        row_set_str(&row.outcome, xstrdup("harness:generate"));
                    }
                    else if (input_timed_out)
                    {
                        row.result_class = CLASS_TIMEOUT;
                        row_set_str(&row.outcome, xstrdup("generate:timeout"));
                        row_set_str(&row.actual_exit, xstrdup("timeout"));
                    }
                    else
                    {
                        row.result_class = CLASS_BUILD_FAILURE;
                        row_set_str(&row.outcome, xstrdup("generate:failed"));
                    }
                    rows[written_rows] = row;
                    written_rows += 1;
                }
                else
                {
                    char* comp_work = format_alloc("%s/%s", case_work, comp->name);
                    if (!make_directory(comp_work))
                    {
                        ResultRow row = init_result_row(c, comp);
                        row.result_class = CLASS_HARNESS_ERROR;
                        row_set_str(&row.outcome, xstrdup("harness:workdir"));
                        row_set_str(&row.stage, xstrdup("compile"));
                        row_set_str(&row.command, format_alloc("mkdir -p %s", comp_work));
                        row_set_str(&row.diag, format_alloc("can't create %s", comp_work));
                        rows[written_rows] = row;
                        written_rows += 1;
                    }
                    else
                    {
                        rows[written_rows] = run_one_case_compiler(c, comp, c_input, comp_work, linker_abs);
                        written_rows += 1;
                    }
                    free(comp_work);
                }
            }
            generated_input_clear(&gen);
            free(c_input);
            free(input_cmd);
            free(input_diag);
            free(case_work);
        }

        const bool wrote_tsv = write_results_tsv(config->output_path, rows, written_rows);
        if (!wrote_tsv)
        {
            fprintf(stderr, "bend-exec: can't write results table %s\n", config->output_path);
            ok = false;
        }
        if (ok && config->summary_path != NULL)
        {
            if (!write_summary_md(config->summary_path, &manifest, config->suite, config->group, config->mode,
                                  &config->compilers, rows, written_rows))
            {
                fprintf(stderr, "bend-exec: can't write summary %s\n", config->summary_path);
                ok = false;
            }
        }
        print_row_flags(rows, written_rows);

        size_t harness_errors = 0;
        size_t non_pass = 0;
        size_t ref_non_pass = 0;
        for (size_t i = 0; i < written_rows; i += 1)
        {
            if (rows[i].result_class == CLASS_HARNESS_ERROR)
            {
                harness_errors += 1;
            }
            if (rows[i].result_class != CLASS_PASS)
            {
                non_pass += 1;
                if (strcmp(rows[i].compiler_kind, "reference") == 0)
                {
                    ref_non_pass += 1;
                }
            }
        }
        if (!ok || harness_errors > 0)
        {
            exit_code = 2;
        }
        else
        {
            VerifyOptions vopt = {
                .results_path = config->output_path,
                .manifest_path = config->manifest_path,
                .bend_dir = bend_root,
                .suite = config->suite,
                .group = config->group,
                .require_pin = config->require_pin,
                .account_all = config->account_all,
                .workloads = config->workloads,
                .compilers = config->compilers,
            };
            const bool verified = verify_results_file(&vopt, false);
            if (!verified)
            {
                exit_code = 2;
            }
            else if (strcmp(config->mode, "strict") == 0)
            {
                exit_code = non_pass == 0 ? 0 : 1;
            }
            else
            {
                exit_code = ref_non_pass == 0 ? 0 : 1;
            }
        }
    }
    for (size_t i = 0; i < written_rows; i += 1)
    {
        result_row_clear(&rows[i]);
    }
    free(rows);
    free(planned);
    free(planned_filtered);
    if (temp_work && work_root != NULL)
    {
        (void)remove_tree(work_root);
    }
    free(work_root);
    free(generator_abs);
    free(linker_abs);
    free(bend_root);
    manifest_clear(&manifest);
    return exit_code;
}

// --- Self-test ---

static void st_check(size_t* checks, size_t* failures, bool cond, const char* what)
{
    *checks += 1;
    if (!cond)
    {
        *failures += 1;
        fprintf(stderr, "bend-exec --self-test: FAIL: %s\n", what);
    }
}

static bool write_executable_script(const char* path, const char* body)
{
    const bool ok = write_file_text(path, body, strlen(body)) && chmod(path, 0755) == 0;
    return ok;
}

static bool tsv_contains_row(const char* path, const char* case_id, const char* compiler, const char* cls,
                             const char* outcome)
{
    size_t len = 0;
    char* text = read_file_text(path, &len);
    bool found = false;
    char* cursor = text;
    while (cursor != NULL && *cursor != 0 && !found)
    {
        char* nl = strchr(cursor, '\n');
        if (nl != NULL)
        {
            *nl = 0;
        }
        char* fields[BUSTER_BEND_RESULT_COLS + 1];
        const size_t n = split_tsv_line(cursor, fields, BUSTER_BEND_RESULT_COLS);
        if (n == BUSTER_BEND_RESULT_COLS && strcmp(fields[0], case_id) == 0 && strcmp(fields[4], compiler) == 0 &&
            strcmp(fields[11], cls) == 0 && (outcome == NULL || strcmp(fields[12], outcome) == 0))
        {
            found = true;
        }
        cursor = nl != NULL ? nl + 1 : NULL;
    }
    free(text);
    return found;
}

static char* replace_once(const char* text, const char* from, const char* to)
{
    const char* at = strstr(text, from);
    char* out = NULL;
    if (at != NULL)
    {
        const size_t pre = (size_t)(at - text);
        const size_t flen = strlen(from);
        const size_t tlen = strlen(to);
        const size_t rest = strlen(at + flen);
        out = xmalloc(pre + tlen + rest + 1);
        memcpy(out, text, pre);
        memcpy(out + pre, to, tlen);
        memcpy(out + pre + tlen, at + flen, rest + 1);
    }
    return out;
}

static int run_self_test(const char* self_argv0)
{
    size_t checks = 0;
    size_t failures = 0;
    char self_buf[PATH_MAX];
    const ssize_t self_len = readlink("/proc/self/exe", self_buf, sizeof(self_buf) - 1);
    char* self_exe = NULL;
    if (self_len > 0)
    {
        self_buf[self_len] = 0;
        self_exe = xstrdup(self_buf);
    }
    else
    {
        char* resolved = realpath(self_argv0, NULL);
        self_exe = resolved != NULL ? resolved : xstrdup(self_argv0);
    }
    char root[] = "/tmp/bend-exec-selftest.XXXXXX";
    const bool mk_ok = mkdtemp(root) != NULL;
    st_check(&checks, &failures, mk_ok, "create self-test temp directory");

    if (mk_ok)
    {
        char* bend_dir = format_alloc("%s/bend", root);
        char* hw_dir = format_alloc("%s/bend/bench/runtime/lexer", root);
        char* pin_dir = format_alloc("%s/bend/bench/runtime/_pin_", root);
        char* bend2_dir = format_alloc("%s/bend/bend2", root);
        char* tools_dir = format_alloc("%s/tools", root);
        const bool dirs_ok = make_directory(hw_dir) && make_directory(pin_dir) && make_directory(bend2_dir) &&
                             make_directory(tools_dir);
        st_check(&checks, &failures, dirs_ok, "create fixture directories");

        // Write pinned external fixture files.
        char* lic_path = format_alloc("%s/LICENSE", bend_dir);
        char* chk_path = format_alloc("%s/bench/runtime/_pin_/apple_m4.txt", bend_dir);
        char* hw_src = format_alloc("%s/main.c", hw_dir);
        char* gen_src = format_alloc("%s/main.bend", hw_dir);
        char* gen_expected_c = format_alloc("%s/expected_gen.c", tools_dir);

        const char* hw_code =
            "#include <stdio.h>\n"
            "int main(void) { printf(\"2401049475\\n\"); return 0; }\n";
        const char* gen_bend = "def main() -> IO(Unit): IO.print(\"2401049475\")\n";
        const char* gen_code =
            "#include <stdio.h>\n"
            "#include <string.h>\n"
            "int main(int argc, char** argv) {\n"
            "  if (argc < 5 || strcmp(argv[1], \"+RTS\") != 0 || strcmp(argv[2], \"--threads\") != 0 ||\n"
            "      strcmp(argv[3], \"1\") != 0 || strcmp(argv[4], \"--gpu\") != 0) return 9;\n"
            "  printf(\"2401049475\\n\");\n"
            "  return 0;\n"
            "}\n";
        const char* lic_text = "Apache License 2.0 fixture\n";
        const char* chk_text = "| lexer | 0.1s | 0.1s | 0.1s | 0.1s | 2401049475 |\n";

        st_check(&checks, &failures,
                 write_file_text(lic_path, lic_text, strlen(lic_text)) &&
                     write_file_text(chk_path, chk_text, strlen(chk_text)) &&
                     write_file_text(hw_src, hw_code, strlen(hw_code)) &&
                     write_file_text(gen_src, gen_bend, strlen(gen_bend)) &&
                     write_file_text(gen_expected_c, gen_code, strlen(gen_code)),
                 "write fixture source files");

        char lic_sha[65];
        char chk_sha[65];
        char hw_sha[65];
        char gen_bend_sha[65];
        char gen_c_sha[65];
        st_check(&checks, &failures,
                 hash_regular_file(lic_path, false, lic_sha) && hash_regular_file(chk_path, false, chk_sha) &&
                     hash_regular_file(hw_src, false, hw_sha) && hash_regular_file(gen_src, false, gen_bend_sha) &&
                     hash_regular_file(gen_expected_c, false, gen_c_sha),
                 "compute fixture SHA-256 hashes");

        // Write a deterministic fake Bend C generator script.
        char* gen_script = format_alloc("%s/fake-gen.sh", tools_dir);
        char* gen_body = format_alloc("#!/usr/bin/env bash\nset -euo pipefail\ncp '%s' \"$2\"\n", gen_expected_c);
        st_check(&checks, &failures, write_executable_script(gen_script, gen_body), "write fake Bend generator");
        free(gen_body);

        // Write manifest.
        char* manifest_path = format_alloc("%s/manifest.tsv", root);
        Buffer mbuf = { 0 };
        buffer_append_format(
            &mbuf,
            "%s\n"
            "meta\tsource_repo\thttps://example.invalid/bend\n"
            "meta\tsource_revision\t6dda2093ab084e21529e1906b3d0e55b8b5ebe50\n"
            "meta\tsource_license\tApache-2.0\n"
            "pin_file\tlicense\tLICENSE\t%s\n"
            "pin_file\tchecksums\tbench/runtime/_pin_/apple_m4.txt\t%s\n"
            "case_id\tworkload\tgroup\tsuite\tsource_path\tsource_sha256\tgenerated_sha256\tinput_args\t"
            "compile_flags\tlink_flags\tfp_contract\tvariation\texpect_exit\texpect_stdout\textensions\t"
            "compile_timeout_s\trun_timeout_s\tstack_kib\tfsize_mib\tparallel_contract\n"
            "lexer-handwritten\tlexer\thandwritten\tlexer\tbench/runtime/lexer/main.c\t%s\t-\t-\t-std=c11\t-lm\t"
            "none\texact\t0\t2401049475\t-\t10\t5\t8192\t16\tserial-single-thread\n"
            "lexer-generated\tlexer\tgenerated\tlexer\tbench/runtime/lexer/main.bend\t%s\t%s\t"
            "+RTS --threads 1 --gpu off\t-std=c11\t-lm\toff\texact\t0\t2401049475\tmusttail\t10\t5\t8192\t16\t"
            "serial-single-thread\n",
            BUSTER_BEND_MANIFEST_MAGIC, lic_sha, chk_sha, hw_sha, gen_bend_sha, gen_c_sha);
        st_check(&checks, &failures, write_file_text(manifest_path, mbuf.data, mbuf.length), "write self-test manifest");
        buffer_clear(&mbuf);

        // Write a configurable stand-in driver script controlled by BEND_TEST_MODE.
        char* fake_drv = format_alloc("%s/fake-driver.sh", tools_dir);
        const char* fake_drv_body =
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            "mode=\"${BEND_TEST_MODE:-ok}\"\n"
            "out=''\n"
            "src=''\n"
            "rec=''\n"
            "for ((i=1; i<=$#; i++)); do\n"
            "  a=\"${!i}\"\n"
            "  if [ \"$a\" = '-o' ]; then i=$((i+1)); out=\"${!i}\";\n"
            "  elif [[ \"$a\" == --opt-verify=* ]]; then rec=\"${a#--opt-verify=}\";\n"
            "  elif [[ \"$a\" == *.c ]]; then src=\"$a\"; fi\n"
            "done\n"
            "case \"$mode\" in\n"
            "  compile-timeout) sleep 60; exit 0 ;;\n"
            "  unsupported-musttail) echo \"$src:12:5: error: unsupported 'musttail' attribute on return\" >&2; exit 1 ;;\n"
            "  compile-refused) echo \"$src:3:1: error: undeclared identifier 'bad_sym'\" >&2; exit 1 ;;\n"
            "  compile-crash) echo 'internal compiler error: crash' >&2; exit 1 ;;\n"
            "esac\n"
            "tmp_c=\"$out.src.c\"\n"
            "case \"$mode\" in\n"
            "  wrong-checksum)\n"
            "    printf '#include <stdio.h>\\nint main(void){printf(\"2401049476\\\\n\");return 0;}\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  no-newline)\n"
            "    printf '#include <stdio.h>\\nint main(void){printf(\"2401049475\");return 0;}\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  exit-fail)\n"
            "    printf '#include <stdio.h>\\nint main(void){printf(\"2401049475\\\\n\");fprintf(stderr,\"boom\\\\n\");return 7;}\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  sig-segv|fallback-segv)\n"
            "    printf '#include <signal.h>\\n#include <stdio.h>\\nint main(void){fprintf(stderr,\"bend: memory fault\\\\n\");raise(SIGSEGV);return 0;}\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  stack-overflow)\n"
            "    printf '#include <stdio.h>\\nstatic volatile int g; static int rec(int n){ char buf[4096]; buf[0]=(char)n; g+=buf[0]; return n?rec(n-1)+buf[0]:0; } int main(void){ printf(\"%%d\\\\n\", rec(4000)); return 0; }\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  run-timeout)\n"
            "    printf '#include <unistd.h>\\nint main(void){ sleep(60); return 0; }\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  pipe-hold)\n"
            "    printf '#include <unistd.h>\\nint main(void){ if(fork()==0){ sleep(60); _exit(0); } return 0; }\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  link-fail)\n"
            "    printf 'extern int missing_symbol_xyz(void); int main(void){ return missing_symbol_xyz(); }\\n' > \"$tmp_c\"\n"
            "    ;;\n"
            "  *)\n"
            "    cp \"$src\" \"$tmp_c\"\n"
            "    ;;\n"
            "esac\n"
            "clang -std=c11 -O0 -fno-pie -c \"$tmp_c\" -o \"$out\"\n"
            "rm -f \"$tmp_c\"\n"
            "if [ -n \"$rec\" ]; then\n"
            "  sha=$(sha256sum \"$out\" | awk '{print $1}')\n"
            "  case \"$mode\" in\n"
            "    fallback-json|fallback-segv)\n"
            "      echo \"buster-opt: 'loop3' takes -O0's code: B1 unsupported musttail\" >&2\n"
            "      printf '{\"format\":\"buster-object-check/1\",\"object_sha256\":\"%s\",\"verdict\":\"pass\",\"functions\":4,\"checked\":3,\"fallbacks\":[{\"count\":1,\"reason\":\"B1 unsupported musttail\",\"first_function\":\"loop3\"}]}\\n' \"$sha\" > \"$rec\"\n"
            "      ;;\n"
            "    bad-opt-record)\n"
            "      printf '{\"format\":\"buster-object-check/1\",\"object_sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\",\"verdict\":\"pass\",\"functions\":4,\"checked\":4,\"fallbacks\":[]}\\n' > \"$rec\"\n"
            "      ;;\n"
            "    *)\n"
            "      printf '{\"format\":\"buster-object-check/1\",\"object_sha256\":\"%s\",\"verdict\":\"pass\",\"functions\":4,\"checked\":4,\"fallbacks\":[]}\\n' \"$sha\" > \"$rec\"\n"
            "      ;;\n"
            "  esac\n"
            "fi\n";
        st_check(&checks, &failures, write_executable_script(fake_drv, fake_drv_body), "write fake driver script");

        const char* const mode_names[] = {
            "ok", "fallback-json", "wrong-checksum", "exit-fail", "sig-segv", "stack-overflow",
            "run-timeout", "pipe-hold", "compile-timeout", "unsupported-musttail", "compile-refused",
            "compile-crash", "link-fail", "bad-opt-record", "no-newline", "fallback-segv"
        };
        const size_t mode_count = sizeof(mode_names) / sizeof(mode_names[0]);
        char* wrappers[sizeof(mode_names) / sizeof(mode_names[0])] = { 0 };
        for (size_t i = 0; i < mode_count; i += 1)
        {
            wrappers[i] = format_alloc("%s/drv-%s.sh", tools_dir, mode_names[i]);
            char* body = format_alloc("#!/usr/bin/env bash\nexport BEND_TEST_MODE='%s'\nexec '%s' \"$@\"\n",
                                      mode_names[i], fake_drv);
            st_check(&checks, &failures, write_executable_script(wrappers[i], body), "write mode wrapper");
            free(body);
        }

        // 1. Baseline: handwritten and generated groups pass separately with Clang and both Buster drivers.
        char* tsv_hw = format_alloc("%s/hw-pass.tsv", root);
        char* sum_hw = format_alloc("%s/hw-pass.md", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_cc = format_alloc("buster-cc=%s", wrappers[0]);
            char* drv_opt = format_alloc("buster-opt=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_hw,
                "--summary", sum_hw, "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin",
                "--generator", gen_script, "--linker", "clang",
                "--reference", ref_clang, "--compiler-path", "clang=clang-O3",
                "--driver", drv_cc, "--compiler-path", "buster-cc=wavefront-O0",
                "--driver", drv_opt, "--compiler-path", "buster-opt=wavefront-O2",
                "--compiler-opt-verify", "buster-opt", "--compiler-opt-report", "buster-opt", NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 0,
                     "handwritten baseline passes strictly");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_hw, "lexer-handwritten", "clang", "pass", "pass") &&
                         tsv_contains_row(tsv_hw, "lexer-handwritten", "buster-cc", "pass", "pass") &&
                         tsv_contains_row(tsv_hw, "lexer-handwritten", "buster-opt", "pass", "pass"),
                     "handwritten TSV records pass for Clang and both Buster drivers");
            free(ref_clang);
            free(drv_cc);
            free(drv_opt);
            process_result_clear(&res);
        }

        char* tsv_gen = format_alloc("%s/gen-pass.tsv", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_cc = format_alloc("buster-cc=%s", wrappers[0]);
            char* drv_opt = format_alloc("buster-opt=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_gen,
                "--suite", "lexer", "--group", "generated", "--mode", "strict", "--require-pin",
                "--generator", gen_script, "--linker", "clang",
                "--reference", ref_clang, "--compiler-path", "clang=clang-O3",
                "--driver", drv_cc, "--compiler-path", "buster-cc=wavefront-O0",
                "--driver", drv_opt, "--compiler-path", "buster-opt=wavefront-O2",
                "--compiler-opt-verify", "buster-opt", "--compiler-opt-report", "buster-opt", NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 0,
                     "generated baseline passes strictly with pinned C hash");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_gen, "lexer-generated", "clang", "pass", "pass") &&
                         tsv_contains_row(tsv_gen, "lexer-generated", "buster-cc", "pass", "pass") &&
                         tsv_contains_row(tsv_gen, "lexer-generated", "buster-opt", "pass", "pass"),
                     "generated TSV records pass separately from handwritten");
            free(ref_clang);
            free(drv_cc);
            free(drv_opt);
            process_result_clear(&res);
        }

        // 2. Deliberately changed checksum and missing trailing newline are caught, exit 1, name workload/compiler/cmd.
        char* tsv_wrong = format_alloc("%s/wrong-checksum.tsv", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_bad = format_alloc("buster-cc=%s", wrappers[2]);
            char* drv_nonl = format_alloc("nonl-drv=%s", wrappers[14]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_wrong,
                "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin",
                "--linker", "clang", "--reference", ref_clang, "--driver", drv_bad, "--driver", drv_nonl, NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 1,
                     "deliberately changed checksum fails strict run with exit 1");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_wrong, "lexer-handwritten", "buster-cc", "wrong-output", "run:wrong-output") &&
                         tsv_contains_row(tsv_wrong, "lexer-handwritten", "nonl-drv", "wrong-output",
                                          "run:wrong-output"),
                     "changed checksum and missing trailing newline classified as wrong-output");
            st_check(&checks, &failures,
                     strstr(res.err_data, "workload=lexer") != NULL &&
                         strstr(res.err_data, "compiler=buster-cc") != NULL &&
                         strstr(res.err_data, "class=wrong-output") != NULL &&
                         strstr(res.err_data, "command=") != NULL &&
                         strstr(res.err_data, "actual=0/2401049476") != NULL &&
                         strstr(res.err_data, "actual=0/2401049475<no-newline>") != NULL,
                     "changed checksum flag names workload, compiler, actual output and command");
            free(ref_clang);
            free(drv_bad);
            free(drv_nonl);
            process_result_clear(&res);
        }

        // 3. Failed process (non-zero exit even after printing expected checksum, SIGSEGV, 8 MiB stack overflow, and
        //    post-compile SIGSEGV after optimizer fallback).
        char* tsv_fail = format_alloc("%s/proc-fail.tsv", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_exit = format_alloc("exit-drv=%s", wrappers[3]);
            char* drv_segv = format_alloc("segv-drv=%s", wrappers[4]);
            char* drv_stack = format_alloc("stack-drv=%s", wrappers[5]);
            char* drv_opt_segv = format_alloc("opt-segv=%s", wrappers[15]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_fail,
                "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin",
                "--linker", "clang", "--reference", ref_clang, "--driver", drv_exit, "--driver", drv_segv,
                "--driver", drv_stack, "--driver", drv_opt_segv, "--compiler-path", "opt-segv=wavefront-O2",
                "--compiler-opt-verify", "opt-segv", "--compiler-opt-report", "opt-segv", NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 1,
                     "failed processes fail strict run with exit 1");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_fail, "lexer-handwritten", "exit-drv", "exec-failure", "run:exit:7") &&
                         tsv_contains_row(tsv_fail, "lexer-handwritten", "segv-drv", "exec-failure", "run:signal:11") &&
                         tsv_contains_row(tsv_fail, "lexer-handwritten", "stack-drv", "exec-failure", "run:signal:11") &&
                         tsv_contains_row(tsv_fail, "lexer-handwritten", "opt-segv", "exec-failure", "run:signal:11"),
                     "exit failure, SIGSEGV, 8 MiB stack overflow and fallback-SIGSEGV classified as exec-failure");
            st_check(&checks, &failures,
                     strstr(res.err_data, "workload=lexer") != NULL &&
                         strstr(res.err_data, "compiler=exit-drv") != NULL &&
                         strstr(res.err_data, "compiler=segv-drv") != NULL &&
                         strstr(res.err_data, "compiler=opt-segv") != NULL &&
                         strstr(res.err_data, "command=") != NULL,
                     "failed process flags identify workload, compiler and command");
            free(ref_clang);
            free(drv_exit);
            free(drv_segv);
            free(drv_stack);
            free(drv_opt_segv);
            process_result_clear(&res);
        }

        // 4. Separate recording of fallback, unsupported-extension (musttail), refusal, build-failure, link-failure.
        char* tsv_classes = format_alloc("%s/classes.tsv", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_fb = format_alloc("opt-fb=%s", wrappers[1]);
            char* drv_mt = format_alloc("musttail-drv=%s", wrappers[9]);
            char* drv_ref = format_alloc("refuse-drv=%s", wrappers[10]);
            char* drv_crash = format_alloc("crash-drv=%s", wrappers[11]);
            char* drv_link = format_alloc("link-drv=%s", wrappers[12]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_classes,
                "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin",
                "--linker", "clang", "--reference", ref_clang,
                "--driver", drv_fb, "--compiler-path", "opt-fb=wavefront-O2",
                "--compiler-opt-verify", "opt-fb", "--compiler-opt-report", "opt-fb",
                "--driver", drv_mt, "--driver", drv_ref, "--driver", drv_crash, "--driver", drv_link, NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 1,
                     "fallback and refusals fail strict mode");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_classes, "lexer-handwritten", "opt-fb", "fallback", "fallback:pass") &&
                         tsv_contains_row(tsv_classes, "lexer-handwritten", "musttail-drv", "unsupported-extension",
                                          "compile:unsupported-extension") &&
                         tsv_contains_row(tsv_classes, "lexer-handwritten", "refuse-drv", "refusal",
                                          "compile:refused") &&
                         tsv_contains_row(tsv_classes, "lexer-handwritten", "crash-drv", "build-failure",
                                          "compile:exit:1") &&
                         tsv_contains_row(tsv_classes, "lexer-handwritten", "link-drv", "build-failure", "link:failed"),
                     "fallback, unsupported-extension, refusal and build-failure recorded separately");
            free(ref_clang);
            free(drv_fb);
            free(drv_mt);
            free(drv_ref);
            free(drv_crash);
            free(drv_link);
            process_result_clear(&res);
        }

        // 5. Report mode allows driver failures when reference passes, but FAILS when reference fails.
        char* tsv_rep_ok = format_alloc("%s/report-ok.tsv", root);
        {
            char* ref_clang = format_alloc("clang=%s", wrappers[0]);
            char* drv_mt = format_alloc("musttail-drv=%s", wrappers[9]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_rep_ok,
                "--suite", "lexer", "--group", "handwritten", "--mode", "report", "--require-pin", "--linker", "clang",
                "--reference", ref_clang, "--driver", drv_mt, NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 0,
                     "report mode passes when reference passes and driver records unsupported-extension");
            free(ref_clang);
            free(drv_mt);
            process_result_clear(&res);
        }
        char* tsv_rep_bad = format_alloc("%s/report-ref-bad.tsv", root);
        {
            char* ref_bad = format_alloc("clang=%s", wrappers[2]);
            char* drv_ok = format_alloc("buster-cc=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_rep_bad,
                "--suite", "lexer", "--group", "handwritten", "--mode", "report", "--require-pin", "--linker", "clang",
                "--reference", ref_bad, "--driver", drv_ok, NULL
            };
            ProcessResult res = run_process_io(argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 1,
                     "report mode fails when reference produces wrong checksum");
            free(ref_bad);
            free(drv_ok);
            process_result_clear(&res);
        }

        // 6. Timeouts (run timeout & compile timeout) using a short-timeout manifest, plus pipe-holding child.
        char* short_manifest = format_alloc("%s/short-manifest.tsv", root);
        Buffer sm = { 0 };
        buffer_append_format(
            &sm,
            "%s\n"
            "meta\tsource_repo\thttps://example.invalid/bend\n"
            "meta\tsource_revision\t6dda2093ab084e21529e1906b3d0e55b8b5ebe50\n"
            "meta\tsource_license\tApache-2.0\n"
            "pin_file\tlicense\tLICENSE\t%s\n"
            "case_id\tworkload\tgroup\tsuite\tsource_path\tsource_sha256\tgenerated_sha256\tinput_args\t"
            "compile_flags\tlink_flags\tfp_contract\tvariation\texpect_exit\texpect_stdout\textensions\t"
            "compile_timeout_s\trun_timeout_s\tstack_kib\tfsize_mib\tparallel_contract\n"
            "lexer-handwritten\tlexer\thandwritten\tlexer\tbench/runtime/lexer/main.c\t%s\t-\t-\t-std=c11\t-lm\t"
            "none\texact\t0\t2401049475\t-\t1\t1\t8192\t16\tserial-single-thread\n",
            BUSTER_BEND_MANIFEST_MAGIC, lic_sha, hw_sha);
        st_check(&checks, &failures, write_file_text(short_manifest, sm.data, sm.length), "write 1s timeout manifest");
        buffer_clear(&sm);

        char* tsv_to = format_alloc("%s/timeouts.tsv", root);
        {
            char* drv_rto = format_alloc("rto=%s", wrappers[6]);
            char* drv_cto = format_alloc("cto=%s", wrappers[8]);
            char* argv[] = {
                self_exe, "run", "--manifest", short_manifest, "--bend-dir", bend_dir, "--output", tsv_to,
                "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin", "--linker", "clang",
                "--driver", drv_rto, "--driver", drv_cto, NULL
            };
            ProcessResult res = run_process_io(argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 1,
                     "compile and run timeouts finish promptly and exit 1");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_to, "lexer-handwritten", "rto", "timeout", "run:timeout") &&
                         tsv_contains_row(tsv_to, "lexer-handwritten", "cto", "timeout", "compile:timeout"),
                     "compile:timeout and run:timeout recorded as timeout");
            free(drv_rto);
            free(drv_cto);
            process_result_clear(&res);
        }

        // 7. Harness errors: pipe-holding descendant, bad --opt-verify record SHA-256, missing compiler binary.
        char* tsv_herr = format_alloc("%s/harness-err.tsv", root);
        {
            char* drv_pipe = format_alloc("pipe=%s", wrappers[7]);
            char* drv_badrec = format_alloc("badrec=%s", wrappers[13]);
            char* argv[] = {
                self_exe, "run", "--manifest", short_manifest, "--bend-dir", bend_dir, "--output", tsv_herr,
                "--suite", "lexer", "--group", "handwritten", "--mode", "report", "--require-pin", "--linker", "clang",
                "--driver", drv_pipe, "--driver", drv_badrec, "--compiler-opt-verify", "badrec",
                "--driver", "missing=/nonexistent/bend-exec-missing-compiler", NULL
            };
            ProcessResult res = run_process_io(argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 2,
                     "harness errors fail even in report mode with exit 2");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_herr, "lexer-handwritten", "pipe", "harness-error", "harness:run") &&
                         tsv_contains_row(tsv_herr, "lexer-handwritten", "badrec", "harness-error",
                                          "harness:opt-record") &&
                         tsv_contains_row(tsv_herr, "lexer-handwritten", "missing", "harness-error",
                                          "harness:compile"),
                     "pipe-hold, bad opt-verify record and missing compiler recorded as harness-error");
            free(drv_pipe);
            free(drv_badrec);
            process_result_clear(&res);
        }

        // 8. Skipped and filtered row accounting (--skip-case and --account-all).
        char* tsv_skip = format_alloc("%s/skip.tsv", root);
        {
            char* drv_ok = format_alloc("buster-cc=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_skip,
                "--suite", "lexer", "--group", "handwritten", "--account-all", "--skip-case", "lexer-handwritten",
                "--mode", "report", "--require-pin", "--linker", "clang", "--driver", drv_ok, NULL
            };
            ProcessResult res = run_process_io(argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 0,
                     "account-all and skip-case run cleanly and pass verify");
            st_check(&checks, &failures,
                     tsv_contains_row(tsv_skip, "lexer-handwritten", "buster-cc", "unrun", "unrun:skipped") &&
                         tsv_contains_row(tsv_skip, "lexer-generated", "buster-cc", "unrun", "unrun:filtered"),
                     "skipped and filtered rows explicitly accounted for as unrun");
            free(drv_ok);
            process_result_clear(&res);
        }

        // 9. Verify tamper checks: missing row, false pass on fallback/unsupported-ext/refusal, inconsistent opt_fns.
        size_t classes_len = 0;
        char* classes_text = read_file_text(tsv_classes, &classes_len);
        st_check(&checks, &failures, classes_text != NULL, "read classes TSV for tamper tests");
        if (classes_text != NULL)
        {
            const struct
            {
                const char* label;
                const char* from;
                const char* to;
            } tampers[] = {
                { "fallback disguised as pass", "\tfallback\tfallback:pass\t", "\tpass\tpass\t" },
                { "unsupported-musttail disguised as pass", "\tunsupported-extension\tcompile:unsupported-extension\t",
                  "\tpass\tpass\t" },
                { "refusal disguised as pass", "\trefusal\tcompile:refused\t", "\tpass\tpass\t" },
                { "contradictory opt_fns vs fallback_fns", "\t3/4\t1\t", "\t4/4\t1\t" },
                { "fallback with unrelated actual_path", "\twavefront-O2\twavefront-O2-fallback-O0\t",
                  "\twavefront-O2\tunrelated-path\t" },
                { "compile build-failure with link stage", "\tcompile:exit:1\tcompile\t", "\tcompile:exit:1\tlink\t" },
                { "link build-failure with compile stage", "\tlink:failed\tlink\t", "\tlink:failed\tcompile\t" },
            };
            for (size_t ti = 0; ti < sizeof(tampers) / sizeof(tampers[0]); ti += 1)
            {
                char* mutated = replace_once(classes_text, tampers[ti].from, tampers[ti].to);
                st_check(&checks, &failures, mutated != NULL, tampers[ti].label);
                if (mutated != NULL)
                {
                    char* bad_tsv = format_alloc("%s/tamper-%zu.tsv", root, ti);
                    (void)write_file_text(bad_tsv, mutated, strlen(mutated));
                    char* argv[] = {
                        self_exe, "verify", bad_tsv, "--manifest", manifest_path, "--suite", "lexer",
                        "--group", "handwritten", "--reference", "clang", "--driver", "opt-fb",
                        "--driver", "musttail-drv", "--driver", "refuse-drv", "--driver", "crash-drv",
                        "--driver", "link-drv", NULL
                    };
                    ProcessResult vres = run_process_io(argv, root, 15000, 0, 0);
                    st_check(&checks, &failures, !vres.harness_error && !vres.timed_out && vres.exit_code != 0,
                             tampers[ti].label);
                    process_result_clear(&vres);
                    free(bad_tsv);
                    free(mutated);
                }
            }
            char* dropped_tsv = format_alloc("%s/tamper-missing.tsv", root);
            const char* last_nl = classes_len > 1 ? memrchr(classes_text, '\n', classes_len - 1) : NULL;
            if (last_nl != NULL)
            {
                (void)write_file_text(dropped_tsv, classes_text, (size_t)(last_nl - classes_text + 1));
                char* argv[] = {
                    self_exe, "verify", dropped_tsv, "--manifest", manifest_path, "--suite", "lexer",
                    "--group", "handwritten", "--reference", "clang", "--driver", "opt-fb",
                    "--driver", "musttail-drv", "--driver", "refuse-drv", "--driver", "crash-drv",
                    "--driver", "link-drv", NULL
                };
                ProcessResult vres = run_process_io(argv, root, 15000, 0, 0);
                st_check(&checks, &failures, !vres.harness_error && !vres.timed_out && vres.exit_code != 0,
                         "verify rejects missing compiler row");
                process_result_clear(&vres);

                char* dup_tsv = format_alloc("%s/tamper-dup.tsv", root);
                Buffer dbuf = { 0 };
                buffer_append(&dbuf, classes_text, classes_len);
                buffer_append_text(&dbuf, last_nl + 1);
                (void)write_file_text(dup_tsv, dbuf.data, dbuf.length);
                buffer_clear(&dbuf);
                char* dup_argv[] = {
                    self_exe, "verify", dup_tsv, "--manifest", manifest_path, "--suite", "lexer",
                    "--group", "handwritten", "--reference", "clang", "--driver", "opt-fb",
                    "--driver", "musttail-drv", "--driver", "refuse-drv", "--driver", "crash-drv",
                    "--driver", "link-drv", NULL
                };
                ProcessResult dvres = run_process_io(dup_argv, root, 15000, 0, 0);
                st_check(&checks, &failures, !dvres.harness_error && !dvres.timed_out && dvres.exit_code != 0,
                         "verify rejects duplicate compiler row");
                process_result_clear(&dvres);
                free(dup_tsv);
            }
            free(dropped_tsv);
            free(classes_text);
        }
        {
            size_t wlen = 0;
            char* wtext = read_file_text(tsv_wrong, &wlen);
            if (wtext != NULL)
            {
                char* wmut = replace_once(wtext, "\twrong-output\trun:wrong-output\t", "\tpass\tpass\t");
                st_check(&checks, &failures, wmut != NULL, "mutate wrong-output row to pass");
                if (wmut != NULL)
                {
                    char* wt_path = format_alloc("%s/tamper-wrong.tsv", root);
                    (void)write_file_text(wt_path, wmut, strlen(wmut));
                    char* wargv[] = {
                        self_exe, "verify", wt_path, "--manifest", manifest_path, "--suite", "lexer",
                        "--group", "handwritten", "--reference", "clang", "--driver", "buster-cc",
                        "--driver", "nonl-drv", NULL
                    };
                    ProcessResult wres = run_process_io(wargv, root, 15000, 0, 0);
                    st_check(&checks, &failures, !wres.harness_error && !wres.timed_out && wres.exit_code != 0,
                             "verify rejects wrong-output disguised as pass");
                    process_result_clear(&wres);
                    free(wt_path);
                    free(wmut);
                }
                free(wtext);
            }
            size_t flen = 0;
            char* ftext = read_file_text(tsv_fail, &flen);
            if (ftext != NULL)
            {
                const struct
                {
                    const char* label;
                    const char* from;
                    const char* to;
                } fail_tampers[] = {
                    { "verify rejects exec-failure disguised as pass", "\texec-failure\trun:exit:7\t", "\tpass\tpass\t" },
                    { "verify rejects fallback exec-failure rewritten to non-fallback path",
                      "\twavefront-O2\twavefront-O2-fallback-O0\t", "\twavefront-O2\twavefront-O2\t" },
                    { "verify rejects non-fallback exec-failure rewritten to fallback path", "\tsegv-drv\tsegv-drv\t",
                      "\tsegv-drv\tsegv-drv-fallback-O0\t" },
                };
                for (size_t fi = 0; fi < sizeof(fail_tampers) / sizeof(fail_tampers[0]); fi += 1)
                {
                    char* fmut = replace_once(ftext, fail_tampers[fi].from, fail_tampers[fi].to);
                    st_check(&checks, &failures, fmut != NULL, fail_tampers[fi].label);
                    if (fmut != NULL)
                    {
                        char* ft_path = format_alloc("%s/tamper-fail-%zu.tsv", root, fi);
                        (void)write_file_text(ft_path, fmut, strlen(fmut));
                        char* fargv[] = {
                            self_exe, "verify", ft_path, "--manifest", manifest_path, "--suite", "lexer",
                            "--group", "handwritten", "--reference", "clang", "--driver", "exit-drv",
                            "--driver", "segv-drv", "--driver", "stack-drv", "--driver", "opt-segv", NULL
                        };
                        ProcessResult fres = run_process_io(fargv, root, 15000, 0, 0);
                        st_check(&checks, &failures, !fres.harness_error && !fres.timed_out && fres.exit_code != 0,
                                 fail_tampers[fi].label);
                        process_result_clear(&fres);
                        free(ft_path);
                        free(fmut);
                    }
                }
                free(ftext);
            }
            size_t hwlen = 0;
            char* hwtext = read_file_text(tsv_hw, &hwlen);
            if (hwtext != NULL)
            {
                const struct
                {
                    const char* label;
                    const char* from;
                    const char* to;
                } hw_tampers[] = {
                    { "verify rejects pass row with fallback actual_path", "\twavefront-O2\twavefront-O2\t",
                      "\twavefront-O2\twavefront-O2-fallback-O0\t" },
                    { "verify rejects pass row with fallback requested_path", "\twavefront-O2\twavefront-O2\t",
                      "\twavefront-O2-fallback-O0\twavefront-O2-fallback-O0\t" },
                    { "verify rejects opt_fns without fallback_fns", "\t4/4\t0\t", "\t4/4\t-\t" },
                };
                for (size_t hi = 0; hi < sizeof(hw_tampers) / sizeof(hw_tampers[0]); hi += 1)
                {
                    char* hmut = replace_once(hwtext, hw_tampers[hi].from, hw_tampers[hi].to);
                    st_check(&checks, &failures, hmut != NULL, hw_tampers[hi].label);
                    if (hmut != NULL)
                    {
                        char* ht_path = format_alloc("%s/tamper-hw-%zu.tsv", root, hi);
                        (void)write_file_text(ht_path, hmut, strlen(hmut));
                        char* hargv[] = {
                            self_exe, "verify", ht_path, "--manifest", manifest_path, "--suite", "lexer",
                            "--group", "handwritten", "--reference", "clang", "--driver", "buster-cc",
                            "--driver", "buster-opt", NULL
                        };
                        ProcessResult hres = run_process_io(hargv, root, 15000, 0, 0);
                        st_check(&checks, &failures, !hres.harness_error && !hres.timed_out && hres.exit_code != 0,
                                 hw_tampers[hi].label);
                        process_result_clear(&hres);
                        free(ht_path);
                        free(hmut);
                    }
                }
                // verify --require-pin without --bend-dir must fail rather than skipping checkout checks.
                {
                    char* pin_argv[] = {
                        self_exe, "verify", tsv_hw, "--manifest", manifest_path, "--suite", "lexer",
                        "--group", "handwritten", "--require-pin", "--reference", "clang", "--driver", "buster-cc",
                        "--driver", "buster-opt", NULL
                    };
                    ProcessResult pres = run_process_io(pin_argv, root, 15000, 0, 0);
                    st_check(&checks, &failures, !pres.harness_error && !pres.timed_out && pres.exit_code != 0,
                             "verify --require-pin rejects missing --bend-dir");
                    process_result_clear(&pres);
                }
                // 24th result column (non-empty and empty trailing tab) must be rejected.
                const char* first_nl = strchr(hwtext, '\n');
                const char* second_nl = first_nl != NULL ? strchr(first_nl + 1, '\n') : NULL;
                if (second_nl != NULL)
                {
                    const char* const suffixes[2] = { "\textra", "\t" };
                    const char* const labels[2] = {
                        "verify rejects 24th result column",
                        "verify rejects trailing empty 24th result column",
                    };
                    for (size_t ei = 0; ei < 2; ei += 1)
                    {
                        Buffer ebuf = { 0 };
                        buffer_append(&ebuf, hwtext, (size_t)(second_nl - hwtext));
                        buffer_append_text(&ebuf, suffixes[ei]);
                        buffer_append_text(&ebuf, second_nl);
                        char* et_path = format_alloc("%s/tamper-extra-col-%zu.tsv", root, ei);
                        (void)write_file_text(et_path, ebuf.data, ebuf.length);
                        buffer_clear(&ebuf);
                        char* eargv[] = {
                            self_exe, "verify", et_path, "--manifest", manifest_path, "--suite", "lexer",
                            "--group", "handwritten", "--reference", "clang", "--driver", "buster-cc",
                            "--driver", "buster-opt", NULL
                        };
                        ProcessResult eres = run_process_io(eargv, root, 15000, 0, 0);
                        st_check(&checks, &failures, !eres.harness_error && !eres.timed_out && eres.exit_code != 0,
                                 labels[ei]);
                        process_result_clear(&eres);
                        free(et_path);
                    }
                }
                free(hwtext);
            }
            size_t tolen = 0;
            char* totext = read_file_text(tsv_to, &tolen);
            if (totext != NULL)
            {
                const struct
                {
                    const char* label;
                    const char* from;
                    const char* to;
                } to_tampers[] = {
                    { "verify rejects compile:timeout with run stage", "\tcompile:timeout\tcompile\t",
                      "\tcompile:timeout\trun\t" },
                    { "verify rejects run:timeout with actual_path=none", "\trto\trto\t", "\trto\tnone\t" },
                };
                for (size_t ti = 0; ti < sizeof(to_tampers) / sizeof(to_tampers[0]); ti += 1)
                {
                    char* tmut = replace_once(totext, to_tampers[ti].from, to_tampers[ti].to);
                    st_check(&checks, &failures, tmut != NULL, to_tampers[ti].label);
                    if (tmut != NULL)
                    {
                        char* tt_path = format_alloc("%s/tamper-to-%zu.tsv", root, ti);
                        (void)write_file_text(tt_path, tmut, strlen(tmut));
                        char* targv[] = {
                            self_exe, "verify", tt_path, "--manifest", short_manifest, "--suite", "lexer",
                            "--group", "handwritten", "--driver", "rto", "--driver", "cto", NULL
                        };
                        ProcessResult tres = run_process_io(targv, root, 15000, 0, 0);
                        st_check(&checks, &failures, !tres.harness_error && !tres.timed_out && tres.exit_code != 0,
                                 to_tampers[ti].label);
                        process_result_clear(&tres);
                        free(tt_path);
                        free(tmut);
                    }
                }
                free(totext);
            }
            // 21st manifest column (case row) and extra meta/pin columns must be rejected.
            size_t mlen = 0;
            char* mtext = read_file_text(manifest_path, &mlen);
            if (mtext != NULL)
            {
                const struct
                {
                    const char* label;
                    const char* from;
                    const char* to;
                } m_tampers[] = {
                    { "manifest rejects 21st case column", "\tserial-single-thread\n", "\tserial-single-thread\textra\n" },
                    { "manifest rejects 4th meta column", "meta\tsource_license\tApache-2.0\n",
                      "meta\tsource_license\tApache-2.0\textra\n" },
                    { "manifest rejects 5th pin_file column", "pin_file\tlicense\tLICENSE\t",
                      "pin_file\tlicense\tLICENSE\textra\t" },
                };
                for (size_t mi = 0; mi < sizeof(m_tampers) / sizeof(m_tampers[0]); mi += 1)
                {
                    char* mmut = replace_once(mtext, m_tampers[mi].from, m_tampers[mi].to);
                    st_check(&checks, &failures, mmut != NULL, m_tampers[mi].label);
                    if (mmut != NULL)
                    {
                        char* bad_m = format_alloc("%s/tamper-manifest-%zu.tsv", root, mi);
                        (void)write_file_text(bad_m, mmut, strlen(mmut));
                        char* margv[] = {
                            self_exe, "verify-checkout", "--manifest", bad_m, "--bend-dir", bend_dir, NULL
                        };
                        ProcessResult mres = run_process_io(margv, root, 15000, 0, 0);
                        st_check(&checks, &failures, !mres.harness_error && !mres.timed_out && mres.exit_code != 0,
                                 m_tampers[mi].label);
                        process_result_clear(&mres);
                        free(bad_m);
                        free(mmut);
                    }
                }
                free(mtext);
            }
        }

        // 9b. Relative driver, checkout, work directory, and generator paths work from the caller's working directory
        //     while bare PATH commands (like clang) stay resolved via PATH.
        {
            char* rel_hw_argv[] = {
                self_exe, "run", "--manifest", "manifest.tsv", "--bend-dir", "bend", "--work", "rel-work-hw",
                "--output", "rel-hw.tsv", "--summary", "rel-hw.md", "--suite", "lexer", "--group", "handwritten",
                "--mode", "strict", "--require-pin", "--linker", "clang",
                "--reference", "clang=./tools/drv-ok.sh", "--compiler-path", "clang=clang-O3",
                "--driver", "buster-cc=tools/drv-ok.sh", "--compiler-path", "buster-cc=wavefront-O0",
                "--driver", "buster-opt=./tools/drv-ok.sh", "--compiler-path", "buster-opt=wavefront-O2",
                "--compiler-opt-verify", "buster-opt", "--compiler-opt-report", "buster-opt", NULL
            };
            ProcessResult rhw = run_process_io(rel_hw_argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !rhw.harness_error && !rhw.timed_out && rhw.exit_code == 0,
                     "relative driver, checkout and work directory run handwritten group cleanly");
            process_result_clear(&rhw);

            char* rel_gen_argv[] = {
                self_exe, "run", "--manifest", "./manifest.tsv", "--bend-dir", "./bend", "--work", "./rel-work-gen",
                "--output", "rel-gen.tsv", "--suite", "lexer", "--group", "generated", "--mode", "strict",
                "--require-pin", "--generator", "./tools/fake-gen.sh", "--linker", "clang",
                "--driver", "buster-cc=tools/drv-ok.sh", "--compiler-path", "buster-cc=wavefront-O0", NULL
            };
            ProcessResult rgen = run_process_io(rel_gen_argv, root, 30000, 0, 0);
            st_check(&checks, &failures, !rgen.harness_error && !rgen.timed_out && rgen.exit_code == 0,
                     "relative driver, generator, checkout and work directory run generated group cleanly");
            process_result_clear(&rgen);

            char* rel_ver_argv[] = {
                self_exe, "verify", "rel-hw.tsv", "--manifest", "manifest.tsv", "--bend-dir", "bend",
                "--suite", "lexer", "--group", "handwritten", "--require-pin",
                "--reference", "clang", "--driver", "buster-cc", "--driver", "buster-opt", NULL
            };
            ProcessResult rver = run_process_io(rel_ver_argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !rver.harness_error && !rver.timed_out && rver.exit_code == 0,
                     "relative verify --require-pin passes with relative --bend-dir");
            process_result_clear(&rver);
        }

        // 10. Local pinned git fetch (cold, cached, and relative paths) and verify-checkout proof.
        {
            char* local_repo = format_alloc("%s/local-git-repo", root);
            char* repo_lex_dir = format_alloc("%s/bench/runtime/lexer", local_repo);
            char* repo_pin_dir = format_alloc("%s/bench/runtime/_pin_", local_repo);
            char* repo_hw = format_alloc("%s/main.c", repo_lex_dir);
            char* repo_gen = format_alloc("%s/main.bend", repo_lex_dir);
            char* repo_lic = format_alloc("%s/LICENSE", local_repo);
            char* repo_chk = format_alloc("%s/apple_m4.txt", repo_pin_dir);
            const bool repo_ok = make_directory(repo_lex_dir) && make_directory(repo_pin_dir) &&
                                 write_file_text(repo_lic, lic_text, strlen(lic_text)) &&
                                 write_file_text(repo_chk, chk_text, strlen(chk_text)) &&
                                 write_file_text(repo_hw, hw_code, strlen(hw_code)) &&
                                 write_file_text(repo_gen, gen_bend, strlen(gen_bend));
            st_check(&checks, &failures, repo_ok, "stage local git fixture repo");
            char* commit_sha = NULL;
            if (repo_ok)
            {
                char* git_init[] = { "git", "init", "--quiet", local_repo, NULL };
                char* git_add[] = { "git", "-C", local_repo, "add", ".", NULL };
                char* git_commit[] = {
                    "git", "-C", local_repo, "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                    "-c", "commit.gpgsign=false", "commit", "--quiet", "-m", "fixture", NULL
                };
                char* git_rev[] = { "git", "-C", local_repo, "rev-parse", "HEAD", NULL };
                ProcessResult r1 = run_process_io(git_init, root, 15000, 0, 0);
                ProcessResult r2 = run_process_io(git_add, root, 15000, 0, 0);
                ProcessResult r3 = run_process_io(git_commit, root, 15000, 0, 0);
                ProcessResult r4 = run_process_io(git_rev, root, 15000, 0, 0);
                const bool git_ok = r1.exit_code == 0 && r2.exit_code == 0 && r3.exit_code == 0 && r4.exit_code == 0;
                st_check(&checks, &failures, git_ok, "commit local git fixture repo");
                if (git_ok)
                {
                    commit_sha = first_meaningful_line(r4.out_data);
                }
                process_result_clear(&r1);
                process_result_clear(&r2);
                process_result_clear(&r3);
                process_result_clear(&r4);
            }
            if (commit_sha != NULL && is_hex_commit(commit_sha))
            {
                char* fetch_manifest = format_alloc("%s/fetch-manifest.tsv", root);
                char* repo_url = format_alloc("file://%s", local_repo);
                Buffer fm = { 0 };
                buffer_append_format(
                    &fm,
                    "%s\n"
                    "meta\tsource_repo\t%s\n"
                    "meta\tsource_revision\t%s\n"
                    "meta\tsource_license\tApache-2.0\n"
                    "pin_file\tlicense\tLICENSE\t%s\n"
                    "pin_file\tchecksums\tbench/runtime/_pin_/apple_m4.txt\t%s\n"
                    "case_id\tworkload\tgroup\tsuite\tsource_path\tsource_sha256\tgenerated_sha256\tinput_args\t"
                    "compile_flags\tlink_flags\tfp_contract\tvariation\texpect_exit\texpect_stdout\textensions\t"
                    "compile_timeout_s\trun_timeout_s\tstack_kib\tfsize_mib\tparallel_contract\n"
                    "lexer-handwritten\tlexer\thandwritten\tlexer\tbench/runtime/lexer/main.c\t%s\t-\t-\t-std=c11\t"
                    "-lm\tnone\texact\t0\t2401049475\t-\t10\t5\t8192\t16\tserial-single-thread\n"
                    "lexer-generated\tlexer\tgenerated\tlexer\tbench/runtime/lexer/main.bend\t%s\t%s\t"
                    "+RTS --threads 1 --gpu off\t-std=c11\t-lm\toff\texact\t0\t2401049475\tmusttail\t10\t5\t8192\t16\t"
                    "serial-single-thread\n",
                    BUSTER_BEND_MANIFEST_MAGIC, repo_url, commit_sha, lic_sha, chk_sha, hw_sha, gen_bend_sha,
                    gen_c_sha);
                (void)write_file_text(fetch_manifest, fm.data, fm.length);
                buffer_clear(&fm);

                char* fetched_a = format_alloc("%s/fetched-a", root);
                char* fetched_b = format_alloc("%s/fetched-b", root);
                char* cache_dir = format_alloc("%s/git-cache", root);
                char* f1[] = {
                    self_exe, "fetch", "--manifest", fetch_manifest, "--dest", fetched_a, "--cache", cache_dir, NULL
                };
                char* f2[] = {
                    self_exe, "fetch", "--manifest", fetch_manifest, "--dest", fetched_b, "--cache", cache_dir, NULL
                };
                char* frel[] = {
                    self_exe, "fetch", "--manifest", "fetch-manifest.tsv", "--dest", "rel-fetched", "--cache",
                    "rel-git-cache", NULL
                };
                char* fdup[] = {
                    self_exe, "fetch", "--manifest", fetch_manifest, "--dest", fetched_a, "--cache", cache_dir, NULL
                };
                char* vchk[] = {
                    self_exe, "verify-checkout", "--manifest", fetch_manifest, "--bend-dir", fetched_a,
                    "--require-git", NULL
                };
                ProcessResult rf1 = run_process_io(f1, root, 30000, 0, 0);
                ProcessResult rf2 = run_process_io(f2, root, 30000, 0, 0);
                ProcessResult rfrel = run_process_io(frel, root, 30000, 0, 0);
                ProcessResult rfdup = run_process_io(fdup, root, 15000, 0, 0);
                ProcessResult rvchk = run_process_io(vchk, root, 15000, 0, 0);
                st_check(&checks, &failures, !rf1.harness_error && rf1.exit_code == 0,
                         "fetch populates cache mirror and verifies pinned checkout");
                st_check(&checks, &failures, !rf2.harness_error && rf2.exit_code == 0,
                         "second fetch reuses cache mirror cleanly");
                st_check(&checks, &failures, !rfrel.harness_error && rfrel.exit_code == 0,
                         "fetch works with relative --dest and --cache");
                st_check(&checks, &failures, !rfdup.harness_error && rfdup.exit_code != 0,
                         "fetch refuses existing destination");
                st_check(&checks, &failures, !rvchk.harness_error && rvchk.exit_code == 0,
                         "verify-checkout --require-git passes on fetched checkout");
                process_result_clear(&rf1);
                process_result_clear(&rf2);
                process_result_clear(&rfrel);
                process_result_clear(&rfdup);
                process_result_clear(&rvchk);
                free(fetched_a);
                free(fetched_b);
                free(cache_dir);
                free(repo_url);
                free(fetch_manifest);
            }
            free(commit_sha);
            free(repo_hw);
            free(repo_gen);
            free(repo_lic);
            free(repo_chk);
            free(repo_lex_dir);
            free(repo_pin_dir);
            free(local_repo);
        }

        // 11. Tampered generated C hash and tampered source file are caught by --require-pin.
        st_check(&checks, &failures,
                 write_file_text(gen_expected_c, "int main(void){return 0;}\n", 26),
                 "tamper generated C fixture");
        char* tsv_badgen = format_alloc("%s/bad-gen.tsv", root);
        {
            char* drv_ok = format_alloc("buster-cc=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_badgen,
                "--suite", "lexer", "--group", "generated", "--mode", "report", "--require-pin",
                "--generator", gen_script, "--linker", "clang", "--driver", drv_ok, NULL
            };
            ProcessResult res = run_process_io(argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 2,
                     "tampered generated C SHA-256 rejected with exit 2");
            free(drv_ok);
            process_result_clear(&res);
        }

        st_check(&checks, &failures, write_file_text(hw_src, "int main(void){return 1;}\n", 26),
                 "tamper handwritten source fixture");
        char* tsv_badsrc = format_alloc("%s/bad-src.tsv", root);
        {
            char* drv_ok = format_alloc("buster-cc=%s", wrappers[0]);
            char* argv[] = {
                self_exe, "run", "--manifest", manifest_path, "--bend-dir", bend_dir, "--output", tsv_badsrc,
                "--suite", "lexer", "--group", "handwritten", "--mode", "strict", "--require-pin",
                "--linker", "clang", "--driver", drv_ok, NULL
            };
            ProcessResult res = run_process_io(argv, root, 15000, 0, 0);
            st_check(&checks, &failures, !res.harness_error && !res.timed_out && res.exit_code == 2,
                     "tampered pinned source rejected before compiling with exit 2");
            free(drv_ok);
            process_result_clear(&res);
        }

        for (size_t i = 0; i < mode_count; i += 1)
        {
            free(wrappers[i]);
        }
        free(tsv_hw);
        free(sum_hw);
        free(tsv_gen);
        free(tsv_wrong);
        free(tsv_fail);
        free(tsv_classes);
        free(tsv_rep_ok);
        free(tsv_rep_bad);
        free(short_manifest);
        free(tsv_to);
        free(tsv_herr);
        free(tsv_skip);
        free(tsv_badgen);
        free(tsv_badsrc);
        free(fake_drv);
        free(manifest_path);
        free(gen_script);
        free(lic_path);
        free(chk_path);
        free(hw_src);
        free(gen_src);
        free(gen_expected_c);
        free(bend_dir);
        free(hw_dir);
        free(pin_dir);
        free(bend2_dir);
        free(tools_dir);
        (void)remove_tree(root);
    }

    free(self_exe);
    printf("bend-exec --self-test: %zu checks, %zu failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}

// --- CLI parsing & main ---

static bool parse_name_value(const char* arg, char** name_out, char** value_out)
{
    const char* eq = strchr(arg, '=');
    const bool ok = eq != NULL && eq != arg && eq[1] != 0;
    if (ok)
    {
        *name_out = xmalloc((size_t)(eq - arg) + 1);
        memcpy(*name_out, arg, (size_t)(eq - arg));
        (*name_out)[eq - arg] = 0;
        *value_out = xstrdup(eq + 1);
    }
    return ok;
}

static bool add_compiler_arg(CompilerList* list, const char* spec, const char* flag_name, int kind)
{
    char* name = NULL;
    char* value = NULL;
    bool ok = parse_name_value(spec, &name, &value);
    if (ok)
    {
        CompilerSpec* comp = compiler_list_find(list, name);
        ok = comp != NULL;
        if (!ok)
        {
            fprintf(stderr, "bend-exec: %s names unknown compiler '%s'\n", flag_name, name);
        }
        else if (kind == 0)
        {
            string_list_add(&comp->extra_args, value);
        }
        else if (kind == 1)
        {
            free(comp->fp_off_flag);
            comp->fp_off_flag = xstrdup(value);
        }
        else if (!valid_requested_path(value))
        {
            fprintf(stderr, "bend-exec: %s invalid requested path '%s'\n", flag_name, value);
            ok = false;
        }
        else
        {
            free(comp->requested_path);
            comp->requested_path = xstrdup(value);
        }
    }
    else
    {
        fprintf(stderr, "bend-exec: %s expects NAME=VALUE (got '%s')\n", flag_name, spec);
    }
    free(name);
    free(value);
    return ok;
}

static int cmd_fetch(int argc, char** argv)
{
    const char* manifest_path = "src/buster/tools/ci/bend-exec.tsv";
    const char* dest = NULL;
    const char* cache_dir = getenv("BUSTER_CI_CACHE");
    bool ok = true;
    for (int i = 2; i < argc && ok; i += 1)
    {
        if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc)
        {
            manifest_path = argv[++i];
        }
        else if (strcmp(argv[i], "--dest") == 0 && i + 1 < argc)
        {
            dest = argv[++i];
        }
        else if (strcmp(argv[i], "--cache") == 0 && i + 1 < argc)
        {
            cache_dir = argv[++i];
        }
        else
        {
            fprintf(stderr, "bend-exec fetch: unknown or incomplete option '%s'\n", argv[i]);
            ok = false;
        }
    }
    if (ok && dest == NULL)
    {
        fputs("bend-exec fetch: --dest DIR is required\n", stderr);
        ok = false;
    }
    Manifest manifest = { 0 };
    if (ok)
    {
        ok = manifest_load(manifest_path, &manifest) && fetch_pinned_bend(&manifest, dest, cache_dir);
    }
    if (ok)
    {
        printf("bend-exec fetch: verified Bend %s in %s (%zu manifest cases)\n", manifest.source_revision, dest,
               manifest.case_count);
    }
    manifest_clear(&manifest);
    return ok ? 0 : 1;
}

static int cmd_verify_checkout(int argc, char** argv)
{
    const char* manifest_path = "src/buster/tools/ci/bend-exec.tsv";
    const char* bend_dir = NULL;
    const char* suite = "all";
    const char* group = "all";
    bool require_git = false;
    StringList workloads = { 0 };
    bool ok = true;
    for (int i = 2; i < argc && ok; i += 1)
    {
        if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc)
        {
            manifest_path = argv[++i];
        }
        else if (strcmp(argv[i], "--bend-dir") == 0 && i + 1 < argc)
        {
            bend_dir = argv[++i];
        }
        else if (strcmp(argv[i], "--suite") == 0 && i + 1 < argc)
        {
            suite = argv[++i];
        }
        else if (strcmp(argv[i], "--group") == 0 && i + 1 < argc)
        {
            group = argv[++i];
        }
        else if (strcmp(argv[i], "--workload") == 0 && i + 1 < argc)
        {
            string_list_add(&workloads, argv[++i]);
        }
        else if (strcmp(argv[i], "--require-git") == 0)
        {
            require_git = true;
        }
        else
        {
            fprintf(stderr, "bend-exec verify-checkout: unknown or incomplete option '%s'\n", argv[i]);
            ok = false;
        }
    }
    if (ok && bend_dir == NULL)
    {
        fputs("bend-exec verify-checkout: --bend-dir DIR is required\n", stderr);
        ok = false;
    }
    Manifest manifest = { 0 };
    if (ok)
    {
        ok = manifest_load(manifest_path, &manifest) &&
             verify_checkout_pins(&manifest, bend_dir, suite, group, &workloads, require_git, false);
    }
    if (ok)
    {
        printf("bend-exec verify-checkout: %s matches Bend %s (suite=%s, group=%s)\n", bend_dir,
               manifest.source_revision, suite, group);
    }
    string_list_clear(&workloads);
    manifest_clear(&manifest);
    return ok ? 0 : 1;
}

static int cmd_run(int argc, char** argv)
{
    RunConfig cfg = {
        .manifest_path = "src/buster/tools/ci/bend-exec.tsv",
        .suite = "lexer",
        .group = "all",
        .mode = "strict",
        .generator = "auto",
        .linker = "clang",
    };
    bool ok = true;
    for (int i = 2; i < argc && ok; i += 1)
    {
        const char* a = argv[i];
        if (strcmp(a, "--manifest") == 0 && i + 1 < argc)
        {
            cfg.manifest_path = argv[++i];
        }
        else if (strcmp(a, "--bend-dir") == 0 && i + 1 < argc)
        {
            cfg.bend_dir = argv[++i];
        }
        else if (strcmp(a, "--output") == 0 && i + 1 < argc)
        {
            cfg.output_path = argv[++i];
        }
        else if (strcmp(a, "--summary") == 0 && i + 1 < argc)
        {
            cfg.summary_path = argv[++i];
        }
        else if (strcmp(a, "--work") == 0 && i + 1 < argc)
        {
            cfg.work_dir = argv[++i];
        }
        else if (strcmp(a, "--suite") == 0 && i + 1 < argc)
        {
            cfg.suite = argv[++i];
        }
        else if (strcmp(a, "--group") == 0 && i + 1 < argc)
        {
            cfg.group = argv[++i];
        }
        else if (strcmp(a, "--mode") == 0 && i + 1 < argc)
        {
            cfg.mode = argv[++i];
        }
        else if (strcmp(a, "--generator") == 0 && i + 1 < argc)
        {
            cfg.generator = argv[++i];
        }
        else if (strcmp(a, "--linker") == 0 && i + 1 < argc)
        {
            cfg.linker = argv[++i];
        }
        else if (strcmp(a, "--require-pin") == 0)
        {
            cfg.require_pin = true;
        }
        else if (strcmp(a, "--account-all") == 0)
        {
            cfg.account_all = true;
        }
        else if (strcmp(a, "--workload") == 0 && i + 1 < argc)
        {
            string_list_add(&cfg.workloads, argv[++i]);
        }
        else if (strcmp(a, "--skip-case") == 0 && i + 1 < argc)
        {
            string_list_add(&cfg.skip_cases, argv[++i]);
        }
        else if ((strcmp(a, "--reference") == 0 || strcmp(a, "--driver") == 0) && i + 1 < argc)
        {
            const bool is_ref = strcmp(a, "--reference") == 0;
            char* name = NULL;
            char* path = NULL;
            ok = parse_name_value(argv[++i], &name, &path);
            if (!ok)
            {
                fprintf(stderr, "bend-exec: %s expects NAME=PATH\n", a);
            }
            else if (compiler_list_find(&cfg.compilers, name) != NULL)
            {
                fprintf(stderr, "bend-exec: duplicate compiler '%s'\n", name);
                ok = false;
            }
            else
            {
                char* resolved_path = resolve_path_from_cwd(path, true, false);
                (void)compiler_list_add(&cfg.compilers, name, resolved_path, is_ref);
                free(resolved_path);
            }
            free(name);
            free(path);
        }
        else if (strcmp(a, "--compiler-arg") == 0 && i + 1 < argc)
        {
            ok = add_compiler_arg(&cfg.compilers, argv[++i], "--compiler-arg", 0);
        }
        else if (strcmp(a, "--compiler-fp-off") == 0 && i + 1 < argc)
        {
            ok = add_compiler_arg(&cfg.compilers, argv[++i], "--compiler-fp-off", 1);
        }
        else if (strcmp(a, "--compiler-path") == 0 && i + 1 < argc)
        {
            ok = add_compiler_arg(&cfg.compilers, argv[++i], "--compiler-path", 2);
        }
        else if (strcmp(a, "--compiler-opt-verify") == 0 && i + 1 < argc)
        {
            CompilerSpec* comp = compiler_list_find(&cfg.compilers, argv[++i]);
            ok = comp != NULL;
            if (ok)
            {
                comp->opt_verify = true;
            }
            else
            {
                fprintf(stderr, "bend-exec: --compiler-opt-verify names unknown compiler '%s'\n", argv[i]);
            }
        }
        else if (strcmp(a, "--compiler-opt-report") == 0 && i + 1 < argc)
        {
            CompilerSpec* comp = compiler_list_find(&cfg.compilers, argv[++i]);
            ok = comp != NULL;
            if (ok)
            {
                comp->opt_report = true;
            }
            else
            {
                fprintf(stderr, "bend-exec: --compiler-opt-report names unknown compiler '%s'\n", argv[i]);
            }
        }
        else
        {
            fprintf(stderr, "bend-exec run: unknown or incomplete option '%s'\n", a);
            ok = false;
        }
    }
    if (ok && (cfg.bend_dir == NULL || cfg.output_path == NULL))
    {
        fputs("bend-exec run: --bend-dir DIR and --output FILE are required\n", stderr);
        ok = false;
    }
    const int rc = ok ? run_suite_command(&cfg) : 2;
    string_list_clear(&cfg.workloads);
    string_list_clear(&cfg.skip_cases);
    compiler_list_clear(&cfg.compilers);
    return rc;
}

static int cmd_verify(int argc, char** argv)
{
    VerifyOptions opt = {
        .manifest_path = "src/buster/tools/ci/bend-exec.tsv",
        .suite = "lexer",
        .group = "all",
    };
    bool ok = argc >= 3;
    if (!ok)
    {
        fputs("usage: bend-exec verify RESULTS.tsv --manifest FILE [options]\n", stderr);
    }
    else
    {
        opt.results_path = argv[2];
    }
    for (int i = 3; i < argc && ok; i += 1)
    {
        const char* a = argv[i];
        if (strcmp(a, "--manifest") == 0 && i + 1 < argc)
        {
            opt.manifest_path = argv[++i];
        }
        else if (strcmp(a, "--bend-dir") == 0 && i + 1 < argc)
        {
            opt.bend_dir = argv[++i];
        }
        else if (strcmp(a, "--suite") == 0 && i + 1 < argc)
        {
            opt.suite = argv[++i];
        }
        else if (strcmp(a, "--group") == 0 && i + 1 < argc)
        {
            opt.group = argv[++i];
        }
        else if (strcmp(a, "--require-pin") == 0)
        {
            opt.require_pin = true;
        }
        else if (strcmp(a, "--account-all") == 0)
        {
            opt.account_all = true;
        }
        else if (strcmp(a, "--workload") == 0 && i + 1 < argc)
        {
            string_list_add(&opt.workloads, argv[++i]);
        }
        else if ((strcmp(a, "--reference") == 0 || strcmp(a, "--driver") == 0) && i + 1 < argc)
        {
            const bool is_ref = strcmp(a, "--reference") == 0;
            const char* raw = argv[++i];
            const char* eq = strchr(raw, '=');
            char* name = eq != NULL ? xmalloc((size_t)(eq - raw) + 1) : xstrdup(raw);
            if (eq != NULL)
            {
                memcpy(name, raw, (size_t)(eq - raw));
                name[eq - raw] = 0;
            }
            if (name[0] == 0 || compiler_list_find(&opt.compilers, name) != NULL)
            {
                fprintf(stderr, "bend-exec verify: invalid or duplicate compiler '%s'\n", raw);
                ok = false;
            }
            else
            {
                (void)compiler_list_add(&opt.compilers, name, "-", is_ref);
            }
            free(name);
        }
        else
        {
            fprintf(stderr, "bend-exec verify: unknown or incomplete option '%s'\n", a);
            ok = false;
        }
    }
    const bool valid = ok && verify_results_file(&opt, false);
    string_list_clear(&opt.workloads);
    compiler_list_clear(&opt.compilers);
    return valid ? 0 : 1;
}

int main(int argc, char** argv)
{
    int rc = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        rc = run_self_test(argv[0]);
    }
    else if (argc >= 2 && strcmp(argv[1], "fetch") == 0)
    {
        rc = cmd_fetch(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "verify-checkout") == 0)
    {
        rc = cmd_verify_checkout(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "run") == 0)
    {
        rc = cmd_run(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "verify") == 0)
    {
        rc = cmd_verify(argc, argv);
    }
    else
    {
        fputs("usage: bend-exec fetch --manifest FILE --dest DIR [--cache DIR]\n"
              "       bend-exec verify-checkout --manifest FILE --bend-dir DIR [--suite NAME] [--group NAME]\n"
              "       bend-exec run --manifest FILE --bend-dir DIR --output FILE [options]\n"
              "       bend-exec verify RESULTS.tsv --manifest FILE [options]\n"
              "       bend-exec --self-test\n",
              stderr);
    }
    return rc;
}
