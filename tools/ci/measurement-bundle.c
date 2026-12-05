// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The closed identity and file contract for hosted Zen 5 measurement bundles (#2035).
// `seal ROOT IDENTITY` records a complete, regular-file-only tree. `verify ROOT EXPECTED`
// compares its independently supplied identity and regenerates the exact file manifest.
// `archive FILE` or `archive - BYTES` checks bounded, unambiguous ustar archives
// under bundle/ before extraction. No executable from a bundle runs here.
// This administrative reader is outside compiler and measurement hot paths. SHA-256
// is the performance tools' existing first-party implementation, streamed per file.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../performance/core.c"
#pragma GCC diagnostic pop

#define BUSTER_BUNDLE_PATH_LIMIT 1024u
#define BUSTER_BUNDLE_ENTRY_LIMIT 262144u
#define BUSTER_BUNDLE_IDENTITY_LIMIT 4096u
#define BUSTER_BUNDLE_ARCHIVE_LIMIT (UINT64_C(32) * 1024 * 1024 * 1024)

typedef struct BundleEntry BundleEntry;
struct BundleEntry
{
    size_t name;
    uint64_t bytes;
    unsigned int mode;
    bool directory;
    char digest[65];
};

typedef struct BundleTree BundleTree;
struct BundleTree
{
    BundleEntry* entries;
    size_t count;
    size_t capacity;
    uint64_t bytes;
    PerfBuffer names;
};

typedef struct BundleIdentity BundleIdentity;
struct BundleIdentity
{
    bool base;
    unsigned int placements;
    char harness[41];
    char corpus[65];
    char toolchain[65];
    char sysroot[65];
};

static bool bundle_error(const char* what, const char* path)
{
    fprintf(stderr, "measurement-bundle: %s%s%s\n", what, path != NULL ? ": " : "", path != NULL ? path : "");
    return false;
}

static bool bundle_hex(PerfBytes value, size_t width)
{
    bool valid = value.size == width;
    for (size_t i = 0; i < value.size && valid; ++i)
    {
        valid = (value.data[i] >= '0' && value.data[i] <= '9') || (value.data[i] >= 'a' && value.data[i] <= 'f');
    }
    return valid;
}

static bool bundle_number(PerfBytes value)
{
    bool valid = value.size > 0 && value.size <= 20 && value.data[0] >= '1' && value.data[0] <= '9';
    uint64_t number = 0;
    for (size_t i = 0; i < value.size && valid; ++i)
    {
        const unsigned int digit = value.data[i] - '0';
        valid = digit <= 9 && number <= (UINT64_MAX - digit) / 10;
        if (valid)
        {
            number = number * 10 + digit;
        }
    }
    return valid;
}

static bool bundle_is(PerfBytes value, const char* text)
{
    bool valid = perf_bytes_equal(value, perf_literal(text));
    return valid;
}

static bool bundle_identity(PerfBytes text, BundleIdentity* identity)
{
    static const char* const keys[] =
    {
        "format",
        "repository",
        "run",
        "attempt",
        "head",
        "head_tree",
        "base",
        "base_tree",
        "placements",
        "target",
        "config",
        "bake",
        "toolchain",
        "sysroot",
        "harness",
        "recipe",
        "corpus"
    };
    PerfBytes values[sizeof(keys) / sizeof(keys[0])] =
    {
        0
    };
    bool valid = text.size > 0 && text.size <= BUSTER_BUNDLE_IDENTITY_LIMIT;
    size_t offset = 0;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && valid; ++i)
    {
        const unsigned char* line = text.data + offset;
        const unsigned char* end = memchr(line, '\n', text.size - offset);
        const size_t key_size = strlen(keys[i]);
        valid = end != NULL && (size_t)(end - line) > key_size + 1 && memcmp(line, keys[i], key_size) == 0 && line[key_size] == '\t';
        if (valid)
        {
            values[i] = (PerfBytes)
            {
                .data = line + key_size + 1,
                .size = (size_t)(end - line) - key_size - 1
            };
            for (size_t j = 0; j < values[i].size && valid; ++j)
            {
                valid = values[i].data[j] >= 33 && values[i].data[j] <= 126;
            }
            offset = (size_t)(end - text.data) + 1;
        }
    }
    valid = valid && offset == text.size;
    if (valid)
    {
        valid = bundle_is(values[0], "buster-zen5-bundle-v1") && bundle_is(values[1], "1421805693") &&
                bundle_number(values[2]) && bundle_number(values[3]) && bundle_hex(values[4], 40) && bundle_hex(values[5], 40) &&
                bundle_is(values[9], "znver5") && bundle_is(values[10], "Release") && bundle_is(values[11], "deferred") &&
                bundle_hex(values[12], 64) && bundle_hex(values[13], 64) && bundle_hex(values[14], 40) &&
                bundle_hex(values[15], 64) && bundle_hex(values[16], 64);
        identity->base = !bundle_is(values[6], "none");
        valid = valid && (identity->base ? bundle_hex(values[6], 40) && bundle_hex(values[7], 40) : bundle_is(values[7], "none"));
        identity->placements = bundle_is(values[8], "none") ? 0 : bundle_is(values[8], "checker") ? 1 : bundle_is(values[8], "legacy") ? 2 : 3;
        valid = valid && identity->placements < 3 && (identity->placements == 0 || identity->base);
        if (valid)
        {
            memcpy(identity->harness, values[14].data, 40);
            identity->harness[40] = 0;
            memcpy(identity->corpus, values[16].data, 64);
            identity->corpus[64] = 0;
            memcpy(identity->toolchain, values[12].data, 64);
            identity->toolchain[64] = 0;
            memcpy(identity->sysroot, values[13].data, 64);
            identity->sysroot[64] = 0;
        }
    }
    if (!valid)
    {
        bundle_error("invalid or noncanonical identity", NULL);
    }
    return valid;
}

