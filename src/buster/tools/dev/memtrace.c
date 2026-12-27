// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_memtrace (#5687): how many bytes one buster-cc compile loads and stores, by engine stage and by named buffer.
//
// It builds the stage-marked driver (tools/dev/memtrace_cc.c) and the Pin tool (tools/dev/memtrace_pin.cpp, against an
// Intel Pin kit outside the repository), runs the compile under Pin and joins the trace with the engine's layout. Run
// it from the repository root:
//
//   clang -O2 -Wall -Wextra -Werror src/buster/tools/dev/memtrace.c -o build/wf_memtrace
//   build/wf_memtrace --pin PIN_KIT [options] -- BUSTER-WF-CC-ARGUMENTS...
//   build/wf_memtrace --report PREFIX [--top N] [--all-rows] [--src-bytes N]
//   build/wf_memtrace --self-test
//
// Layout map: wfm_run (child processes), wfm_read_manifest and wfm_write_manifest (a trace's files and their sizes),
// wfm_name_buffers (mappings, static symbols, engine and tile fields, the buffers behind the engine's pointers),
// wfm_load_lines and wfm_load_pages (the trace), wfm_print_* (the report's sections), wfm_report, wfm_build_* and
// wfm_trace (the driver, the Pin tool, the slots and the run), wfm_self_test (the reader on a made-up trace, no Pin),
// main.
//
// A report is only as whole as its trace: PREFIX.manifest lists every file the report reads with its size, the Pin
// tool writes it last and only when all its writes succeeded, and the report refuses a trace whose files differ.
//
// A buffer's name is the most specific of: a field of the static WfEngine or of a tile (gdb's `ptype /o`), a static
// symbol (nm), the range behind an engine pointer (read at exit by the Pin tool), a mapping (/proc/self/maps).
#define _GNU_SOURCE
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "memtrace.h"

#define BUSTER_WFM_MAX_RANGES 8192u
#define BUSTER_WFM_MAX_NAMES 4096u
#define BUSTER_WFM_MAX_POINTERS 1024u
#define BUSTER_WFM_MAX_MAPPINGS 512u
#define BUSTER_WFM_MAX_ARGUMENTS 4096u
#define BUSTER_WFM_PATH 4096u
#define BUSTER_WFM_MAX_FILES 32u
#define BUSTER_WFM_SUFFIX 32u

typedef struct WfmRange WfmRange;
struct WfmRange
{
    uint64_t start;
    uint64_t end;
    uint32_t name;
};

typedef struct WfmLevel WfmLevel;
struct WfmLevel
{
    WfmRange ranges[BUSTER_WFM_MAX_RANGES];
    uint32_t count;
};

typedef struct WfmTotals WfmTotals;
struct WfmTotals
{
    uint64_t loads;
    uint64_t load_bytes;
    uint64_t stores;
    uint64_t store_bytes;
    uint64_t lines_read;
    uint64_t lines_written;
    uint64_t distinct_read;
    uint64_t distinct_written;
    uint64_t lines_any;
    uint64_t pages_first;
    uint64_t l1_fills;
    uint64_t l2_fills;
    uint64_t l3_fills;
};

typedef struct WfmPointer WfmPointer;
struct WfmPointer
{
    uint64_t value;
    char name[256];
};

// An mmap of the compile: kind 0 anonymous, 1 private file, 2 shared file.
typedef struct WfmMapping WfmMapping;
struct WfmMapping
{
    uint64_t start;
    uint64_t end;
    uint32_t kind;
};

// PREFIX.manifest: the suffixes of a trace's files, each checked against its recorded size when read.
typedef struct WfmManifest WfmManifest;
struct WfmManifest
{
    char suffixes[BUSTER_WFM_MAX_FILES][BUSTER_WFM_SUFFIX];
    uint32_t count;
};

typedef struct WfmOptions WfmOptions;
struct WfmOptions
{
    const char* pin;
    const char* prefix;
    const char* work;
    const char* clang;
    const char* gdb;
    const char* host_flags;
    const char* lean;
    const char* report;
    double src_bytes;
    uint32_t top;
    bool all_rows;
    char** compile;
    int compile_count;
};

static const char* const wfm_stage_names[BUSTER_WF_MEMTRACE_STAGES] = {
    "READ",
    "LEX",
    "INTERN",
    "PP",
    "STRUCT",
    "FILE_SCOPE",
    "FUNC_BODY",
    "ENCODE",
    "ELF_WRITE",
    "START",
};
static char* wfm_names[BUSTER_WFM_MAX_NAMES];
static uint32_t wfm_name_count;
static WfmLevel wfm_fields;
static WfmLevel wfm_symbols;
static WfmLevel wfm_pointed;
static WfmLevel wfm_mappings;
static WfmTotals wfm_by_stage[BUSTER_WF_MEMTRACE_STAGES];
static WfmTotals wfm_by_buffer[BUSTER_WFM_MAX_NAMES];
static WfmTotals wfm_by_both[BUSTER_WF_MEMTRACE_STAGES][BUSTER_WFM_MAX_NAMES];
static WfmTotals wfm_total;
static uint32_t wfm_order[BUSTER_WFM_MAX_NAMES];

__attribute__((noreturn, format(printf, 1, 2))) static void wfm_fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "wf_memtrace: ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
    exit(1);
}

__attribute__((format(printf, 3, 4))) static void wfm_format(char* out, size_t size, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int length = vsnprintf(out, size, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= size)
    {
        wfm_fail("a path or name is longer than %zu bytes", size);
    }
}

// PREFIX's file with this suffix; a missing optional file is NULL.
static FILE* wfm_open(const char* prefix, const char* suffix, const char* mode, bool required)
{
    char path[BUSTER_WFM_PATH];
    wfm_format(path, sizeof(path), "%s%s", prefix, suffix);
    FILE* const file = fopen(path, mode);
    if (file == NULL && required)
    {
        wfm_fail("cannot open %s", path);
    }
    return file;
}

static void wfm_close(FILE* file)
{
    if (file != NULL)
    {
        fclose(file);
    }
}

static bool wfm_is_directory(const char* path)
{
    struct stat status;
    return stat(path, &status) == 0 && S_ISDIR(status.st_mode);
}

