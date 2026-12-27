// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// mold's benchmark suite (#6363, #6366): one gzipped tar archive of 27 GB with a folder for each link.
//
//   fetch-suite [--lock FILE] [--archive FILE] DESTINATION [LINK...]   unpacks the links named, or all, into DESTINATION
//   fetch-suite [--lock FILE] --list                                   prints the links with their sizes
//   fetch-suite --index ARCHIVE|- [URL]                                prints a lock file for an archive
//   fetch-suite --self-test                                            on small archives of its own
//
//   clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/fetch-suite.c -lz -o build/fetch-suite
//
// Without --archive, a local copy, each link is one range request, so a link of 115 MB takes that and not 27 GB. The lock
// file, src/buster/tools/ci/linker-suite.lock, has for each link:
//
//   - where unpacking starts: at a deflate block some MB before the link, by the archive's byte and the bits that the block
//     has in the byte before. The decoder starts there with a history of zeros, so its first bytes are wrong. --index runs
//     such a decoder beside the right one and takes the place only if the two agree over a whole window of 32 KB before
//     the link: from there on they can't differ any more;
//   - how many unpacked bytes lie between that place and the link's first tar header, and where the link ends;
//   - how many files and bytes it has, and a SHA-256 over its sorted entries: type, mode, size, contents' SHA-256 or a symbolic link's target, and path.
//
// A link is unpacked into a folder beside its place that this attempt alone has, compared with that SHA-256 and then
// renamed, so that a stopped or a wrong one never stands as a link, and two attempts don't meet. A file's mode in the
// SHA-256 is the archive's; the unpacked file has it too, with reading and writing for its owner added. An entry of another type than file, folder or symbolic link is refused, and so is a
// path outside the link's folder, a path twice, and a symbolic link that points out of the folder.
//
// The CPU needs the SHA extensions. The archive comes through curl, as fetch-pinned.c's files do: TLS, proxies and
// certificates are its part.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <immintrin.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#define BUSTER_SUITE_WINDOW 32768u
#define BUSTER_SUITE_INPUT_BYTES (1u << 20)
#define BUSTER_SUITE_OUTPUT_BYTES (4u << 20)
// How far apart --index looks for places to start from, and how long a decoder may take until it agrees.
#define BUSTER_SUITE_POINT_DISTANCE (8ull << 20)
#define BUSTER_SUITE_POINT_LIMIT (256ull << 20)
#define BUSTER_SUITE_LINKS 64u
#define BUSTER_SUITE_TRIES 10u

__attribute__((format(printf, 1, 2))) static void suite_error(const char* format, ...)
{
    va_list list;
    va_start(list, format);
    fputs("fetch-suite: ", stderr);
    vfprintf(stderr, format, list);
    fputc('\n', stderr);
    va_end(list);
}

typedef struct SuiteHash SuiteHash;
struct SuiteHash
{
    uint32_t state[8];
    uint64_t bytes;
    uint8_t tail[64];
};

static const uint32_t suite_hash_constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74,
    0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
    0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e,
    0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

// SHA-256's compression (FIPS 180-4) of whole blocks with the SHA extensions, whose rounds take the state as ABEF and CDGH.
__attribute__((target("sha,sse4.1,ssse3"))) static void suite_hash_blocks(uint32_t state[8], const uint8_t* bytes, size_t blocks)
{
    const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bll, 0x0405060700010203ll);
    const __m128i low = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)(const void*)state), 0xb1);
    const __m128i high = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)(const void*)(state + 4)), 0x1b);
    __m128i abef = _mm_alignr_epi8(low, high, 8);
    __m128i cdgh = _mm_blend_epi16(high, low, 0xf0);
    for (size_t b = 0; b < blocks; b += 1)
    {
        const __m128i abef_before = abef;
        const __m128i cdgh_before = cdgh;
        __m128i words[4];
        for (uint32_t i = 0; i < 16; i += 1)
        {
            if (i < 4)
            {
                words[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(const void*)(bytes + b * 64 + i * 16)), swap);
            }
            else
            {
                const __m128i before = _mm_alignr_epi8(words[(i + 3) & 3], words[(i + 2) & 3], 4);
                const __m128i sum = _mm_add_epi32(_mm_sha256msg1_epu32(words[i & 3], words[(i + 1) & 3]), before);
                words[i & 3] = _mm_sha256msg2_epu32(sum, words[(i + 3) & 3]);
            }
            const __m128i keyed = _mm_add_epi32(words[i & 3], _mm_loadu_si128((const __m128i*)(const void*)(suite_hash_constants + i * 4)));
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, keyed);
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(keyed, 0x0e));
        }
        abef = _mm_add_epi32(abef, abef_before);
        cdgh = _mm_add_epi32(cdgh, cdgh_before);
    }
    const __m128i first = _mm_shuffle_epi32(abef, 0x1b);
    const __m128i second = _mm_shuffle_epi32(cdgh, 0xb1);
    _mm_storeu_si128((__m128i*)(void*)state, _mm_blend_epi16(first, second, 0xf0));
    _mm_storeu_si128((__m128i*)(void*)(state + 4), _mm_alignr_epi8(second, first, 8));
}

static void suite_hash_begin(SuiteHash* hash)
{
    *hash = (SuiteHash){ .state = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 } };
}

static void suite_hash_add(SuiteHash* hash, const void* data, size_t size)
{
    const uint8_t* bytes = data;
    const size_t used = hash->bytes % 64;
    hash->bytes += size;
    if (used != 0)
    {
        const size_t taken = size < 64 - used ? size : 64 - used;
        memcpy(hash->tail + used, bytes, taken);
        bytes += taken;
        size -= taken;
        if (used + taken == 64)
        {
            suite_hash_blocks(hash->state, hash->tail, 1);
        }
    }
    suite_hash_blocks(hash->state, bytes, size / 64);
    if (size % 64 != 0)
    {
        memcpy(hash->tail, bytes + size / 64 * 64, size % 64);
    }
}

