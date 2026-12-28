// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The eight corpora that the C compiler is timed on, and whose objects show that a change leaves them alone (#6269,
// docs/commands/wavefront-checks.md, "The corpora"). wf_bench --corpora and --sweep (tools/dev/bench_corpora.c) and wf_gates'
// object gate (tests/compiler/gates_objcheck.c) take from here which files a corpus has, the directory that the compiler runs
// in, and its flags.
//
// Each corpus has a hash of all of that and of every file in the directories that its units come from and include from. Both
// tools compare it, so neither can lose a file, take another one or drop a flag without failing.
//
// Layout: the table (wf_corpus_kinds); wf_corpora_load, which finds the files; wf_corpus_hash; wf_corpora_check; and
// wf_corpora_machine, for the headers that belong to the machine and not to a corpus.
#pragma once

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
#include <sys/wait.h>
#include <unistd.h>

#include "../../compiler/opt/cli_objrecord.h" // SHA-256
#if defined(__x86_64__)
#include "../ci/suite_hash.h"
#endif

typedef enum WfCorpusId
{
    WF_CORPUS_SQLITE3,
    WF_CORPUS_SHELL,
    WF_CORPUS_LUA33,
    WF_CORPUS_MUSL1336,
    WF_CORPUS_CTEST220,
    WF_CORPUS_RADDBG,
    WF_CORPUS_RADBIN,
    WF_CORPUS_LNK,
    WF_CORPORA,
} WfCorpusId;

// Where the corpora are: fetch-pinned's layout `wavefront`, or a directory for each. The flags for the headers of the RAD
// Debugger's libraries and of the system are the machine's own, so they are in no hash.
typedef struct WfCorporaRoots WfCorporaRoots;
struct WfCorporaRoots
{
    const char* corpus; // SQLite and musl
    const char* lua;    // Lua's src
    const char* ctest;  // c-testsuite's tests/single-exec
    const char* rad;    // the RAD Debugger's checkout
    char* const* headers;
    uint32_t header_count;
};

#define BUSTER_WF_CORPUS_TREES 4u
#define BUSTER_WF_CORPUS_FLAGS 16u

// What a corpus is. In a flag or a path, @corpus, @lua, @ctest and @rad stand for the roots.
typedef struct WfCorpusKind WfCorpusKind;
struct WfCorpusKind
{
    const char* label;
    const char* hash;      // the first 16 digits
    uint32_t units;
    const char* bytes;     // of its unit, for a rate, or "0"
    const char* directory; // where the compiler runs, or null for anywhere
    const char* from;      // its unit, or a directory whose C files are its units
    const char* except;    // but for this one
    const char* trees[BUSTER_WF_CORPUS_TREES]; // every file in these is in the hash
    const char* flags[BUSTER_WF_CORPUS_FLAGS];
};

#define BUSTER_WF_CORPUS_RAD_FLAGS \
    { \
        "-c", "-w", "-O0", "-mcx16", "-DBUILD_DEBUG=1", "-D_GNU_SOURCE", "-D_USE_MATH_DEFINES", "-Dstrdup=_strdup", "-Dgnu_printf=printf", "-DLNX_WM_ICON=1", \
            "-DBUILD_GIT_HASH=\"5b0d5f6\"", "-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103", "-nostdinc", "-I../src", "-I../local", \
    }