// Runs argv to its end and gives its exit status (127 when it could not start, 128 + signal when it was killed);
// stdout_path and stderr_path, if any, take its standard output and error.
static int wfm_run(char* const* argv, const char* stdout_path, const char* stderr_path)
{
    int result = 127;
    fflush(stdout);
    fflush(stderr);
    const pid_t child = fork();
    if (child == 0)
    {
        if (stdout_path != NULL)
        {
            const int fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
        }
        if (stderr_path != NULL)
        {
            const int fd = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0 || dup2(fd, STDERR_FILENO) < 0)
            {
                _exit(127);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    else if (child > 0)
    {
        int status = 0;
        if (waitpid(child, &status, 0) == child)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        }
    }
    return result;
}

static void wfm_run_or_fail(char* const* argv, const char* stdout_path, const char* what)
{
    const int status = wfm_run(argv, stdout_path, NULL);
    if (status != 0)
    {
        wfm_fail("%s failed with status %d (%s)", what, status, argv[0]);
    }
}

// --- the manifest ---

// The size of PREFIX's file with this suffix, or -1 when there is none.
static int64_t wfm_file_size(const char* prefix, const char* suffix)
{
    char path[BUSTER_WFM_PATH];
    struct stat status;
    wfm_format(path, sizeof(path), "%s%s", prefix, suffix);
    return stat(path, &status) == 0 && S_ISREG(status.st_mode) ? (int64_t)status.st_size : -1;
}

static bool wfm_manifest_has(const WfmManifest* manifest, const char* suffix)
{
    bool result = false;
    for (uint32_t i = 0u; i < manifest->count; i += 1u)
    {
        result = result || strcmp(manifest->suffixes[i], suffix) == 0;
    }
    return result;
}

static void wfm_manifest_add(WfmManifest* manifest, const char* suffix)
{
    if (!wfm_manifest_has(manifest, suffix))
    {
        if (manifest->count == BUSTER_WFM_MAX_FILES)
        {
            wfm_fail("a manifest of more than %u files", BUSTER_WFM_MAX_FILES);
        }
        wfm_format(manifest->suffixes[manifest->count], BUSTER_WFM_SUFFIX, "%s", suffix);
        manifest->count += 1u;
    }
}

// Reads PREFIX.manifest ("SUFFIX BYTES" a file, then "end COUNT") and fails unless every file it lists is there at
// its recorded size: a trace cut short, copied in part or changed since gives a report that understates the traffic.
static void wfm_read_manifest(const char* prefix, WfmManifest* manifest)
{
    char line[256];
    bool ended = false;
    manifest->count = 0u;
    FILE* const file = wfm_open(prefix, ".manifest", "r", false);
    if (file == NULL)
    {
        wfm_fail("%s.manifest is missing: the trace did not finish, or only part of it was copied", prefix);
    }
    while (fgets(line, sizeof(line), file) != NULL)
    {
        char suffix[BUSTER_WFM_SUFFIX];
        unsigned long long size = 0u;
        if (ended || sscanf(line, "%31s %llu", suffix, &size) != 2)
        {
            wfm_fail("%s.manifest is malformed at: %s", prefix, line);
        }
        if (strcmp(suffix, "end") == 0)
        {
            ended = size == manifest->count;
            if (!ended)
            {
                wfm_fail("%s.manifest lists %u files where its end line says %llu", prefix, manifest->count, size);
            }
        }
        else
        {
            const int64_t actual = wfm_file_size(prefix, suffix);
            if (actual != (int64_t)size)
            {
                wfm_fail("%s%s holds %lld bytes where its manifest says %llu: the trace is truncated or was changed", prefix, suffix, (long long)actual, size);
            }
            wfm_manifest_add(manifest, suffix);
        }
    }
    fclose(file);
    if (!ended)
    {
        wfm_fail("%s.manifest has no end line: the trace did not finish", prefix);
    }
}

static void wfm_write_manifest(const char* prefix, const WfmManifest* manifest)
{
    FILE* const file = wfm_open(prefix, ".manifest", "w", true);
    for (uint32_t i = 0u; i < manifest->count; i += 1u)
    {
        const int64_t size = wfm_file_size(prefix, manifest->suffixes[i]);
        if (size < 0)
        {
            wfm_fail("%s%s is missing", prefix, manifest->suffixes[i]);
        }
        fprintf(file, "%s %lld\n", manifest->suffixes[i], (long long)size);
    }
    fprintf(file, "end %u\n", manifest->count);
    const bool failed = ferror(file) != 0;
    if (fclose(file) != 0 || failed)
    {
        wfm_fail("cannot write %s.manifest", prefix);
    }
}

static uint32_t wfm_name_id(const char* name)
{
    uint32_t result = wfm_name_count;
    for (uint32_t i = 0u; i < wfm_name_count; i += 1u)
    {
        if (strcmp(wfm_names[i], name) == 0)
        {
            result = i;
            break;
        }
    }
    if (result == wfm_name_count)
    {
        if (wfm_name_count == BUSTER_WFM_MAX_NAMES)
        {
            wfm_fail("more than %u buffer names", BUSTER_WFM_MAX_NAMES);
        }
        wfm_names[wfm_name_count] = strdup(name);
        wfm_name_count += 1u;
    }
    return result;
}

static void wfm_level_add(WfmLevel* level, uint64_t start, uint64_t end, const char* name)
{
    if (end > start)
    {
        if (level->count == BUSTER_WFM_MAX_RANGES)
        {
            wfm_fail("more than %u ranges", BUSTER_WFM_MAX_RANGES);
        }
        level->ranges[level->count].start = start;
        level->ranges[level->count].end = end;
        level->ranges[level->count].name = wfm_name_id(name);
        level->count += 1u;
    }
}

static int wfm_range_compare(const void* a, const void* b)
{
    const WfmRange* const x = a;
    const WfmRange* const y = b;
    return x->start < y->start ? -1 : (x->start > y->start ? 1 : 0);
}

static void wfm_level_sort(WfmLevel* level)
{
    qsort(level->ranges, level->count, sizeof(WfmRange), wfm_range_compare);
}

// The range of a sorted level that holds addr, or NULL.
static const WfmRange* wfm_level_find(const WfmLevel* level, uint64_t addr)
{
    const WfmRange* result = NULL;
    uint32_t low = 0u;
    uint32_t high = level->count;
    while (low < high)
    {
        const uint32_t middle = (low + high) / 2u;
        if (level->ranges[middle].start <= addr)
        {
            low = middle + 1u;
        }
        else
        {
            high = middle;
        }
    }
    if (low != 0u && addr < level->ranges[low - 1u].end)
    {
        result = &level->ranges[low - 1u];
    }
    return result;
}

static uint32_t wfm_buffer_of(uint64_t addr)
{
    const WfmRange* range = wfm_level_find(&wfm_fields, addr);
    if (range == NULL)
    {
        range = wfm_level_find(&wfm_symbols, addr);
    }
    if (range == NULL)
    {
        range = wfm_level_find(&wfm_pointed, addr);
    }
    if (range == NULL)
    {
        range = wfm_level_find(&wfm_mappings, addr);
    }
    return range != NULL ? range->name : wfm_name_id("(unmapped)");
}

// --- gdb `ptype /o` layouts ---

// A struct's size, from the layout's "total size (bytes)" line.
static uint64_t wfm_layout_size(const char* prefix, const char* suffix)
{
    uint64_t result = 0u;
    char line[1024];
    FILE* const file = wfm_open(prefix, suffix, "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        const char* const at = strstr(line, "total size (bytes):");
        if (at != NULL)
        {
            result = strtoull(at + strlen("total size (bytes):"), NULL, 10);
        }
    }
    fclose(file);
    if (result == 0u)
    {
        wfm_fail("%s%s has no struct layout (gdb's ptype /o needs the stage-marked driver's -g)", prefix, suffix);
    }
    return result;
}

// A member line "/* offset | 8 */ TYPE *name;" at any depth: an 8-byte pointer to data. Function pointers and
// arrays of pointers do not match.
static bool wfm_layout_pointer(const char* line, uint64_t* offset, char* name, size_t name_size)
{
    bool result = false;
    unsigned long long off = 0u;
    unsigned long long size = 0u;
    int consumed = 0;
    if (sscanf(line, "/* %llu | %llu */%n", &off, &size, &consumed) == 2 && size == 8u && line[consumed] == ' ')
    {
        const char* p = line + consumed;
        while (*p == ' ' || *p == '_' || (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))
        {
            p += 1;
        }
        const char* const stars = p;
        while (*p == '*')
        {
            p += 1;
        }
        const char* const start = p;
        while (*p == '_' || (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z'))
        {
            p += 1;
        }
        if (p != start && start != stars && *p == ';' && (size_t)(p - start) < name_size)
        {
            memcpy(name, start, (size_t)(p - start));
            name[p - start] = '\0';
            *offset = off;
            result = true;
        }
    }
    return result;
}

// Fields of a layout at the struct's top level, of at least min_size bytes, as ranges based at base; the rest of the
// struct is "PREFIX.(small fields)".
static void wfm_add_layout(const char* prefix, const char* suffix, uint64_t base, const char* owner, uint64_t min_size, uint64_t total_size)
{
    char line[1024];
    char name[512];
    FILE* const file = wfm_open(prefix, suffix, "r", true);
    wfm_format(name, sizeof(name), "%s.(small fields)", owner);
    wfm_level_add(&wfm_fields, base, base + total_size, name);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long off = 0u;
        unsigned long long size = 0u;
        int consumed = 0;
        if (sscanf(line, "/* %llu | %llu */%n", &off, &size, &consumed) == 2 && strncmp(line + consumed, "    ", 4) == 0 && line[consumed + 4] != ' ')
        {
            char* const semicolon = strrchr(line, ';');
            if (semicolon != NULL && size >= min_size)
            {
                *semicolon = '\0';
                char* end = semicolon;
                char* const bracket = strchr(line + consumed, '[');
                if (bracket != NULL)
                {
                    *bracket = '\0';
                    end = bracket;
                }
                const char* p = end;
                while (p > line + consumed && p[-1] != ' ' && p[-1] != '*')
                {
                    p -= 1;
                }
                wfm_format(name, sizeof(name), "%s.%s", owner, p);
                wfm_level_add(&wfm_fields, base + off, base + off + size, name);
            }
        }
    }
    fclose(file);
}

// The whole-struct fallbacks overlap their fields: split them into the gaps between the named fields.
static void wfm_flatten_fields(void)
{
    static WfmRange flat[BUSTER_WFM_MAX_RANGES];
    uint32_t flat_count = 0u;
    wfm_level_sort(&wfm_fields);
    for (uint32_t i = 0u; i < wfm_fields.count; i += 1u)
    {
        const WfmRange whole = wfm_fields.ranges[i];
        if (strstr(wfm_names[whole.name], "(small fields)") == NULL)
        {
            flat[flat_count] = whole;
            flat_count += 1u;
        }
        else
        {
            uint64_t at = whole.start;
            for (uint32_t k = 0u; k <= wfm_fields.count; k += 1u)
            {
                // The last turn closes the struct's tail.
                WfmRange field = { .start = whole.end, .end = whole.end, .name = whole.name };
                bool inside = k == wfm_fields.count;
                if (!inside)
                {
                    field = wfm_fields.ranges[k];
                    inside = k != i && field.start >= whole.start && field.end <= whole.end && strstr(wfm_names[field.name], "(small fields)") == NULL;
                }
                if (inside)
                {
                    if (field.start > at)
                    {
                        if (flat_count == BUSTER_WFM_MAX_RANGES)
                        {
                            wfm_fail("more than %u ranges", BUSTER_WFM_MAX_RANGES);
                        }
                        flat[flat_count].start = at;
                        flat[flat_count].end = field.start;
                        flat[flat_count].name = whole.name;
                        flat_count += 1u;
                    }
                    if (field.end > at)
                    {
                        at = field.end;
                    }
                }
            }
        }
    }
    memcpy(wfm_fields.ranges, flat, (size_t)flat_count * sizeof(WfmRange));
    wfm_fields.count = flat_count;
    wfm_level_sort(&wfm_fields);
}

// The address of a symbol in `nm -S --defined-only` output, or 0.
static uint64_t wfm_symbol_address(const char* prefix, const char* symbol)
{
    uint64_t result = 0u;
    char line[4096];
    FILE* const file = wfm_open(prefix, ".nm", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long address = 0u;
        unsigned long long size = 0u;
        char type = 0;
        char name[1024];
        if (sscanf(line, "%llx %llx %c %1023s", &address, &size, &type, name) == 4 && strcmp(name, symbol) == 0)
        {
            result = address;
        }
    }
    fclose(file);
    return result;
}

static bool wfm_is_pin_path(const char* path)
{
    return strstr(path, "pinkit") != NULL || strstr(path, "/pin") != NULL || strstr(path, "memtrace") != NULL || strstr(path, ".so") != NULL;
}

static void wfm_load_mappings(const char* prefix)
{
    char line[4096];
    FILE* const file = wfm_open(prefix, ".maps", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long start = 0u;
        unsigned long long end = 0u;
        char permissions[8];
        char path[2048] = "";
        if (sscanf(line, "%llx-%llx %7s %*s %*s %*s %2047[^\n]", &start, &end, permissions, path) >= 3)
        {
            char name[2200];
            if (path[0] == '\0')
            {
                wfm_format(name, sizeof(name), "anon@%llx(%lluK)", start, (end - start) >> 10);
            }
            else if (path[0] == '[')
            {
                wfm_format(name, sizeof(name), "%s", path);
            }
            else
            {
                const char* const slash = strrchr(path, '/');
                wfm_format(name, sizeof(name), "file:%s%s", slash != NULL ? slash + 1 : path, wfm_is_pin_path(path) ? "(pin)" : "");
            }
            wfm_level_add(&wfm_mappings, start, end, name);
        }
    }
    fclose(file);
    wfm_level_sort(&wfm_mappings);
}

// Static data: a symbol of a page or more by its name, the rest as small data or small read-only data.
static void wfm_load_symbols(const char* prefix)
{
    char line[4096];
    FILE* const file = wfm_open(prefix, ".nm", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long address = 0u;
        unsigned long long size = 0u;
        char type = 0;
        char symbol[1024];
        if (sscanf(line, "%llx %llx %c %1023s", &address, &size, &type, symbol) == 4 && strchr("bBdDrR", type) != NULL && strcmp(symbol, "eng") != 0)
        {
            char name[1100];
            wfm_format(name, sizeof(name), "static:%s", size >= 4096u ? symbol : (strchr("rR", type) != NULL ? "(small rodata)" : "(small data/bss)"));
            wfm_level_add(&wfm_symbols, address, address + size, name);
        }
    }
    fclose(file);
    wfm_level_sort(&wfm_symbols);
}

static bool wfm_inside(uint64_t value, uint64_t base, uint64_t size)
{
    return base != 0u && value >= base && value < base + size;
}

// The engine's pointers as the Pin tool read them at exit: each distinct value outside the engine and the tiles names
// the range from it to the next pointer or to its mapping's end. Names the engine's and the tiles' fields too.
static void wfm_name_buffers(const char* prefix)
{
    static WfmPointer pointers[BUSTER_WFM_MAX_POINTERS];
    uint32_t pointer_count = 0u;
    uint64_t tile = 0u;
    uint64_t lazy_tile = 0u;
    char line[4096];
    const uint64_t engine = wfm_symbol_address(prefix, "eng");
    const uint64_t engine_size = wfm_layout_size(prefix, ".engine_layout");
    const uint64_t tile_size = wfm_layout_size(prefix, ".tile_layout");
    if (engine == 0u)
    {
        wfm_fail("%s.nm has no symbol eng", prefix);
    }
    wfm_load_mappings(prefix);
    wfm_load_symbols(prefix);
    wfm_add_layout(prefix, ".engine_layout", engine, "eng", 2048u, engine_size);
    FILE* const file = wfm_open(prefix, ".slots", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        char name[256];
        unsigned long long slot = 0u;
        unsigned long long value = 0u;
        if (sscanf(line, "%255s %llx %llx", name, &slot, &value) == 3 && value != 0u && pointer_count < BUSTER_WFM_MAX_POINTERS)
        {
            if (strcmp(name, "tile") == 0)
            {
                tile = value;
            }
            else if (strcmp(name, "lazy_tile") == 0)
            {
                lazy_tile = value;
            }
            pointers[pointer_count].value = value;
            wfm_format(pointers[pointer_count].name, sizeof(pointers[pointer_count].name), "%s", name);
            pointer_count += 1u;
        }
    }
    fclose(file);
    if (tile != 0u)
    {
        wfm_add_layout(prefix, ".tile_layout", tile, "tile", 64u, tile_size);
    }
    if (lazy_tile != 0u)
    {
        wfm_add_layout(prefix, ".tile_layout", lazy_tile, "lazy_tile", 64u, tile_size);
    }
    // By value, pointers of one value in the engine's order.
    for (uint32_t i = 1u; i < pointer_count; i += 1u)
    {
        for (uint32_t j = i; j > 0u && pointers[j].value < pointers[j - 1u].value; j -= 1u)
        {
            const WfmPointer swap = pointers[j];
            pointers[j] = pointers[j - 1u];
            pointers[j - 1u] = swap;
        }
    }
    uint32_t i = 0u;
    while (i < pointer_count)
    {
        const uint64_t value = pointers[i].value;
        const bool in_struct = wfm_inside(value, engine, engine_size) || (value != tile && wfm_inside(value, tile, tile_size)) || (value != lazy_tile && wfm_inside(value, lazy_tile, tile_size));
        char name[1024] = "->";
        uint32_t j = i;
        while (j < pointer_count && pointers[j].value == value)
        {
            if (strlen(name) + strlen(pointers[j].name) + 2u < sizeof(name))
            {
                strcat(name, name[2] != '\0' ? "=" : "");
                strcat(name, pointers[j].name);
            }
            j += 1u;
        }
        if (!in_struct && value != tile && value != lazy_tile)
        {
            const WfmRange* const mapping = wfm_level_find(&wfm_mappings, value);
            uint64_t end = mapping != NULL ? mapping->end : value + 4096u;
            bool found = false;
            for (uint32_t k = j; k < pointer_count && !found; k += 1u)
            {
                const uint64_t next = pointers[k].value;
                if (!wfm_inside(next, engine, engine_size) && next > value)
                {
                    end = next < end ? next : end;
                    found = true;
                }
            }
            wfm_level_add(&wfm_pointed, value, end, name);
        }
        i = j;
    }
    wfm_level_sort(&wfm_pointed);
    wfm_flatten_fields();
}

// --- the trace ---

static void wfm_totals_add(WfmTotals* totals, const WfMemtraceLine* line)
{
    totals->loads += line->loads;
    totals->load_bytes += line->load_bytes;
    totals->stores += line->stores;
    totals->store_bytes += line->store_bytes;
    totals->l1_fills += line->l1_fills;
    totals->l2_fills += line->l2_fills;
    totals->l3_fills += line->l3_fills;
}

static void wfm_totals_footprint(WfmTotals* totals, uint64_t read_mask, uint64_t write_mask)
{
    totals->lines_read += read_mask != 0u;
    totals->lines_written += write_mask != 0u;
    totals->lines_any += 1u;
    totals->distinct_read += (uint64_t)__builtin_popcountll(read_mask);
    totals->distinct_written += (uint64_t)__builtin_popcountll(write_mask);
}

static int wfm_line_compare(const void* a, const void* b)
{
    const WfMemtraceLine* const x = a;
    const WfMemtraceLine* const y = b;
    return x->key < y->key ? -1 : (x->key > y->key ? 1 : 0);
}

// Sums the (line, stage) records by stage, by buffer and by both. A stage's footprint counts the lines and distinct
// bytes it touched; a buffer's and the total's count each line once, whatever number of stages touched it.
static void wfm_load_lines(const char* prefix)
{
    FILE* const file = wfm_open(prefix, ".lines", "rb", true);
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    if (size < 0 || (size_t)size % sizeof(WfMemtraceLine) != 0u)
    {
        wfm_fail("%s.lines is not a whole number of %zu-byte records", prefix, sizeof(WfMemtraceLine));
    }
    const size_t count = (size_t)size / sizeof(WfMemtraceLine);
    fseek(file, 0, SEEK_SET);
    WfMemtraceLine* const lines = malloc((count + 1u) * sizeof(WfMemtraceLine));
    if (lines == NULL || fread(lines, sizeof(WfMemtraceLine), count, file) != count)
    {
        wfm_fail("cannot read %s.lines", prefix);
    }
    fclose(file);
    qsort(lines, count, sizeof(WfMemtraceLine), wfm_line_compare);
    size_t i = 0u;
    while (i < count)
    {
        const uint64_t address_line = lines[i].key >> 4;
        const uint32_t buffer = wfm_buffer_of(address_line << 6);
        uint64_t read_mask = 0u;
        uint64_t write_mask = 0u;
        size_t j = i;
        while (j < count && (lines[j].key >> 4) == address_line)
        {
            const WfMemtraceLine* const line = &lines[j];
            const uint32_t stage = (uint32_t)(line->key & 15u);
            if (stage >= BUSTER_WF_MEMTRACE_STAGES)
            {
                wfm_fail("%s.lines names stage %u", prefix, stage);
            }
            wfm_totals_add(&wfm_by_stage[stage], line);
            wfm_totals_add(&wfm_by_buffer[buffer], line);
            wfm_totals_add(&wfm_by_both[stage][buffer], line);
            wfm_totals_add(&wfm_total, line);
            wfm_totals_footprint(&wfm_by_stage[stage], line->read_mask, line->write_mask);
            wfm_totals_footprint(&wfm_by_both[stage][buffer], line->read_mask, line->write_mask);
            read_mask |= line->read_mask;
            write_mask |= line->write_mask;
            j += 1u;
        }
        wfm_totals_footprint(&wfm_by_buffer[buffer], read_mask, write_mask);
        wfm_totals_footprint(&wfm_total, read_mask, write_mask);
        i = j;
    }
    free(lines);
}

static void wfm_load_pages(const char* prefix)
{
    char line[256];
    FILE* const file = wfm_open(prefix, ".pages", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long page = 0u;
        unsigned stage = 0u;
        unsigned is_write = 0u;
        if (sscanf(line, "%llx %u %u", &page, &stage, &is_write) == 3 && stage < BUSTER_WF_MEMTRACE_STAGES)
        {
            const uint32_t buffer = wfm_buffer_of(page);
            wfm_by_stage[stage].pages_first += 1u;
            wfm_by_buffer[buffer].pages_first += 1u;
            wfm_by_both[stage][buffer].pages_first += 1u;
            wfm_total.pages_first += 1u;
        }
    }
    fclose(file);
}

// One system call of PREFIX.sys: "stage nr a0..a5 ret" in hex but for stage and nr.
static bool wfm_parse_syscall(const char* line, uint64_t* nr, uint64_t arguments[6], uint64_t* result)
{
    unsigned stage = 0u;
    unsigned long long number = 0u;
    unsigned long long a[6];
    unsigned long long ret = 0u;
    const bool ok = sscanf(line, "%u %llu %llx %llx %llx %llx %llx %llx %llx", &stage, &number, &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &ret) == 9;
    if (ok)
    {
        *nr = number;
        *result = ret;
        for (uint32_t i = 0u; i < 6u; i += 1u)
        {
            arguments[i] = a[i];
        }
    }
    return ok;
}

static bool wfm_syscall_failed(uint64_t result)
{
    return result > UINT64_C(0xfffffffffffff000);
}

// The text that entered the compiler: what read() returned (the stage marks aside) and the files it mapped privately
// at a fixed address (a source file mapped over the source arena).
static double wfm_source_bytes(const char* prefix)
{
    uint64_t result = 0u;
    char line[1024];
    FILE* const file = wfm_open(prefix, ".sys", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        uint64_t nr = 0u;
        uint64_t a[6];
        uint64_t ret = 0u;
        if (wfm_parse_syscall(line, &nr, a, &ret) && !wfm_syscall_failed(ret))
        {
            if (nr == 0u && a[2] != BUSTER_WF_MEMTRACE_MARK_BYTES)
            {
                result += ret;
            }
            else if (nr == 9u && a[3] == 0x12u && a[4] < (UINT64_C(1) << 31))
            {
                result += a[1];
            }
        }
    }
    fclose(file);
    if (result == 0u)
    {
        wfm_fail("%s.sys shows no source read; pass --src-bytes", prefix);
    }
    return (double)result;
}

// --- the report ---

static double wfm_ratio(uint64_t numerator, uint64_t denominator)
{
    return denominator != 0u ? (double)numerator / (double)denominator : 0.0;
}

static int wfm_order_compare(const void* a, const void* b)
{
    const uint32_t x = *(const uint32_t*)a;
    const uint32_t y = *(const uint32_t*)b;
    const uint64_t moved_x = wfm_by_buffer[x].load_bytes + wfm_by_buffer[x].store_bytes;
    const uint64_t moved_y = wfm_by_buffer[y].load_bytes + wfm_by_buffer[y].store_bytes;
    return moved_x > moved_y ? -1 : (moved_x < moved_y ? 1 : 0);
}

static void wfm_print_stages(double src_bytes)
{
    printf("## by stage (per source byte = / %.0f)\n", src_bytes);
    printf("stage\tloads\tload_B\tstores\tstore_B\tload_B/src\tstore_B/src\tuniq_rd_B\tuniq_wr_B\tlines_rd\tlines_wr\tlines_any\tpages_first\trd_reuse\twr_reuse\twr_line_amp\tl1_fills\tl2_fills\tl3_fills\tl1_fill_B/src\tl2_fill_B/src\n");
    for (uint32_t stage = 0u; stage <= BUSTER_WF_MEMTRACE_STAGES; stage += 1u)
    {
        const WfmTotals* const t = stage < BUSTER_WF_MEMTRACE_STAGES ? &wfm_by_stage[stage] : &wfm_total;
        printf("%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%.3f\t", stage < BUSTER_WF_MEMTRACE_STAGES ? wfm_stage_names[stage] : "TOTAL", t->loads, t->load_bytes, t->stores, t->store_bytes, (double)t->load_bytes / src_bytes, (double)t->store_bytes / src_bytes);
        printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t", t->distinct_read, t->distinct_written, t->lines_read, t->lines_written, t->lines_any, t->pages_first);
        printf("%.2f\t%.2f\t%.2f\t", wfm_ratio(t->load_bytes, t->distinct_read), wfm_ratio(t->store_bytes, t->distinct_written), 64.0 * wfm_ratio(t->lines_written, t->distinct_written));
        printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%.3f\n", t->l1_fills, t->l2_fills, t->l3_fills, 64.0 * (double)t->l1_fills / src_bytes, 64.0 * (double)t->l2_fills / src_bytes);
    }
}

static void wfm_print_buffers(double src_bytes, uint32_t top)
{
    printf("\n## by buffer, all stages (top %u by bytes moved)\n", top);
    printf("buffer\tload_B\tstore_B\tload_B/src\tstore_B/src\tuniq_rd_B\tuniq_wr_B\tlines_rd\tlines_wr\tpages_first\trd_reuse\twr_reuse\twr_line_amp\tl1_fills\tl2_fills\tl3_fills\tloads\tstores\n");
    for (uint32_t k = 0u; k < wfm_name_count && k < top; k += 1u)
    {
        const WfmTotals* const t = &wfm_by_buffer[wfm_order[k]];
        if (t->load_bytes + t->store_bytes != 0u)
        {
            printf("%s\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%.3f\t", wfm_names[wfm_order[k]], t->load_bytes, t->store_bytes, (double)t->load_bytes / src_bytes, (double)t->store_bytes / src_bytes);
            printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t", t->distinct_read, t->distinct_written, t->lines_read, t->lines_written, t->pages_first);
            printf("%.2f\t%.2f\t%.2f\t", wfm_ratio(t->load_bytes, t->distinct_read), wfm_ratio(t->store_bytes, t->distinct_written), 64.0 * wfm_ratio(t->lines_written, t->distinct_written));
            printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n", t->l1_fills, t->l2_fills, t->l3_fills, t->loads, t->stores);
        }
    }
}

// Without all_rows: the entries of at least 0.5% of all bytes moved or 1% of all L1 fills.
static void wfm_print_stage_buffers(double src_bytes, bool all_rows)
{
    const uint64_t least_bytes = all_rows ? 1u : (wfm_total.load_bytes + wfm_total.store_bytes) / 200u;
    printf("\n## stage x buffer (%s)\n", all_rows ? "every entry" : "entries of at least 0.5% of all bytes moved");
    printf("stage\tbuffer\tload_B\tstore_B\tload_B/src\tstore_B/src\tuniq_rd_B\tuniq_wr_B\tlines_rd\tlines_wr\tpages_first\tl1_fills\tl2_fills\tl3_fills\tloads\tstores\n");
    for (uint32_t stage = 0u; stage < BUSTER_WF_MEMTRACE_STAGES; stage += 1u)
    {
        for (uint32_t k = 0u; k < wfm_name_count; k += 1u)
        {
            const WfmTotals* const t = &wfm_by_both[stage][wfm_order[k]];
            if (t->load_bytes + t->store_bytes >= least_bytes || (!all_rows && t->l1_fills * 100u >= wfm_total.l1_fills))
            {
                printf("%s\t%s\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%.3f\t", wfm_stage_names[stage], wfm_names[wfm_order[k]], t->load_bytes, t->store_bytes, (double)t->load_bytes / src_bytes, (double)t->store_bytes / src_bytes);
                printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t", t->distinct_read, t->distinct_written, t->lines_read, t->lines_written, t->pages_first);
                printf("%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n", t->l1_fills, t->l2_fills, t->l3_fills, t->loads, t->stores);
            }
        }
    }
}

static void wfm_print_kernel_row(const char* item, uint64_t bytes, double src_bytes)
{
    printf("%s\t%" PRIu64 "\t%.3f\n", item, bytes, (double)bytes / src_bytes);
}

// What the kernel moved for the compile: read() and write() copies from the system-call log, and the pages it gave
// zeroed from the mappings at exit.
static void wfm_print_kernel(const char* prefix, double src_bytes)
{
    static WfmMapping mappings[BUSTER_WFM_MAX_MAPPINGS];
    uint32_t mapping_count = 0u;
    uint64_t read_bytes = 0u;
    uint64_t read_calls = 0u;
    uint64_t write_bytes = 0u;
    uint64_t mark_reads = 0u;
    char line[4096];
    FILE* file = wfm_open(prefix, ".sys", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        uint64_t nr = 0u;
        uint64_t a[6];
        uint64_t ret = 0u;
        if (wfm_parse_syscall(line, &nr, a, &ret) && !wfm_syscall_failed(ret))
        {
            if (nr == 0u && a[2] == BUSTER_WF_MEMTRACE_MARK_BYTES)
            {
                mark_reads += 1u;
            }
            else if (nr == 0u || nr == 17u)
            {
                read_bytes += ret;
                read_calls += 1u;
            }
            else if (nr == 1u || nr == 18u || nr == 20u)
            {
                write_bytes += ret;
            }
            else if (nr == 9u && mapping_count < BUSTER_WFM_MAX_MAPPINGS)
            {
                mappings[mapping_count].start = ret;
                mappings[mapping_count].end = ret + a[1];
                mappings[mapping_count].kind = (a[3] & 0x20u) != 0u ? 0u : ((a[3] & 1u) != 0u ? 2u : 1u);
                mapping_count += 1u;
            }
        }
    }
    fclose(file);
    uint64_t huge_kb = 0u;
    uint64_t small_kb = 0u;
    uint64_t image_dirty_kb = 0u;
    uint64_t file_private_kb = 0u;
    uint64_t file_shared_kb = 0u;
    uint64_t start = 0u;
    uint64_t rss = 0u;
    uint64_t huge = 0u;
    uint64_t dirty = 0u;
    char path[2048] = "";
    file = wfm_open(prefix, ".smaps", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned long long x = 0u;
        unsigned long long y = 0u;
        unsigned long long kb = 0u;
        char name[2048] = "";
        if (sscanf(line, "%llx-%llx %*s %*s %*s %*s %2047[^\n]", &x, &y, name) >= 2 && strchr(line, '-') != NULL && line[0] != 'V' && strstr(line, " kB") == NULL)
        {
            start = x;
            wfm_format(path, sizeof(path), "%s", name);
            rss = 0u;
            huge = 0u;
            dirty = 0u;
        }
        else if (sscanf(line, "Rss: %llu kB", &kb) == 1)
        {
            rss = kb;
        }
        else if (sscanf(line, "AnonHugePages: %llu kB", &kb) == 1)
        {
            huge = kb;
        }
        else if (sscanf(line, "Private_Dirty: %llu kB", &kb) == 1)
        {
            dirty = kb;
        }
        else if (strncmp(line, "VmFlags:", 8) == 0)
        {
            // The latest mmap of the compile that covers the mapping decides its kind (a file mapped over an arena).
            int kind = -1;
            for (uint32_t i = 0u; i < mapping_count; i += 1u)
            {
                if (start >= mappings[i].start && start < mappings[i].end)
                {
                    kind = (int)mappings[i].kind;
                }
            }
            const bool image = start < UINT64_C(0x10000000) || strcmp(path, "[stack]") == 0;
            if (kind == 0 || (kind < 0 && image && path[0] != '/'))
            {
                huge_kb += huge;
                small_kb += dirty - (huge < dirty ? huge : dirty);
            }
            else if (kind < 0 && image)
            {
                image_dirty_kb += dirty;
            }
            else if (kind == 1)
            {
                file_private_kb += rss;
            }
            else if (kind == 2)
            {
                file_shared_kb += rss;
            }
        }
    }
    fclose(file);
    printf("\n## kernel (this process's mappings at exit; copies from the system-call log)\n");
    printf("item\tbytes\tper_src_byte\n");
    wfm_print_kernel_row("huge pages given zeroed", huge_kb << 10, src_bytes);
    wfm_print_kernel_row("4 KiB anonymous pages given zeroed", small_kb << 10, src_bytes);
    wfm_print_kernel_row("zeroed in all", (huge_kb + small_kb) << 10, src_bytes);
    wfm_print_kernel_row("image pages copied on write", image_dirty_kb << 10, src_bytes);
    wfm_print_kernel_row("file pages mapped, not copied (source)", file_private_kb << 10, src_bytes);
    wfm_print_kernel_row("shared file pages mapped (object)", file_shared_kb << 10, src_bytes);
    printf("read() copies (%" PRIu64 " calls)\t%" PRIu64 "\t%.3f\n", read_calls, read_bytes, (double)read_bytes / src_bytes);
    wfm_print_kernel_row("write() copies", write_bytes, src_bytes);
    printf("stage-marker reads excluded\t%" PRIu64 "\t0\n", mark_reads * BUSTER_WF_MEMTRACE_MARK_BYTES);
    wfm_print_kernel_row("user lines dirtied x 64", wfm_total.lines_written * 64u, src_bytes);
}

static void wfm_print_pages(void)
{
    printf("\n## first-touch pages by buffer (at least 16 pages)\n");
    printf("buffer\tpages_first\tKiB\tlines_any\ttouched_fraction_of_pages\n");
    for (uint32_t k = 0u; k < wfm_name_count; k += 1u)
    {
        const WfmTotals* const t = &wfm_by_buffer[wfm_order[k]];
        if (t->pages_first >= 16u)
        {
            printf("%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.3f\n", wfm_names[wfm_order[k]], t->pages_first, t->pages_first * 4u, t->lines_any, (double)t->lines_any / (64.0 * (double)t->pages_first));
        }
    }
}

// Instructions by stage (PREFIX.stages) beside the instructions whose memory operand is the stack by definition
// (PREFIX.kinds): the control traffic a stage's loads and stores hold.
static void wfm_print_control(const char* prefix)
{
    uint64_t instructions[BUSTER_WF_MEMTRACE_STAGES] = { 0u };
    uint64_t kinds[BUSTER_WF_MEMTRACE_STAGES][BUSTER_WF_MEMTRACE_KINDS] = { { 0u } };
    uint64_t total[1u + BUSTER_WF_MEMTRACE_KINDS] = { 0u };
    char line[4096];
    FILE* file = wfm_open(prefix, ".stages", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned stage = 0u;
        unsigned long long count = 0u;
        if (sscanf(line, "%u %llu", &stage, &count) == 2 && stage < BUSTER_WF_MEMTRACE_STAGES)
        {
            instructions[stage] = count;
        }
    }
    fclose(file);
    file = wfm_open(prefix, ".kinds", "r", true);
    while (fgets(line, sizeof(line), file) != NULL)
    {
        unsigned stage = 0u;
        unsigned long long k[BUSTER_WF_MEMTRACE_KINDS];
        if (sscanf(line, "%u %llu %llu %llu %llu %llu", &stage, &k[0], &k[1], &k[2], &k[3], &k[4]) == 6 && stage < BUSTER_WF_MEMTRACE_STAGES)
        {
            for (uint32_t i = 0u; i < BUSTER_WF_MEMTRACE_KINDS; i += 1u)
            {
                kinds[stage][i] = k[i];
            }
        }
    }
    fclose(file);
    printf("\n## instructions and stack instructions by stage\n");
    printf("stage\tinstructions\tdirect_calls\tindirect_calls\trets\tpushes\tpops\n");
    for (uint32_t stage = 0u; stage <= BUSTER_WF_MEMTRACE_STAGES; stage += 1u)
    {
        const bool is_total = stage == BUSTER_WF_MEMTRACE_STAGES;
        printf("%s\t%" PRIu64, is_total ? "TOTAL" : wfm_stage_names[stage], is_total ? total[0] : instructions[stage]);
        total[0] += is_total ? 0u : instructions[stage];
        for (uint32_t i = 0u; i < BUSTER_WF_MEMTRACE_KINDS; i += 1u)
        {
            printf("\t%" PRIu64, is_total ? total[1u + i] : kinds[stage][i]);
            total[1u + i] += is_total ? 0u : kinds[stage][i];
        }
        printf("\n");
    }
}

// The trace must hold stage marks, each read as the stage the engine then stored (tools/dev/memtrace_pin.cpp's
// on_stage_done).
static void wfm_check_marks(const char* prefix)
{
    unsigned long long transitions = 0u;
    unsigned long long mismatches = 0u;
    char line[256] = "";
    FILE* const file = wfm_open(prefix, ".stages", "r", true);
    const bool read = fgets(line, sizeof(line), file) != NULL && sscanf(line, "# transitions %llu mismatches %llu", &transitions, &mismatches) == 2;
    fclose(file);
    if (!read || transitions == 0u)
    {
        wfm_fail("%s.stages has no stage marks: the driver ran without its trace hooks", prefix);
    }
    if (mismatches != 0u)
    {
        wfm_fail("%llu of %llu stage marks were misread: wf_perf_switch_cold no longer takes the stage in its first argument register (update tools/dev/memtrace_pin.cpp's on_stage)", mismatches, transitions);
    }
    fprintf(stderr, "wf_memtrace: %s: %llu stage marks, each read as the engine stored it\n", prefix, transitions);
}

// The files a report reads: each must be in the trace's manifest, at its recorded size.
static const char* const wfm_report_files[] = {
    ".lines",
    ".pages",
    ".stages",
    ".kinds",
    ".sys",
    ".maps",
    ".smaps",
    ".slots",
    ".engine_layout",
    ".tile_layout",
    ".nm",
};

static void wfm_report(const char* prefix, const WfmOptions* options)
{
    static WfmManifest manifest;
    wfm_read_manifest(prefix, &manifest);
    for (size_t i = 0u; i < sizeof(wfm_report_files) / sizeof(wfm_report_files[0]); i += 1u)
    {
        if (!wfm_manifest_has(&manifest, wfm_report_files[i]))
        {
            wfm_fail("%s.manifest does not list %s", prefix, wfm_report_files[i]);
        }
    }
    wfm_check_marks(prefix);
    const double src_bytes = options->src_bytes > 0.0 ? options->src_bytes : wfm_source_bytes(prefix);
    wfm_name_buffers(prefix);
    wfm_load_lines(prefix);
    wfm_load_pages(prefix);
    for (uint32_t i = 0u; i < wfm_name_count; i += 1u)
    {
        wfm_order[i] = i;
    }
    qsort(wfm_order, wfm_name_count, sizeof(uint32_t), wfm_order_compare);
    wfm_print_stages(src_bytes);
    wfm_print_buffers(src_bytes, options->top);
    wfm_print_stage_buffers(src_bytes, options->all_rows);
    wfm_print_kernel(prefix, src_bytes);
    wfm_print_pages();
    wfm_print_control(prefix);
}

// --- building and running ---

static int wfm_push(char** argv, int count, const char* argument)
{
    if ((uint32_t)count + 1u >= BUSTER_WFM_MAX_ARGUMENTS)
    {
        wfm_fail("more than %u arguments", BUSTER_WFM_MAX_ARGUMENTS);
    }
    argv[count] = (char*)argument;
    argv[count + 1] = NULL;
    return count + 1;
}

// The stage-marked driver, with wf_gates' flags for buster-cc plus -g (gdb reads the engine's layout from it) and
// -Wno-unused-function (the trace build keeps helpers the lean driver's paths never call).
static void wfm_build_driver(const WfmOptions* options, const char* driver)
{
    static char* argv[BUSTER_WFM_MAX_ARGUMENTS];
    static char flags[BUSTER_WFM_PATH];
    const char* const fixed[] = {
        "-O3",
        "-g",
        "-fno-strict-aliasing",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-function",
        "-static",
        "-Wl,--wrap=__register_frame_info",
        "-Wl,--wrap=__deregister_frame_info",
        "-Wl,-e,wf_cc_start",
        "-Isrc",
        "src/buster/tools/dev/memtrace_cc.c",
        "-o",
    };
    int count = wfm_push(argv, 0, options->clang);
    wfm_format(flags, sizeof(flags), "%s", options->host_flags);
    for (char* flag = strtok(flags, " "); flag != NULL; flag = strtok(NULL, " "))
    {
        count = wfm_push(argv, count, flag);
    }
    for (size_t i = 0u; i < sizeof(fixed) / sizeof(fixed[0]); i += 1u)
    {
        count = wfm_push(argv, count, fixed[i]);
    }
    count = wfm_push(argv, count, driver);
    wfm_run_or_fail(argv, NULL, "building the stage-marked driver");
}

// The Pin tool, by the kit's own makefiles: a generated makefile in the work directory names the source here.
static void wfm_build_pin_tool(const WfmOptions* options)
{
    char path[BUSTER_WFM_PATH];
    char pin_root[BUSTER_WFM_PATH];
    char source[BUSTER_WFM_PATH];
    char pin_real[BUSTER_WFM_PATH];
    if (realpath("src/buster/tools/dev", source) == NULL || realpath(options->pin, pin_real) == NULL)
    {
        wfm_fail("cannot resolve src/buster/tools/dev (run from the repository root) or the Pin kit %s", options->pin);
    }
    wfm_format(path, sizeof(path), "%s/makefile", options->work);
    FILE* const file = fopen(path, "w");
    if (file == NULL)
    {
        wfm_fail("cannot write %s", path);
    }
    fprintf(file, "CONFIG_ROOT := $(PIN_ROOT)/source/tools/Config\n");
    fprintf(file, "include $(CONFIG_ROOT)/makefile.config\n");
    fprintf(file, "vpath %%.cpp %s\n", source);
    fprintf(file, "TOOL_CXXFLAGS += -I%s\n", source);
    fprintf(file, "TOOL_ROOTS := memtrace_pin\n");
    fprintf(file, "$(OBJDIR)memtrace_pin$(OBJ_SUFFIX): %s/memtrace.h\n", source);
    fprintf(file, "include $(TOOLS_ROOT)/Config/makefile.default.rules\n");
    fclose(file);
    wfm_format(pin_root, sizeof(pin_root), "PIN_ROOT=%s", pin_real);
    char* const argv[] = {
        "make",
        "-s",
        "-C",
        (char*)options->work,
        pin_root,
        "obj-intel64/memtrace_pin.so",
        NULL,
    };
    wfm_run_or_fail(argv, NULL, "building the Pin tool");
}

// The engine's layout and symbols beside the trace, where --report finds them again.
static void wfm_write_layouts(const WfmOptions* options, const char* driver)
{
    char path[BUSTER_WFM_PATH];
    char* const engine[] = {
        (char*)options->gdb,
        "-batch",
        "-ex",
        "set max-value-size unlimited",
        "-ex",
        "ptype /o struct WfEngine",
        (char*)driver,
        NULL,
    };
    char* const tile[] = {
        (char*)options->gdb,
        "-batch",
        "-ex",
        "set max-value-size unlimited",
        "-ex",
        "ptype /o struct WfTile",
        (char*)driver,
        NULL,
    };
    char* const symbols[] = {
        "nm",
        "-S",
        "--defined-only",
        (char*)driver,
        NULL,
    };
    wfm_format(path, sizeof(path), "%s.engine_layout", options->prefix);
    wfm_run_or_fail(engine, path, "gdb's ptype of WfEngine");
    wfm_format(path, sizeof(path), "%s.tile_layout", options->prefix);
    wfm_run_or_fail(tile, path, "gdb's ptype of WfTile");
    wfm_format(path, sizeof(path), "%s.nm", options->prefix);
    wfm_run_or_fail(symbols, path, "nm");
}

// The slots the Pin tool reads at exit: "S name address" for every data pointer of the static engine, and
// "D owner.name slot offset" for every data pointer of the tile behind the engine's tile and lazy_tile.
// Gives the addresses of the engine's source arena pointer and capacity.
static void wfm_write_slots(const WfmOptions* options, uint64_t* src_slot, uint64_t* src_cap)
{
    static const char* const owners[2] = {
        "tile",
        "lazy_tile",
    };
    uint64_t owner_slots[2] = { 0u, 0u };
    char line[1024];
    char name[256];
    const uint64_t engine = wfm_symbol_address(options->prefix, "eng");
    if (engine == 0u)
    {
        wfm_fail("the stage-marked driver has no symbol eng");
    }
    FILE* const out = wfm_open(options->prefix, ".slotspec", "w", true);
    FILE* file = wfm_open(options->prefix, ".engine_layout", "r", true);
    *src_slot = 0u;
    *src_cap = 0u;
    while (fgets(line, sizeof(line), file) != NULL)
    {
        uint64_t offset = 0u;
        unsigned long long cap_offset = 0u;
        if (wfm_layout_pointer(line, &offset, name, sizeof(name)))
        {
            fprintf(out, "S %s %" PRIx64 "\n", name, engine + offset);
            for (uint32_t i = 0u; i < 2u; i += 1u)
            {
                if (strcmp(name, owners[i]) == 0)
                {
                    owner_slots[i] = engine + offset;
                }
            }
            if (strcmp(name, "src_arena") == 0)
            {
                *src_slot = engine + offset;
            }
        }
        else if (sscanf(line, "/* %llu | 8 */ uint64_t src_arena_cap;", &cap_offset) == 1 && strstr(line, " src_arena_cap;") != NULL)
        {
            *src_cap = engine + cap_offset;
        }
    }
    fclose(file);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        file = wfm_open(options->prefix, ".tile_layout", "r", true);
        while (owner_slots[i] != 0u && fgets(line, sizeof(line), file) != NULL)
        {
            uint64_t offset = 0u;
            if (wfm_layout_pointer(line, &offset, name, sizeof(name)))
            {
                fprintf(out, "D %s.%s %" PRIx64 " %" PRIx64 "\n", owners[i], name, owner_slots[i], offset);
            }
        }
        fclose(file);
    }
    fclose(out);
    if (*src_slot == 0u || *src_cap == 0u)
    {
        wfm_fail("WfEngine has no src_arena or src_arena_cap: update wfm_write_slots");
    }
}

// The compile's -o operand, or NULL.
static const char* wfm_output_path(const WfmOptions* options)
{
    const char* result = NULL;
    for (int i = 0; i < options->compile_count; i += 1)
    {
        const char* const argument = options->compile[i];
        if (strcmp(argument, "-o") == 0 && i + 1 < options->compile_count)
        {
            result = options->compile[i + 1];
        }
        else if (strncmp(argument, "-o", 2) == 0 && argument[2] != '\0')
        {
            result = argument + 2;
        }
    }
    return result;
}

static bool wfm_same_file(const char* a, const char* b)
{
    bool result = false;
    FILE* const x = fopen(a, "rb");
    FILE* const y = fopen(b, "rb");
    if (x != NULL && y != NULL)
    {
        static char left[65536];
        static char right[65536];
        size_t n = sizeof(left);
        result = true;
        while (result && n == sizeof(left))
        {
            n = fread(left, 1, sizeof(left), x);
            result = fread(right, 1, sizeof(right), y) == n && memcmp(left, right, n) == 0;
        }
    }
    wfm_close(x);
    wfm_close(y);
    return result;
}

// --lean: the lean driver's object for the same command line must be the traced one, byte for byte, so the trace
// describes the product's compile.
static void wfm_check_lean(const WfmOptions* options)
{
    static char* argv[BUSTER_WFM_MAX_ARGUMENTS];
    char kept[BUSTER_WFM_PATH];
    const char* const output = wfm_output_path(options);
    if (output == NULL)
    {
        wfm_fail("--lean compares the object: give the compile -o FILE");
    }
    wfm_format(kept, sizeof(kept), "%s.marked.o", options->prefix);
    char* const copy[] = {
        "cp",
        (char*)output,
        kept,
        NULL,
    };
    wfm_run_or_fail(copy, NULL, "keeping the traced object");
    int count = wfm_push(argv, 0, options->lean);
    for (int i = 0; i < options->compile_count; i += 1)
    {
        count = wfm_push(argv, count, options->compile[i]);
    }
    wfm_run_or_fail(argv, NULL, "the lean driver's compile");
    if (!wfm_same_file(output, kept))
    {
        wfm_fail("the lean driver's %s differs from the stage-marked driver's %s", output, kept);
    }
    fprintf(stderr, "wf_memtrace: %s is byte-identical from the lean and the stage-marked driver\n", output);
}

static void wfm_trace(const WfmOptions* options)
{
    static char* argv[BUSTER_WFM_MAX_ARGUMENTS];
    static WfmManifest manifest;
    char manifest_path[BUSTER_WFM_PATH];
    char driver[BUSTER_WFM_PATH];
    char pin[BUSTER_WFM_PATH];
    char tool[BUSTER_WFM_PATH];
    char slots[BUSTER_WFM_PATH];
    char src_slot_text[32];
    char src_cap_text[32];
    char stage_text[32];
    uint64_t src_slot = 0u;
    uint64_t src_cap = 0u;
    (void)mkdir("build", 0755);
    (void)mkdir(options->work, 0755);
    if (!wfm_is_directory(options->work))
    {
        wfm_fail("cannot create the directory %s (run from the repository root)", options->work);
    }
    wfm_format(driver, sizeof(driver), "%s/buster-cc-marks", options->work);
    wfm_format(pin, sizeof(pin), "%s/pin", options->pin);
    wfm_format(tool, sizeof(tool), "%s/obj-intel64/memtrace_pin.so", options->work);
    wfm_format(slots, sizeof(slots), "%s.slotspec", options->prefix);
    wfm_build_driver(options, driver);
    wfm_build_pin_tool(options);
    wfm_write_layouts(options, driver);
    wfm_write_slots(options, &src_slot, &src_cap);
    wfm_format(src_slot_text, sizeof(src_slot_text), "0x%" PRIx64, src_slot);
    wfm_format(src_cap_text, sizeof(src_cap_text), "0x%" PRIx64, src_cap);
    const uint64_t stage_pointer = wfm_symbol_address(options->prefix, "wf_memtrace_cur_stage");
    if (stage_pointer == 0u)
    {
        wfm_fail("the stage-marked driver has no symbol wf_memtrace_cur_stage");
    }
    wfm_format(stage_text, sizeof(stage_text), "0x%" PRIx64, stage_pointer);
    const char* const fixed[] = {
        pin,
        "-t",
        tool,
        "-o",
        options->prefix,
        "-slots",
        slots,
        "-srcslot",
        src_slot_text,
        "-srccap",
        src_cap_text,
        "-stagevar",
        stage_text,
        "--",
        driver,
    };
    int count = 0;
    for (size_t i = 0u; i < sizeof(fixed) / sizeof(fixed[0]); i += 1u)
    {
        count = wfm_push(argv, count, fixed[i]);
    }
    for (int i = 0; i < options->compile_count; i += 1)
    {
        count = wfm_push(argv, count, options->compile[i]);
    }
    // A manifest left by an earlier trace of this prefix must not vouch for this one's files.
    wfm_format(manifest_path, sizeof(manifest_path), "%s.manifest", options->prefix);
    (void)unlink(manifest_path);
    wfm_run_or_fail(argv, NULL, "the traced compile");
    // The Pin tool's manifest covers its own files; the layout the harness wrote beside them joins it.
    wfm_read_manifest(options->prefix, &manifest);
    wfm_manifest_add(&manifest, ".engine_layout");
    wfm_manifest_add(&manifest, ".tile_layout");
    wfm_manifest_add(&manifest, ".nm");
    wfm_manifest_add(&manifest, ".slotspec");
    wfm_write_manifest(options->prefix, &manifest);
    if (options->lean != NULL)
    {
        wfm_check_lean(options);
    }
}

// --- the self-test: the reader on a made-up trace, without Pin ---

static void wfm_write_text(const char* prefix, const char* suffix, const char* text)
{
    FILE* const file = wfm_open(prefix, suffix, "w", true);
    fputs(text, file);
    if (fclose(file) != 0)
    {
        wfm_fail("cannot write %s%s", prefix, suffix);
    }
}

// The fixture's files, .lines last.
static const char* const wfm_self_test_files[] = {
    ".nm",
    ".engine_layout",
    ".tile_layout",
    ".slots",
    ".maps",
    ".smaps",
    ".sys",
    ".pages",
    ".stages",
    ".kinds",
    ".lines",
};
#define BUSTER_WFM_SELF_TEST_FILES (sizeof(wfm_self_test_files) / sizeof(wfm_self_test_files[0]))

// The manifest of the fixture's first count files as they now are.
static void wfm_self_test_manifest(const char* prefix, size_t count)
{
    static WfmManifest manifest;
    manifest.count = 0u;
    for (size_t i = 0u; i < count; i += 1u)
    {
        wfm_manifest_add(&manifest, wfm_self_test_files[i]);
    }
    wfm_write_manifest(prefix, &manifest);
}

// A made-up trace of five records: an engine at 0x600000 whose tile is at 0x10000000 and whose source arena is at
// 0x20000000, a stack, 1,000 bytes of source read, one stage mark and a 512-byte write.
static void wfm_self_test_fixture(const char* prefix)
{
    const WfMemtraceLine lines[] = {
        { .key = (UINT64_C(0x20000000) >> 6) << 4 | 1u, .load_bytes = 128u, .read_mask = ~UINT64_C(0), .loads = 2u, .l1_fills = 1u },
        { .key = (UINT64_C(0x20000000) >> 6) << 4 | 3u, .load_bytes = 64u, .read_mask = ~UINT64_C(0), .loads = 1u },
        { .key = (UINT64_C(0x600040) >> 6) << 4 | 7u, .store_bytes = 64u, .write_mask = ~UINT64_C(0), .stores = 1u },
        { .key = (UINT64_C(0x10000040) >> 6) << 4 | 3u, .store_bytes = 32u, .write_mask = UINT64_C(0xffffffff), .stores = 4u },
        { .key = (UINT64_C(0x7ffd1000) >> 6) << 4 | 6u, .load_bytes = 8u, .store_bytes = 8u, .read_mask = 0xffu, .write_mask = 0xffu, .loads = 1u, .stores = 1u },
    };
    wfm_write_text(prefix, ".nm", "0000000000600000 0000000000002000 b eng\n0000000000500000 0000000000001000 r wf_table\n");
    wfm_write_text(prefix, ".engine_layout", "/* offset      |    size */  type = struct WfEngine {\n"
                                             "/*      0      |       8 */    WfTile *tile;\n"
                                             "/*      8      |       8 */    uint8_t *src_arena;\n"
                                             "/*     16      |       8 */    uint64_t src_arena_cap;\n"
                                             "/*     64      |    4096 */    uint64_t mops[512];\n"
                                             "\n"
                                             "                               /* total size (bytes): 8192 */\n"
                                             "                             }\n");
    wfm_write_text(prefix, ".tile_layout", "/* offset      |    size */  type = struct WfTile {\n"
                                           "/*      0      |       4 */    uint32_t count;\n"
                                           "/*     64      |     128 */    uint32_t data_buf0[32];\n"
                                           "\n"
                                           "                               /* total size (bytes): 4096 */\n"
                                           "                             }\n");
    wfm_write_text(prefix, ".slots", "tile 600000 10000000\nsrc_arena 600008 20000000\n");
    wfm_write_text(prefix, ".maps", "00400000-00700000 r-xp 00000000 08:01 1 /x/buster-cc-marks\n"
                                    "10000000-10100000 rw-p 00000000 00:00 0 \n"
                                    "20000000-20100000 rw-p 00000000 00:00 0 \n"
                                    "7ffd0000-7ffe0000 rw-p 00000000 00:00 0 [stack]\n");
    wfm_write_text(prefix, ".smaps", "10000000-10100000 rw-p 00000000 00:00 0 \n"
                                     "Rss:                  64 kB\n"
                                     "AnonHugePages:         0 kB\n"
                                     "Private_Dirty:        64 kB\n"
                                     "VmFlags: rd wr\n");
    wfm_write_text(prefix, ".sys", "9 9 0 100000 3 22 ffffffffffffffff 0 10000000\n"
                                   "0 0 3 20000000 1000 0 0 0 3e8\n"
                                   "1 0 4 7ffd0000 18 0 0 0 18\n"
                                   "8 1 5 0 200 0 0 0 200\n");
    wfm_write_text(prefix, ".pages", "20000000 1 0\n10000000 3 1\n");
    wfm_write_text(prefix, ".stages", "# transitions 2 mismatches 0\n# stage ins\n1 5000 2 128 0 0\n3 300 1 64 4 32\n6 700 1 8 1 8\n7 100 0 0 1 64\n");
    wfm_write_text(prefix, ".kinds", "# stage direct_calls indirect_calls rets pushes pops\n6 10 0 10 30 28\n");
    FILE* const file = wfm_open(prefix, ".lines", "wb", true);
    fwrite(lines, sizeof(lines[0]), sizeof(lines) / sizeof(lines[0]), file);
    if (fclose(file) != 0)
    {
        wfm_fail("cannot write %s.lines", prefix);
    }
    wfm_self_test_manifest(prefix, BUSTER_WFM_SELF_TEST_FILES);
}

// Runs this program's --report on the fixture; the report goes to PREFIX.report.
static int wfm_self_test_report(const char* self, const char* prefix)
{
    char report[BUSTER_WFM_PATH];
    char errors[BUSTER_WFM_PATH];
    char* const argv[] = {
        (char*)self,
        "--report",
        (char*)prefix,
        NULL,
    };
    wfm_format(report, sizeof(report), "%s.report", prefix);
    wfm_format(errors, sizeof(errors), "%s.errors", prefix);
    return wfm_run(argv, report, errors);
}

static void wfm_self_test_expect(const char* report, const char* row)
{
    if (strstr(report, row) == NULL)
    {
        wfm_fail("self-test: the report lacks the row: %s", row);
    }
}

// The report must refuse the fixture as it now is, and for this reason.
static void wfm_self_test_reject(const char* self, const char* prefix, const char* what, const char* reason)
{
    static char errors[4096];
    if (wfm_self_test_report(self, prefix) == 0)
    {
        wfm_fail("self-test: the report accepted %s", what);
    }
    FILE* const file = wfm_open(prefix, ".errors", "rb", true);
    const size_t length = fread(errors, 1, sizeof(errors) - 1u, file);
    fclose(file);
    errors[length] = '\0';
    if (strstr(errors, reason) == NULL)
    {
        wfm_fail("self-test: the report refused %s, but not because \"%s\": %s", what, reason, errors);
    }
}

static void wfm_self_test(void)
{
    static const char* const rows[] = {
        "## by stage (per source byte = / 1000)\n",
        "\nLEX\t2\t128\t0\t0\t0.128\t0.000\t64\t0\t1\t0\t1\t1\t",
        "\nPP\t1\t64\t4\t32\t0.064\t0.032\t64\t32\t1\t1\t2\t1\t",
        "\nFUNC_BODY\t1\t8\t1\t8\t0.008\t0.008\t8\t8\t1\t1\t1\t0\t",
        "\nENCODE\t0\t0\t1\t64\t0.000\t0.064\t0\t64\t0\t1\t1\t0\t",
        "\nTOTAL\t4\t200\t6\t104\t0.200\t0.104\t72\t104\t2\t3\t4\t2\t",
        "\n->src_arena\t192\t0\t0.192\t0.000\t64\t0\t1\t0\t1\t3.00\t",
        "\neng.mops\t0\t64\t0.000\t0.064\t0\t64\t0\t1\t0\t",
        "\ntile.data_buf0\t0\t32\t0.000\t0.032\t0\t32\t0\t1\t0\t0.00\t1.00\t2.00\t",
        "\n[stack]\t8\t8\t0.008\t0.008\t8\t8\t1\t1\t0\t",
        "\nPP\ttile.data_buf0\t0\t32\t",
        "\n4 KiB anonymous pages given zeroed\t65536\t65.536\n",
        "\nread() copies (1 calls)\t1000\t1.000\n",
        "\nwrite() copies\t512\t0.512\n",
        "\nstage-marker reads excluded\t24\t0\n",
        "\nFUNC_BODY\t700\t10\t0\t10\t30\t28\n",
        "\nTOTAL\t6100\t10\t0\t10\t30\t28\n",
    };
    static const char* const others[] = {
        ".manifest",
        ".report",
        ".errors",
    };
    static char report[65536];
    char self[BUSTER_WFM_PATH];
    char directory[BUSTER_WFM_PATH];
    char prefix[BUSTER_WFM_PATH];
    char path[BUSTER_WFM_PATH];
    const char* const temporary = getenv("TMPDIR");
    const ssize_t self_length = readlink("/proc/self/exe", self, sizeof(self) - 1u);
    wfm_format(directory, sizeof(directory), "%s/wf_memtrace.XXXXXX", temporary != NULL ? temporary : "/tmp");
    if (self_length <= 0 || mkdtemp(directory) == NULL)
    {
        wfm_fail("self-test: cannot find this program or make %s", directory);
    }
    self[self_length] = '\0';
    wfm_format(prefix, sizeof(prefix), "%s/t", directory);

    // 1. A whole trace reports, with every figure of the fixture.
    wfm_self_test_fixture(prefix);
    if (wfm_self_test_report(self, prefix) != 0)
    {
        wfm_fail("self-test: the report of a whole trace failed; see %s.errors", prefix);
    }
    FILE* const file = wfm_open(prefix, ".report", "rb", true);
    const size_t length = fread(report, 1, sizeof(report) - 1u, file);
    fclose(file);
    report[length] = '\0';
    for (size_t i = 0u; i < sizeof(rows) / sizeof(rows[0]); i += 1u)
    {
        wfm_self_test_expect(report, rows[i]);
    }

    // 2. A trace cut short, in its records or in its text, is refused; so is one without a manifest.
    wfm_format(path, sizeof(path), "%s.lines", prefix);
    if (truncate(path, (off_t)(4u * sizeof(WfMemtraceLine))) != 0)
    {
        wfm_fail("self-test: cannot truncate %s", path);
    }
    wfm_self_test_reject(self, prefix, "a .lines file one record short", ".lines holds 256 bytes where its manifest says 320");
    wfm_self_test_fixture(prefix);
    wfm_format(path, sizeof(path), "%s.sys", prefix);
    if (truncate(path, 40) != 0)
    {
        wfm_fail("self-test: cannot truncate %s", path);
    }
    wfm_self_test_reject(self, prefix, "a truncated .sys file", ".sys holds 40 bytes where its manifest says");
    wfm_self_test_fixture(prefix);
    wfm_format(path, sizeof(path), "%s.manifest", prefix);
    if (unlink(path) != 0)
    {
        wfm_fail("self-test: cannot remove %s", path);
    }
    wfm_self_test_reject(self, prefix, "a trace without a manifest", ".manifest is missing");

    // 3. A manifest that leaves a file out is refused, and so is a trace whose stage marks were misread.
    wfm_self_test_fixture(prefix);
    wfm_self_test_manifest(prefix, BUSTER_WFM_SELF_TEST_FILES - 1u);
    wfm_self_test_reject(self, prefix, "a manifest that does not list .lines", ".manifest does not list .lines");
    wfm_self_test_fixture(prefix);
    wfm_write_text(prefix, ".stages", "# transitions 2 mismatches 1\n1 5000\n");
    wfm_self_test_manifest(prefix, BUSTER_WFM_SELF_TEST_FILES);
    wfm_self_test_reject(self, prefix, "a trace with a misread stage mark", "1 of 2 stage marks were misread");

    for (size_t i = 0u; i < BUSTER_WFM_SELF_TEST_FILES + sizeof(others) / sizeof(others[0]); i += 1u)
    {
        wfm_format(path, sizeof(path), "%s%s", prefix, i < BUSTER_WFM_SELF_TEST_FILES ? wfm_self_test_files[i] : others[i - BUSTER_WFM_SELF_TEST_FILES]);
        (void)unlink(path);
    }
    (void)rmdir(directory);
    printf("wf_memtrace: self-test passed (%zu report rows, 5 refusals)\n", sizeof(rows) / sizeof(rows[0]));
}

static void wfm_usage(void)
{
    fprintf(stderr, "usage: wf_memtrace --pin PIN_KIT [options] -- BUSTER-WF-CC-ARGUMENTS...\n"
                    "       wf_memtrace --report PREFIX [--top N] [--all-rows] [--src-bytes N]\n"
                    "       wf_memtrace --self-test\n"
                    "  --pin DIR          Intel Pin kit (holds pin and source/tools/Config); default $PIN_ROOT\n"
                    "  --out PREFIX       the trace's files, PREFIX.* (default build/wf_memtrace_work/trace)\n"
                    "  --work DIR         where the stage-marked driver and the Pin tool are built (default build/wf_memtrace_work)\n"
                    "  --lean PATH        a lean buster-cc: fail unless its object for the same arguments is byte-identical\n"
                    "  --clang PATH       default clang\n"
                    "  --gdb PATH         default gdb\n"
                    "  --host-flags FLAGS default the Zen 5 version's, BUSTER_HOST_ARCH=znver5\n"
                    "  --top N            rows of the buffer table (default 40)\n"
                    "  --all-rows         every stage x buffer entry\n"
                    "  --src-bytes N      the divisor, in place of the source bytes the system calls show\n"
                    "  --report PREFIX    print the report of an existing trace again; a trace cut short is refused\n"
                    "  --self-test        check the report on a made-up trace, without Pin\n");
}

int main(int argc, char** argv)
{
    int result = 0;
    bool bad = false;
    bool self_test = false;
    WfmOptions options = {
        .pin = getenv("PIN_ROOT"),
        .prefix = "build/wf_memtrace_work/trace",
        .work = "build/wf_memtrace_work",
        .clang = "clang",
        .gdb = "gdb",
        .host_flags = "-march=x86-64-v4 -maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni -mtune=znver5",
        .top = 40u,
    };
    int i = 1;
    while (i < argc && !bad && options.compile == NULL)
    {
        const char* const argument = argv[i];
        const char* const value = i + 1 < argc ? argv[i + 1] : NULL;
        const char** text = NULL;
        if (strcmp(argument, "--") == 0)
        {
            options.compile = argv + i + 1;
            options.compile_count = argc - i - 1;
        }
        else if (strcmp(argument, "--all-rows") == 0)
        {
            options.all_rows = true;
        }
        else if (strcmp(argument, "--self-test") == 0)
        {
            self_test = true;
        }
        else if (strcmp(argument, "--top") == 0 && value != NULL)
        {
            options.top = (uint32_t)strtoul(value, NULL, 10);
            i += 1;
        }
        else if (strcmp(argument, "--src-bytes") == 0 && value != NULL)
        {
            options.src_bytes = strtod(value, NULL);
            i += 1;
        }
        else
        {
            text = strcmp(argument, "--pin") == 0 ? &options.pin : text;
            text = strcmp(argument, "--out") == 0 ? &options.prefix : text;
            text = strcmp(argument, "--work") == 0 ? &options.work : text;
            text = strcmp(argument, "--lean") == 0 ? &options.lean : text;
            text = strcmp(argument, "--clang") == 0 ? &options.clang : text;
            text = strcmp(argument, "--gdb") == 0 ? &options.gdb : text;
            text = strcmp(argument, "--host-flags") == 0 ? &options.host_flags : text;
            text = strcmp(argument, "--report") == 0 ? &options.report : text;
            if (text != NULL && value != NULL)
            {
                *text = value;
                i += 1;
            }
            else
            {
                fprintf(stderr, "wf_memtrace: unknown option or missing value: %s\n", argument);
                bad = true;
            }
        }
        i += 1;
    }
    if (!bad && self_test && argc == 2)
    {
        wfm_self_test();
    }
    else if (!bad && !self_test && options.report != NULL && options.compile == NULL)
    {
        wfm_report(options.report, &options);
    }
    else if (!bad && !self_test && options.report == NULL && options.compile_count > 0 && options.pin != NULL)
    {
        wfm_trace(&options);
        wfm_report(options.prefix, &options);
    }
    else
    {
        wfm_usage();
        result = 1;
    }
    return result;
}