static void suite_hash_end(SuiteHash* hash, char hex[65])
{
    const uint64_t bits = hash->bytes * 8;
    const size_t used = hash->bytes % 64;
    uint8_t end[128] = { 0x80 };
    const size_t padding = (used < 56 ? 56 : 120) - used;
    for (uint32_t i = 0; i < 8; i += 1)
    {
        end[padding + i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    suite_hash_add(hash, end, padding + 8);
    for (uint32_t i = 0; i < 8; i += 1)
    {
        snprintf(hex + 8 * i, 9, "%08x", hash->state[i]);
    }
}

// One entry of a link, as a line of its SHA-256: "type mode size contents path".
typedef struct SuiteEntry SuiteEntry;
struct SuiteEntry
{
    char* path;
    char* line;
};

typedef struct SuiteEntries SuiteEntries;
struct SuiteEntries
{
    SuiteEntry* entries;
    size_t count;
    size_t capacity;
    uint64_t files;
    uint64_t bytes;
};

static void suite_entries_clear(SuiteEntries* entries)
{
    for (size_t i = 0; i < entries->count; i += 1)
    {
        free(entries->entries[i].path);
        free(entries->entries[i].line);
    }
    free(entries->entries);
    *entries = (SuiteEntries){ 0 };
}

static int suite_compare_entries(const void* a, const void* b)
{
    return strcmp(((const SuiteEntry*)a)->path, ((const SuiteEntry*)b)->path);
}

// The SHA-256 of a link's entries in the order of their paths, or false for a path that is there twice.
static bool suite_entries_hash(SuiteEntries* entries, char hex[65])
{
    SuiteHash hash;
    bool result = entries->count != 0;
    suite_hash_begin(&hash);
    if (entries->count != 0)
    {
        qsort(entries->entries, entries->count, sizeof(entries->entries[0]), suite_compare_entries);
    }
    for (size_t i = 0; result && i < entries->count; i += 1)
    {
        result = i == 0 || strcmp(entries->entries[i].path, entries->entries[i - 1].path) != 0;
        if (!result)
        {
            suite_error("%s is in the archive twice", entries->entries[i].path);
        }
        suite_hash_add(&hash, entries->entries[i].line, strlen(entries->entries[i].line));
    }
    suite_hash_end(&hash, hex);
    return result;
}

// A tar archive's unpacked bytes, read as they come. A link's entries are the ones below bench/LINK/.
typedef struct SuiteTar SuiteTar;
struct SuiteTar
{
    // The folder that `link` is unpacked into, or 0 to read the entries alone.
    const char* folder;
    char link[NAME_MAX + 1];
    // Called at the first header of each link and after its last entry, and may be 0.
    bool (*changed)(void* context, SuiteTar* tar, const char* link);
    void* context;
    SuiteEntries entries;
    uint64_t offset;
    // Where the entry being read begins: at its own header, or at that of the long name before it, if there is one.
    uint64_t entry;
    bool in_entry;
    uint8_t header[512];
    size_t header_size;
    // The file being read: what is left of it and its padding, its descriptor if it is written, its hash and its line's
    // beginning.
    uint64_t left;
    uint64_t padding;
    int file;
    SuiteHash hash;
    char path[PATH_MAX];
    uint32_t mode;
    uint64_t size;
    // The long name or link target that the entries before the next one give it.
    char* long_text;
    size_t long_size;
    char long_name[PATH_MAX];
    char long_target[PATH_MAX];
    bool in_file;
    bool ended;
    bool failed;
};

static uint64_t suite_tar_number(const uint8_t* field, size_t size)
{
    uint64_t result = 0;
    if ((field[0] & 0x80) != 0)
    {
        // GNU's numbers in base 256.
        for (size_t i = 1; i < size; i += 1)
        {
            result = result << 8 | field[i];
        }
    }
    else
    {
        for (size_t i = 0; i < size && field[i] != 0; i += 1)
        {
            result = field[i] >= '0' && field[i] <= '7' ? result << 3 | (uint64_t)(field[i] - '0') : result;
        }
    }
    return result;
}

// Whether a path stays below the folder that it starts in: relative, and without a part that is "." or ".." or empty.
static bool suite_path_inside(const char* path)
{
    bool result = path[0] != 0 && path[0] != '/' && strchr(path, '\n') == 0;
    for (const char* part = path; result && part != 0;)
    {
        const char* slash = strchr(part, '/');
        const size_t length = slash != 0 ? (size_t)(slash - part) : strlen(part);
        result = length != 0 && !(length == 1 && part[0] == '.') && !(length == 2 && part[0] == '.' && part[1] == '.');
        part = slash != 0 ? slash + 1 : 0;
    }
    return result;
}

// Whether the target of a symbolic link at `path` stays in the link's folder, by the text of both.
static bool suite_target_inside(const char* path, const char* target)
{
    int64_t depth = 0;
    for (const char* at = path; *at != 0; at += 1)
    {
        depth += *at == '/' ? 1 : 0;
    }
    bool result = target[0] != 0 && target[0] != '/' && strchr(target, '\n') == 0;
    for (const char* part = target; result && part != 0;)
    {
        const char* slash = strchr(part, '/');
        const size_t length = slash != 0 ? (size_t)(slash - part) : strlen(part);
        const bool up = length == 2 && part[0] == '.' && part[1] == '.';
        depth += up ? -1 : length == 0 || (length == 1 && part[0] == '.') ? 0 : 1;
        result = depth >= 0;
        part = slash != 0 ? slash + 1 : 0;
    }
    return result;
}

// Makes the folders that lead to `path` below `folder`, without following a symbolic link on the way.
static bool suite_make_parents(const char* folder, const char* path)
{
    char part[2 * PATH_MAX];
    bool result = true;
    const size_t base = strlen(folder) + 1;
    snprintf(part, sizeof(part), "%s/%s", folder, path);
    for (char* slash = strchr(part + base, '/'); result && slash != 0; slash = strchr(slash + 1, '/'))
    {
        struct stat status;
        *slash = 0;
        result = mkdir(part, 0755) == 0 || (errno == EEXIST && lstat(part, &status) == 0 && S_ISDIR(status.st_mode));
        *slash = '/';
    }
    return result;
}

static bool suite_add_entry(SuiteTar* tar, char type, const char* contents)
{
    SuiteEntries* entries = &tar->entries;
    if (entries->count == entries->capacity)
    {
        const size_t capacity = entries->capacity != 0 ? entries->capacity * 2 : 256;
        SuiteEntry* grown = realloc(entries->entries, capacity * sizeof(SuiteEntry));
        entries->entries = grown != 0 ? grown : entries->entries;
        entries->capacity = grown != 0 ? capacity : entries->capacity;
    }
    SuiteEntry entry = { .path = strdup(tar->path) };
    const bool made = asprintf(&entry.line, "%c %04o %llu %s %s\n", type, tar->mode, (unsigned long long)tar->size, contents, tar->path) > 0;
    const bool result = entries->count < entries->capacity && entry.path != 0 && made;
    if (result)
    {
        entries->entries[entries->count] = entry;
        entries->count += 1;
        entries->files += type == 'f' ? 1 : 0;
        entries->bytes += tar->size;
    }
    return result;
}

static bool suite_tar_end_file(SuiteTar* tar)
{
    char hex[65];
    suite_hash_end(&tar->hash, hex);
    bool result = suite_add_entry(tar, 'f', hex);
    if (tar->file >= 0)
    {
        result = fchmod(tar->file, tar->mode | 0600) == 0 && result;
        result = close(tar->file) == 0 && result;
        tar->file = -1;
    }
    tar->in_file = false;
    return result;
}

// Takes one header, and starts what it says: a file whose bytes follow, or a folder or a symbolic link, which have none.
static bool suite_tar_header(SuiteTar* tar)
{
    const uint8_t* header = tar->header;
    char name[PATH_MAX];
    char target[PATH_MAX];
    bool empty = true;
    uint64_t sum = 0;
    for (size_t i = 0; i < 512; i += 1)
    {
        empty = empty && header[i] == 0;
        sum += i >= 148 && i < 156 ? ' ' : header[i];
    }
    const char type = (char)header[156];
    const bool long_entry = type == 'L' || type == 'K';
    const uint64_t size = suite_tar_number(header + 124, 12);
    const char* prefix = memcmp(header + 257, "ustar\0", 6) == 0 && header[345] != 0 ? (const char*)header + 345 : "";
    snprintf(name, sizeof(name), "%.155s%s%.100s", prefix, prefix[0] != 0 ? "/" : "", (const char*)header);
    snprintf(target, sizeof(target), "%.100s", (const char*)header + 157);
    if (!long_entry && tar->long_name[0] != 0)
    {
        memcpy(name, tar->long_name, sizeof(name));
        tar->long_name[0] = 0;
    }
    if (!long_entry && tar->long_target[0] != 0)
    {
        memcpy(target, tar->long_target, sizeof(target));
        tar->long_target[0] = 0;
    }
    bool result = empty || sum == suite_tar_number(header + 148, 8);
    if (!result)
    {
        suite_error("no tar header at unpacked byte %llu", (unsigned long long)(tar->offset - 512));
    }
    tar->ended = empty;
    tar->entry = tar->in_entry ? tar->entry : tar->offset - 512;
    tar->in_entry = long_entry;
    if (result && !empty && long_entry)
    {
        result = size < PATH_MAX;
        tar->long_text = type == 'L' ? tar->long_name : tar->long_target;
        tar->long_size = 0;
        memset(tar->long_text, 0, PATH_MAX);
        tar->left = size;
        tar->padding = (512 - size % 512) % 512;
    }
    else
    {
        // "bench/LINK/path", or something that is in no link.
        char* first = !empty ? strchr(name, '/') : 0;
        char* second = first != 0 ? strchr(first + 1, '/') : 0;
        char link[NAME_MAX + 1] = { 0 };
        if (result && second != 0)
        {
            result = (size_t)(second - first - 1) < sizeof(link);
            memcpy(link, first + 1, result ? (size_t)(second - first - 1) : 0);
        }
        if (result && strcmp(link, tar->link) != 0)
        {
            result = tar->changed == 0 || tar->changed(tar->context, tar, link);
            snprintf(tar->link, sizeof(tar->link), "%s", link);
        }
        tar->left = empty || type == '5' || type == '2' ? 0 : size;
        tar->padding = (512 - tar->left % 512) % 512;
        const bool folder = type == '5';
        size_t length = second != 0 ? strlen(second + 1) : 0;
        while (length != 0 && second[length] == '/' && folder)
        {
            second[length] = 0;
            length -= 1;
        }
        if (result && link[0] != 0 && !tar->ended && !(folder && length == 0))
        {
            tar->mode = (uint32_t)suite_tar_number(header + 100, 8) & 0777;
            tar->size = type == '0' || type == 0 ? size : 0;
            snprintf(tar->path, sizeof(tar->path), "%s", second + 1);
            const bool known = type == '0' || type == 0 || type == '2' || folder;
            const bool inside = suite_path_inside(tar->path) && (type != '2' || suite_target_inside(tar->path, target));
            char path[2 * PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", tar->folder != 0 ? tar->folder : "", tar->path);
            result = known && inside && (tar->folder == 0 || suite_make_parents(tar->folder, tar->path));
            if (!known || !inside)
            {
                suite_error("%s: %s", name, !known ? "neither a file, a folder nor a symbolic link" : "leaves its link's folder");
            }
            else if (folder)
            {
                struct stat status;
                result = result && (tar->folder == 0 || mkdir(path, 0755) == 0 || (errno == EEXIST && lstat(path, &status) == 0 && S_ISDIR(status.st_mode)));
                result = result && suite_add_entry(tar, 'd', "-");
            }
            else if (type == '2')
            {
                result = result && (tar->folder == 0 || symlink(target, path) == 0);
                result = result && suite_add_entry(tar, 'l', target);
            }
            else
            {
                tar->in_file = true;
                suite_hash_begin(&tar->hash);
                if (tar->folder != 0 && result)
                {
                    tar->file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
                    result = tar->file >= 0;
                }
                result = result && (tar->left != 0 || suite_tar_end_file(tar));
            }
            if (!result && known && inside)
            {
                suite_error("%s: %s", path, strerror(errno));
            }
        }
    }
    return result;
}

static void suite_tar_add(SuiteTar* tar, const uint8_t* bytes, size_t size)
{
    while (size != 0 && !tar->failed && !tar->ended)
    {
        size_t taken = 0;
        if (tar->left != 0)
        {
            taken = size < tar->left ? size : (size_t)tar->left;
            tar->left -= taken;
            if (tar->long_text != 0)
            {
                memcpy(tar->long_text + tar->long_size, bytes, taken);
                tar->long_size += taken;
                tar->long_text = tar->left != 0 ? tar->long_text : 0;
            }
            else if (tar->in_file)
            {
                suite_hash_add(&tar->hash, bytes, taken);
                for (size_t written = 0; tar->file >= 0 && !tar->failed && written < taken;)
                {
                    const ssize_t now = write(tar->file, bytes + written, taken - written);
                    tar->failed = now <= 0 && errno != EINTR;
                    written += now > 0 ? (size_t)now : 0;
                }
                if (tar->failed)
                {
                    suite_error("%s: %s", tar->path, strerror(errno));
                }
                tar->failed = tar->failed || (tar->left == 0 && !suite_tar_end_file(tar));
            }
        }
        else if (tar->padding != 0)
        {
            taken = size < tar->padding ? size : (size_t)tar->padding;
            tar->padding -= taken;
        }
        else
        {
            taken = size < 512 - tar->header_size ? size : 512 - tar->header_size;
            memcpy(tar->header + tar->header_size, bytes, taken);
            tar->header_size += taken;
        }
        tar->offset += taken;
        bytes += taken;
        size -= taken;
        if (tar->header_size == 512)
        {
            tar->header_size = 0;
            tar->failed = !suite_tar_header(tar);
        }
    }
}

// Where one link is in the archive: a line of the lock file.
typedef struct SuiteLink SuiteLink;
struct SuiteLink
{
    char name[NAME_MAX + 1];
    // The archive's byte that unpacking starts at, how many bits of the byte before it belong to that block, how many
    // unpacked bytes lie before the link's first header, and the archive's byte that the link has ended before.
    uint64_t begin;
    uint32_t bits;
    uint64_t skip;
    uint64_t end;
    uint64_t files;
    uint64_t bytes;
    char hash[65];
};

typedef struct SuiteLock SuiteLock;
struct SuiteLock
{
    char url[1024];
    uint64_t size;
    SuiteLink links[BUSTER_SUITE_LINKS];
    size_t count;
};

static bool suite_read_lock(const char* path, SuiteLock* lock)
{
    FILE* file = fopen(path, "r");
    char line[2048];
    bool result = file != 0;
    *lock = (SuiteLock){ 0 };
    while (result && fgets(line, sizeof(line), file) != 0)
    {
        unsigned long long number[5] = { 0 };
        SuiteLink* link = &lock->links[lock->count < BUSTER_SUITE_LINKS ? lock->count : 0];
        if (strncmp(line, "archive ", 8) == 0)
        {
            result = sscanf(line, "archive %1023s %llu", lock->url, &number[0]) == 2;
            lock->size = number[0];
        }
        else if (strncmp(line, "link ", 5) == 0)
        {
            result = lock->count < BUSTER_SUITE_LINKS && sscanf(line, "link %255s %llu %u %llu %llu %llu %llu %64s", link->name, &number[0], &link->bits, &number[1], &number[2], &number[3],
                                                         &number[4], link->hash) == 8 &&
                     link->bits < 8 && strlen(link->hash) == 64 && strchr(link->name, '/') == 0 && link->name[0] != '.' && number[0] != 0 && number[0] < number[2];
            link->begin = number[0];
            link->skip = number[1];
            link->end = number[2];
            link->files = number[3];
            link->bytes = number[4];
            for (size_t i = 0; result && i < lock->count; i += 1)
            {
                result = strcmp(lock->links[i].name, link->name) != 0;
            }
            lock->count += result ? 1 : 0;
        }
        else
        {
            result = line[0] == '#' || line[0] == '\n';
        }
    }
    result = result && lock->count != 0 && lock->size != 0;
    for (size_t i = 0; result && i < lock->count; i += 1)
    {
        result = lock->links[i].end <= lock->size;
    }
    if (file != 0)
    {
        fclose(file);
    }
    if (!result)
    {
        suite_error("%s: %s", path, file == 0 ? strerror(errno) : "not a lock file");
    }
    return result;
}

// The archive's bytes from `at` to `end`: a local file's, or those that curl gets, which starts again where it stopped.
// `size` is the whole archive's. `refused` is set by an answer that isn't the range asked for, which no retry mends.
typedef struct SuiteSource SuiteSource;
struct SuiteSource
{
    const char* url;
    int file;
    uint64_t at;
    uint64_t end;
    uint64_t size;
    pid_t curl;
    int pipe;
    uint32_t tries;
    bool refused;
};

static void suite_source_stop(SuiteSource* source)
{
    if (source->curl > 0)
    {
        close(source->pipe);
        kill(source->curl, SIGTERM);
        waitpid(source->curl, 0, 0);
        source->curl = 0;
    }
}

// Reads one line of curl's headers into `line`, without its end: whether there was a whole one.
static bool suite_source_line(const SuiteSource* source, char* line, size_t size)
{
    size_t length = 0;
    char byte = 0;
    bool more = true;
    while (more)
    {
        more = read(source->pipe, &byte, 1) == 1;
        if (more && byte != '\n' && length + 1 < size)
        {
            line[length] = byte;
            length += 1;
        }
        more = more && byte != '\n';
    }
    length -= length != 0 && line[length - 1] == '\r' ? 1 : 0;
    line[length] = 0;
    return byte == '\n';
}

// Reads the headers before the body: whether the body is the range asked for, of an archive of the right size. A server that
// takes no ranges answers 200 with the whole archive, whose first bytes would stand for the link's. Redirections come with
// headers of their own, before the answer's.
static bool suite_source_headers(SuiteSource* source)
{
    char line[4096];
    unsigned status = 0;
    bool ranged = false;
    bool complete = true;
    while (complete && (status == 0 || (status >= 300 && status < 400) || status < 200))
    {
        status = 0;
        ranged = false;
        complete = suite_source_line(source, line, sizeof(line)) && sscanf(line, "HTTP/%*s %u", &status) == 1;
        while (complete && line[0] != 0)
        {
            complete = suite_source_line(source, line, sizeof(line));
            unsigned long long range[3];
            if (strncasecmp(line, "content-range:", 14) == 0)
            {
                ranged = sscanf(line + 14, " bytes %llu-%llu/%llu", &range[0], &range[1], &range[2]) == 3 && range[0] == source->at && range[1] == source->end - 1 &&
                         range[2] == source->size;
            }
        }
    }
    // An error's answer has no body, by curl's -f, and is tried again.
    if (complete && status < 400 && (status != 206 || !ranged))
    {
        suite_error("%s: status %u and not the bytes %llu to %llu of %llu", source->url, status, (unsigned long long)source->at, (unsigned long long)(source->end - 1),
                    (unsigned long long)source->size);
        source->refused = true;
    }
    return complete && status == 206 && ranged;
}

static bool suite_source_start(SuiteSource* source)
{
    int ends[2];
    bool result = pipe2(ends, O_CLOEXEC) == 0;
    if (result)
    {
        char range[64];
        snprintf(range, sizeof(range), "%llu-%llu", (unsigned long long)source->at, (unsigned long long)(source->end - 1));
        source->curl = fork();
        if (source->curl == 0)
        {
            dup2(ends[1], STDOUT_FILENO);
            execlp("curl", "curl", "-sS", "-f", "-L", "-i", "--suppress-connect-headers", "--connect-timeout", "30", "--speed-limit", "1000", "--speed-time", "60", "-r", range, source->url, (char*)0);
            _exit(127);
        }
        close(ends[1]);
        source->pipe = ends[0];
        result = source->curl > 0;
        if (!result)
        {
            close(ends[0]);
        }
        result = result && suite_source_headers(source);
    }
    return result;
}

// Reads up to `size` bytes, 0 at the end or where no more can be had.
static size_t suite_source_read(SuiteSource* source, uint8_t* bytes, size_t size)
{
    const uint64_t left = source->end - source->at;
    const size_t wanted = left < size ? (size_t)left : size;
    ssize_t got = 0;
    while (got <= 0 && wanted != 0 && source->tries < BUSTER_SUITE_TRIES && !source->refused)
    {
        if (source->file >= 0)
        {
            got = pread(source->file, bytes, wanted, (off_t)source->at);
            source->tries = got <= 0 ? BUSTER_SUITE_TRIES : 0;
        }
        else
        {
            if (source->curl <= 0 && source->tries != 0)
            {
                sleep(source->tries);
            }
            got = source->curl > 0 || suite_source_start(source) ? read(source->pipe, bytes, wanted) : 0;
            if (got <= 0)
            {
                suite_source_stop(source);
                source->tries += 1;
            }
            else
            {
                source->tries = 0;
            }
        }
    }
    source->at += got > 0 ? (uint64_t)got : 0;
    return got > 0 ? (size_t)got : 0;
}

static int suite_remove_entry(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)status;
    (void)kind;
    (void)walk;
    return remove(path);
}

static bool suite_remove_tree(const char* path)
{
    struct stat status;
    return lstat(path, &status) != 0 || nftw(path, suite_remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
}

// Starts a decoder of raw deflate data at a block that has `bits` bits in the byte `before`, with a history of zeros.
static bool suite_inflate_begin(z_stream* stream, uint32_t bits, uint8_t before)
{
    static const uint8_t zeros[BUSTER_SUITE_WINDOW];
    *stream = (z_stream){ 0 };
    bool result = inflateInit2(stream, -15) == Z_OK;
    result = result && inflateSetDictionary(stream, zeros, sizeof(zeros)) == Z_OK;
    return result && (bits == 0 || inflatePrime(stream, (int)bits, before >> (8 - bits)) == Z_OK);
}

// The link's own part of the archive is over: there is nothing more to unpack.
static bool suite_fetch_changed(void* context, SuiteTar* tar, const char* link)
{
    const SuiteLink* wanted = context;
    tar->ended = strcmp(tar->link, wanted->name) == 0;
    return tar->ended || strcmp(link, wanted->name) == 0;
}

// Unpacks one link into `destination`, whose folder of the link's name must not be there.
static bool suite_fetch(const SuiteLock* lock, const SuiteLink* link, const char* archive, const char* destination)
{
    char place[PATH_MAX];
    char partial[PATH_MAX];
    struct stat status;
    // One byte earlier, for the block's first bits.
    SuiteSource source = { .url = lock->url, .file = -1, .at = link->begin - 1, .end = link->end, .size = lock->size };
    bool result = (size_t)snprintf(place, sizeof(place), "%s/%s", destination, link->name) < sizeof(place) &&
                  (size_t)snprintf(partial, sizeof(partial), "%s/.%s.XXXXXX", destination, link->name) < sizeof(partial);
    if (!result)
    {
        suite_error("%.80s...: too long a path", destination);
    }
    else if (lstat(place, &status) == 0)
    {
        suite_error("%s is there already", place);
        result = false;
    }
    if (result && archive != 0)
    {
        source.file = open(archive, O_RDONLY | O_CLOEXEC);
        result = source.file >= 0 && fstat(source.file, &status) == 0 && (uint64_t)status.st_size == lock->size;
        if (!result)
        {
            suite_error("%s: not the archive of %llu bytes", archive, (unsigned long long)lock->size);
        }
    }
    uint8_t* input = malloc(BUSTER_SUITE_INPUT_BYTES);
    uint8_t* output = malloc(BUSTER_SUITE_OUTPUT_BYTES);
    SuiteTar* tar = calloc(1, sizeof(SuiteTar));
    // This attempt's own folder, which nothing else writes or removes. One that a killed attempt left stays there.
    const bool own = result && input != 0 && output != 0 && tar != 0 && mkdtemp(partial) != 0;
    if (result && !own)
    {
        suite_error("%s: %s", partial, strerror(errno));
    }
    result = own && chmod(partial, 0755) == 0;
    z_stream stream = { 0 };
    uint8_t before = 0;
    result = result && suite_source_read(&source, &before, 1) == 1 && suite_inflate_begin(&stream, link->bits, before);
    if (result)
    {
        *tar = (SuiteTar){ .folder = partial, .changed = suite_fetch_changed, .context = (void*)(uintptr_t)link, .file = -1 };
        uint64_t skip = link->skip;
        int state = Z_OK;
        while (state == Z_OK && !tar->ended && !tar->failed)
        {
            if (stream.avail_in == 0)
            {
                stream.next_in = input;
                stream.avail_in = (uInt)suite_source_read(&source, input, BUSTER_SUITE_INPUT_BYTES);
            }
            stream.next_out = output;
            stream.avail_out = BUSTER_SUITE_OUTPUT_BYTES;
            state = stream.avail_in != 0 ? inflate(&stream, Z_NO_FLUSH) : Z_BUF_ERROR;
            const size_t made = BUSTER_SUITE_OUTPUT_BYTES - stream.avail_out;
            const size_t skipped = made < skip ? made : (size_t)skip;
            skip -= skipped;
            suite_tar_add(tar, output + skipped, made - skipped);
        }
        // The link is whole once the header after it has come, another link's or the archive's end. Then its totals and its
        // SHA-256 have to be the lock file's.
        char hash[65] = { 0 };
        const SuiteEntries* entries = &tar->entries;
        const bool unpacked = !tar->failed && suite_entries_hash(&tar->entries, hash);
        const bool ended = unpacked && tar->ended && !tar->in_file;
        const bool counted = ended && entries->files == link->files && entries->bytes == link->bytes;
        result = counted && strcmp(hash, link->hash) == 0;
        if (ended && !counted)
        {
            suite_error("%s: %llu files of %llu bytes, and the lock file says %llu of %llu", link->name, (unsigned long long)entries->files, (unsigned long long)entries->bytes,
                        (unsigned long long)link->files, (unsigned long long)link->bytes);
        }
        else if (!result)
        {
            suite_error("%s: %s", link->name, ended ? "its SHA-256 isn't the lock file's" : unpacked ? "ends too early" : "can't be unpacked");
        }
        // Another attempt's link that has come meanwhile is as right as this one, and stays.
        if (result && renameat2(AT_FDCWD, partial, AT_FDCWD, place, RENAME_NOREPLACE) != 0)
        {
            suite_error("%s: %s", place, errno == EEXIST ? "is there already" : strerror(errno));
            result = false;
        }
        if (tar->file >= 0)
        {
            close(tar->file);
        }
        suite_entries_clear(&tar->entries);
    }
    inflateEnd(&stream);
    suite_source_stop(&source);
    if (source.file >= 0)
    {
        close(source.file);
    }
    if (own && !result)
    {
        suite_remove_tree(partial);
    }
    free(tar);
    free(output);
    free(input);
    return result;
}

// A place that unpacking can start at: once `right` bytes are unpacked, a decoder from there gives the right ones.
typedef struct SuitePoint SuitePoint;
struct SuitePoint
{
    uint64_t begin;
    uint32_t bits;
    uint64_t start;
    uint64_t right;
};

typedef struct SuiteIndex SuiteIndex;
struct SuiteIndex
{
    SuiteLock* lock;
    SuitePoint* points;
    size_t point_count;
    size_t point_capacity;
    // How much of the archive is read, counted after each piece that is unpacked.
    uint64_t consumed;
    bool failed;
};

static bool suite_index_add_point(SuiteIndex* index, SuitePoint point)
{
    if (index->point_count == index->point_capacity)
    {
        const size_t capacity = index->point_capacity != 0 ? index->point_capacity * 2 : 1024;
        SuitePoint* grown = realloc(index->points, capacity * sizeof(SuitePoint));
        index->points = grown != 0 ? grown : index->points;
        index->point_capacity = grown != 0 ? capacity : index->point_capacity;
    }
    const bool result = index->point_count < index->point_capacity;
    if (result)
    {
        index->points[index->point_count] = point;
        index->point_count += 1;
    }
    return result;
}

static bool suite_index_changed(void* context, SuiteTar* tar, const char* link)
{
    SuiteIndex* index = context;
    SuiteLock* lock = index->lock;
    bool result = true;
    if (tar->link[0] != 0)
    {
        SuiteLink* ended = &lock->links[lock->count - 1];
        ended->files = tar->entries.files;
        ended->bytes = tar->entries.bytes;
        result = suite_entries_hash(&tar->entries, ended->hash);
        // The archive's byte after the piece that this header is in, set when that is unpacked.
        ended->end = 0;
        // A folder without a response file isn't a link: the archive has one with its scripts. The entries are in the order
        // of their paths now.
        const SuiteEntry response = { .path = (char*)(uintptr_t)"rsp" };
        const bool is_link = tar->entries.count != 0 && bsearch(&response, tar->entries.entries, tar->entries.count, sizeof(SuiteEntry), suite_compare_entries) != 0;
        lock->count -= is_link ? 0 : 1;
        suite_entries_clear(&tar->entries);
    }
    if (link[0] != 0)
    {
        for (size_t i = 0; i < lock->count; i += 1)
        {
            if (strcmp(lock->links[i].name, link) == 0)
            {
                suite_error("%s is in two parts of the archive", link);
                result = false;
            }
        }
        const uint64_t header = tar->entry;
        const SuitePoint* best = 0;
        for (size_t i = 0; i < index->point_count; i += 1)
        {
            best = index->points[i].right <= header ? &index->points[i] : best;
        }
        result = result && best != 0 && lock->count < BUSTER_SUITE_LINKS;
        if (result)
        {
            SuiteLink* begun = &lock->links[lock->count];
            snprintf(begun->name, sizeof(begun->name), "%s", link);
            begun->begin = best->begin;
            begun->bits = best->bits;
            begun->skip = header - best->start;
            begun->end = UINT64_MAX;
            lock->count += 1;
        }
        else
        {
            suite_error("%s: no place to start before it", link);
        }
    }
    return result;
}

// Reads a whole archive from `file` and finds its links, their hashes and the places to start from.
static bool suite_index(FILE* file, SuiteLock* lock)
{
    uint8_t* input = malloc(BUSTER_SUITE_INPUT_BYTES);
    uint8_t* output = malloc(BUSTER_SUITE_OUTPUT_BYTES);
    uint8_t* second = malloc(BUSTER_SUITE_OUTPUT_BYTES);
    SuiteTar* tar = calloc(1, sizeof(SuiteTar));
    SuiteIndex index = { .lock = lock };
    z_stream stream = { 0 };
    z_stream shadow = { 0 };
    SuitePoint point = { 0 };
    bool shadowed = false;
    uint64_t wrong_until = 0;
    uint64_t unpacked = 0;
    uint64_t next_point = 0;
    uint64_t printed = 0;
    int state = Z_OK;
    bool result = input != 0 && output != 0 && second != 0 && tar != 0 && inflateInit2(&stream, 31) == Z_OK;
    if (result)
    {
        *tar = (SuiteTar){ .changed = suite_index_changed, .context = &index, .file = -1 };
    }
    while (result && state == Z_OK)
    {
        if (stream.avail_in == 0)
        {
            stream.next_in = input;
            stream.avail_in = (uInt)fread(input, 1, BUSTER_SUITE_INPUT_BYTES, file);
        }
        const uint8_t* from = stream.next_in;
        const uInt had = stream.avail_in;
        stream.next_out = output;
        stream.avail_out = BUSTER_SUITE_OUTPUT_BYTES;
        state = had != 0 ? inflate(&stream, Z_BLOCK) : Z_BUF_ERROR;
        const uInt taken = had - stream.avail_in;
        const size_t made = BUSTER_SUITE_OUTPUT_BYTES - stream.avail_out;
        index.consumed += taken;
        if (shadowed)
        {
            shadow.next_in = (Bytef*)(uintptr_t)from;
            shadow.avail_in = taken;
            shadow.next_out = second;
            shadow.avail_out = (uInt)made;
            const int shadow_state = taken != 0 || made != 0 ? inflate(&shadow, Z_BLOCK) : Z_OK;
            const bool same_size = (shadow_state == Z_OK || shadow_state == Z_BUF_ERROR || shadow_state == Z_STREAM_END) && shadow.avail_out == 0;
            for (size_t i = made; same_size && i != 0; i -= 1)
            {
                if (output[i - 1] != second[i - 1])
                {
                    wrong_until = unpacked + i;
                    i = 1;
                }
            }
            const bool agrees = same_size && unpacked + made >= wrong_until + BUSTER_SUITE_WINDOW && unpacked + made >= point.start + BUSTER_SUITE_WINDOW;
            if (agrees)
            {
                point.right = wrong_until + BUSTER_SUITE_WINDOW;
                result = suite_index_add_point(&index, point);
            }
            if (agrees || !same_size || unpacked + made > point.start + BUSTER_SUITE_POINT_LIMIT)
            {
                inflateEnd(&shadow);
                shadowed = false;
            }
        }
        // The archive's first block has nothing before it: a decoder from there is right at once.
        if (index.point_count == 0 && unpacked + made == 0 && state == Z_OK && (stream.data_type & 128) != 0)
        {
            result = suite_index_add_point(&index, (SuitePoint){ .begin = index.consumed });
        }
        const size_t links = lock->count;
        suite_tar_add(tar, output, made);
        unpacked += made;
        for (size_t i = 0; i < links; i += 1)
        {
            lock->links[i].end = lock->links[i].end == 0 ? index.consumed : lock->links[i].end;
        }
        result = result && !tar->failed;
        // At the end of a block, with the bits that are left of its last byte.
        if (result && state == Z_OK && !shadowed && unpacked >= next_point && (stream.data_type & 128) != 0 && (stream.data_type & 64) == 0 && taken != 0)
        {
            const uint32_t bits = (uint32_t)stream.data_type & 7;
            shadowed = suite_inflate_begin(&shadow, bits, stream.next_in[-1]);
            point = (SuitePoint){ .begin = index.consumed, .bits = bits, .start = unpacked };
            wrong_until = unpacked;
            next_point = unpacked + BUSTER_SUITE_POINT_DISTANCE;
            result = shadowed;
        }
        if (index.consumed >= printed + (1ull << 30))
        {
            printed = index.consumed;
            fprintf(stderr, "fetch-suite: %.1f GB read, %.1f GB unpacked, %zu links\n", (double)index.consumed / 1e9, (double)unpacked / 1e9, lock->count);
        }
    }
    // The tar's end marker closes the last link.
    result = result && state == Z_STREAM_END && tar->ended && lock->count != 0;
    for (size_t i = 0; i < lock->count; i += 1)
    {
        lock->links[i].end = lock->links[i].end == 0 || lock->links[i].end == UINT64_MAX ? index.consumed : lock->links[i].end;
    }
    lock->size = index.consumed;
    if (!result)
    {
        suite_error("the archive can't be read past byte %llu", (unsigned long long)index.consumed);
    }
    if (shadowed)
    {
        inflateEnd(&shadow);
    }
    inflateEnd(&stream);
    if (tar != 0)
    {
        suite_entries_clear(&tar->entries);
    }
    free(index.points);
    free(tar);
    free(second);
    free(output);
    free(input);
    return result;
}

static void suite_print_lock(const SuiteLock* lock, FILE* out)
{
    fprintf(out, "# mold's benchmark suite, for src/buster/tools/ci/fetch-suite.c, which made this file (--index) and says what it means.\n");
    fprintf(out, "# archive URL bytes\n# link name begin bits skip end files bytes sha256\n");
    fprintf(out, "archive %s %llu\n", lock->url, (unsigned long long)lock->size);
    for (size_t i = 0; i < lock->count; i += 1)
    {
        const SuiteLink* link = &lock->links[i];
        fprintf(out, "link %s %llu %u %llu %llu %llu %llu %s\n", link->name, (unsigned long long)link->begin, link->bits, (unsigned long long)link->skip, (unsigned long long)link->end,
                (unsigned long long)link->files, (unsigned long long)link->bytes, link->hash);
    }
}

// The self-test's archives: a tar of made-up entries, gzipped as the suite's is, with a flush every so often.
typedef struct SuiteMade SuiteMade;
struct SuiteMade
{
    uint8_t* bytes;
    size_t size;
    size_t capacity;
};

static void suite_make_bytes(SuiteMade* made, const void* bytes, size_t size)
{
    if (made->size + size > made->capacity)
    {
        made->capacity = (made->size + size) * 2;
        made->bytes = realloc(made->bytes, made->capacity);
    }
    if (made->bytes == 0)
    {
        abort();
    }
    memcpy(made->bytes + made->size, bytes, size);
    made->size += size;
}

static void suite_make_entry(SuiteMade* made, char type, const char* path, const char* target, const uint8_t* bytes, size_t size)
{
    static const uint8_t zeros[512];
    const size_t length = strlen(path);
    if (length > 100)
    {
        suite_make_entry(made, 'L', "././@LongLink", "", (const uint8_t*)path, length + 1);
    }
    char header[512] = { 0 };
    memcpy(header, path, length < 100 ? length : 100);
    snprintf(header + 100, 8, "%07o", type == '5' ? 0755u : 0644u);
    snprintf(header + 124, 12, "%011llo", (unsigned long long)size);
    memcpy(header + 148, "        ", 8);
    header[156] = type;
    snprintf(header + 157, 100, "%s", target);
    memcpy(header + 257, "ustar  ", 7);
    uint32_t sum = 0;
    for (size_t i = 0; i < 512; i += 1)
    {
        sum += (uint8_t)header[i];
    }
    snprintf(header + 148, 8, "%06o", sum);
    suite_make_bytes(made, header, 512);
    if (size != 0)
    {
        suite_make_bytes(made, bytes, size);
        suite_make_bytes(made, zeros, (512 - size % 512) % 512);
    }
}

// Writes `tar` gzipped to `path`, in blocks of all sizes.
static bool suite_write_gzip(const char* path, const SuiteMade* tar)
{
    z_stream stream = { 0 };
    const size_t capacity = tar->size + tar->size / 8 + (1u << 20);
    uint8_t* output = malloc(capacity);
    bool result = output != 0 && deflateInit2(&stream, 6, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) == Z_OK;
    stream.next_out = output;
    stream.avail_out = (uInt)capacity;
    for (size_t at = 0; result && at < tar->size;)
    {
        const size_t piece = tar->size - at < 700001 ? tar->size - at : 700001;
        stream.next_in = tar->bytes + at;
        stream.avail_in = (uInt)piece;
        at += piece;
        result = deflate(&stream, at == tar->size ? Z_FINISH : Z_SYNC_FLUSH) != Z_STREAM_ERROR;
    }
    FILE* file = result ? fopen(path, "w") : 0;
    result = file != 0 && fwrite(output, 1, stream.total_out, file) == stream.total_out;
    result = file != 0 && fclose(file) == 0 && result;
    deflateEnd(&stream);
    free(output);
    return result;
}

static bool suite_index_file(const char* path, SuiteLock* lock)
{
    FILE* file = fopen(path, "r");
    *lock = (SuiteLock){ .url = "https://fixture.invalid/bench.tar.gz" };
    const bool result = file != 0 && suite_index(file, lock);
    if (file != 0)
    {
        fclose(file);
    }
    return result;
}

static uint32_t suite_test_failures;
static uint32_t suite_test_checks;

static void suite_expect(bool right, const char* what)
{
    suite_test_checks += 1;
    if (!right)
    {
        suite_test_failures += 1;
        printf("  fetch-suite: %s\n", what);
    }
}

// What the self-test's server does with a request for a range.
typedef enum SuiteServerWay
{
    SUITE_SERVER_RIGHT,
    // Closes the connection in the middle of the first answer.
    SUITE_SERVER_BREAKS,
    // Sends the whole file with status 200.
    SUITE_SERVER_WHOLE,
    // Says that the file has another size.
    SUITE_SERVER_OTHER,
    SUITE_SERVER_WAYS,
} SuiteServerWay;

static void suite_send(int connection, const uint8_t* bytes, size_t size)
{
    ssize_t sent = 1;
    for (size_t at = 0; at < size && sent > 0; at += (size_t)sent)
    {
        sent = write(connection, bytes + at, size - at);
        sent = sent > 0 ? sent : 0;
    }
}

// Answers one request at a time for the file `bytes`, until it is killed.
_Noreturn static void suite_serve(int listener, SuiteServerWay way, const uint8_t* bytes, size_t size)
{
    for (uint32_t served = 0;; served += 1)
    {
        const int connection = accept(listener, 0, 0);
        char request[8192];
        size_t length = 0;
        ssize_t got = 1;
        request[0] = 0;
        while (connection >= 0 && got > 0 && length + 1 < sizeof(request) && strstr(request, "\r\n\r\n") == 0)
        {
            got = read(connection, request + length, sizeof(request) - 1 - length);
            length += got > 0 ? (size_t)got : 0;
            request[length] = 0;
        }
        const char* range = strcasestr(request, "\r\nrange: bytes=");
        unsigned long long first = 0;
        unsigned long long last = 0;
        if (range != 0 && sscanf(range + 15, "%llu-%llu", &first, &last) == 2 && first <= last && last < size)
        {
            const bool whole = way == SUITE_SERVER_WHOLE;
            const size_t left = whole ? size : (size_t)(last + 1 - first);
            char headers[512];
            const int header_length = whole ? snprintf(headers, sizeof(headers), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", size) :
                                              snprintf(headers, sizeof(headers), "HTTP/1.1 206 Partial Content\r\nContent-Length: %zu\r\nContent-Range: bytes %llu-%llu/%zu\r\nConnection: close\r\n\r\n",
                                                       left, first, last, size + (way == SUITE_SERVER_OTHER ? 1 : 0));
            suite_send(connection, (const uint8_t*)headers, (size_t)header_length);
            suite_send(connection, bytes + (whole ? 0 : first), way == SUITE_SERVER_BREAKS && served == 0 ? left / 2 : left);
        }
        if (connection >= 0)
        {
            close(connection);
        }
    }
}

// Fetches `link` by HTTP from a server on this machine that behaves in `way`.
static bool suite_fetch_served(const SuiteLock* lock, const SuiteLink* link, SuiteServerWay way, const uint8_t* bytes, const char* destination)
{
    const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t address_size = sizeof(address);
    bool result = listener >= 0 && bind(listener, (const struct sockaddr*)&address, sizeof(address)) == 0 && listen(listener, 8) == 0 &&
                  getsockname(listener, (struct sockaddr*)&address, &address_size) == 0;
    const pid_t server = result ? fork() : -1;
    if (server == 0)
    {
        suite_serve(listener, way, bytes, lock->size);
    }
    SuiteLock* served = malloc(sizeof(SuiteLock));
    result = server > 0 && served != 0;
    if (result)
    {
        *served = *lock;
        snprintf(served->url, sizeof(served->url), "http://127.0.0.1:%u/bench.tar.gz", (unsigned)ntohs(address.sin_port));
        result = suite_fetch(served, link, 0, destination);
    }
    if (server > 0)
    {
        kill(server, SIGKILL);
        waitpid(server, 0, 0);
    }
    if (listener >= 0)
    {
        close(listener);
    }
    free(served);
    return result;
}

// How many hidden entries `directory` has: folders of attempts that didn't end.
static uint32_t suite_count_hidden(const char* directory)
{
    DIR* folder = opendir(directory);
    uint32_t result = 0;
    const struct dirent* entry = folder != 0 ? readdir(folder) : 0;
    while (entry != 0)
    {
        result += entry->d_name[0] == '.' && strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 ? 1 : 0;
        entry = readdir(folder);
    }
    if (folder != 0)
    {
        closedir(folder);
    }
    return result;
}

// Whether the lock file `text` is taken.
static bool suite_test_lock(const char* path, const char* text)
{
    SuiteLock* lock = malloc(sizeof(SuiteLock));
    FILE* file = fopen(path, "w");
    bool result = lock != 0 && file != 0 && fputs(text, file) >= 0;
    result = file != 0 && fclose(file) == 0 && result && suite_read_lock(path, lock);
    free(lock);
    return result;
}

static int suite_self_test(void)
{
    char directory[] = "/tmp/fetch-suite-XXXXXX";
    bool ready = mkdtemp(directory) != 0;
    char archive[PATH_MAX];
    char broken[PATH_MAX];
    snprintf(archive, sizeof(archive), "%s/bench.tar.gz", directory);
    snprintf(broken, sizeof(broken), "%s/broken.tar.gz", directory);
    // Bytes that compress as text does: words of a small vocabulary, so that a block refers to the ones before it.
    const size_t text_size = 48u << 20;
    uint8_t* text = malloc(text_size);
    uint64_t random = 88172645463325252ull;
    for (size_t i = 0; text != 0 && i + 8 <= text_size; i += 8)
    {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        const uint64_t word = (random % 2048) * 0x9e3779b97f4a7c15ull;
        memcpy(text + i, &word, 8);
    }
    char hash[65];
    SuiteHash empty;
    suite_hash_begin(&empty);
    suite_hash_add(&empty, "abc", 3);
    suite_hash_end(&empty, hash);
    suite_expect(strcmp(hash, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "SHA-256 of abc");
    suite_hash_begin(&empty);
    for (uint32_t i = 0; i < 1000; i += 1)
    {
        suite_hash_add(&empty, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1 + i % 100);
    }
    suite_hash_end(&empty, hash);
    // What Python's hashlib gives for the same 50,500 letters.
    suite_expect(strcmp(hash, "116fcf271fbe643837054addd37dc50a2384d06e46fff16dd36be2ecb3b24f5b") == 0, "SHA-256 in uneven pieces");
    char long_path[200];
    memset(long_path, 'n', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = 0;
    memcpy(long_path, "bench/second/", 13);
    SuiteMade tar = { 0 };
    const uint8_t end[1024] = { 0 };
    ready = ready && text != 0;
    if (ready)
    {
        suite_make_entry(&tar, '5', "bench/", "", 0, 0);
        suite_make_entry(&tar, '5', "bench/first/", "", 0, 0);
        suite_make_entry(&tar, '0', "bench/first/rsp", "", text + 5, 1000);
        suite_make_entry(&tar, '0', "bench/first/deep/er/a.o", "", text + 77, 9u << 20);
        suite_make_entry(&tar, '2', "bench/first/deep/link", "../rsp", 0, 0);
        suite_make_entry(&tar, '0', "bench/README", "", text, 20u << 20);
        suite_make_entry(&tar, '0', long_path, "", text + 4096, (18u << 20) + 13);
        suite_make_entry(&tar, '0', "bench/second/empty", "", 0, 0);
        suite_make_entry(&tar, '0', "bench/second/rsp", "", text, 10);
        suite_make_entry(&tar, '0', "bench/scripts/run.sh", "", text, 10);
        suite_make_entry(&tar, '0', "bench/third/rsp", "", text, 512);
        suite_make_bytes(&tar, end, sizeof(end));
        ready = suite_write_gzip(archive, &tar);
    }
    suite_expect(ready, "make an archive");
    SuiteLock lock;
    const bool indexed = ready && suite_index_file(archive, &lock);
    suite_expect(indexed && lock.count == 3 && lock.links[0].files == 2 && lock.links[1].files == 3 && lock.links[2].files == 1 && strcmp(lock.links[2].name, "third") == 0,
                 "index three links and no other folder");
    suite_expect(indexed && lock.links[0].skip < 1024 && lock.links[1].begin > lock.links[0].end, "a link starts in the middle of the archive");
    for (size_t i = 0; indexed && i < lock.count; i += 1)
    {
        suite_expect(suite_fetch(&lock, &lock.links[i], archive, directory), "a link by its own part of the archive is what the whole has");
    }
    if (indexed)
    {
        char path[PATH_MAX];
        char target[64] = { 0 };
        struct stat status;
        snprintf(path, sizeof(path), "%s/first/deep/er/a.o", directory);
        FILE* file = fopen(path, "r");
        uint8_t* read_back = malloc(9u << 20);
        suite_expect(file != 0 && read_back != 0 && fread(read_back, 1, 9u << 20, file) == 9u << 20 && memcmp(read_back, text + 77, 9u << 20) == 0, "a file's contents");
        if (file != 0)
        {
            fclose(file);
        }
        free(read_back);
        snprintf(path, sizeof(path), "%s/first/deep/link", directory);
        suite_expect(readlink(path, target, sizeof(target) - 1) == 6 && strcmp(target, "../rsp") == 0, "a symbolic link");
        snprintf(path, sizeof(path), "%s/%s", directory, long_path + 6);
        suite_expect(stat(path, &status) == 0 && status.st_size == (18u << 20) + 13, "a long name");
        fflush(stdout);
        suite_expect(!suite_fetch(&lock, &lock.links[0], archive, directory), "a link that is there is left alone");
        // A changed byte in the link's part.
        uint8_t* whole = malloc(lock.size);
        file = fopen(archive, "r");
        bool changed = whole != 0 && file != 0 && fread(whole, 1, lock.size, file) == lock.size;
        if (file != 0)
        {
            fclose(file);
        }
        const size_t at = (size_t)(lock.links[1].end - 100000);
        file = changed ? fopen(broken, "w") : 0;
        if (file != 0)
        {
            whole[at] ^= 0x10;
            changed = fwrite(whole, 1, lock.size, file) == lock.size;
            changed = fclose(file) == 0 && changed;
            whole[at] ^= 0x10;
        }
        snprintf(path, sizeof(path), "%s/second", directory);
        const bool removed = suite_remove_tree(path);
        suite_expect(changed && file != 0 && removed && !suite_fetch(&lock, &lock.links[1], broken, directory) && lstat(path, &status) != 0, "a changed byte is refused and leaves no link");
        SuiteLink wrong = lock.links[1];
        wrong.hash[7] = wrong.hash[7] == '0' ? '1' : '0';
        suite_expect(!suite_fetch(&lock, &wrong, archive, directory), "another SHA-256 is refused");
        wrong = lock.links[1];
        wrong.files += 1;
        suite_expect(!suite_fetch(&lock, &wrong, archive, directory), "another number of files is refused");
        wrong = lock.links[1];
        wrong.bytes -= 1;
        suite_expect(!suite_fetch(&lock, &wrong, archive, directory), "another number of bytes is refused");
        // The range ends in a file, and then before the archive's last block, where every file is whole.
        wrong = lock.links[1];
        wrong.end -= 100000;
        suite_expect(!suite_fetch(&lock, &wrong, archive, directory), "a link that ends in a file is refused");
        SuiteMade cut = tar;
        cut.size -= sizeof(end);
        snprintf(path, sizeof(path), "%s/third", directory);
        SuiteLock cut_lock = lock;
        struct stat cut_status = { 0 };
        const bool made_cut = suite_remove_tree(path) && suite_write_gzip(broken, &cut) && stat(broken, &cut_status) == 0;
        cut_lock.size = (uint64_t)cut_status.st_size;
        SuiteLink last = lock.links[2];
        last.end = last.end < cut_lock.size ? last.end : cut_lock.size;
        suite_expect(made_cut && !suite_fetch(&cut_lock, &last, broken, directory) && lstat(path, &status) != 0, "an archive that ends after the last file is refused");
        snprintf(path, sizeof(path), "%s/second", directory);
        suite_expect(suite_count_hidden(directory) == 0, "nothing half unpacked is left");
        // By HTTP, from a server on this machine.
        static const char* const ways[SUITE_SERVER_WAYS] = {
            [SUITE_SERVER_RIGHT] = "a range by HTTP",
            [SUITE_SERVER_BREAKS] = "a connection that breaks is taken up where it stopped",
            [SUITE_SERVER_WHOLE] = "a server that takes no ranges is refused",
            [SUITE_SERVER_OTHER] = "an archive of another size is refused",
        };
        setenv("no_proxy", "127.0.0.1", 1);
        for (uint32_t way = 0; changed && way < SUITE_SERVER_WAYS; way += 1)
        {
            const bool fetched = suite_fetch_served(&lock, &lock.links[1], (SuiteServerWay)way, whole, directory);
            const bool there = lstat(path, &status) == 0;
            suite_expect(fetched == (way < SUITE_SERVER_WHOLE) && there == fetched && suite_remove_tree(path), ways[way]);
        }
        free(whole);
        // Two attempts at once, beside what a killed one left: one of them makes the link, and the other changes nothing.
        char left[PATH_MAX];
        snprintf(left, sizeof(left), "%s/.second.killed", directory);
        const bool made = mkdir(left, 0755) == 0;
        fflush(stdout);
        pid_t attempts[2];
        uint32_t succeeded = 0;
        for (uint32_t i = 0; i < 2; i += 1)
        {
            attempts[i] = fork();
            if (attempts[i] == 0)
            {
                _exit(suite_fetch(&lock, &lock.links[1], archive, directory) ? 0 : 1);
            }
        }
        for (uint32_t i = 0; i < 2; i += 1)
        {
            int ended = 1;
            succeeded += attempts[i] > 0 && waitpid(attempts[i], &ended, 0) == attempts[i] && ended == 0 ? 1 : 0;
        }
        snprintf(path, sizeof(path), "%s/%s", directory, long_path + 6);
        suite_expect(succeeded == 1 && stat(path, &status) == 0 && status.st_size == (18u << 20) + 13, "one of two attempts at once makes the link");
        suite_expect(made && lstat(left, &status) == 0 && suite_count_hidden(directory) == 1, "an attempt removes its own folder and no other's");
        rmdir(left);
        char* deep = malloc(PATH_MAX + 1);
        memset(deep, 'd', PATH_MAX);
        deep[PATH_MAX] = 0;
        suite_expect(!suite_fetch(&lock, &lock.links[0], archive, deep), "too long a path is refused");
        free(deep);
    }
#define BUSTER_SUITE_TEST_HASH "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define BUSTER_SUITE_TEST_LINK(name, end) "link " name " 10 0 0 " end " 1 1 " BUSTER_SUITE_TEST_HASH "\n"
    suite_expect(suite_test_lock(broken, "archive https://fixture.invalid/a 100\n" BUSTER_SUITE_TEST_LINK("a", "50") BUSTER_SUITE_TEST_LINK("b", "100")), "a lock file");
    suite_expect(!suite_test_lock(broken, "archive https://fixture.invalid/a 100\n" BUSTER_SUITE_TEST_LINK("a", "50") BUSTER_SUITE_TEST_LINK("a", "100")), "a link twice is refused");
    suite_expect(!suite_test_lock(broken, "archive https://fixture.invalid/a 100\n" BUSTER_SUITE_TEST_LINK("a", "101")), "a link past the archive's end is refused");
    // Entries that a link must not have.
    static const struct
    {
        char type;
        const char* path;
        const char* target;
        const char* what;
    } refused[] = {
        { '0', "bench/bad/../../escape", "", "a path out of the folder" },
        { '0', "bench/bad//absolute", "", "a path with an empty part" },
        { '2', "bench/bad/link", "../outside", "a symbolic link out of the folder" },
        { '2', "bench/bad/link", "/etc/passwd", "an absolute symbolic link" },
        { '1', "bench/bad/hard", "bench/bad/one", "a hard link" },
        { '3', "bench/bad/device", "", "a device" },
        { '0', "bench/bad/one", "", "a path twice" },
    };
    for (size_t i = 0; ready && i < sizeof(refused) / sizeof(refused[0]); i += 1)
    {
        SuiteMade bad = { 0 };
        SuiteLock bad_lock;
        suite_make_entry(&bad, '0', "bench/README", "", text, 12u << 20);
        suite_make_entry(&bad, '0', "bench/bad/one", "", text, 100);
        suite_make_entry(&bad, '0', "bench/bad/rsp", "", text, 100);
        suite_make_entry(&bad, refused[i].type, refused[i].path, refused[i].target, 0, 0);
        suite_make_entry(&bad, '0', "bench/good/two", "", text, 100);
        suite_make_bytes(&bad, end, sizeof(end));
        suite_expect(suite_write_gzip(broken, &bad) && !suite_index_file(broken, &bad_lock), refused[i].what);
        free(bad.bytes);
    }
    suite_remove_tree(directory);
    free(tar.bytes);
    free(text);
    printf("fetch-suite: %u checks, %u failures\n", suite_test_checks, suite_test_failures);
    return suite_test_failures == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    const char* lock_path = "src/buster/tools/ci/linker-suite.lock";
    const char* archive = 0;
    const char* index = 0;
    const char* destination = 0;
    bool list = false;
    bool self_test = false;
    bool valid = true;
    char* names[BUSTER_SUITE_LINKS + 1];
    size_t name_count = 0;
    for (int i = 1; valid && i < argc; i += 1)
    {
        const bool has_value = i + 1 < argc;
        if (strcmp(argv[i], "--lock") == 0 && has_value)
        {
            lock_path = argv[++i];
        }
        else if (strcmp(argv[i], "--archive") == 0 && has_value)
        {
            archive = argv[++i];
        }
        else if (strcmp(argv[i], "--index") == 0 && has_value)
        {
            index = argv[++i];
        }
        else if (strcmp(argv[i], "--list") == 0)
        {
            list = true;
        }
        else if (strcmp(argv[i], "--self-test") == 0)
        {
            self_test = true;
        }
        else if (argv[i][0] != '-' && destination == 0)
        {
            destination = argv[i];
        }
        else
        {
            valid = argv[i][0] != '-' && name_count < BUSTER_SUITE_LINKS;
            names[name_count] = argv[i];
            name_count += valid ? 1 : 0;
        }
    }
    int result = 1;
    SuiteLock* lock = calloc(1, sizeof(SuiteLock));
    signal(SIGPIPE, SIG_IGN);
    if (!valid || lock == 0 || (destination == 0 && index == 0 && !list && !self_test))
    {
        fputs("usage: fetch-suite [--lock FILE] [--archive FILE] DESTINATION [LINK...]\n"
              "       fetch-suite [--lock FILE] --list\n"
              "       fetch-suite --index ARCHIVE|- [URL]\n"
              "       fetch-suite --self-test\n", stderr);
        result = 2;
    }
    else if (__builtin_cpu_supports("sha") == 0)
    {
        suite_error("this CPU has no SHA extensions");
    }
    else if (self_test)
    {
        result = suite_self_test();
    }
    else if (index != 0)
    {
        FILE* file = strcmp(index, "-") == 0 ? stdin : fopen(index, "r");
        snprintf(lock->url, sizeof(lock->url), "%s", destination != 0 ? destination : "https://zenodo.org/records/21882261/files/bench.tar.gz");
        if (file != 0 && suite_index(file, lock))
        {
            suite_print_lock(lock, stdout);
            result = 0;
        }
    }
    else if (suite_read_lock(lock_path, lock))
    {
        result = 0;
        for (size_t i = 0; list && i < lock->count; i += 1)
        {
            printf("%-24s %8.1f MB to fetch %8.2f GiB unpacked %8llu files\n", lock->links[i].name, (double)(lock->links[i].end - lock->links[i].begin) / 1e6,
                   (double)lock->links[i].bytes / (1 << 30), (unsigned long long)lock->links[i].files);
        }
        for (size_t n = 0; !list && n < (name_count != 0 ? name_count : lock->count); n += 1)
        {
            const SuiteLink* link = name_count != 0 ? 0 : &lock->links[n];
            for (size_t i = 0; name_count != 0 && i < lock->count; i += 1)
            {
                link = strcmp(lock->links[i].name, names[n]) == 0 ? &lock->links[i] : link;
            }
            if (link == 0)
            {
                suite_error("no link %s in %s", names[n], lock_path);
            }
            const bool made = link != 0 && (mkdir(destination, 0755) == 0 || errno == EEXIST) && suite_fetch(lock, link, archive, destination);
            result = made ? result : 1;
            if (made)
            {
                printf("%s/%s: %llu files, %.2f GiB\n", destination, link->name, (unsigned long long)link->files, (double)link->bytes / (1 << 30));
                fflush(stdout);
            }
        }
    }
    free(lock);
    return result;
}