static const WfCorpusKind wf_corpus_kinds[WF_CORPORA] = {
    [WF_CORPUS_SQLITE3] = {
        .label = "sqlite3",
        .hash = "14a3058d7a4e2831",
        .units = 1u,
        .bytes = "9507037",
        .from = "@corpus/sqlite/sqlite3.c",
        .trees = { "@corpus/sqlite" },
        .flags = { "-w", "-c", "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION", "-I@corpus/sqlite" },
    },
    [WF_CORPUS_SHELL] = {
        .label = "shell",
        .hash = "3c93cce10b411fd2",
        .units = 1u,
        .bytes = "1182638",
        .from = "@corpus/sqlite/shell.c",
        .trees = { "@corpus/sqlite" },
        .flags = { "-w", "-c", "-I@corpus/sqlite" },
    },
    [WF_CORPUS_LUA33] = {
        .label = "lua33",
        .hash = "ae759aa057977678",
        .units = 33u,
        .bytes = "0",
        .from = "@lua",
        .except = "luac.c",
        .trees = { "@lua" },
        .flags = { "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c" },
    },
    [WF_CORPUS_MUSL1336] = {
        .label = "musl1336",
        .hash = "704cedacf9b758d1",
        .units = 1336u,
        .bytes = "0",
        .from = "@corpus/libc/musl/src",
        .trees = { "@corpus/libc/musl/arch", "@corpus/libc/musl/include", "@corpus/libc/musl/src", "@corpus/musl-generated/obj" },
        .flags = { "-w", "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700", "-I@corpus/libc/musl/arch/x86_64", "-I@corpus/libc/musl/arch/generic",
                   "-I@corpus/musl-generated/obj/src/internal", "-I@corpus/libc/musl/src/include", "-I@corpus/libc/musl/src/internal", "-I@corpus/musl-generated/obj/include",
                   "-I@corpus/libc/musl/include", "-c" },
    },
    [WF_CORPUS_CTEST220] = {
        .label = "ctest220",
        .hash = "0b1828ccf6750458",
        .units = 220u,
        .bytes = "0",
        .from = "@ctest",
        .trees = { "@ctest" },
        .flags = { "-w", "-c" },
    },
    [WF_CORPUS_RADDBG] = {
        .label = "raddbg",
        .hash = "d2f96b15e8485a8f",
        .units = 1u,
        .bytes = "0",
        .directory = "@rad/build",
        .from = "../src/raddbg/raddbg_main.c",
        .trees = { "@rad/src", "@rad/local" },
        .flags = BUSTER_WF_CORPUS_RAD_FLAGS,
    },
    [WF_CORPUS_RADBIN] = {
        .label = "radbin",
        .hash = "a214c91250be11b5",
        .units = 1u,
        .bytes = "0",
        .directory = "@rad/build",
        .from = "../src/radbin/radbin_main.c",
        .trees = { "@rad/src", "@rad/local" },
        .flags = BUSTER_WF_CORPUS_RAD_FLAGS,
    },
    [WF_CORPUS_LNK] = {
        .label = "lnk",
        .hash = "cbbd8ebb0ad9d42b",
        .units = 1u,
        .bytes = "0",
        .directory = "@rad/build",
        .from = "../src/linker/lnk.c",
        .trees = { "@rad/src", "@rad/local" },
        .flags = BUSTER_WF_CORPUS_RAD_FLAGS,
    },
};

// Texts, up to a null one that isn't counted.
typedef struct WfTexts WfTexts;
struct WfTexts
{
    char** items;
    uint32_t count;
    uint32_t capacity;
    bool failed; // a directory's entries couldn't all be read
};

// A corpus as it is on this machine.
typedef struct WfCorpus WfCorpus;
struct WfCorpus
{
    const WfCorpusKind* kind;
    const WfCorporaRoots* roots;
    char* directory; // or null
    WfTexts flags;   // the kind's, and behind them the machine's headers
    uint32_t own;    // how many are the machine's
    WfTexts units;
};

__attribute__((format(printf, 1, 2))) static inline char* wf_corpora_text(const char* format, ...)
{
    va_list arguments;
    char* text = NULL;
    va_start(arguments, format);
    const int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0)
    {
        abort();
    }
    return text;
}

static inline void wf_texts_add(WfTexts* texts, char* text)
{
    if (texts->count + 1u >= texts->capacity)
    {
        texts->capacity = texts->capacity == 0u ? 64u : 2u * texts->capacity;
        texts->items = realloc(texts->items, texts->capacity * sizeof(texts->items[0]));
        if (texts->items == NULL)
        {
            abort();
        }
    }
    texts->items[texts->count] = text;
    texts->count += 1u;
    texts->items[texts->count] = NULL;
}