// Relative names are deliberately narrower than POSIX permits: no control bytes,
// escapes, empty components or dot components can change a TSV or tar's meaning.
// ASCII spaces are regular filename bytes, including in the pinned CMake help tree.
// The same predicate is used before packing and before extraction.
static bool bundle_path(const char* path)
{
    const size_t length = strlen(path);
    bool valid = length > 0 && length < BUSTER_BUNDLE_PATH_LIMIT;
    size_t component = 0;
    for (size_t i = 0; i <= length && valid; ++i)
    {
        const unsigned char byte = (unsigned char)path[i];
        if (byte == '/' || byte == 0)
        {
            const size_t size = i - component;
            valid = size > 0 && !(size == 1 && path[component] == '.') && !(size == 2 && path[component] == '.' && path[component + 1] == '.');
            component = i + 1;
        }
        else
        {
            valid = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
                    byte == ' ' || byte == '.' || byte == '_' || byte == '-' || byte == '+' || byte == '@';
        }
    }
    return valid;
}

static const char* bundle_name(const BundleTree* tree, size_t index)
{
    const char* name = (const char*)tree->names.data + tree->entries[index].name;
    return name;
}

static bool bundle_add(BundleTree* tree, const char* path, bool directory, uint64_t bytes, unsigned int mode)
{
    bool valid = tree->count < BUSTER_BUNDLE_ENTRY_LIMIT && bundle_path(path) && bytes <= BUSTER_BUNDLE_ARCHIVE_LIMIT - tree->bytes;
    if (valid && tree->count == tree->capacity)
    {
        const size_t capacity = tree->capacity == 0 ? 256 : tree->capacity * 2;
        BundleEntry* entries = realloc(tree->entries, capacity * sizeof(*entries));
        valid = entries != NULL;
        if (valid)
        {
            tree->entries = entries;
            tree->capacity = capacity;
        }
    }
    const size_t name = tree->names.size;
    valid = valid && perf_buffer_append(&tree->names, perf_literal(path)) && perf_buffer_byte(&tree->names, 0);
    if (valid)
    {
        tree->bytes += bytes;
        tree->entries[tree->count++] = (BundleEntry)
        {
            .name = name,
            .bytes = bytes,
            .mode = mode,
            .directory = directory
        };
    }
    if (!valid)
    {
        bundle_error("unsafe name or bundle entry limit exceeded", path);
    }
    return valid;
}

static int bundle_compare(const void* left, const void* right, void* context)
{
    const BundleTree* tree = context;
    const BundleEntry* a = left;
    const BundleEntry* b = right;
    int result = strcmp((const char*)tree->names.data + a->name, (const char*)tree->names.data + b->name);
    return result;
}