static inline int wf_texts_order(const void* left, const void* right)
{
    return strcmp(*(char* const*)left, *(char* const*)right);
}

// The I-th root and its name, or null behind the last one.
static inline const char* wf_corpora_root(const WfCorporaRoots* roots, uint32_t i, const char** path)
{
    static const char* const names[4] = { "@corpus", "@lua", "@ctest", "@rad" };
    const char* const paths[4] = { roots->corpus, roots->lua, roots->ctest, roots->rad };
    *path = i < 4u ? paths[i] : NULL;
    return i < 4u ? names[i] : NULL;
}

// TEXT with a root's path in the place of its name, or with NAMED the reverse.
static inline char* wf_corpora_expand(const WfCorporaRoots* roots, const char* text, bool named)
{
    const char* path = NULL;
    char* result = NULL;
    const char* name = wf_corpora_root(roots, 0u, &path);
    for (uint32_t i = 0u; result == NULL && name != NULL; i += 1u, name = wf_corpora_root(roots, i, &path))
    {
        const char* const from = named ? path : name;
        const char* const at = from != NULL && from[0] != '\0' ? strstr(text, from) : NULL;
        const char* const rest = at != NULL ? at + strlen(from) : "";
        if (at != NULL && (rest[0] == '/' || rest[0] == '\0'))
        {
            result = wf_corpora_text("%.*s%s%s", (int)(at - text), text, named ? name : path, rest);
        }
    }
    return result != NULL ? result : wf_corpora_text("%s", text);
}

// The next entry of a directory, or null behind the last one. FAILED tells when it is null because of an error.
static inline const struct dirent* wf_corpora_next(DIR* stream, bool* failed)
{
    errno = 0;
    const struct dirent* const entry = stream != NULL ? readdir(stream) : NULL;
    *failed = *failed || (stream != NULL && entry == NULL && errno != 0);
    return entry;
}

// The entries of DIRECTORY that are of TYPE, as paths in the bytes' order: directories, files, or with SOURCES only C files.
static inline WfTexts wf_corpora_entries(const char* directory, mode_t type, bool sources)
{
    WfTexts paths = { 0 };
    DIR* const stream = opendir(directory);
    paths.failed = stream == NULL && errno != ENOENT;
    for (const struct dirent* entry = wf_corpora_next(stream, &paths.failed); entry != NULL; entry = wf_corpora_next(stream, &paths.failed))
    {
        const size_t length = strlen(entry->d_name);
        const bool dots = strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
        const bool source = length > 2u && strcmp(entry->d_name + length - 2u, ".c") == 0;
        char* const path = wf_corpora_text("%s/%s", directory, entry->d_name);
        struct stat status;
        if (!dots && (source || !sources) && lstat(path, &status) == 0 && (status.st_mode & S_IFMT) == type)
        {
            wf_texts_add(&paths, path);
        }
        else
        {
            free(path);
        }
    }
    if (stream != NULL)
    {
        closedir(stream);
    }
    if (paths.count != 0u)
    {
        qsort(paths.items, paths.count, sizeof(paths.items[0]), wf_texts_order);
    }
    return paths;
}