static bool bundle_sort(BundleTree* tree)
{
    if (tree->count > 1)
    {
        qsort_r(tree->entries, tree->count, sizeof(*tree->entries), bundle_compare, tree);
    }
    bool valid = true;
    for (size_t i = 1; i < tree->count && valid; ++i)
    {
        valid = strcmp(bundle_name(tree, i - 1), bundle_name(tree, i)) != 0;
        if (!valid)
        {
            bundle_error("duplicate bundle entry", bundle_name(tree, i));
        }
    }
    return valid;
}

static void bundle_free(BundleTree* tree)
{
    free(tree->entries);
    free(tree->names.data);
}

// Open every component beneath the already opened root, refusing symlinks at each
// step. O_NONBLOCK prevents a concurrently replaced file becoming a blocking FIFO.
static int bundle_open(int root, const char* path, int flags)
{
    int descriptor = -1;
    if (bundle_path(path))
    {
        char name[BUSTER_BUNDLE_PATH_LIMIT];
        memcpy(name, path, strlen(path) + 1);
        int parent = dup(root);
        char* component = name;
        bool more = parent >= 0;
        while (more)
        {
            char* slash = strchr(component, '/');
            if (slash != NULL)
            {
                *slash = 0;
            }
            const int child_flags = slash != NULL ? O_RDONLY | O_DIRECTORY : flags;
            const int child = openat(parent, component, child_flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            close(parent);
            parent = child;
            more = child >= 0 && slash != NULL;
            if (slash != NULL)
            {
                component = slash + 1;
            }
        }
        descriptor = parent;
    }
    return descriptor;
}

static bool bundle_read(int root, const char* path, PerfBuffer* bytes)
{
    const int descriptor = bundle_open(root, path, O_RDONLY);
    struct stat status;
    bool valid = descriptor >= 0 && fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && (status.st_mode & 07777) == 0644 &&
                 status.st_size >= 0 && (uint64_t)status.st_size <= BUSTER_PERF_BYTE_LIMIT;
    bool done = false;
    unsigned char block[65536];
    while (valid && !done)
    {
        const ssize_t count = read(descriptor, block, sizeof(block));
        if (count > 0)
        {
            valid = perf_buffer_append(bytes, (PerfBytes)
            {
                .data = block,
                .size = (size_t)count
            });
        }
        else if (count == 0)
        {
            done = true;
        }
        else
        {
            valid = errno == EINTR;
        }
    }
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    if (!valid)
    {
        bundle_error("cannot read regular 0644 metadata file", path);
    }
    return valid;
}

static bool bundle_hash(int root, BundleTree* tree, size_t index)
{
    const char* path = bundle_name(tree, index);
    const int descriptor = bundle_open(root, path, O_RDONLY);
    struct stat before;
    struct stat after;
    bool valid = descriptor >= 0 && fstat(descriptor, &before) == 0 && S_ISREG(before.st_mode) && before.st_size >= 0 &&
                 (uint64_t)before.st_size == tree->entries[index].bytes && (unsigned int)(before.st_mode & 07777) == tree->entries[index].mode;
    PerfSha256 hash = perf_sha256_start();
    unsigned char block[65536];
    bool done = false;
    while (valid && !done)
    {
        const ssize_t count = read(descriptor, block, sizeof(block));
        if (count > 0)
        {
            valid = perf_sha256_add(&hash, (PerfBytes)
            {
                .data = block,
                .size = (size_t)count
            });
        }
        else if (count == 0)
        {
            done = true;
        }
        else
        {
            valid = errno == EINTR;
        }
    }
    valid = valid && hash.bytes == (uint64_t)before.st_size && fstat(descriptor, &after) == 0 &&
            before.st_size == after.st_size && before.st_mode == after.st_mode &&
            before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
            before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    if (valid)
    {
        perf_sha256_finish(&hash, tree->entries[index].digest);
    }
    else
    {
        bundle_error("cannot hash a stable regular file", path);
    }
    return valid;
}

static bool bundle_scan_directory(int root, BundleTree* tree, const char* parent, bool omit_manifest)
{
    const int descriptor = *parent == 0 ? dup(root) : bundle_open(root, parent, O_RDONLY | O_DIRECTORY);
    DIR* directory = descriptor >= 0 ? fdopendir(descriptor) : NULL;
    bool valid = directory != NULL;
    if (directory == NULL && descriptor >= 0)
    {
        close(descriptor);
    }
    bool done = false;
    while (valid && !done)
    {
        errno = 0;
        const struct dirent* entry = readdir(directory);
        if (entry == NULL)
        {
            valid = errno == 0;
            done = true;
        }
        else if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
        {
            char path[BUSTER_BUNDLE_PATH_LIMIT];
            const int size = snprintf(path, sizeof(path), "%s%s%s", parent, *parent != 0 ? "/" : "", entry->d_name);
            struct stat status;
            valid = size > 0 && (size_t)size < sizeof(path) && fstatat(dirfd(directory), entry->d_name, &status, AT_SYMLINK_NOFOLLOW) == 0 &&
                    (S_ISDIR(status.st_mode) || S_ISREG(status.st_mode)) && (status.st_mode & 07000) == 0 && status.st_size >= 0;
            if (valid && (!omit_manifest || strcmp(path, "files.tsv") != 0))
            {
                valid = bundle_add(tree, path, S_ISDIR(status.st_mode), S_ISDIR(status.st_mode) ? 0 : (uint64_t)status.st_size, status.st_mode & 0777);
            }
            if (!valid)
            {
                bundle_error("unsupported or inaccessible bundle entry", path);
            }
        }
    }
    if (directory != NULL)
    {
        valid = closedir(directory) == 0 && valid;
    }
    if (!valid)
    {
        bundle_error("cannot enumerate bundle directory", parent);
    }
    return valid;
}

static bool bundle_scan(int root, BundleTree* tree, bool omit_manifest)
{
    bool valid = bundle_scan_directory(root, tree, "", omit_manifest);
    // Appended directory entries form an explicit breadth-first worklist. Copy the
    // current name before enumeration, since appending names can grow its arena.
    for (size_t i = 0; i < tree->count && valid; ++i)
    {
        if (tree->entries[i].directory)
        {
            char parent[BUSTER_BUNDLE_PATH_LIMIT];
            memcpy(parent, bundle_name(tree, i), strlen(bundle_name(tree, i)) + 1);
            valid = bundle_scan_directory(root, tree, parent, omit_manifest);
        }
    }
    valid = valid && bundle_sort(tree);
    for (size_t i = 0; i < tree->count && valid; ++i)
    {
        if (!tree->entries[i].directory)
        {
            valid = bundle_hash(root, tree, i);
        }
    }
    return valid;
}

static const BundleEntry* bundle_find(const BundleTree* tree, const char* path)
{
    size_t low = 0;
    size_t high = tree->count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(bundle_name(tree, middle), path);
        if (order < 0)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const BundleEntry* entry = low < tree->count && strcmp(bundle_name(tree, low), path) == 0 ? tree->entries + low : NULL;
    return entry;
}

static bool bundle_require(const BundleTree* tree, const char* path, bool executable)
{
    const BundleEntry* entry = bundle_find(tree, path);
    bool valid = entry != NULL && !entry->directory && entry->bytes > 0 && (!executable || entry->mode == 0755);
    if (!valid)
    {
        bundle_error(executable ? "missing regular 0755 executable" : "missing nonempty resource", path);
    }
    return valid;
}

static bool bundle_manifest(const BundleTree* tree, const char* prefix, PerfBuffer* manifest);

static bool bundle_resources(int root, const BundleTree* tree, const BundleIdentity* identity)
{
    static const char* const required[] =
    {
        "head/src/buster/include/stddef.h",
        "head/src/buster/include/stdint.h",
        "head/src/buster/include/stdarg.h",
        "head/build/predefines.h",
        "records/head-configuration",
        "records/head-flags",
        "records/head-target",
        "records/head-link-inputs",
        "corpus/MANIFESTS.sha256",
        "corpus/sqlite/sqlite3.c",
        "corpus/provenance/gnu17-pinned-predefines.txt",
        "corpus/headers/usr/include/stdlib.h",
        "toolchain/hosted-tools.lock",
        "sysroot/usr/include/stdio.h",
        "harness/REVISION",
        "harness/tier1/REVISION",
        "inputs/c-testsuite.REVISION",
        "inputs/c-testsuite/tests/single-exec/00001.c",
        "inputs/sqlite.REVISION",
        "inputs/sqlite/src/main.c"
    };
    static const char* const base[] =
    {
        "base/src/buster/include/stddef.h",
        "base/src/buster/include/stdint.h",
        "base/src/buster/include/stdarg.h",
        "base/build/predefines.h",
        "records/base-configuration",
        "records/base-flags",
        "records/base-target",
        "records/base-link-inputs"
    };
    bool valid = bundle_require(tree, "head/build/compiler", true) && bundle_require(tree, "oracle/bin/oracle", true) && bundle_require(tree, "oracle/bin/loader", true);
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]) && valid; ++i)
    {
        valid = bundle_require(tree, required[i], false);
    }
    if (identity->base)
    {
        valid = valid && bundle_require(tree, "base/build/compiler", true);
        for (size_t i = 0; i < sizeof(base) / sizeof(base[0]) && valid; ++i)
        {
            valid = bundle_require(tree, base[i], false);
        }
    }
    unsigned int placement_files = 0;
    for (size_t i = 0; i < tree->count && valid; ++i)
    {
        const char* name = bundle_name(tree, i);
        if (!identity->base && (strcmp(name, "base") == 0 || strncmp(name, "base/", 5) == 0 || strncmp(name, "records/base-", 13) == 0))
        {
            valid = bundle_error("base resources supplied for a no-base identity", name);
        }
        if (!tree->entries[i].directory && (strncmp(name, "head/build/placements/", 22) == 0 || strncmp(name, "base/build/placements/", 22) == 0))
        {
            placement_files += 1;
        }
    }
    valid = valid && placement_files == (identity->placements != 0 ? 8u : 0u);
    if (!valid)
    {
        bundle_error("unexpected base or placement resources", NULL);
    }
    if (identity->placements != 0)
    {
        static const unsigned int shifts[2][4] =
        {
            {
                0,
                16,
                32,
                48
            },
            {
                0,
                1088,
                2112,
                3136
            }
        };
        for (size_t side = 0; side < 2 && valid; ++side)
        {
            for (size_t i = 0; i < 4 && valid; ++i)
            {
                char path[128];
                snprintf(path, sizeof(path), "%s/build/placements/compiler-%u", side == 0 ? "head" : "base", shifts[identity->placements - 1][i]);
                valid = bundle_require(tree, path, true);
            }
        }
    }
    PerfBuffer revision =
    {
        0
    };
    valid = valid && bundle_read(root, "harness/REVISION", &revision) && revision.size == 41 &&
            memcmp(revision.data, identity->harness, 40) == 0 && revision.data[40] == '\n';
    free(revision.data);
    static const char* const revisions[] =
    {
        "harness/tier1/REVISION",
        "inputs/c-testsuite.REVISION",
        "inputs/sqlite.REVISION"
    };
    for (size_t i = 0; i < sizeof(revisions) / sizeof(revisions[0]) && valid; ++i)
    {
        PerfBuffer pin =
        {
            0
        };
        valid = bundle_read(root, revisions[i], &pin) && pin.size == 41 && pin.data[40] == '\n' && bundle_hex((PerfBytes)
        {
            .data = pin.data,
            .size = 40
        }, 40);
        free(pin.data);
    }
    if (valid)
    {
        const BundleEntry* corpus = bundle_find(tree, "corpus/MANIFESTS.sha256");
        valid = corpus != NULL && strcmp(corpus->digest, identity->corpus) == 0;
        if (!valid)
        {
            bundle_error("corpus manifest differs from identity", NULL);
        }
    }
    static const char* const closures[] =
    {
        "toolchain/",
        "sysroot/"
    };
    for (size_t i = 0; i < sizeof(closures) / sizeof(closures[0]) && valid; ++i)
    {
        PerfBuffer manifest =
        {
            0
        };
        char digest[65];
        const char* expected = i == 0 ? identity->toolchain : identity->sysroot;
        valid = bundle_manifest(tree, closures[i], &manifest) && perf_sha256(perf_buffer_bytes(&manifest), digest) && strcmp(digest, expected) == 0;
        free(manifest.data);
        if (!valid)
        {
            bundle_error("input closure differs from identity", closures[i]);
        }
    }
    if (!valid)
    {
        bundle_error("bundle resource contract failed", NULL);
    }
    return valid;
}