static inline const char* wf_corpora_name(const char* path)
{
    const char* const slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// Adds DIRECTORY's C files, but for EXCEPT and those whose name one of the units has already.
static inline void wf_corpora_units(WfTexts* units, const char* directory, const char* except)
{
    const WfTexts files = wf_corpora_entries(directory, S_IFREG, true);
    for (uint32_t i = 0u; i < files.count; i += 1u)
    {
        const char* const name = wf_corpora_name(files.items[i]);
        bool wanted = except == NULL || strcmp(name, except) != 0;
        for (uint32_t k = 0u; wanted && k < units->count; k += 1u)
        {
            wanted = strcmp(wf_corpora_name(units->items[k]), name) != 0;
        }
        if (wanted)
        {
            wf_texts_add(units, files.items[i]);
        }
    }
    free(files.items);
}

// The corpus ID at ROOTS, with the units that are there: wf_corpora_check says whether these are all of them.
static inline WfCorpus wf_corpora_load(const WfCorporaRoots* roots, WfCorpusId id)
{
    const WfCorpusKind* const kind = &wf_corpus_kinds[id];
    WfCorpus corpus = { .kind = kind, .roots = roots, .directory = kind->directory != NULL ? wf_corpora_expand(roots, kind->directory, false) : NULL };
    for (uint32_t i = 0u; i < BUSTER_WF_CORPUS_FLAGS && kind->flags[i] != NULL; i += 1u)
    {
        wf_texts_add(&corpus.flags, wf_corpora_expand(roots, kind->flags[i], false));
    }
    corpus.own = kind->directory != NULL ? roots->header_count : 0u;
    for (uint32_t i = 0u; i < corpus.own; i += 1u)
    {
        wf_texts_add(&corpus.flags, wf_corpora_text("%s", roots->headers[i]));
    }
    char* const from = wf_corpora_expand(roots, kind->from, false);
    if (id == WF_CORPUS_MUSL1336)
    {
        // musl's x86_64 sources stand in for the generic ones of the same name.
        const WfTexts parts = wf_corpora_entries(from, S_IFDIR, false);
        for (uint32_t i = 0u; i < 2u * parts.count; i += 1u)
        {
            wf_corpora_units(&corpus.units, wf_corpora_text("%s%s", parts.items[i % parts.count], i < parts.count ? "/x86_64" : ""), NULL);
        }
    }
    else if (kind->units == 1u)
    {
        wf_texts_add(&corpus.units, from);
    }
    else
    {
        wf_corpora_units(&corpus.units, from, kind->except);
    }
    return corpus;
}

// Each sweep cell checks every file again. Use fetch-suite's implementation where the CPU
// supports it. Keep the portable object-record implementation for other machines.
static inline void wf_corpora_sha256(const uint8_t* data, size_t bytes, char hex[65])
{
#if defined(__x86_64__)
    if (__builtin_cpu_supports("sha") && __builtin_cpu_supports("ssse3") && __builtin_cpu_supports("sse4.1"))
    {
        SuiteHash hash;
        suite_hash_begin(&hash);
        suite_hash_add(&hash, data, bytes);
        suite_hash_end(&hash, hex);
    }
    else
#endif
    {
        wf_sha256_hex(data, bytes, hex);
    }
}

// SHA-256's first 16 digits of a text.
static inline void wf_corpora_digits(const char* text, size_t bytes, char out[17])
{
    char hex[65];
    wf_corpora_sha256((const uint8_t*)text, bytes, hex);
    memcpy(out, hex, 16u);
    out[16] = '\0';
}

// SHA-256 of a file, in hexadecimal digits. False, with another text, if it can't be read.
static inline bool wf_corpora_file(const char* path, char hex[65])
{
    FILE* const file = fopen(path, "rb");
    struct stat status;
    uint8_t* const bytes = file != NULL && fstat(fileno(file), &status) == 0 ? malloc((size_t)status.st_size + 1u) : NULL;
    const bool read = bytes != NULL && fread(bytes, 1u, (size_t)status.st_size, file) == (size_t)status.st_size;
    strcpy(hex, "unread");
    if (read)
    {
        wf_corpora_sha256(bytes, (size_t)status.st_size, hex);
    }
    free(bytes);
    if (file != NULL)
    {
        fclose(file);
    }
    return read;
}

// Writes the name and the hash of each file below DIRECTORY to OUT, in the bytes' order. A directory without files counts as one
// that isn't there: a compiler can't tell them apart, and the sweep makes such a one.
static inline void wf_corpora_tree(const WfCorporaRoots* roots, const char* directory, FILE* out)
{
    char* const name = wf_corpora_expand(roots, directory, true);
    const WfTexts files = wf_corpora_entries(directory, S_IFREG, false);
    for (uint32_t i = 0u; i < files.count; i += 1u)
    {
        char hash[65];
        (void)wf_corpora_file(files.items[i], hash);
        fprintf(out, "file %s %s/%s\n", hash, name, wf_corpora_name(files.items[i]));
        free(files.items[i]);
    }
    const WfTexts below = wf_corpora_entries(directory, S_IFDIR, false);
    for (uint32_t i = 0u; i < below.count; i += 1u)
    {
        wf_corpora_tree(roots, below.items[i], out);
        free(below.items[i]);
    }
    if (files.failed || below.failed)
    {
        fprintf(out, "unread %s\n", name); // no hash in the table has such a line
    }
    free(files.items);
    free(below.items);
    free(name);
}

// What stands in DIRECTORY or below it and isn't in the hash, or null: an entry that is neither a file nor a directory, such as a
// link, whose target could be anything, and a file or a directory that can't be read. That DIRECTORY isn't there is no fault.
static inline char* wf_corpora_unhashed(const char* directory)
{
    DIR* const stream = opendir(directory);
    bool failed = stream == NULL && errno != ENOENT;
    char* found = NULL;
    for (const struct dirent* entry = wf_corpora_next(stream, &failed); found == NULL && entry != NULL; entry = found == NULL ? wf_corpora_next(stream, &failed) : NULL)
    {
        char* const path = wf_corpora_text("%s/%s", directory, entry->d_name);
        const bool dots = strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
        struct stat status = { 0 };
        const bool known = dots || lstat(path, &status) == 0;
        const bool below = known && !dots && S_ISDIR(status.st_mode);
        if (below)
        {
            found = wf_corpora_unhashed(path);
        }
        else if (!known || (!dots && (!S_ISREG(status.st_mode) || access(path, R_OK) != 0)))
        {
            found = wf_corpora_text("%s", path);
        }
        free(path);
    }
    if (stream != NULL)
    {
        closedir(stream);
    }
    return found == NULL && failed ? wf_corpora_text("%s", directory) : found;
}

// What CORPUS is, as text: the directory, the flags but for the machine's own, the units and the files of its trees.
static inline char* wf_corpus_text(const WfCorpus* corpus, size_t* bytes)
{
    char* text = NULL;
    FILE* const out = open_memstream(&text, bytes);
    if (out == NULL)
    {
        abort();
    }
    fprintf(out, "corpus %s\n", corpus->kind->label);
    const char* const directory = corpus->directory != NULL ? corpus->directory : "anywhere";
    fprintf(out, "directory %s\n", wf_corpora_expand(corpus->roots, directory, true));
    for (uint32_t i = 0u; i + corpus->own < corpus->flags.count; i += 1u)
    {
        fprintf(out, "flag %s\n", wf_corpora_expand(corpus->roots, corpus->flags.items[i], true));
    }
    for (uint32_t i = 0u; i < corpus->units.count; i += 1u)
    {
        fprintf(out, "unit %s\n", wf_corpora_expand(corpus->roots, corpus->units.items[i], true));
    }
    for (uint32_t i = 0u; i < BUSTER_WF_CORPUS_TREES && corpus->kind->trees[i] != NULL; i += 1u)
    {
        wf_corpora_tree(corpus->roots, wf_corpora_expand(corpus->roots, corpus->kind->trees[i], false), out);
    }
    fclose(out);
    return text;
}

static inline void wf_corpus_hash(const WfCorpus* corpus, char out[17])
{
    size_t bytes = 0u;
    char* const text = wf_corpus_text(corpus, &bytes);
    wf_corpora_digits(text, bytes, out);
    free(text);
}

// Only the test of /bench's recipe (src/tests/tools/ci/bench-run.c) defines this, for its own build of wf_bench: that takes a
// corpus with the right count of units if each of them is an empty file or isn't there. Any other corpus needs its hash
// there too.
#ifndef BUSTER_WF_CORPORA_EMPTY_UNITS
#define BUSTER_WF_CORPORA_EMPTY_UNITS 0
#endif

// Whether no unit of CORPUS has a byte.
static inline bool wf_corpora_is_empty(const WfCorpus* corpus)
{
    bool empty = true;
    for (uint32_t i = 0u; empty && i < corpus->units.count; i += 1u)
    {
        struct stat status;
        empty = stat(corpus->units.items[i], &status) != 0 || status.st_size == 0;
    }
    return empty;
}

// Null if CORPUS is the one of the table, or what is wrong. HASH is what it has.
static inline char* wf_corpora_check(const WfCorpus* corpus, char hash[17])
{
    const WfCorpusKind* const kind = corpus->kind;
    char* wrong = NULL;
    char* unhashed = NULL;
    wf_corpus_hash(corpus, hash);
    for (uint32_t i = 0u; unhashed == NULL && i < BUSTER_WF_CORPUS_TREES && kind->trees[i] != NULL; i += 1u)
    {
        unhashed = wf_corpora_unhashed(wf_corpora_expand(corpus->roots, kind->trees[i], false));
    }
    if (unhashed != NULL)
    {
        wrong = wf_corpora_text("%s has something that its hash can't cover, a link or what can't be read: %s", kind->label, unhashed);
    }
    else if (corpus->units.count != kind->units)
    {
        wrong = wf_corpora_text("%s has %u units and not %u", kind->label, corpus->units.count, kind->units);
    }
    else if (strcmp(hash, kind->hash) != 0 && !(BUSTER_WF_CORPORA_EMPTY_UNITS && wf_corpora_is_empty(corpus)))
    {
        wrong = wf_corpora_text("%s is another corpus than tools/dev/corpora.h's: its files or its flags have the hash %s and not %s", kind->label, hash, kind->hash);
    }
    return wrong;
}

// Runs ARGV in DIRECTORY and gives what it writes to its standard error, or null if it can't be read or if ARGV fails.
static inline char* wf_corpora_said(char* const* argv, const char* directory)
{
    int ends[2] = { -1, -1 };
    const bool piped = pipe(ends) == 0;
    fflush(NULL);
    const pid_t child = piped ? fork() : -1;
    if (child == 0)
    {
        const int nowhere = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (chdir(directory) == 0 && dup2(nowhere, 0) == 0 && dup2(nowhere, 1) == 1 && dup2(ends[1], 2) == 2)
        {
            close(ends[0]);
            close(ends[1]);
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    if (piped)
    {
        close(ends[1]);
    }
    char* text = NULL;
    size_t bytes = 0u;
    FILE* const out = open_memstream(&text, &bytes);
    char part[4096];
    ssize_t got = child > 0 && out != NULL ? 1 : -1;
    while (got > 0)
    {
        got = read(ends[0], part, sizeof(part));
        got = got < 0 && errno == EINTR ? 1 : got > 0 && fwrite(part, 1u, (size_t)got, out) != (size_t)got ? -1 : got;
    }
    if (piped)
    {
        close(ends[0]);
    }
    int status = -1;
    pid_t ended = -1;
    do
    {
        ended = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (child > 0 && ended < 0 && errno == EINTR);
    const bool good = out != NULL && fclose(out) == 0 && got == 0 && ended == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!good)
    {
        free(text);
        text = NULL;
    }
    return text;
}

// Whether the file at the resolved PATH stands in one of the trees that CORPUS's hash covers.
static inline bool wf_corpora_covers(const WfCorpus* corpus, const char* path)
{
    bool covered = false;
    for (uint32_t i = 0u; !covered && i < BUSTER_WF_CORPUS_TREES && corpus->kind->trees[i] != NULL; i += 1u)
    {
        char* const tree = realpath(wf_corpora_expand(corpus->roots, corpus->kind->trees[i], false), NULL);
        const size_t length = tree != NULL ? strlen(tree) : 0u;
        covered = tree != NULL && strncmp(path, tree, length) == 0 && path[length] == '/';
        free(tree);
    }
    return covered;
}

// The headers that CORPUS's units read from outside of the trees that its hash covers, as CLANG lists them: how many, and the first
// digits of a hash of their names and bytes. They belong to the machine, so an equal corpus alone doesn't say that two machines
// compile the same. It is clang's view: another compiler can look for a header in other places. False if clang fails, says
// something else than a list, or names a file that can't be read. A corpus that takes no header of the machine has none.
static inline bool wf_corpora_machine(const WfCorpus* corpus, const char* clang, uint32_t* count, char hash[17])
{
    WfTexts argv = { 0 };
    bool alone = false;
    wf_texts_add(&argv, wf_corpora_text("%s", clang));
    wf_texts_add(&argv, wf_corpora_text("-E"));
    wf_texts_add(&argv, wf_corpora_text("-H")); // a line for each header: a dot for each level, a space, and its name as it is
    for (uint32_t i = 0u; i < corpus->flags.count; i += 1u)
    {
        alone = alone || (corpus->own == 0u && strcmp(corpus->flags.items[i], "-nostdinc") == 0);
        if (strcmp(corpus->flags.items[i], "-c") != 0)
        {
            wf_texts_add(&argv, wf_corpora_text("%s", corpus->flags.items[i]));
        }
    }
    for (uint32_t i = 0u; i < corpus->units.count; i += 1u)
    {
        wf_texts_add(&argv, wf_corpora_text("%s", corpus->units.items[i]));
    }
    const char* const directory = corpus->directory != NULL ? corpus->directory : "/";
    char* const said = alone ? wf_corpora_text("%s", "") : wf_corpora_said(argv.items, directory);
    bool good = said != NULL;
    WfTexts paths = { 0 };
    char* rest = said;
    for (char* line = good ? strsep(&rest, "\n") : NULL; good && line != NULL; line = strsep(&rest, "\n"))
    {
        const size_t dots = strspn(line, ".");
        const char* const name = line + dots + 1u;
        const bool last = line[0] == '\0' && rest == NULL;
        char* const path = !last && dots != 0u && line[dots] == ' ' ? realpath(name[0] == '/' ? wf_corpora_text("%s", name) : wf_corpora_text("%s/%s", directory, name), NULL) : NULL;
        good = last || path != NULL;
        if (path != NULL && !wf_corpora_covers(corpus, path))
        {
            wf_texts_add(&paths, path);
        }
    }
    WfTexts files = { 0 };
    if (paths.count != 0u)
    {
        qsort(paths.items, paths.count, sizeof(paths.items[0]), wf_texts_order);
    }
    for (uint32_t i = 0u; good && i < paths.count; i += 1u)
    {
        char digest[65];
        if (i == 0u || strcmp(paths.items[i], paths.items[i - 1u]) != 0)
        {
            good = wf_corpora_file(paths.items[i], digest);
            wf_texts_add(&files, wf_corpora_text("%s %s\n", wf_corpora_name(paths.items[i]), digest));
        }
    }
    if (files.count != 0u)
    {
        qsort(files.items, files.count, sizeof(files.items[0]), wf_texts_order);
    }
    char* text = NULL;
    size_t bytes = 0u;
    FILE* const out = open_memstream(&text, &bytes);
    if (out == NULL)
    {
        abort();
    }
    for (uint32_t i = 0u; i < files.count; i += 1u)
    {
        fputs(files.items[i], out);
    }
    fclose(out);
    wf_corpora_digits(text, bytes, hash);
    *count = files.count;
    free(text);
    free(said);
    return good;
}