static bool bundle_manifest(const BundleTree* tree, const char* prefix, PerfBuffer* manifest)
{
    bool valid = perf_buffer_append(manifest, perf_literal("buster-zen5-files-v1\n"));
    const size_t prefix_size = strlen(prefix);
    for (size_t i = 0; i < tree->count && valid; ++i)
    {
        const BundleEntry* entry = tree->entries + i;
        const char* name = bundle_name(tree, i);
        if (!entry->directory && strncmp(name, prefix, prefix_size) == 0)
        {
            char line[BUSTER_BUNDLE_PATH_LIMIT + 128];
            const int size = snprintf(line, sizeof(line), "%04o\t%llu\t%s\t%s\n", entry->mode, (unsigned long long)entry->bytes, entry->digest, name + prefix_size);
            valid = size > 0 && (size_t)size < sizeof(line) && perf_buffer_append(manifest, (PerfBytes)
            {
                .data = (const unsigned char*)line,
                .size = (size_t)size
            });
        }
    }
    return valid;
}

static bool bundle_write(int root, const char* path, PerfBytes bytes)
{
    const int descriptor = openat(root, path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
    bool valid = descriptor >= 0 && fchmod(descriptor, 0644) == 0;
    size_t offset = 0;
    while (valid && offset < bytes.size)
    {
        const ssize_t count = write(descriptor, bytes.data + offset, bytes.size - offset);
        if (count > 0)
        {
            offset += (size_t)count;
        }
        else
        {
            valid = count < 0 && errno == EINTR;
        }
    }
    if (descriptor >= 0)
    {
        valid = fsync(descriptor) == 0 && valid;
        valid = close(descriptor) == 0 && valid;
        if (!valid)
        {
            unlinkat(root, path, 0);
        }
    }
    if (!valid)
    {
        bundle_error("cannot create immutable metadata file", path);
    }
    return valid;
}

static bool bundle_tree_command(const char* command, const char* path, const char* expected_path)
{
    const bool seal = strcmp(command, "seal") == 0;
    const int root = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    PerfBuffer expected =
    {
        0
    };
    PerfBuffer identity_bytes =
    {
        0
    };
    PerfBuffer manifest =
    {
        0
    };
    PerfBuffer actual =
    {
        0
    };
    BundleIdentity identity =
    {
        0
    };
    BundleTree tree =
    {
        0
    };
    bool valid = root >= 0 && perf_read_file(expected_path, &expected) && bundle_identity(perf_buffer_bytes(&expected), &identity);
    bool wrote_identity = false;
    if (valid && seal)
    {
        struct stat status;
        valid = fstatat(root, "files.tsv", &status, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT &&
                bundle_write(root, "identity.tsv", perf_buffer_bytes(&expected));
        wrote_identity = valid;
    }
    else if (valid)
    {
        valid = bundle_read(root, "identity.tsv", &identity_bytes) && perf_bytes_equal(perf_buffer_bytes(&identity_bytes), perf_buffer_bytes(&expected));
        if (!valid)
        {
            bundle_error("bundle identity differs from independent expectation", path);
        }
    }
    valid = valid && bundle_scan(root, &tree, true) && bundle_resources(root, &tree, &identity) && bundle_manifest(&tree, "", &manifest);
    if (valid && seal)
    {
        valid = bundle_write(root, "files.tsv", perf_buffer_bytes(&manifest));
    }
    else if (valid)
    {
        valid = bundle_read(root, "files.tsv", &actual) && perf_bytes_equal(perf_buffer_bytes(&actual), perf_buffer_bytes(&manifest));
        if (!valid)
        {
            bundle_error("bundle files, sizes, modes or SHA-256 values differ from manifest", path);
        }
    }
    if (!valid && wrote_identity)
    {
        unlinkat(root, "identity.tsv", 0);
    }
    if (root >= 0)
    {
        valid = close(root) == 0 && valid;
    }
    bundle_free(&tree);
    free(expected.data);
    free(identity_bytes.data);
    free(manifest.data);
    free(actual.data);
    if (!valid)
    {
        bundle_error("bundle was not accepted", path);
    }
    return valid;
}

static bool bundle_tree_digest(const char* path)
{
    const int root = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    BundleTree tree =
    {
        0
    };
    PerfBuffer manifest =
    {
        0
    };
    char digest[65];
    bool valid = root >= 0 && bundle_scan(root, &tree, false) && bundle_manifest(&tree, "", &manifest) && perf_sha256(perf_buffer_bytes(&manifest), digest);
    if (root >= 0)
    {
        valid = close(root) == 0 && valid;
    }
    bundle_free(&tree);
    free(manifest.data);
    if (valid)
    {
        printf("%s\n", digest);
    }
    else
    {
        bundle_error("cannot identify input tree", path);
    }
    return valid;
}

static bool bundle_zero(const unsigned char* bytes, size_t size)
{
    bool zero = true;
    for (size_t i = 0; i < size; ++i)
    {
        zero = zero && bytes[i] == 0;
    }
    return zero;
}

static bool bundle_octal(const unsigned char* bytes, size_t size, uint64_t* value)
{
    uint64_t result = 0;
    size_t offset = 0;
    while (offset < size && bytes[offset] == ' ')
    {
        offset += 1;
    }
    bool valid = offset < size;
    while (offset < size && bytes[offset] >= '0' && bytes[offset] <= '7' && valid)
    {
        valid = result <= (UINT64_MAX - (bytes[offset] - '0')) / 8;
        if (valid)
        {
            result = result * 8 + bytes[offset] - '0';
            offset += 1;
        }
    }
    for (; offset < size && valid; ++offset)
    {
        valid = bytes[offset] == 0 || bytes[offset] == ' ';
    }
    *value = result;
    return valid;
}

static bool bundle_tar_name(const unsigned char header[512], bool directory, char path[BUSTER_BUNDLE_PATH_LIMIT])
{
    const size_t name = strnlen((const char*)header, 100);
    const size_t prefix = strnlen((const char*)header + 345, 155);
    const size_t length = prefix + (prefix != 0 ? 1 : 0) + name;
    bool valid = name > 0 && length < BUSTER_BUNDLE_PATH_LIMIT &&
                 bundle_zero(header + name, 100 - name) && bundle_zero(header + 345 + prefix, 155 - prefix);
    if (valid)
    {
        size_t used = 0;
        if (prefix != 0)
        {
            memcpy(path, header + 345, prefix);
            path[prefix] = '/';
            used = prefix + 1;
        }
        memcpy(path + used, header, name);
        path[length] = 0;
        if (directory && path[length - 1] == '/')
        {
            path[length - 1] = 0;
        }
        valid = bundle_path(path) && (strcmp(path, "bundle") == 0 ? directory : strncmp(path, "bundle/", 7) == 0);
    }
    return valid;
}

static bool bundle_discard(FILE* file, uint64_t length)
{
    unsigned char block[65536];
    while (length != 0)
    {
        const size_t count = length < sizeof(block) ? (size_t)length : sizeof(block);
        if (fread(block, 1, count, file) != count)
        {
            return false;
        }
        length -= count;
    }
    return true;
}

static bool bundle_archive(const char* path, uint64_t stream_bytes)
{
    const bool streaming = path == NULL;
    FILE* file = stdin;
    uint64_t remaining = stream_bytes;
    bool valid = true;
    if (!streaming)
    {
        const int descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        file = descriptor >= 0 ? fdopen(descriptor, "rb") : NULL;
        if (file == NULL && descriptor >= 0)
        {
            close(descriptor);
        }
        struct stat status;
        valid = file != NULL && fstat(fileno(file), &status) == 0 && S_ISREG(status.st_mode) && status.st_size >= 0;
        if (valid)
        {
            remaining = (uint64_t)status.st_size;
        }
    }
    valid = valid && remaining >= 1024 && remaining <= BUSTER_BUNDLE_ARCHIVE_LIMIT && remaining % 512 == 0;
    BundleTree members =
    {
        0
    };
    bool ended = false;
    while (valid && remaining >= 512 && !ended)
    {
        unsigned char header[512];
        valid = fread(header, 1, sizeof(header), file) == sizeof(header);
        remaining -= sizeof(header);
        if (valid && bundle_zero(header, sizeof(header)))
        {
            ended = true;
            valid = remaining >= 512;
            while (valid && remaining >= 512)
            {
                valid = fread(header, 1, sizeof(header), file) == sizeof(header) && bundle_zero(header, sizeof(header));
                remaining -= sizeof(header);
            }
        }
        else if (valid)
        {
            const bool directory = header[156] == '5';
            uint64_t checksum = 0;
            uint64_t size = 0;
            uint64_t mode = 0;
            uint64_t ignored = 0;
            valid = memcmp(header + 257, "ustar\0" "00", 8) == 0 &&
                    (directory || header[156] == '0' || header[156] == 0) &&
                    bundle_zero(header + 157, 100) && bundle_zero(header + 500, 12) &&
                    bundle_octal(header + 148, 8, &checksum) && bundle_octal(header + 100, 8, &mode) && mode <= 0777 &&
                    bundle_octal(header + 108, 8, &ignored) && bundle_octal(header + 116, 8, &ignored) &&
                    bundle_octal(header + 136, 12, &ignored) && bundle_octal(header + 124, 12, &size) &&
                    bundle_octal(header + 329, 8, &ignored) && ignored == 0 && bundle_octal(header + 337, 8, &ignored) && ignored == 0 &&
                    size <= remaining && (!directory || size == 0);
            unsigned int sum = 0;
            for (size_t i = 0; i < sizeof(header); ++i)
            {
                sum += i >= 148 && i < 156 ? ' ' : header[i];
            }
            char name[BUSTER_BUNDLE_PATH_LIMIT] =
            {
                0
            };
            valid = valid && sum == checksum && bundle_tar_name(header, directory, name) && bundle_add(&members, name, directory, size, (unsigned int)mode);
            const uint64_t padded = (size + 511) & ~UINT64_C(511);
            valid = valid && padded <= remaining;
            if (valid)
            {
                // Skip content blocks. The caller checks the archive SHA-256 and verify
                // checks extracted contents. Padding must still contain only zeros.
                const uint64_t complete = size & ~UINT64_C(511);
                valid = streaming ? bundle_discard(file, complete) : fseeko(file, (off_t)complete, SEEK_CUR) == 0;
                if (valid && complete != padded)
                {
                    unsigned char tail[512];
                    const size_t content = (size_t)(size - complete);
                    valid = fread(tail, 1, sizeof(tail), file) == sizeof(tail) && bundle_zero(tail + content, sizeof(tail) - content);
                }
                remaining -= padded;
            }
        }
    }
    valid = valid && ended && remaining == 0 && members.count > 0 && bundle_sort(&members);
    if (valid)
    {
        const BundleEntry* root = bundle_find(&members, "bundle");
        valid = root != NULL && root->directory;
        // Every parent must be an explicit directory member. A later regular file
        // cannot replace an earlier directory implied by a child path.
        for (size_t i = 0; i < members.count && valid; ++i)
        {
            char parent[BUSTER_BUNDLE_PATH_LIMIT];
            memcpy(parent, bundle_name(&members, i), strlen(bundle_name(&members, i)) + 1);
            char* slash = strrchr(parent, '/');
            if (slash != NULL)
            {
                *slash = 0;
                const BundleEntry* entry = bundle_find(&members, parent);
                valid = entry != NULL && entry->directory;
            }
        }
    }
    if (streaming)
    {
        valid = valid && fgetc(file) == EOF && !ferror(file);
    }
    else if (file != NULL)
    {
        valid = fclose(file) == 0 && valid;
    }
    bundle_free(&members);
    if (!valid)
    {
        bundle_error("archive is not a complete, unambiguous regular-file ustar bundle", streaming ? "stdin" : path);
    }
    return valid;
}

int main(int argc, char** argv)
{
    bool valid = false;
    if (argc == 4 && (strcmp(argv[1], "seal") == 0 || strcmp(argv[1], "verify") == 0))
    {
        valid = bundle_tree_command(argv[1], argv[2], argv[3]);
    }
    else if (argc == 3 && strcmp(argv[1], "archive") == 0)
    {
        valid = bundle_archive(argv[2], 0);
    }
    else if (argc == 4 && strcmp(argv[1], "archive") == 0 && strcmp(argv[2], "-") == 0)
    {
        const size_t length = strlen(argv[3]);
        const bool bounded = length > 0 && length <= 11 && strspn(argv[3], "0123456789") == length;
        valid = bundle_archive(NULL, bounded ? strtoull(argv[3], NULL, 10) : 0);
    }
    else if (argc == 3 && strcmp(argv[1], "verify-identity") == 0)
    {
        PerfBuffer bytes =
        {
            0
        };
        BundleIdentity identity =
        {
            0
        };
        valid = perf_read_file(argv[2], &bytes) && bundle_identity(perf_buffer_bytes(&bytes), &identity);
        free(bytes.data);
        if (!valid)
        {
            bundle_error("identity was not accepted", argv[2]);
        }
    }
    else if (argc == 3 && strcmp(argv[1], "tree-digest") == 0)
    {
        valid = bundle_tree_digest(argv[2]);
    }
    else
    {
        fprintf(stderr, "usage: measurement-bundle seal ROOT IDENTITY | verify ROOT EXPECTED_IDENTITY | verify-identity IDENTITY | archive TAR | archive - BYTES | tree-digest ROOT\n");
    }
    return valid ? 0 : 1;
}
