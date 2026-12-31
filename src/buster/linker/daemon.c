// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Persistent in-memory linker daemon and client helpers for buster-ld.
// Included inside app/ld.c after linker/driver.c and linker/response.c.

#include <buster/linker/daemon.h>
#include <buster/linker/daemon_internal.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/os.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <buster/linker/response.h>
#include <buster/linker/write.h>
#include <buster/linker/options.h>
#include <buster/linker/resolve.h>
#include <buster/linker/unwind.h>
#include <buster/linker/converted.h>
#include <buster/linker/debug.h>
#include <buster/linker/convert.h>
#include <buster/linker/literals.h>
#include <buster/linker/icf.h>
#include <buster/linker/driver.h>
#include <buster/linker/wire.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <x86intrin.h>

#define BUSTER_LD_MAX_ARGC 131072u
#define BUSTER_LD_FILE_CACHE_BYTES (2ull << 30)
#define BUSTER_LD_FILE_CACHE_MAX_ENTRIES 16384u
// The links a daemon keeps by default, least recently used first out; --entries sets another count, up to the maximum
// (#5397). A suite of many small executables wants one for each: on the 9700X, a sweep of 220 small links took 100 ms
// a pass with 16 entries and 31 ms warm with 256. Entries are also evicted, least recently used first, while their
// arenas have written more than BUSTER_LD_LINK_LRU_BYTES together (DaemonLinkEntry.bytes; an entry held 0.9 MB for an
// empty C program, 3.8 MB for sqlite3's shell and 4.3 MB for raddbg), and while the process's address space is past
// BUSTER_LD_LINK_LRU_ADDRESS: each entry keeps its arenas' reservations, 64 GiB for the resolution's (app/ld.c),
// 64 GiB for each of its lanes and 80 GiB for the link's; with a 1 TiB resolution arena, the 9700X's 149th entry's
// reservations failed. The link just made or patched always stays.
#define BUSTER_LD_LINK_LRU_CAPACITY 256u

#ifndef BUSTER_LD_LINK_LRU_BYTES
#define BUSTER_LD_LINK_LRU_BYTES (512ull << 20)
#endif

#ifndef BUSTER_LD_LINK_LRU_ADDRESS
#define BUSTER_LD_LINK_LRU_ADDRESS (96ull << 40)
#endif

#define BUSTER_LD_MAX_PATCH_OBJECTS 16u
#define BUSTER_LD_MAX_LANES 64u
#define BUSTER_LD_POOL_SLOTS 16u
#define BUSTER_LD_POOL_MAX_BYTES (256ull << 20)
#define BUSTER_LD_READ_TILE_BYTES (64ull << 10)
#define BUSTER_LD_READ_TILE_PAGES 16u
#define BUSTER_LD_HASH_FAST_THRESHOLD (1ull << 20)
#define BUSTER_LD_OVERLAY_MAX_DIRTY_BYTES (4ull << 20)
#define BUSTER_LD_MAX_SPARSE_DIRTY_PAGES 256u
#define BUSTER_LD_DEBUG_TILE_BYTES (256ull << 10)
#define BUSTER_LD_STAT_PARALLEL_THRESHOLD 16u
#define BUSTER_DAEMON_RCMP_MODE_L2_SPARSE 0u
#define BUSTER_DAEMON_RCMP_MODE_READ_ONLY 1u
#define BUSTER_DAEMON_RCMP_MODE_SHIFTED_TILES 2u
#define BUSTER_DAEMON_FLOW_STAT 100u
#define BUSTER_DAEMON_FLOW_READ_CMP 101u
#define BUSTER_DAEMON_FLOW_CMP_RANGES 102u
#define BUSTER_DAEMON_FLOW_PATCH_ATOMS 103u
#define BUSTER_DAEMON_FLOW_PATCH_DEBUG 104u
#define BUSTER_DAEMON_FLOW_HASH_CHUNKS 105u

// What a request says of its client.
typedef struct DaemonClient DaemonClient;
struct DaemonClient
{
    // Each with a NUL after it.
    String8 strings[DAEMON_CLIENT_STRINGS];
    uint64_t device;
    uint64_t inode;
    uint32_t mask;
};

static bool daemon_read_exact(int fd, void* dst, size_t len)
{
    uint8_t* out = dst;
    size_t got = 0;
    bool ok = true;
    while (ok && got < len)
    {
        const ssize_t n = read(fd, out + got, len - got);
        if (n > 0)
        {
            got += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool daemon_write_exact(int fd, const void* src, size_t len, bool is_socket)
{
    const uint8_t* in = src;
    size_t sent = 0;
    bool ok = true;
    while (ok && sent < len)
    {
        const ssize_t n = is_socket ? send(fd, in + sent, len - sent, MSG_NOSIGNAL) : write(fd, in + sent, len - sent);
        if (n > 0)
        {
            sent += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static int daemon_connect_socket(const char* socket_path)
{
    int result = -1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        const size_t path_len = strlen(socket_path);
        struct sockaddr_un addr = { 0 };
        if (path_len < sizeof(addr.sun_path))
        {
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = AF_UNIX;
                memcpy(addr.sun_path, socket_path, path_len + 1);
                const socklen_t addr_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + path_len + 1);
                int rc = -1;
                do
                {
                    rc = connect(fd, (const struct sockaddr*)&addr, addr_len);
                }
                while (rc < 0 && errno == EINTR);
                if (rc == 0)
                {
                    result = fd;
                }
                else
                {
                    close(fd);
                }
            }
        }
    }
    return result;
}

// Writes a string of a request at `cursor`: where the next one starts.
static size_t daemon_wire_put(uint8_t* wire, size_t cursor, const char* text)
{
    const uint32_t length = (uint32_t)strlen(text);
    memcpy(wire + cursor, &length, sizeof(length));
    memcpy(wire + cursor + sizeof(length), text, (size_t)length + 1);
    return cursor + sizeof(length) + length + 1;
}

// Reads the string of a request at `cursor`, which moves to the next one: false, with the cursor as it was, for one that
// doesn't end in the payload with its NUL.
static bool daemon_wire_take(uint8_t* payload, size_t bytes, size_t* cursor, String8* out)
{
    uint32_t length = 0;
    bool result = *cursor + sizeof(length) <= bytes;
    if (result)
    {
        memcpy(&length, payload + *cursor, sizeof(length));
        const size_t begin = *cursor + sizeof(length);
        result = begin + (size_t)length + 1 <= bytes && payload[begin + length] == 0;
        if (result)
        {
            *out = (String8){ .pointer = (char*)(payload + begin), .length = length };
            *cursor = begin + length + 1;
        }
    }
    return result;
}

bool buster_ld_client_request(const char* socket_path, DaemonRequestKind kind, int argc, char** argv, int* out_exit)
{
    bool handled = false;
    *out_exit = 1;
    const int fd = daemon_connect_socket(socket_path);
    if (fd >= 0)
    {
        char cwd_buf[PATH_MAX];
        const char* cwd = getcwd(cwd_buf, sizeof(cwd_buf));
        const char* const run_path = getenv("LD_RUN_PATH");
        const char* const library_path = getenv("LD_LIBRARY_PATH");
        const char* const strings[DAEMON_CLIENT_STRINGS] = {
            [DAEMON_CLIENT_DIRECTORY] = cwd != 0 ? cwd : "",
            [DAEMON_CLIENT_RUN_PATH] = run_path != 0 ? run_path : "",
            [DAEMON_CLIENT_LIBRARY_PATH] = library_path != 0 ? library_path : "",
        };
        uint64_t total_payload = 0;
        for (uint32_t s = 0; s < DAEMON_CLIENT_STRINGS; s += 1)
        {
            total_payload += 4ull + strlen(strings[s]) + 1ull;
        }
        const uint32_t u_argc = argc > 0 ? (uint32_t)argc : 0u;
        // A client whose working directory has no path, as a deleted one, links by itself.
        struct stat directory = { 0 };
        const bool placed = cwd != 0 && stat(".", &directory) == 0;
        bool valid = (placed || kind != DAEMON_REQ_LINK) && u_argc <= BUSTER_LD_MAX_ARGC && total_payload <= BUSTER_LD_MAX_PAYLOAD;
        for (uint32_t i = 0; valid && i < u_argc; i += 1)
        {
            const size_t alen = strlen(argv[i]);
            total_payload += 4ull + alen + 1ull;
            if (total_payload > BUSTER_LD_MAX_PAYLOAD)
            {
                valid = false;
            }
        }
        if (valid)
        {
            const size_t total_wire = sizeof(DaemonWireRequest) + (size_t)total_payload;
            uint8_t* wire = malloc(total_wire);
            if (wire != 0)
            {
                // A process reads its umask by setting it.
                const mode_t mask = umask(0);
                umask(mask);
                const DaemonWireRequest hdr = {
                    .magic = BUSTER_LD_MAGIC,
                    .kind = (uint32_t)kind,
                    .argc = u_argc,
                    .payload_bytes = (uint32_t)total_payload,
                    .mask = (uint32_t)mask,
                    .device = (uint64_t)directory.st_dev,
                    .inode = (uint64_t)directory.st_ino,
                };
                memcpy(wire, &hdr, sizeof(hdr));
                size_t cursor = sizeof(hdr);
                for (uint32_t s = 0; s < DAEMON_CLIENT_STRINGS; s += 1)
                {
                    cursor = daemon_wire_put(wire, cursor, strings[s]);
                }
                for (uint32_t i = 0; i < u_argc; i += 1)
                {
                    cursor = daemon_wire_put(wire, cursor, argv[i]);
                }
                if (daemon_write_exact(fd, wire, total_wire, true))
                {
                    DaemonWireResponse resp = { 0 };
                    if (daemon_read_exact(fd, &resp, sizeof(resp)) && resp.magic == BUSTER_LD_MAGIC && resp.stderr_bytes <= BUSTER_LD_MAX_PAYLOAD)
                    {
                        bool err_ok = true;
                        if (resp.stderr_bytes != 0)
                        {
                            uint8_t* err_buf = malloc(resp.stderr_bytes);
                            if (err_buf != 0)
                            {
                                err_ok = daemon_read_exact(fd, err_buf, resp.stderr_bytes);
                                if (err_ok)
                                {
                                    daemon_write_exact(STDERR_FILENO, err_buf, resp.stderr_bytes, false);
                                }
                                free(err_buf);
                            }
                            else
                            {
                                err_ok = false;
                            }
                        }
                        if (err_ok)
                        {
                            *out_exit = resp.exit_code;
                            handled = true;
                        }
                    }
                }
                free(wire);
            }
        }
        close(fd);
    }
    return handled;
}

// ---------------------------------------------------------------------------------------------------------------------
// Thread-safe mapped file cache & warm buffer pool
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonFileEntry DaemonFileEntry;
struct DaemonFileEntry
{
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    uint64_t capacity;
    ForeignFileTimes times;
    uint8_t* bytes;
    uint8_t* tile_hashes;
    uint32_t tile_hash_count;
    uint32_t pin_count;
    bool retired;
    uint64_t generation;
    // The last full link that took its bytes (DaemonFileCache.link).
    uint64_t link;
    DaemonFileEntry* hash_next;
    DaemonFileEntry* lru_prev;
    DaemonFileEntry* lru_next;
};

typedef struct DaemonPoolBuffer DaemonPoolBuffer;
struct DaemonPoolBuffer
{
    uint8_t* bytes;
    uint64_t capacity;
};

typedef struct DaemonFileCache DaemonFileCache;
struct DaemonFileCache
{
    pthread_mutex_t mutex;
    DaemonFileEntry** buckets;
    uint32_t bucket_count;
    DaemonFileEntry* lru_head;
    DaemonFileEntry* lru_tail;
    DaemonFileEntry* retired_head;
    uint32_t entry_count;
    uint64_t total_bytes;
    uint64_t generation;
    // The full links made so far, and the number of the one being made, or 0: its files' bytes are pinned only once it's done.
    uint64_t links;
    uint64_t link;
    DaemonPoolBuffer pool[BUSTER_LD_POOL_SLOTS];
    uint32_t pool_count;
    uint64_t pool_bytes;
};

static bool daemon_same_times(ForeignFileTimes a, ForeignFileTimes b)
{
    return a.modified == b.modified && a.changed == b.changed;
}

// Whether a file's times, which were `read` when it was read, show that it hasn't changed since.
static bool daemon_times_hold(ForeignFileTimes read, const struct stat* status)
{
    return !read.young && daemon_same_times(read, foreign_file_times(status, INT64_MAX));
}

static uint64_t daemon_hash_identity(uint64_t dev, uint64_t ino)
{
    uint64_t h = dev * 0x9e3779b97f4a7c15ull ^ ino * 0xbf58476d1ce4e5b9ull;
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebull;
    h ^= h >> 31;
    return h;
}

static bool daemon_file_cache_init(DaemonFileCache* cache)
{
    *cache = (DaemonFileCache){ 0 };
    cache->bucket_count = 16384u;
    cache->buckets = calloc(cache->bucket_count, sizeof(*cache->buckets));
    bool ok = cache->buckets != 0;
    if (ok)
    {
        ok = pthread_mutex_init(&cache->mutex, 0) == 0;
        if (!ok)
        {
            free(cache->buckets);
            cache->buckets = 0;
        }
    }
    return ok;
}

static void daemon_file_cache_buf_recycle_locked(DaemonFileCache* cache, uint8_t* bytes, uint64_t capacity)
{
    if (bytes != 0)
    {
        if (cache->buckets != 0 && capacity != 0 && cache->pool_count < BUSTER_LD_POOL_SLOTS &&
            capacity <= BUSTER_LD_POOL_MAX_BYTES && cache->pool_bytes <= BUSTER_LD_POOL_MAX_BYTES - capacity)
        {
            cache->pool[cache->pool_count++] = (DaemonPoolBuffer){
                .bytes = bytes,
                .capacity = capacity,
            };
            cache->pool_bytes += capacity;
        }
        else
        {
            free(bytes);
        }
    }
}

static void daemon_file_cache_buf_recycle(DaemonFileCache* cache, uint8_t* bytes, uint64_t capacity)
{
    if (bytes != 0)
    {
        if (cache->buckets != 0)
        {
            pthread_mutex_lock(&cache->mutex);
            daemon_file_cache_buf_recycle_locked(cache, bytes, capacity);
            pthread_mutex_unlock(&cache->mutex);
        }
        else
        {
            free(bytes);
        }
    }
}

static uint8_t* daemon_file_cache_buf_checkout(DaemonFileCache* cache, uint64_t min_bytes, uint64_t* out_cap)
{
    uint8_t* buf = 0;
    uint64_t cap = 0;
    if (min_bytes != 0)
    {
        if (cache->buckets != 0)
        {
            pthread_mutex_lock(&cache->mutex);
            uint32_t best = UINT32_MAX;
            const uint64_t max_cap = min_bytes < 65536ull ? 65536ull : (min_bytes <= (UINT64_MAX >> 2) ? (min_bytes << 2) : UINT64_MAX);
            for (uint32_t i = 0; i < cache->pool_count; i += 1)
            {
                const uint64_t pc = cache->pool[i].capacity;
                if (pc >= min_bytes && pc <= max_cap && (best == UINT32_MAX || pc < cache->pool[best].capacity))
                {
                    best = i;
                }
            }
            if (best != UINT32_MAX)
            {
                buf = cache->pool[best].bytes;
                cap = cache->pool[best].capacity;
                cache->pool_count -= 1;
                cache->pool[best] = cache->pool[cache->pool_count];
                cache->pool[cache->pool_count] = (DaemonPoolBuffer){ 0 };
                cache->pool_bytes -= cap;
            }
            pthread_mutex_unlock(&cache->mutex);
        }
        if (buf == 0)
        {
            uint64_t alloc_cap = min_bytes;
            if (min_bytes >= 65536ull && min_bytes <= (UINT64_MAX - (min_bytes >> 4) - 4096ull))
            {
                alloc_cap = (min_bytes + (min_bytes >> 4) + 4095ull) & ~4095ull;
            }
            if (alloc_cap >= (2ull << 20))
            {
                alloc_cap = (alloc_cap + ((2ull << 20) - 1ull)) & ~((2ull << 20) - 1ull);
                void* aligned_buf = 0;
                if (posix_memalign(&aligned_buf, 2ull << 20, alloc_cap) == 0 && aligned_buf != 0)
                {
                    buf = aligned_buf;
#ifdef MADV_HUGEPAGE
                    madvise(buf, alloc_cap, MADV_HUGEPAGE);
#endif
                }
            }
            if (buf == 0)
            {
                buf = malloc(alloc_cap);
            }
            cap = buf != 0 ? alloc_cap : 0ull;
        }
    }
    *out_cap = cap;
    return buf;
}

static void daemon_file_cache_lru_remove(DaemonFileCache* cache, DaemonFileEntry* entry)
{
    if (entry->lru_prev != 0)
    {
        entry->lru_prev->lru_next = entry->lru_next;
    }
    else if (cache->lru_head == entry)
    {
        cache->lru_head = entry->lru_next;
    }
    if (entry->lru_next != 0)
    {
        entry->lru_next->lru_prev = entry->lru_prev;
    }
    else if (cache->lru_tail == entry)
    {
        cache->lru_tail = entry->lru_prev;
    }
    entry->lru_prev = 0;
    entry->lru_next = 0;
}

static void daemon_file_cache_lru_push_front(DaemonFileCache* cache, DaemonFileEntry* entry)
{
    entry->lru_prev = 0;
    entry->lru_next = cache->lru_head;
    if (cache->lru_head != 0)
    {
        cache->lru_head->lru_prev = entry;
    }
    cache->lru_head = entry;
    if (cache->lru_tail == 0)
    {
        cache->lru_tail = entry;
    }
}

static void daemon_file_cache_hash_unlink(DaemonFileCache* cache, DaemonFileEntry* target)
{
    const uint32_t slot = (uint32_t)(daemon_hash_identity(target->dev, target->ino) & (cache->bucket_count - 1u));
    DaemonFileEntry** link = &cache->buckets[slot];
    while (*link != 0)
    {
        if (*link == target)
        {
            *link = target->hash_next;
            target->hash_next = 0;
            break;
        }
        link = &(*link)->hash_next;
    }
}

static void daemon_file_cache_destroy_entry(DaemonFileCache* cache, DaemonFileEntry* entry, bool recycle)
{
    if (recycle && cache != 0)
    {
        daemon_file_cache_buf_recycle_locked(cache, entry->bytes, entry->capacity);
    }
    else if (entry->bytes != 0)
    {
        free(entry->bytes);
    }
    free(entry->tile_hashes);
    entry->tile_hashes = 0;
    entry->tile_hash_count = 0;
    free(entry);
}

static DaemonFileEntry* daemon_file_cache_find_locked(DaemonFileCache* cache, uint64_t dev, uint64_t ino)
{
    const uint32_t slot = (uint32_t)(daemon_hash_identity(dev, ino) & (cache->bucket_count - 1u));
    DaemonFileEntry* cur = cache->buckets[slot];
    while (cur != 0)
    {
        if (cur->dev == dev && cur->ino == ino)
        {
            break;
        }
        cur = cur->hash_next;
    }
    return cur;
}

// Whether the link being made has taken the entry's bytes.
static bool daemon_file_cache_linking(const DaemonFileCache* cache, const DaemonFileEntry* entry)
{
    return cache->link != 0 && entry->link == cache->link;
}

static void daemon_file_cache_evict_locked(DaemonFileCache* cache)
{
    DaemonFileEntry* cur = cache->lru_tail;
    while (cur != 0 && (cache->total_bytes > BUSTER_LD_FILE_CACHE_BYTES || cache->entry_count > BUSTER_LD_FILE_CACHE_MAX_ENTRIES))
    {
        DaemonFileEntry* prev = cur->lru_prev;
        if (cur->pin_count == 0 && !daemon_file_cache_linking(cache, cur))
        {
            daemon_file_cache_lru_remove(cache, cur);
            daemon_file_cache_hash_unlink(cache, cur);
            cache->entry_count -= 1;
            cache->total_bytes -= cur->size;
            daemon_file_cache_destroy_entry(cache, cur, true);
        }
        cur = prev;
    }
}

static DaemonFileEntry* daemon_file_cache_pin_locked(DaemonFileCache* cache, uint64_t dev, uint64_t ino, uint64_t size, ForeignFileTimes times)
{
    DaemonFileEntry* entry = daemon_file_cache_find_locked(cache, dev, ino);
    if (entry != 0 && entry->size == size && daemon_same_times(entry->times, times))
    {
        entry->pin_count += 1;
    }
    else
    {
        entry = 0;
    }
    return entry;
}

static DaemonFileEntry* daemon_file_cache_pin(DaemonFileCache* cache, uint64_t dev, uint64_t ino, uint64_t size, ForeignFileTimes times)
{
    DaemonFileEntry* result = 0;
    if (size != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        result = daemon_file_cache_pin_locked(cache, dev, ino, size, times);
        pthread_mutex_unlock(&cache->mutex);
    }
    return result;
}

static void daemon_file_cache_unpin_locked(DaemonFileCache* cache, DaemonFileEntry* entry)
{
    if (entry != 0 && entry->pin_count != 0)
    {
        entry->pin_count -= 1;
        if (entry->pin_count == 0 && entry->retired)
        {
            DaemonFileEntry** link = &cache->retired_head;
            while (*link != 0)
            {
                if (*link == entry)
                {
                    *link = entry->hash_next;
                    break;
                }
                link = &(*link)->hash_next;
            }
            daemon_file_cache_destroy_entry(cache, entry, true);
        }
    }
}

static void daemon_file_cache_unpin(DaemonFileCache* cache, DaemonFileEntry* entry)
{
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        daemon_file_cache_unpin_locked(cache, entry);
        pthread_mutex_unlock(&cache->mutex);
    }
}

static void daemon_file_cache_refresh_times(DaemonFileCache* cache, DaemonFileEntry* entry, uint64_t dev, uint64_t ino, ForeignFileTimes times)
{
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        if (!entry->retired && entry->dev == dev && entry->ino == ino)
        {
            entry->times = times;
        }
        pthread_mutex_unlock(&cache->mutex);
    }
}

static bool daemon_file_cache_entry_is_exclusive(DaemonFileCache* cache, const DaemonFileEntry* entry)
{
    bool excl = false;
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        excl = !entry->retired && entry->pin_count == 1u;
        pthread_mutex_unlock(&cache->mutex);
    }
    return excl;
}

static void daemon_file_cache_update_in_place(DaemonFileCache* cache, DaemonFileEntry* entry, uint64_t fdev, uint64_t fino, ForeignFileTimes times)
{
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        if (!entry->retired)
        {
            if (entry->dev != fdev || entry->ino != fino)
            {
                DaemonFileEntry* collide = daemon_file_cache_find_locked(cache, fdev, fino);
                if (collide != 0 && collide != entry)
                {
                    daemon_file_cache_lru_remove(cache, collide);
                    daemon_file_cache_hash_unlink(cache, collide);
                    cache->entry_count -= 1;
                    cache->total_bytes -= collide->size;
                    if (collide->pin_count == 0)
                    {
                        daemon_file_cache_destroy_entry(cache, collide, true);
                    }
                    else
                    {
                        collide->retired = true;
                        collide->hash_next = cache->retired_head;
                        cache->retired_head = collide;
                    }
                }
                daemon_file_cache_hash_unlink(cache, entry);
                entry->dev = fdev;
                entry->ino = fino;
                const uint32_t slot = (uint32_t)(daemon_hash_identity(fdev, fino) & (cache->bucket_count - 1u));
                entry->hash_next = cache->buckets[slot];
                cache->buckets[slot] = entry;
            }
            entry->times = times;
            cache->generation += 1;
            entry->generation = cache->generation;
            daemon_file_cache_lru_remove(cache, entry);
            daemon_file_cache_lru_push_front(cache, entry);
        }
        pthread_mutex_unlock(&cache->mutex);
    }
}

static void daemon_hash_slice_128(const uint8_t* bytes, uint64_t len, uint8_t out[BUSTER_EXECUTABLE_BUILD_ID_BYTES])
{
    ExecutableHash h;
    executable_hash_begin(&h);
    if (len != 0)
    {
        executable_hash_bytes(&h, bytes, len);
    }
    executable_hash_end(&h, out);
}

static const uint8_t* daemon_file_cache_get_tile_hashes(DaemonFileCache* cache, const DaemonFileEntry* entry, uint32_t expect_count)
{
    const uint8_t* res = 0;
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        if (entry->tile_hashes != 0 && entry->tile_hash_count == expect_count)
        {
            res = entry->tile_hashes;
        }
        pthread_mutex_unlock(&cache->mutex);
    }
    return res;
}

static uint32_t daemon_file_cache_tile_hash_count(DaemonFileCache* cache, const DaemonFileEntry* entry)
{
    uint32_t cnt = 0;
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        if (!entry->retired && entry->tile_hashes != 0)
        {
            cnt = entry->tile_hash_count;
        }
        pthread_mutex_unlock(&cache->mutex);
    }
    return cnt;
}

static void daemon_file_cache_install_tile_hashes(DaemonFileCache* cache, DaemonFileEntry* entry, uint8_t* hashes, uint32_t count)
{
    if (hashes != 0)
    {
        bool adopted = false;
        if (entry != 0 && cache->buckets != 0)
        {
            pthread_mutex_lock(&cache->mutex);
            if (entry->tile_hashes == 0)
            {
                entry->tile_hashes = hashes;
                entry->tile_hash_count = count;
                adopted = true;
            }
            pthread_mutex_unlock(&cache->mutex);
        }
        if (!adopted)
        {
            free(hashes);
        }
    }
}

static void daemon_file_cache_set_tile_hash(DaemonFileCache* cache, DaemonFileEntry* entry, uint32_t tile_idx, const uint8_t digest[BUSTER_EXECUTABLE_BUILD_ID_BYTES])
{
    if (entry != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        if (!entry->retired && entry->tile_hashes != 0 && tile_idx < entry->tile_hash_count)
        {
            memcpy(entry->tile_hashes + (uint64_t)tile_idx * BUSTER_EXECUTABLE_BUILD_ID_BYTES, digest, BUSTER_EXECUTABLE_BUILD_ID_BYTES);
        }
        pthread_mutex_unlock(&cache->mutex);
    }
}

// The entry that the current link may take a file's bytes from, given its identity, size and times, or null. A young one is
// the link's own only while that link runs: a later one reads the file again.
static DaemonFileEntry* daemon_file_cache_take_locked(DaemonFileCache* cache, uint64_t dev, uint64_t ino, uint64_t size, ForeignFileTimes* times, bool pin_ref)
{
    DaemonFileEntry* found = daemon_file_cache_find_locked(cache, dev, ino);
    if (found != 0 && found->size == size && daemon_same_times(found->times, *times) && (!found->times.young || daemon_file_cache_linking(cache, found)))
    {
        cache->generation += 1;
        found->generation = cache->generation;
        found->link = cache->link;
        daemon_file_cache_lru_remove(cache, found);
        daemon_file_cache_lru_push_front(cache, found);
        found->pin_count += pin_ref ? 1u : 0u;
        *times = found->times;
    }
    else
    {
        found = 0;
    }
    return found;
}

// Gives the cache a file's bytes that were just read, in `buf`: the new entry, or with `reuse` the one that another lane
// made of the same file meanwhile, whose times then go to `times`.
static DaemonFileEntry* daemon_file_cache_adopt(DaemonFileCache* cache, uint64_t fdev, uint64_t fino, uint64_t map_size, uint64_t cap, ForeignFileTimes* times, uint8_t* buf, bool pin_ref, bool reuse)
{
    DaemonFileEntry* fresh = buf != 0 && map_size != 0 ? calloc(1, sizeof(*fresh)) : 0;
    DaemonFileEntry* result = 0;
    if (fresh == 0)
    {
        daemon_file_cache_buf_recycle(cache, buf, cap);
    }
    else
    {
        pthread_mutex_lock(&cache->mutex);
        result = reuse ? daemon_file_cache_take_locked(cache, fdev, fino, map_size, times, pin_ref) : 0;
        if (result != 0)
        {
            daemon_file_cache_buf_recycle_locked(cache, buf, cap);
            free(fresh);
        }
        else
        {
            DaemonFileEntry* existing = daemon_file_cache_find_locked(cache, fdev, fino);
            if (existing != 0)
            {
                daemon_file_cache_lru_remove(cache, existing);
                daemon_file_cache_hash_unlink(cache, existing);
                cache->entry_count -= 1;
                cache->total_bytes -= existing->size;
                // One that this link has taken already, of a file rewritten since, stays until the daemon ends.
                if (existing->pin_count == 0 && !daemon_file_cache_linking(cache, existing))
                {
                    daemon_file_cache_destroy_entry(cache, existing, true);
                }
                else
                {
                    existing->retired = true;
                    existing->hash_next = cache->retired_head;
                    cache->retired_head = existing;
                }
            }
            cache->generation += 1;
            *fresh = (DaemonFileEntry){
                .dev = fdev,
                .ino = fino,
                .size = map_size,
                .capacity = cap,
                .times = *times,
                .bytes = buf,
                .pin_count = pin_ref ? 1u : 0u,
                .generation = cache->generation,
                .link = cache->link,
            };
            const uint32_t slot = (uint32_t)(daemon_hash_identity(fdev, fino) & (cache->bucket_count - 1u));
            fresh->hash_next = cache->buckets[slot];
            cache->buckets[slot] = fresh;
            daemon_file_cache_lru_push_front(cache, fresh);
            cache->entry_count += 1;
            cache->total_bytes += map_size;
            daemon_file_cache_evict_locked(cache);
            result = fresh;
        }
        pthread_mutex_unlock(&cache->mutex);
    }
    return result;
}

static bool daemon_read_file_exact(int fd, uint8_t* dst, uint64_t size, int* error)
{
    bool ok = true;
    uint64_t done = 0;
    while (ok && done < size)
    {
        const uint64_t rem = size - done;
        const size_t chunk = rem > (64ull << 20) ? (64ull << 20) : (size_t)rem;
        const ssize_t n = read(fd, dst + done, chunk);
        if (n > 0)
        {
            done += (uint64_t)n;
        }
        else if (n == 0)
        {
            *error = EAGAIN;
            ok = false;
        }
        else if (errno != EINTR)
        {
            *error = errno;
            ok = false;
        }
    }
    return ok;
}

static bool daemon_pread_exact(int fd, void* dst, uint64_t size, uint64_t offset)
{
    uint8_t* out = dst;
    uint64_t done = 0;
    bool ok = true;
    while (ok && done < size)
    {
        const uint64_t rem = size - done;
        const size_t chunk = rem > (64ull << 20) ? (64ull << 20) : (size_t)rem;
        const ssize_t n = pread(fd, out + done, chunk, (off_t)(offset + done));
        if (n > 0)
        {
            done += (uint64_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool daemon_pwrite_exact(int fd, const void* src, uint64_t size, uint64_t offset)
{
    const uint8_t* in = src;
    uint64_t done = 0;
    bool ok = true;
    while (ok && done < size)
    {
        const uint64_t rem = size - done;
        const size_t chunk = rem > (64ull << 20) ? (64ull << 20) : (size_t)rem;
        const ssize_t n = pwrite(fd, in + done, chunk, (off_t)(offset + done));
        if (n > 0)
        {
            done += (uint64_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool daemon_avx_bytes_equal(const uint8_t* a, const uint8_t* b, uint64_t len)
{
    uint64_t off = 0;
    bool eq = true;
    while (eq && off + 256 <= len)
    {
        const __m512i a0 = _mm512_loadu_si512(a + off);
        const __m512i b0 = _mm512_loadu_si512(b + off);
        const __m512i a1 = _mm512_loadu_si512(a + off + 64);
        const __m512i b1 = _mm512_loadu_si512(b + off + 64);
        const __m512i a2 = _mm512_loadu_si512(a + off + 128);
        const __m512i b2 = _mm512_loadu_si512(b + off + 128);
        const __m512i a3 = _mm512_loadu_si512(a + off + 192);
        const __m512i b3 = _mm512_loadu_si512(b + off + 192);
        const __mmask64 m = _mm512_cmpneq_epi8_mask(a0, b0) | _mm512_cmpneq_epi8_mask(a1, b1) |
                            _mm512_cmpneq_epi8_mask(a2, b2) | _mm512_cmpneq_epi8_mask(a3, b3);
        eq = m == 0;
        off += 256;
    }
    while (eq && off + 64 <= len)
    {
        const __m512i va = _mm512_loadu_si512(a + off);
        const __m512i vb = _mm512_loadu_si512(b + off);
        eq = _mm512_cmpneq_epi8_mask(va, vb) == 0;
        off += 64;
    }
    if (eq && off < len)
    {
        const __mmask64 tail = _bzhi_u64(UINT64_MAX, len - off);
        const __m512i va = _mm512_maskz_loadu_epi8(tail, a + off);
        const __m512i vb = _mm512_maskz_loadu_epi8(tail, b + off);
        eq = _mm512_mask_cmpneq_epi8_mask(tail, va, vb) == 0;
    }
    return eq;
}

static DaemonFileEntry* daemon_file_cache_acquire(DaemonFileCache* cache, const char* path, int* error, ForeignFileIdentity* identity, ForeignFileTimes* times, bool pin_ref, bool force_reload)
{
    DaemonFileEntry* result_entry = 0;
    *error = 0;
    *identity = (ForeignFileIdentity){ 0 };
    *times = (ForeignFileTimes){ 0 };
    struct stat st = { 0 };
    if (stat(path, &st) != 0)
    {
        *error = errno;
    }
    else if (!S_ISREG(st.st_mode))
    {
        *error = S_ISDIR(st.st_mode) ? EISDIR : EINVAL;
    }
    else
    {
        const uint64_t dev = (uint64_t)st.st_dev;
        const uint64_t ino = (uint64_t)st.st_ino;
        const uint64_t size = (uint64_t)st.st_size;
        *identity = foreign_file_identity(&st);
        *times = foreign_file_times(&st, INT64_MAX);
        if (size != 0)
        {
            pthread_mutex_lock(&cache->mutex);
            result_entry = force_reload ? 0 : daemon_file_cache_take_locked(cache, dev, ino, size, times, pin_ref);
            pthread_mutex_unlock(&cache->mutex);
            if (result_entry == 0)
            {
                const int64_t tick = foreign_tick();
                const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                if (fd < 0)
                {
                    *error = errno;
                }
                else
                {
                    struct stat fst = { 0 };
                    uint8_t* buf = 0;
                    uint64_t buf_cap = 0;
                    uint64_t map_size = 0;
                    uint64_t fdev = 0;
                    uint64_t fino = 0;
                    if (fstat(fd, &fst) != 0)
                    {
                        *error = errno;
                    }
                    else if (!S_ISREG(fst.st_mode))
                    {
                        *error = S_ISDIR(fst.st_mode) ? EISDIR : EINVAL;
                    }
                    else
                    {
                        fdev = (uint64_t)fst.st_dev;
                        fino = (uint64_t)fst.st_ino;
                        map_size = (uint64_t)fst.st_size;
                        *identity = foreign_file_identity(&fst);
                        *times = foreign_file_times(&fst, tick);
                        if (map_size != 0)
                        {
                            buf = daemon_file_cache_buf_checkout(cache, map_size, &buf_cap);
                            if (buf == 0)
                            {
                                *error = ENOMEM;
                            }
                            else if (!daemon_read_file_exact(fd, buf, map_size, error))
                            {
                                daemon_file_cache_buf_recycle(cache, buf, buf_cap);
                                buf = 0;
                            }
                        }
                    }
                    close(fd);
                    if (*error == 0 && map_size != 0)
                    {
                        result_entry = daemon_file_cache_adopt(cache, fdev, fino, map_size, buf_cap, times, buf, pin_ref, !force_reload);
                        if (result_entry == 0)
                        {
                            *error = ENOMEM;
                        }
                    }
                }
            }
        }
    }
    return result_entry;
}

String8 daemon_cache_map(void* cache_ptr, const char* path, int* error, ForeignFileIdentity* identity, ForeignFileTimes* times)
{
    String8 result = { 0 };
    DaemonFileCache* cache = cache_ptr;
    DaemonFileEntry* entry = daemon_file_cache_acquire(cache, path, error, identity, times, false, false);
    if (entry != 0)
    {
        result = (String8){ .pointer = (char*)entry->bytes, .length = entry->size };
    }
    return result;
}

static void daemon_file_cache_release_all(DaemonFileCache* cache)
{
    if (cache->buckets != 0)
    {
        for (uint32_t i = 0; i < cache->bucket_count; i += 1)
        {
            DaemonFileEntry* cur = cache->buckets[i];
            while (cur != 0)
            {
                DaemonFileEntry* next = cur->hash_next;
                daemon_file_cache_destroy_entry(cache, cur, false);
                cur = next;
            }
        }
        DaemonFileEntry* ret = cache->retired_head;
        while (ret != 0)
        {
            DaemonFileEntry* next = ret->hash_next;
            daemon_file_cache_destroy_entry(cache, ret, false);
            ret = next;
        }
        for (uint32_t i = 0; i < cache->pool_count; i += 1)
        {
            free(cache->pool[i].bytes);
        }
        cache->pool_count = 0;
        cache->pool_bytes = 0;
        free(cache->buckets);
        cache->buckets = 0;
        pthread_mutex_destroy(&cache->mutex);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Daemon Link Entry & Parallel Stat
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonSecOverride DaemonSecOverride;
struct DaemonSecOverride
{
    uint8_t* bytes;
    uint64_t cap;
    uint64_t size;
    bool pooled;
};

static void daemon_sec_override_release(DaemonFileCache* cache, DaemonSecOverride* ov)
{
    if (ov != 0 && ov->bytes != 0)
    {
        if (ov->pooled)
        {
            daemon_file_cache_buf_recycle(cache, ov->bytes, ov->cap);
        }
        else
        {
            free(ov->bytes);
        }
        ov->bytes = 0;
        ov->cap = 0;
        ov->size = 0;
        ov->pooled = false;
    }
}

typedef struct DaemonCachedInput DaemonCachedInput;
struct DaemonCachedInput
{
    String8 path;
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    ForeignFileTimes times;
    uint32_t object_id;
    DaemonFileEntry* pinned;
    bool overlay_active;
    uint32_t overlay_sec_count;
    uint64_t base_shdr_off;
    uint16_t base_shstr_sec;
    uint16_t cur_shstr_sec;
    Elf64_Ehdr cur_ehdr;
    Elf64_Shdr* cur_shdrs;
    uint8_t* cur_sec_overridden;
    DaemonSecOverride* sec_overrides;
};

typedef struct DaemonFixupOverride DaemonFixupOverride;
struct DaemonFixupOverride
{
    uint32_t count;
    uint32_t* offsets;
    SymbolId* targets;
    int32_t* addends;
    uint8_t* kinds;
    int64_t* wide_addends;
    uint32_t wide_count;
};

typedef struct DaemonAtomOverride DaemonAtomOverride;
struct DaemonAtomOverride
{
    AtomId atom;
    DaemonFixupOverride fixups;
};

typedef struct DaemonLinkEntry DaemonLinkEntry;
struct DaemonLinkEntry
{
    bool valid;
    uint64_t key_hash;
    uint64_t lru_stamp;
    // The bytes its arenas have written (daemon_entry_measure), counted in DaemonState.entry_bytes, and those of them that
    // went back since (daemon_drop_tables).
    uint64_t bytes;
    uint64_t dropped;
    DaemonClient client;
    uint32_t argc;
    String8* argv;
    Arena key_arena;

    Foreign foreign;
    ForeignLink converted;
    ForeignDriver driver;
    // --merge-strings' merge, in the link's arena: all zero without it.
    ForeignLiterals literals;
    Arena arena;
    Arena names;
    ExecutableCapture capture;
    Arena capture_arena;
    ExecutableResult written;
    uint64_t* slot_sizes;
    uint32_t slot_count;
    SymbolId entry_symbol;

    char* output_path;
    uint64_t out_dev;
    uint64_t out_ino;
    uint64_t out_size;
    int64_t out_mtime_sec;
    int64_t out_mtime_nsec;

    DaemonCachedInput* inputs;
    uint32_t input_count;
    // What else decided the link (daemon_entry_take_asked), in the resolution's and the link's arenas.
    const ForeignAsked** asked;
    uint32_t asked_count;

    // Reverse reference CSR: target symbol -> unique referencing atoms in other objects (or any atom).
    uint32_t* rev_begin;
    AtomId* rev_atoms;
    uint32_t* atom_object;
    uint32_t* atom_section;

    // Debug part lookup [obj_id * BUSTER_EXECUTABLE_DEBUG_KINDS + kind] = part_index + 1, or 0.
    uint32_t* obj_debug_parts;

    // Compact per-atom overridden fixups for multi-edit chains.
    Arena override_arena;
    DaemonAtomOverride* overrides;
    uint32_t override_count;
    uint32_t override_capacity;
    uint32_t* override_slots;
    uint32_t override_slot_cap;
    AtomId* extra_atoms;
    uint32_t extra_atom_count;
    uint32_t extra_atom_capacity;
};

// The inputs, then the other places that decided the link.
typedef struct DaemonStatTask DaemonStatTask;
struct DaemonStatTask
{
    const DaemonCachedInput* inputs;
    const ForeignAsked* const* asked;
    uint32_t count;
    uint32_t asked_count;
    uint8_t* changed;
    struct stat* stats;
    // Whether one of `asked` answers another way than it did; any lane sets it.
    uint32_t moved;
};

// Whether the place still answers as it did when the link looked there.
static bool daemon_asked_same(const ForeignAsked* asked)
{
    struct stat st;
    const bool there = stat(asked->path, &st) == 0;
    bool same = false;
    if (asked->answer == FOREIGN_ANSWER_READ)
    {
        same = there && (uint64_t)st.st_dev == asked->identity.device && (uint64_t)st.st_ino == asked->identity.inode &&
               (uint64_t)st.st_size == asked->size && daemon_times_hold(asked->times, &st);
    }
    else
    {
        same = asked->answer == foreign_answer(there ? &st : 0);
    }
    return same;
}

static void daemon_stat_lane(void* argument)
{
    DaemonStatTask* task = argument;
    const uint64_t count = task->count;
    const Range64 range = lane_range(count + task->asked_count);
    bool moved = false;
    for (uint64_t i = range.begin > count ? range.begin : count; !moved && i < range.end; i += 1)
    {
        moved = !daemon_asked_same(task->asked[i - count]);
    }
    if (moved)
    {
        __atomic_store_n(&task->moved, 1, __ATOMIC_RELAXED);
    }
    for (uint64_t i = range.begin; i < range.end && i < count; i += 1)
    {
        const DaemonCachedInput* in = &task->inputs[i];
        struct stat st = { 0 };
        bool same = in->path.pointer != 0 && stat(in->path.pointer, &st) == 0 && S_ISREG(st.st_mode) &&
                    (uint64_t)st.st_dev == in->dev && (uint64_t)st.st_ino == in->ino &&
                    (uint64_t)st.st_size == in->size && daemon_times_hold(in->times, &st);
        task->stats[i] = st;
        task->changed[i] = same ? 0u : 1u;
    }
}

typedef struct DaemonLaneScratch DaemonLaneScratch;
struct DaemonLaneScratch
{
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint8_t* buf;
    uint64_t cap;
};

typedef struct DaemonState DaemonState;
struct DaemonState
{
    LaneSession session;
    LaneFlow flow;
    DaemonFileCache file_cache;
    DaemonLinkEntry* entries;
    uint32_t entry_count;
    uint64_t entry_bytes;
    Arena aux_arena;
    DaemonLaneScratch lane_scratch[BUSTER_LD_MAX_LANES];
    uint8_t* shared_atom_buf;
    uint64_t shared_atom_cap;
    uint8_t* sparse_page_buf;
    const char* socket_path;
    int listen_fd;
    int orig_stderr;
    int err_fd;
    char cached_interpreter_buf[PATH_MAX];
    String8 cached_interpreter;
    uint64_t lru_clock;
    uint32_t requested_lanes;
    uint32_t lane_count;
    bool stop_requested;
};

static uint8_t* daemon_lane_scratch_ensure(DaemonState* daemon, uint32_t lane, uint64_t need, Arena* fallback_arena)
{
    uint8_t* buf = 0;
    if (need != 0)
    {
        if (lane < BUSTER_LD_MAX_LANES)
        {
            DaemonLaneScratch* ls = &daemon->lane_scratch[lane];
            if (ls->cap < need)
            {
                uint64_t alloc = (need + 4095ull) & ~4095ull;
                if (alloc < 262144ull)
                {
                    alloc = 262144ull;
                }
                uint8_t* next = malloc(alloc);
                if (next == 0)
                {
                    alloc = need;
                    next = malloc(alloc);
                }
                if (next != 0)
                {
                    free(ls->buf);
                    ls->buf = next;
                    ls->cap = alloc;
                }
            }
            if (ls->cap >= need)
            {
                buf = ls->buf;
            }
        }
        else if (fallback_arena != 0)
        {
            buf = BUSTER_ARENA_PUSH_ARRAY(fallback_arena, uint8_t, need);
        }
    }
    return buf;
}

static uint8_t* daemon_shared_atom_buf_ensure(DaemonState* daemon, uint64_t need)
{
    if (need != 0 && daemon->shared_atom_cap < need)
    {
        uint64_t alloc = (need + 4095ull) & ~4095ull;
        uint8_t* next = malloc(alloc);
        if (next == 0)
        {
            alloc = need;
            next = malloc(alloc);
        }
        if (next != 0)
        {
            free(daemon->shared_atom_buf);
            daemon->shared_atom_buf = next;
            daemon->shared_atom_cap = alloc;
        }
    }
    return daemon->shared_atom_cap >= need ? daemon->shared_atom_buf : 0;
}

static uint8_t* daemon_sparse_page_buf_ensure(DaemonState* daemon)
{
    if (daemon->sparse_page_buf == 0)
    {
        const uint64_t bytes = (uint64_t)BUSTER_LD_MAX_SPARSE_DIRTY_PAGES * 4096ull;
        void* aligned_buf = 0;
        if (posix_memalign(&aligned_buf, 4096ull, bytes) == 0 && aligned_buf != 0)
        {
            daemon->sparse_page_buf = aligned_buf;
        }
        else
        {
            daemon->sparse_page_buf = malloc(bytes);
        }
    }
    return daemon->sparse_page_buf;
}

static uint64_t daemon_hash_bytes_fnv(const void* data, size_t len, uint64_t seed)
{
    const uint8_t* bytes = data;
    uint64_t h = seed;
    for (size_t i = 0; i < len; i += 1)
    {
        h ^= bytes[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static bool daemon_same_string(String8 a, String8 b)
{
    return a.length == b.length && (a.length == 0 || memcmp(a.pointer, b.pointer, a.length) == 0);
}

static uint64_t daemon_compute_request_key(const DaemonClient* client, uint32_t argc, const String8* argv)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t s = 0; s < DAEMON_CLIENT_STRINGS; s += 1)
    {
        h = daemon_hash_bytes_fnv(client->strings[s].pointer, client->strings[s].length, h);
        h = daemon_hash_bytes_fnv("\xff", 1, h);
    }
    h = daemon_hash_bytes_fnv(&client->device, sizeof(client->device), h);
    h = daemon_hash_bytes_fnv(&client->inode, sizeof(client->inode), h);
    h = daemon_hash_bytes_fnv(&client->mask, sizeof(client->mask), h);
    for (uint32_t i = 0; i < argc; i += 1)
    {
        h = daemon_hash_bytes_fnv(argv[i].pointer, argv[i].length, h);
        h = daemon_hash_bytes_fnv("\xfe", 1, h);
    }
    return h;
}

static bool daemon_entry_matches_key(const DaemonLinkEntry* entry, uint64_t key_hash, const DaemonClient* client, uint32_t argc, const String8* argv)
{
    bool match = entry->valid && entry->key_hash == key_hash && entry->argc == argc && entry->client.mask == client->mask &&
                 entry->client.device == client->device && entry->client.inode == client->inode;
    for (uint32_t s = 0; match && s < DAEMON_CLIENT_STRINGS; s += 1)
    {
        match = daemon_same_string(entry->client.strings[s], client->strings[s]);
    }
    for (uint32_t i = 0; match && i < argc; i += 1)
    {
        match = daemon_same_string(entry->argv[i], argv[i]);
    }
    return match;
}

static void daemon_entry_release(DaemonState* daemon, DaemonLinkEntry* entry)
{
    if (entry->valid)
    {
        daemon->entry_bytes -= entry->bytes;
        for (uint32_t i = 0; i < entry->input_count; i += 1)
        {
            DaemonCachedInput* cin = &entry->inputs[i];
            if (cin->pinned != 0)
            {
                daemon_file_cache_unpin(&daemon->file_cache, cin->pinned);
                cin->pinned = 0;
            }
            if (cin->sec_overrides != 0)
            {
                for (uint32_t s = 0; s < cin->overlay_sec_count; s += 1)
                {
                    daemon_sec_override_release(&daemon->file_cache, &cin->sec_overrides[s]);
                }
                free(cin->sec_overrides);
                cin->sec_overrides = 0;
            }
            free(cin->cur_shdrs);
            free(cin->cur_sec_overridden);
            cin->cur_shdrs = 0;
            cin->cur_sec_overridden = 0;
            cin->overlay_active = false;
            cin->overlay_sec_count = 0;
            cin->base_shdr_off = 0;
            cin->base_shstr_sec = 0;
            cin->cur_shstr_sec = 0;
            cin->cur_ehdr = (Elf64_Ehdr){ 0 };
        }
        foreign_release(&entry->foreign);
        arena_release(&entry->names);
        arena_release(&entry->arena);
        arena_release(&entry->capture_arena);
        arena_release(&entry->override_arena);
        arena_release(&entry->key_arena);
        *entry = (DaemonLinkEntry){ 0 };
    }
}

static uint32_t daemon_pick_lru_slot(DaemonState* daemon)
{
    uint32_t best = 0;
    uint64_t oldest = UINT64_MAX;
    for (uint32_t i = 0; i < daemon->entry_count; i += 1)
    {
        if (!daemon->entries[i].valid)
        {
            best = i;
            break;
        }
        if (daemon->entries[i].lru_stamp < oldest)
        {
            oldest = daemon->entries[i].lru_stamp;
            best = i;
        }
    }
    return best;
}

// The bytes an entry's arenas have written, their pages' high-water marks: its link, names, capture, key and patch
// overrides, and its resolution's, less what it has given back. The inputs' mappings are the file cache's, which evicting
// the entry leaves.
static uint64_t daemon_entry_measure(const DaemonLinkEntry* entry)
{
    uint64_t bytes = entry->arena.peak + entry->names.peak + entry->capture_arena.peak + entry->key_arena.peak + entry->override_arena.peak +
                     entry->foreign.arena.peak;
    for (uint32_t i = 0; entry->foreign.lane_states != 0 && i < entry->foreign.lanes; i += 1)
    {
        bytes += entry->foreign.lane_states[i].arena.peak;
    }
    return bytes - entry->dropped;
}

// The process's address space in bytes, /proc/self/statm's first field, or 0 where it can't be read.
static uint64_t daemon_address_space(void)
{
    uint64_t pages = 0;
    char text[128] = { 0 };
    const int fd = open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
    if (fd >= 0)
    {
        const ssize_t got = read(fd, text, sizeof(text) - 1);
        for (ssize_t i = 0; got > 0 && i < got && text[i] >= '0' && text[i] <= '9'; i += 1)
        {
            pages = pages * 10 + (uint64_t)(text[i] - '0');
        }
        close(fd);
    }
    return pages * (uint64_t)sysconf(_SC_PAGESIZE);
}

// The least recently used valid entry but `keep`, or null.
static DaemonLinkEntry* daemon_entry_oldest(DaemonState* daemon, const DaemonLinkEntry* keep)
{
    DaemonLinkEntry* oldest = 0;
    for (uint32_t i = 0; i < daemon->entry_count; i += 1)
    {
        DaemonLinkEntry* entry = &daemon->entries[i];
        if (entry->valid && entry != keep && (oldest == 0 || entry->lru_stamp < oldest->lru_stamp))
        {
            oldest = entry;
        }
    }
    return oldest;
}

// After a request: the entry it used counted again, as a patch may have grown its arenas, then the least recently used
// other entries evicted while the entries hold more than BUSTER_LD_LINK_LRU_BYTES, and, after a request that made an
// entry (`made`: a warm one reads no file for it), while the address space is past BUSTER_LD_LINK_LRU_ADDRESS.
static void daemon_entry_budget(DaemonState* daemon, DaemonLinkEntry* current, bool made)
{
    if (current != 0 && current->valid)
    {
        const uint64_t bytes = daemon_entry_measure(current);
        daemon->entry_bytes = daemon->entry_bytes - current->bytes + bytes;
        current->bytes = bytes;
    }
    bool over = daemon->entry_bytes > BUSTER_LD_LINK_LRU_BYTES || (made && daemon_address_space() > BUSTER_LD_LINK_LRU_ADDRESS);
    while (over)
    {
        DaemonLinkEntry* oldest = daemon_entry_oldest(daemon, current);
        if (oldest != 0)
        {
            daemon_entry_release(daemon, oldest);
        }
        over = oldest != 0 && (daemon->entry_bytes > BUSTER_LD_LINK_LRU_BYTES || (made && daemon_address_space() > BUSTER_LD_LINK_LRU_ADDRESS));
    }
}

// Lists what decided the entry's link beside its inputs' bytes (#6107), each place once: a search looks at the same ones
// again for a library that the line names twice. False where one is unknown for want of memory: the link can't be kept.
static bool daemon_entry_take_asked(DaemonLinkEntry* entry)
{
    const Foreign* foreign = &entry->foreign;
    const uint32_t lanes = foreign->lane_states != 0 ? foreign->lanes : 0;
    uint64_t total = entry->driver.asked.count;
    bool result = !entry->driver.asked.lost;
    for (uint32_t l = 0; l < lanes; l += 1)
    {
        total += foreign->lane_states[l].asked.count;
        result = result && !foreign->lane_states[l].asked.lost;
    }
    if (result && total != 0)
    {
        Scratch scratch = scratch_begin(0);
        const uint64_t slot_count = 1ull << (64 - __builtin_clzll(total * 2));
        const ForeignAsked** slots = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, const ForeignAsked*, slot_count);
        entry->asked = BUSTER_ARENA_PUSH_ARRAY(&entry->arena, const ForeignAsked*, total);
        result = slots != 0 && entry->asked != 0;
        if (result)
        {
            memset(slots, 0, slot_count * sizeof(*slots));
        }
        for (uint32_t l = 0; result && l <= lanes; l += 1)
        {
            const ForeignAskedList* list = l < lanes ? &foreign->lane_states[l].asked : &entry->driver.asked;
            for (const ForeignAsked* asked = list->last; asked != 0; asked = asked->previous)
            {
                uint64_t slot = daemon_hash_bytes_fnv(asked->path, strlen(asked->path), 0xcbf29ce484222325ull) & (slot_count - 1);
                bool known = false;
                while (!known && slots[slot] != 0)
                {
                    const ForeignAsked* other = slots[slot];
                    known = other->answer == asked->answer && other->identity.device == asked->identity.device && other->identity.inode == asked->identity.inode &&
                            other->size == asked->size && daemon_same_times(other->times, asked->times) && strcmp(other->path, asked->path) == 0;
                    slot = known ? slot : (slot + 1) & (slot_count - 1);
                }
                if (!known)
                {
                    slots[slot] = asked;
                    entry->asked[entry->asked_count] = asked;
                    entry->asked_count += 1;
                }
            }
        }
        scratch_end(scratch);
    }
    return result;
}

static void daemon_build_entry_indices(DaemonState* daemon, DaemonLinkEntry* entry)
{
    Arena* arena = &entry->capture_arena;
    const Link* link = &entry->converted.link;
    const Foreign* foreign = &entry->foreign;
    const ExecutableCapture* cap = &entry->capture;
    const uint32_t atom_count = link->atoms.count;
    const uint32_t sym_count = link->symbols.count;

    entry->input_count = foreign->input_count;
    if (foreign->input_count != 0)
    {
        entry->inputs = BUSTER_ARENA_PUSH_ARRAY(arena, DaemonCachedInput, foreign->input_count);
        for (uint32_t i = 0; entry->inputs != 0 && i < foreign->input_count; i += 1)
        {
            const ForeignInput* src = &foreign->inputs[i];
            String8 path_copy = { 0 };
            if (src->path.length != 0)
            {
                char* p = arena_push(arena, src->path.length + 1, 1);
                if (p != 0)
                {
                    memcpy(p, src->path.pointer, src->path.length);
                    p[src->path.length] = 0;
                    path_copy = (String8){ .pointer = p, .length = src->path.length };
                }
            }
            DaemonFileEntry* pinned = 0;
            if (src->borrowed && src->bytes.length != 0)
            {
                pinned = daemon_file_cache_pin(&daemon->file_cache, src->identity.device, src->identity.inode, src->bytes.length, src->times);
            }
            entry->inputs[i] = (DaemonCachedInput){
                .path = path_copy,
                .dev = src->identity.device,
                .ino = src->identity.inode,
                .size = src->bytes.length,
                .times = src->times,
                .pinned = pinned,
            };
        }
        for (uint32_t obj = 1; entry->inputs != 0 && obj < foreign->object_count; obj += 1)
        {
            const ForeignObject* fo = &foreign->objects[obj];
            if (fo->member == 0 && fo->library == 0 && fo->input < entry->input_count && entry->inputs[fo->input].object_id == 0)
            {
                entry->inputs[fo->input].object_id = obj;
            }
        }
    }

    if (atom_count != 0)
    {
        entry->atom_object = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atom_count);
        entry->atom_section = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atom_count);
        if (entry->atom_object != 0 && entry->atom_section != 0)
        {
            memset(entry->atom_object, 0, (uint64_t)atom_count * sizeof(uint32_t));
            memset(entry->atom_section, 0, (uint64_t)atom_count * sizeof(uint32_t));
            for (uint32_t obj = 1; obj < foreign->object_count; obj += 1)
            {
                const ImportObject* io = &entry->converted.objects[obj];
                for (uint32_t sec = 1; sec < io->section_count; sec += 1)
                {
                    const AtomId a = io->section_atoms[sec];
                    if (a != 0 && a < atom_count && entry->atom_object[a] == 0)
                    {
                        entry->atom_object[a] = obj;
                        entry->atom_section[a] = sec;
                    }
                }
            }
        }
    }

    // Build debug part map [obj_id * BUSTER_EXECUTABLE_DEBUG_KINDS + kind] = part_index + 1.
    if (foreign->object_count != 0 && !entry->driver.strip_all && !entry->driver.strip_debug)
    {
        const ExecutableDebugSections* dbg = &entry->converted.debug;
        entry->obj_debug_parts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)foreign->object_count * BUSTER_EXECUTABLE_DEBUG_KINDS);
        if (entry->obj_debug_parts != 0)
        {
            memset(entry->obj_debug_parts, 0, (uint64_t)foreign->object_count * BUSTER_EXECUTABLE_DEBUG_KINDS * sizeof(uint32_t));
            for (uint32_t kind = 0; kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
            {
                for (uint32_t p = dbg->part_begin[kind]; p < dbg->part_begin[kind + 1]; p += 1)
                {
                    const uint32_t owner = dbg->parts[p].owner;
                    if (owner < foreign->object_count && entry->obj_debug_parts[(uint64_t)owner * BUSTER_EXECUTABLE_DEBUG_KINDS + kind] == 0)
                    {
                        entry->obj_debug_parts[(uint64_t)owner * BUSTER_EXECUTABLE_DEBUG_KINDS + kind] = p + 1;
                    }
                }
            }
        }
    }

    // Build reverse reference CSR: symbol_id -> unique referencing atoms in file.
    if (sym_count != 0 && atom_count != 0 && cap->atom_file_offsets != 0)
    {
        entry->rev_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)sym_count + 1);
        uint32_t* counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, sym_count);
        if (entry->rev_begin != 0 && counts != 0)
        {
            memset(counts, 0, (uint64_t)sym_count * sizeof(uint32_t));
            Scratch scratch = scratch_begin(0);
            uint32_t* seen = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, sym_count);
            if (seen != 0)
            {
                memset(seen, 0, (uint64_t)sym_count * sizeof(uint32_t));
                uint64_t total_edges = 0;
                for (AtomId a = 1; a < atom_count; a += 1)
                {
                    if (cap->atom_file_offsets[a] == UINT64_MAX)
                    {
                        continue;
                    }
                    const FixupId begin = link->atoms.fixup_begin[a];
                    const FixupId end = begin + link->atoms.fixup_count[a];
                    for (FixupId f = begin; f < end; f += 1)
                    {
                        const SymbolId t = link->fixups.target[f];
                        if (t < sym_count && seen[t] != a)
                        {
                            seen[t] = a;
                            counts[t] += 1;
                            total_edges += 1;
                        }
                    }
                }
                uint32_t cursor = 0;
                for (uint32_t s = 0; s < sym_count; s += 1)
                {
                    entry->rev_begin[s] = cursor;
                    cursor += counts[s];
                    counts[s] = entry->rev_begin[s];
                }
                entry->rev_begin[sym_count] = cursor;
                entry->rev_atoms = total_edges != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, total_edges) : 0;
                if (entry->rev_atoms != 0 || total_edges == 0)
                {
                    memset(seen, 0, (uint64_t)sym_count * sizeof(uint32_t));
                    for (AtomId a = 1; a < atom_count; a += 1)
                    {
                        if (cap->atom_file_offsets[a] == UINT64_MAX)
                        {
                            continue;
                        }
                        const FixupId begin = link->atoms.fixup_begin[a];
                        const FixupId end = begin + link->atoms.fixup_count[a];
                        for (FixupId f = begin; f < end; f += 1)
                        {
                            const SymbolId t = link->fixups.target[f];
                            if (t < sym_count && seen[t] != a)
                            {
                                seen[t] = a;
                                entry->rev_atoms[counts[t]++] = a;
                            }
                        }
                    }
                }
            }
            scratch_end(scratch);
        }
    }
}

// A full link or a patch has written this file: another kept link's output there, whose size and time the write may have
// kept (foreign_tick), is gone.
static void daemon_forget_output(DaemonState* daemon, const DaemonLinkEntry* writer, uint64_t dev, uint64_t ino)
{
    for (uint32_t i = 0; i < daemon->entry_count; i += 1)
    {
        DaemonLinkEntry* entry = &daemon->entries[i];
        if (entry->valid && entry != writer && entry->out_dev == dev && entry->out_ino == ino)
        {
            entry->out_ino = 0;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Tier 1 (warm0) & Tier 2 (touch1) — Single-Read Parallel Compare
// ---------------------------------------------------------------------------------------------------------------------

// The output's time of its last change (st_ctim) isn't compared, as the inputs' is: a build that hard-links each output
// changes it, and would never have one patched.
static bool daemon_check_output_intact(const DaemonLinkEntry* entry)
{
    struct stat st = { 0 };
    return entry->output_path != 0 && stat(entry->output_path, &st) == 0 && S_ISREG(st.st_mode) &&
           (uint64_t)st.st_dev == entry->out_dev && (uint64_t)st.st_ino == entry->out_ino &&
           (uint64_t)st.st_size == entry->out_size && (int64_t)st.st_mtim.tv_sec == entry->out_mtime_sec &&
           (int64_t)st.st_mtim.tv_nsec == entry->out_mtime_nsec;
}

typedef struct DaemonDirtyPage DaemonDirtyPage;
struct DaemonDirtyPage
{
    uint32_t page_index;
    uint32_t length;
    uint8_t* new_bytes;
    uint8_t* old_bytes;
};

typedef struct DaemonChangedInput DaemonChangedInput;
struct DaemonChangedInput
{
    uint32_t input_index;
    DaemonFileEntry* preloaded;
    const uint64_t* page_dirty;
    uint32_t page_word_count;
    bool sparse_in_place;
    DaemonDirtyPage* dirty_pages;
    uint32_t dirty_page_count;
    uint64_t new_dev;
    uint64_t new_ino;
    ForeignFileTimes new_times;
    bool overlay_mode;
    uint64_t new_size;
    Elf64_Ehdr new_ehdr;
    const Elf64_Shdr* new_shdrs;
    uint32_t new_shdr_count;
    uint16_t new_shstr_sec;
    const uint8_t** new_sec_ptrs;
    const uint8_t* sec_matches_base;
    const uint8_t* pre_sec_equal;
    uint32_t owned_sec_idx;
    uint8_t* owned_sec_buf;
    uint64_t owned_sec_cap;
};

typedef enum DaemonShiftJobKind
{
    DAEMON_SHIFT_JOB_CHECK = 0,
    DAEMON_SHIFT_JOB_INIT_HASH = 1,
    DAEMON_SHIFT_JOB_DIRECT_READ = 2,
} DaemonShiftJobKind;

typedef struct DaemonShiftedJob DaemonShiftedJob;
struct DaemonShiftedJob
{
    uint32_t kind;
    uint32_t index;
    uint64_t new_off;
    uint64_t dst_off;
    uint64_t len;
};

typedef struct DaemonReadCmpTask DaemonReadCmpTask;
struct DaemonReadCmpTask
{
    DaemonState* daemon;
    int fd;
    uint32_t mode;
    uint8_t* dst;
    const uint8_t* old_bytes;
    uint64_t size;
    uint32_t tile_count;
    uint64_t* page_dirty;
    uint8_t* sparse_buf;
    uint32_t sparse_cap;
    DaemonDirtyPage* dirty_pages;
    uint32_t dirty_page_count;
    const uint8_t* old_tile_hashes;
    uint8_t* init_tile_hashes;
    uint64_t base_size;
    uint64_t base_shdr_off;
    bool ehdr_safe_skip;
    bool shdr_tail_safe;
    const int64_t* tile_delta;
    const uint8_t* tile_state;
    uint8_t* tile_clean;
    const DaemonShiftedJob* shift_jobs;
    uint32_t shift_job_count;
    uint8_t* direct_dst;
    uint32_t read_failed;
    uint32_t mismatch;
};

static void daemon_read_cmp_lane(void* argument)
{
    DaemonReadCmpTask* task = argument;
    const int fd = task->fd;
    const uint32_t mode = task->mode;
    const uint32_t my_lane = lane_index();
    uint8_t* const dst = task->dst;
    const uint8_t* const old_bytes = task->old_bytes;
    const uint64_t size = task->size;

    if (mode == BUSTER_DAEMON_RCMP_MODE_SHIFTED_TILES)
    {
        const Range64 range = lane_range(task->shift_job_count);
        for (uint64_t ji = range.begin; ji < range.end; ji += 1)
        {
            const DaemonShiftedJob job = task->shift_jobs[ji];
            if (job.kind == DAEMON_SHIFT_JOB_CHECK)
            {
                const uint32_t t = job.index;
                const uint64_t b_off = job.dst_off;
                const uint64_t b_len = job.len;
                bool clean = false;
                uint8_t* lbuf = daemon_lane_scratch_ensure(task->daemon, my_lane, b_len, 0);
                if (lbuf == 0 || !daemon_pread_exact(fd, lbuf, b_len, job.new_off))
                {
                    __atomic_store_n(&task->read_failed, 1u, __ATOMIC_RELAXED);
                }
                else if (task->old_tile_hashes != 0)
                {
                    uint8_t digest[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
                    daemon_hash_slice_128(lbuf, b_len, digest);
                    if (memcmp(digest, task->old_tile_hashes + (uint64_t)t * BUSTER_EXECUTABLE_BUILD_ID_BYTES, BUSTER_EXECUTABLE_BUILD_ID_BYTES) == 0)
                    {
                        clean = true;
                    }
                    else
                    {
                        const uint64_t cmp_lo = (t == 0 && task->tile_delta[0] == 0 && b_len > sizeof(Elf64_Ehdr) && task->ehdr_safe_skip) ? sizeof(Elf64_Ehdr) : 0ull;
                        const uint64_t cmp_hi = (task->shdr_tail_safe && b_off <= task->base_shdr_off && task->base_shdr_off < b_off + b_len) ? (task->base_shdr_off - b_off) : b_len;
                        if (cmp_lo != 0ull || cmp_hi != b_len)
                        {
                            clean = cmp_hi <= cmp_lo || daemon_avx_bytes_equal(lbuf + cmp_lo, old_bytes + b_off + cmp_lo, cmp_hi - cmp_lo);
                        }
                    }
                }
                else
                {
                    const uint64_t cmp_lo = (t == 0 && task->tile_delta[0] == 0 && b_len > sizeof(Elf64_Ehdr) && task->ehdr_safe_skip) ? sizeof(Elf64_Ehdr) : 0ull;
                    const uint64_t cmp_hi = (task->shdr_tail_safe && b_off <= task->base_shdr_off && task->base_shdr_off < b_off + b_len) ? (task->base_shdr_off - b_off) : b_len;
                    clean = cmp_hi <= cmp_lo || daemon_avx_bytes_equal(lbuf + cmp_lo, old_bytes + b_off + cmp_lo, cmp_hi - cmp_lo);
                }
                task->tile_clean[t] = clean ? 1u : 0u;
                if (task->init_tile_hashes != 0)
                {
                    daemon_hash_slice_128(old_bytes + b_off, b_len, task->init_tile_hashes + (uint64_t)t * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                }
            }
            else if (job.kind == DAEMON_SHIFT_JOB_INIT_HASH)
            {
                if (task->init_tile_hashes != 0)
                {
                    daemon_hash_slice_128(old_bytes + job.dst_off, job.len, task->init_tile_hashes + (uint64_t)job.index * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                }
            }
            else if (job.kind == DAEMON_SHIFT_JOB_DIRECT_READ)
            {
                if (task->direct_dst == 0 || !daemon_pread_exact(fd, task->direct_dst + job.dst_off, job.len, job.new_off))
                {
                    __atomic_store_n(&task->read_failed, 1u, __ATOMIC_RELAXED);
                }
            }
        }
    }
    else
    {
        const Range64 range = lane_range(task->tile_count);
        for (uint64_t t = range.begin; t < range.end; t += 1)
        {
            const uint64_t off = t * BUSTER_LD_READ_TILE_BYTES;
            const uint64_t rem = size - off;
            const uint64_t len = rem < BUSTER_LD_READ_TILE_BYTES ? rem : BUSTER_LD_READ_TILE_BYTES;
            if (mode == BUSTER_DAEMON_RCMP_MODE_L2_SPARSE)
            {
                uint8_t* lbuf = daemon_lane_scratch_ensure(task->daemon, my_lane, len, 0);
                if (lbuf == 0 || !daemon_pread_exact(fd, lbuf, len, off))
                {
                    __atomic_store_n(&task->read_failed, 1u, __ATOMIC_RELAXED);
                }
                else if (old_bytes != 0 && task->page_dirty != 0)
                {
                    bool hash_match = false;
                    if (task->old_tile_hashes != 0)
                    {
                        uint8_t digest[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
                        daemon_hash_slice_128(lbuf, len, digest);
                        hash_match = memcmp(digest, task->old_tile_hashes + t * BUSTER_EXECUTABLE_BUILD_ID_BYTES, BUSTER_EXECUTABLE_BUILD_ID_BYTES) == 0;
                    }
                    if (hash_match)
                    {
                        task->page_dirty[t] = 0ull;
                    }
                    else
                    {
                        const uint32_t pages = (uint32_t)((len + 4095ull) >> 12);
                        uint64_t mask = 0;
                        for (uint32_t p = 0; p < pages; p += 1)
                        {
                            const uint64_t p_rel = (uint64_t)p * 4096ull;
                            const uint64_t p_off = off + p_rel;
                            const uint64_t p_rem = size - p_off;
                            const uint64_t p_len = p_rem < 4096ull ? p_rem : 4096ull;
                            if (!daemon_avx_bytes_equal(lbuf + p_rel, old_bytes + p_off, p_len))
                            {
                                mask |= (UINT64_C(1) << p);
                                if (task->dirty_pages != 0 && task->sparse_buf != 0)
                                {
                                    const uint32_t slot = __atomic_fetch_add(&task->dirty_page_count, 1u, __ATOMIC_RELAXED);
                                    if (slot < task->sparse_cap)
                                    {
                                        uint8_t* sdst = task->sparse_buf + (uint64_t)slot * 4096ull;
                                        memcpy(sdst, lbuf + p_rel, p_len);
                                        task->dirty_pages[slot] = (DaemonDirtyPage){
                                            .page_index = (uint32_t)(p_off >> 12),
                                            .length = (uint32_t)p_len,
                                            .new_bytes = sdst,
                                            .old_bytes = 0,
                                        };
                                    }
                                }
                            }
                        }
                        task->page_dirty[t] = mask;
                        if (mask != 0)
                        {
                            __atomic_store_n(&task->mismatch, 1u, __ATOMIC_RELAXED);
                        }
                        if (task->init_tile_hashes != 0)
                        {
                            daemon_hash_slice_128(old_bytes + off, len, task->init_tile_hashes + t * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                        }
                    }
                }
            }
            else if (!daemon_pread_exact(fd, dst + off, len, off))
            {
                __atomic_store_n(&task->read_failed, 1u, __ATOMIC_RELAXED);
            }
        }
    }
}

typedef enum DaemonReadCmpOutcome
{
    DAEMON_RCMP_FALLBACK = 0,
    DAEMON_RCMP_EQUAL = 1,
    DAEMON_RCMP_CHANGED = 2,
} DaemonReadCmpOutcome;

static DaemonReadCmpOutcome daemon_read_and_compare(DaemonState* daemon, DaemonCachedInput* cin, const ForeignObject* old_obj, DaemonChangedInput* out, uint32_t* sparse_used, Arena* tmp)
{
    DaemonReadCmpOutcome outcome = DAEMON_RCMP_FALLBACK;
    const uint32_t saved_idx = out->input_index;
    *out = (DaemonChangedInput){ .input_index = saved_idx };
    if (cin->path.pointer != 0)
    {
        const int64_t tick = foreign_tick();
        const int fd = open(cin->path.pointer, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd >= 0)
        {
            struct stat fst = { 0 };
            if (fstat(fd, &fst) == 0 && S_ISREG(fst.st_mode))
            {
                const uint64_t new_size = (uint64_t)fst.st_size;
                const uint64_t fdev = (uint64_t)fst.st_dev;
                const uint64_t fino = (uint64_t)fst.st_ino;
                ForeignFileTimes times = foreign_file_times(&fst, tick);
                if (new_size == 0)
                {
                    if (cin->size == 0)
                    {
                        cin->dev = fdev;
                        cin->ino = fino;
                        cin->times = times;
                        outcome = DAEMON_RCMP_EQUAL;
                    }
                }
                else
                {
                    const uint8_t* old_bytes = cin->pinned != 0 ? cin->pinned->bytes : 0;
                    const bool same_size = old_bytes != 0 && new_size == cin->size;
                    const uint32_t tile_count = (uint32_t)((new_size + BUSTER_LD_READ_TILE_BYTES - 1ull) / BUSTER_LD_READ_TILE_BYTES);
                    const uint32_t flow_lanes = lane_flow_lanes(&daemon->flow);
                    const uint32_t max_lanes = (flow_lanes > 1 && daemon->lane_count > 1)
                                                   ? (flow_lanes < daemon->lane_count ? flow_lanes : daemon->lane_count)
                                                   : 1u;
                    const uint32_t use_lanes = (tile_count >= 2 && max_lanes > 1)
                                                   ? (tile_count < max_lanes ? tile_count : max_lanes)
                                                   : 1u;
                    if (!cin->overlay_active && same_size)
                    {
                        uint64_t* page_dirty = BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, tile_count);
                        bool scratch_ok = page_dirty != 0;
                        for (uint32_t l = 0; scratch_ok && l < use_lanes; l += 1)
                        {
                            scratch_ok = daemon_lane_scratch_ensure(daemon, l, BUSTER_LD_READ_TILE_BYTES, 0) != 0;
                        }
                        if (scratch_ok)
                        {
                            memset(page_dirty, 0, (uint64_t)tile_count * sizeof(uint64_t));
                            uint8_t* sbuf = daemon_sparse_page_buf_ensure(daemon);
                            const uint32_t used = sparse_used != 0 ? *sparse_used : 0u;
                            const uint32_t rem_sparse = used < BUSTER_LD_MAX_SPARSE_DIRTY_PAGES ? (BUSTER_LD_MAX_SPARSE_DIRTY_PAGES - used) : 0u;
                            DaemonDirtyPage* dpages = (sbuf != 0 && rem_sparse != 0) ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonDirtyPage, rem_sparse) : 0;
                            const uint8_t* old_tile_hashes = daemon_file_cache_get_tile_hashes(&daemon->file_cache, cin->pinned, tile_count);
                            uint8_t* init_tile_hashes = 0;
                            if (old_tile_hashes == 0 && new_size >= BUSTER_LD_HASH_FAST_THRESHOLD)
                            {
                                init_tile_hashes = malloc((uint64_t)tile_count * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                            }
                            DaemonReadCmpTask task = {
                                .daemon = daemon,
                                .fd = fd,
                                .mode = BUSTER_DAEMON_RCMP_MODE_L2_SPARSE,
                                .old_bytes = old_bytes,
                                .size = new_size,
                                .tile_count = tile_count,
                                .page_dirty = page_dirty,
                                .sparse_buf = (sbuf != 0 && dpages != 0) ? (sbuf + (uint64_t)used * 4096ull) : 0,
                                .sparse_cap = dpages != 0 ? rem_sparse : 0u,
                                .dirty_pages = dpages,
                                .old_tile_hashes = old_tile_hashes,
                                .init_tile_hashes = init_tile_hashes,
                            };
                            if (use_lanes > 1u)
                            {
                                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_READ_CMP, &task, use_lanes);
                                daemon_read_cmp_lane(&task);
                                lane_flow_round_end(&daemon->flow);
                            }
                            else
                            {
                                daemon_read_cmp_lane(&task);
                            }
                            if (init_tile_hashes != 0)
                            {
                                if (task.read_failed == 0)
                                {
                                    daemon_file_cache_install_tile_hashes(&daemon->file_cache, cin->pinned, init_tile_hashes, tile_count);
                                }
                                else
                                {
                                    free(init_tile_hashes);
                                }
                            }
                            if (task.read_failed == 0)
                            {
                                if (task.mismatch == 0)
                                {
                                    cin->dev = fdev;
                                    cin->ino = fino;
                                    cin->times = times;
                                    daemon_file_cache_refresh_times(&daemon->file_cache, cin->pinned, fdev, fino, times);
                                    outcome = DAEMON_RCMP_EQUAL;
                                }
                                else
                                {
                                    const uint32_t dcnt = task.dirty_page_count;
                                    bool done_sparse = false;
                                    if (dcnt != 0 && dcnt <= rem_sparse && task.sparse_buf != 0 &&
                                        daemon_file_cache_entry_is_exclusive(&daemon->file_cache, cin->pinned))
                                    {
                                        for (uint32_t i = 1; i < dcnt; i += 1)
                                        {
                                            const DaemonDirtyPage cur = dpages[i];
                                            uint32_t j = i;
                                            while (j > 0 && dpages[j - 1u].page_index > cur.page_index)
                                            {
                                                dpages[j] = dpages[j - 1u];
                                                j -= 1u;
                                            }
                                            dpages[j] = cur;
                                        }
                                        uint8_t* old_pool = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, (uint64_t)dcnt * 4096ull);
                                        if (old_pool != 0)
                                        {
                                            for (uint32_t k = 0; k < dcnt; k += 1)
                                            {
                                                const uint64_t p_off = (uint64_t)dpages[k].page_index * 4096ull;
                                                uint8_t* ob = old_pool + (uint64_t)k * 4096ull;
                                                memcpy(ob, old_bytes + p_off, dpages[k].length);
                                                dpages[k].old_bytes = ob;
                                            }
                                            if (sparse_used != 0)
                                            {
                                                *sparse_used += dcnt;
                                            }
                                            out->page_dirty = page_dirty;
                                            out->page_word_count = tile_count;
                                            out->sparse_in_place = true;
                                            out->dirty_pages = dpages;
                                            out->dirty_page_count = dcnt;
                                            out->new_dev = fdev;
                                            out->new_ino = fino;
                                            out->new_times = times;
                                            outcome = DAEMON_RCMP_CHANGED;
                                            done_sparse = true;
                                        }
                                    }
                                    if (!done_sparse)
                                    {
                                        uint64_t buf_cap = 0;
                                        uint8_t* buf = daemon_file_cache_buf_checkout(&daemon->file_cache, new_size, &buf_cap);
                                        if (buf != 0)
                                        {
                                            DaemonReadCmpTask rtask = {
                                                .daemon = daemon,
                                                .fd = fd,
                                                .mode = BUSTER_DAEMON_RCMP_MODE_READ_ONLY,
                                                .dst = buf,
                                                .size = new_size,
                                                .tile_count = tile_count,
                                            };
                                            if (use_lanes > 1u)
                                            {
                                                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_READ_CMP, &rtask, use_lanes);
                                                daemon_read_cmp_lane(&rtask);
                                                lane_flow_round_end(&daemon->flow);
                                            }
                                            else
                                            {
                                                daemon_read_cmp_lane(&rtask);
                                            }
                                            if (rtask.read_failed != 0)
                                            {
                                                daemon_file_cache_buf_recycle(&daemon->file_cache, buf, buf_cap);
                                            }
                                            else
                                            {
                                                DaemonFileEntry* adopted = daemon_file_cache_adopt(&daemon->file_cache, fdev, fino, new_size, buf_cap, &times, buf, true, false);
                                                if (adopted != 0)
                                                {
                                                    out->preloaded = adopted;
                                                    out->page_dirty = page_dirty;
                                                    out->page_word_count = tile_count;
                                                    outcome = DAEMON_RCMP_CHANGED;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        bool overlay_done = false;
                        const bool try_overlay = (cin->overlay_active || (!same_size && new_size >= BUSTER_LD_HASH_FAST_THRESHOLD)) &&
                                                 cin->pinned != 0 && cin->pinned->bytes != 0 && cin->pinned->size != 0 && old_obj != 0;
                        if (try_overlay)
                        {
                            const uint64_t base_size = cin->pinned->size;
                            const uint8_t* const base_bytes = cin->pinned->bytes;
                            const uint32_t base_scnt = cin->overlay_active ? cin->overlay_sec_count : old_obj->elf.section_count;
                            const uint64_t base_shdr_off = cin->overlay_active ? cin->base_shdr_off : old_obj->elf.section_offset;
                            Elf64_Ehdr eh = { 0 };
                            if (base_scnt > 1u && base_scnt < SHN_LORESERVE &&
                                base_shdr_off <= base_size && (uint64_t)base_scnt * sizeof(Elf64_Shdr) <= base_size - base_shdr_off &&
                                daemon_pread_exact(fd, &eh, sizeof(eh), 0) &&
                                eh.e_ident[EI_MAG0] == ELFMAG0 && eh.e_ident[EI_MAG1] == ELFMAG1 &&
                                eh.e_ident[EI_MAG2] == ELFMAG2 && eh.e_ident[EI_MAG3] == ELFMAG3 &&
                                eh.e_ident[EI_CLASS] == ELFCLASS64 && eh.e_ident[EI_DATA] == ELFDATA2LSB &&
                                eh.e_type == ET_REL && eh.e_machine == EM_X86_64 && eh.e_version == EV_CURRENT &&
                                eh.e_shentsize == sizeof(Elf64_Shdr) && eh.e_shnum == base_scnt &&
                                eh.e_shstrndx != 0u && eh.e_shstrndx < SHN_LORESERVE && eh.e_shstrndx < base_scnt &&
                                eh.e_shoff <= new_size && (uint64_t)eh.e_shnum * sizeof(Elf64_Shdr) <= new_size - eh.e_shoff)
                            {
                                Elf64_Shdr* nsh = BUSTER_ARENA_PUSH_ARRAY(tmp, Elf64_Shdr, base_scnt);
                                const uint32_t base_tile_count = (uint32_t)((base_size + BUSTER_LD_READ_TILE_BYTES - 1ull) / BUSTER_LD_READ_TILE_BYTES);
                                int64_t* tile_delta = BUSTER_ARENA_PUSH_ARRAY(tmp, int64_t, base_tile_count);
                                uint8_t* tile_state = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, base_tile_count);
                                uint8_t* tile_clean = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, base_tile_count);
                                uint32_t* dirty_secs = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, base_scnt);
                                const uint8_t** new_sec_ptrs = BUSTER_ARENA_PUSH_ARRAY(tmp, const uint8_t*, base_scnt);
                                uint8_t* sec_matches_base = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, base_scnt);
                                uint8_t* pre_sec_equal = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, base_scnt);
                                if (nsh != 0 && tile_delta != 0 && tile_state != 0 && tile_clean != 0 && dirty_secs != 0 &&
                                    new_sec_ptrs != 0 && sec_matches_base != 0 && pre_sec_equal != 0 &&
                                    daemon_pread_exact(fd, nsh, (uint64_t)base_scnt * sizeof(Elf64_Shdr), eh.e_shoff))
                                {
                                    memset(tile_state, 0, base_tile_count);
                                    memset(tile_clean, 0, base_tile_count);
                                    memset(new_sec_ptrs, 0, (uint64_t)base_scnt * sizeof(const uint8_t*));
                                    memset(sec_matches_base, 0, base_scnt);
                                    memset(pre_sec_equal, 0, base_scnt);
                                    bool meta_ok = true;
                                    uint64_t min_base_sec_off = UINT64_MAX;
                                    uint64_t max_base_sec_end = 0ull;
                                    uint32_t big_sec = 0u;
                                    uint64_t big_sec_size = 0ull;
                                    const uint8_t* const bsh_base = base_bytes + base_shdr_off;
                                    for (uint32_t s = 1u; meta_ok && s < base_scnt; s += 1u)
                                    {
                                        const Elf64_Shdr nhdr = nsh[s];
                                        if (nhdr.sh_type != SHT_NOBITS && (nhdr.sh_offset > new_size || nhdr.sh_size > new_size - nhdr.sh_offset))
                                        {
                                            meta_ok = false;
                                            break;
                                        }
                                        Elf64_Shdr bhdr;
                                        memcpy(&bhdr, bsh_base + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(bhdr));
                                        if (bhdr.sh_type != SHT_NOBITS && bhdr.sh_size != 0)
                                        {
                                            if (bhdr.sh_offset > base_size || bhdr.sh_size > base_size - bhdr.sh_offset)
                                            {
                                                meta_ok = false;
                                                break;
                                            }
                                            if (bhdr.sh_offset < min_base_sec_off)
                                            {
                                                min_base_sec_off = bhdr.sh_offset;
                                            }
                                            if (bhdr.sh_offset + bhdr.sh_size > max_base_sec_end)
                                            {
                                                max_base_sec_end = bhdr.sh_offset + bhdr.sh_size;
                                            }
                                            const uint32_t t0 = (uint32_t)(bhdr.sh_offset >> 16);
                                            const uint32_t t1 = (uint32_t)((bhdr.sh_offset + bhdr.sh_size - 1ull) >> 16);
                                            const bool ok_shift = nhdr.sh_type == bhdr.sh_type && nhdr.sh_size == bhdr.sh_size;
                                            const int64_t d = ok_shift ? ((int64_t)nhdr.sh_offset - (int64_t)bhdr.sh_offset) : 0;
                                            for (uint32_t t = t0; t <= t1; t += 1u)
                                            {
                                                if (!ok_shift)
                                                {
                                                    tile_state[t] = 2u;
                                                }
                                                else if (tile_state[t] == 0u)
                                                {
                                                    tile_state[t] = 1u;
                                                    tile_delta[t] = d;
                                                }
                                                else if (tile_state[t] == 1u && tile_delta[t] != d)
                                                {
                                                    tile_state[t] = 2u;
                                                }
                                            }
                                        }
                                        if (nhdr.sh_type != SHT_NOBITS && nhdr.sh_size >= (256ull << 10) &&
                                            nhdr.sh_size <= new_size / 2ull && nhdr.sh_size <= BUSTER_LD_OVERLAY_MAX_DIRTY_BYTES &&
                                            (nhdr.sh_type != bhdr.sh_type || nhdr.sh_size != bhdr.sh_size) &&
                                            nhdr.sh_size > big_sec_size)
                                        {
                                            big_sec = s;
                                            big_sec_size = nhdr.sh_size;
                                        }
                                    }
                                    const uint8_t* old_tile_hashes = 0;
                                    uint8_t* init_tile_hashes = 0;
                                    uint8_t* big_buf = 0;
                                    uint64_t big_buf_cap = 0ull;
                                    DaemonShiftedJob* shift_jobs = 0;
                                    uint32_t shift_job_count = 0u;
                                    if (meta_ok)
                                    {
                                        old_tile_hashes = daemon_file_cache_get_tile_hashes(&daemon->file_cache, cin->pinned, base_tile_count);
                                        if (old_tile_hashes == 0 && base_size >= BUSTER_LD_HASH_FAST_THRESHOLD)
                                        {
                                            init_tile_hashes = malloc((uint64_t)base_tile_count * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                                        }
                                        uint32_t big_tiles = 0u;
                                        if (big_sec != 0u)
                                        {
                                            big_buf = daemon_file_cache_buf_checkout(&daemon->file_cache, big_sec_size, &big_buf_cap);
                                            if (big_buf != 0)
                                            {
                                                big_tiles = (uint32_t)((big_sec_size + BUSTER_LD_READ_TILE_BYTES - 1ull) / BUSTER_LD_READ_TILE_BYTES);
                                            }
                                            else
                                            {
                                                big_sec = 0u;
                                                big_sec_size = 0ull;
                                            }
                                        }
                                        shift_jobs = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonShiftedJob, base_tile_count + big_tiles);
                                        if (shift_jobs == 0)
                                        {
                                            meta_ok = false;
                                        }
                                        else
                                        {
                                            for (uint32_t t = 0u; t < base_tile_count; t += 1u)
                                            {
                                                const uint64_t b_off = (uint64_t)t * BUSTER_LD_READ_TILE_BYTES;
                                                const uint64_t b_rem = base_size - b_off;
                                                const uint64_t b_len = b_rem < BUSTER_LD_READ_TILE_BYTES ? b_rem : BUSTER_LD_READ_TILE_BYTES;
                                                if (tile_state[t] == 1u)
                                                {
                                                    const int64_t n_off_s = (int64_t)b_off + tile_delta[t];
                                                    if (n_off_s >= 0 && (uint64_t)n_off_s <= new_size && b_len <= new_size - (uint64_t)n_off_s)
                                                    {
                                                        shift_jobs[shift_job_count++] = (DaemonShiftedJob){
                                                            .kind = DAEMON_SHIFT_JOB_CHECK,
                                                            .index = t,
                                                            .new_off = (uint64_t)n_off_s,
                                                            .dst_off = b_off,
                                                            .len = b_len,
                                                        };
                                                    }
                                                    else if (init_tile_hashes != 0)
                                                    {
                                                        shift_jobs[shift_job_count++] = (DaemonShiftedJob){
                                                            .kind = DAEMON_SHIFT_JOB_INIT_HASH,
                                                            .index = t,
                                                            .dst_off = b_off,
                                                            .len = b_len,
                                                        };
                                                    }
                                                }
                                                else if (init_tile_hashes != 0)
                                                {
                                                    shift_jobs[shift_job_count++] = (DaemonShiftedJob){
                                                        .kind = DAEMON_SHIFT_JOB_INIT_HASH,
                                                        .index = t,
                                                        .dst_off = b_off,
                                                        .len = b_len,
                                                    };
                                                }
                                            }
                                            if (big_sec != 0u && big_buf != 0)
                                            {
                                                const Elf64_Shdr big_hdr = nsh[big_sec];
                                                for (uint32_t bt = 0u; bt < big_tiles; bt += 1u)
                                                {
                                                    const uint64_t rel = (uint64_t)bt * BUSTER_LD_READ_TILE_BYTES;
                                                    const uint64_t rem = big_sec_size - rel;
                                                    const uint64_t blen = rem < BUSTER_LD_READ_TILE_BYTES ? rem : BUSTER_LD_READ_TILE_BYTES;
                                                    shift_jobs[shift_job_count++] = (DaemonShiftedJob){
                                                        .kind = DAEMON_SHIFT_JOB_DIRECT_READ,
                                                        .index = bt,
                                                        .new_off = big_hdr.sh_offset + rel,
                                                        .dst_off = rel,
                                                        .len = blen,
                                                    };
                                                }
                                            }
                                        }
                                    }
                                    const uint32_t ov_lanes = (shift_job_count >= 2u && max_lanes > 1u)
                                                                  ? (shift_job_count < max_lanes ? shift_job_count : max_lanes)
                                                                  : 1u;
                                    bool scratch_ok = meta_ok;
                                    for (uint32_t l = 0; scratch_ok && l < ov_lanes; l += 1u)
                                    {
                                        scratch_ok = daemon_lane_scratch_ensure(daemon, l, BUSTER_LD_READ_TILE_BYTES, 0) != 0;
                                    }
                                    if (!scratch_ok && init_tile_hashes != 0)
                                    {
                                        free(init_tile_hashes);
                                        init_tile_hashes = 0;
                                    }
                                    if (scratch_ok)
                                    {
                                        DaemonReadCmpTask otask = {
                                            .daemon = daemon,
                                            .fd = fd,
                                            .mode = BUSTER_DAEMON_RCMP_MODE_SHIFTED_TILES,
                                            .old_bytes = base_bytes,
                                            .size = new_size,
                                            .tile_count = base_tile_count,
                                            .old_tile_hashes = old_tile_hashes,
                                            .init_tile_hashes = init_tile_hashes,
                                            .base_size = base_size,
                                            .base_shdr_off = base_shdr_off,
                                            .ehdr_safe_skip = min_base_sec_off >= sizeof(Elf64_Ehdr),
                                            .shdr_tail_safe = max_base_sec_end <= base_shdr_off,
                                            .tile_delta = tile_delta,
                                            .tile_state = tile_state,
                                            .tile_clean = tile_clean,
                                            .shift_jobs = shift_jobs,
                                            .shift_job_count = shift_job_count,
                                            .direct_dst = big_buf,
                                        };
                                        if (shift_job_count != 0u)
                                        {
                                            if (ov_lanes > 1u)
                                            {
                                                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_READ_CMP, &otask, ov_lanes);
                                                daemon_read_cmp_lane(&otask);
                                                lane_flow_round_end(&daemon->flow);
                                            }
                                            else
                                            {
                                                daemon_read_cmp_lane(&otask);
                                            }
                                        }
                                        if (init_tile_hashes != 0)
                                        {
                                            if (otask.read_failed == 0)
                                            {
                                                daemon_file_cache_install_tile_hashes(&daemon->file_cache, cin->pinned, init_tile_hashes, base_tile_count);
                                            }
                                            else
                                            {
                                                free(init_tile_hashes);
                                            }
                                        }
                                        if (otask.read_failed == 0)
                                        {
                                            uint32_t dirty_sec_cnt = 0;
                                            uint64_t dirty_sec_bytes = 0ull;
                                            bool edge_read_failed = false;
                                            for (uint32_t s = 1u; !edge_read_failed && s < base_scnt; s += 1u)
                                            {
                                                const Elf64_Shdr nhdr = nsh[s];
                                                Elf64_Shdr bhdr;
                                                memcpy(&bhdr, bsh_base + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(bhdr));
                                                if (nhdr.sh_type == SHT_NOBITS || nhdr.sh_size == 0)
                                                {
                                                    if (bhdr.sh_type == nhdr.sh_type && bhdr.sh_size == nhdr.sh_size)
                                                    {
                                                        sec_matches_base[s] = 1u;
                                                    }
                                                }
                                                else if (s == big_sec && big_buf != 0)
                                                {
                                                    sec_matches_base[s] = 0u;
                                                    new_sec_ptrs[s] = big_buf;
                                                }
                                                else
                                                {
                                                    if (bhdr.sh_type == nhdr.sh_type && bhdr.sh_size == nhdr.sh_size)
                                                    {
                                                        const int64_t want_delta = (int64_t)nhdr.sh_offset - (int64_t)bhdr.sh_offset;
                                                        const uint32_t t0 = (uint32_t)(bhdr.sh_offset >> 16);
                                                        const uint32_t t1 = (uint32_t)((bhdr.sh_offset + bhdr.sh_size - 1ull) >> 16);
                                                        uint32_t clean_cnt = 0u;
                                                        uint32_t unclean_cnt = 0u;
                                                        for (uint32_t t = t0; t <= t1; t += 1u)
                                                        {
                                                            if (tile_clean[t] != 0u && tile_delta[t] == want_delta)
                                                            {
                                                                clean_cnt += 1u;
                                                            }
                                                            else
                                                            {
                                                                unclean_cnt += 1u;
                                                            }
                                                        }
                                                        if (unclean_cnt == 0u)
                                                        {
                                                            sec_matches_base[s] = 1u;
                                                            new_sec_ptrs[s] = base_bytes + bhdr.sh_offset;
                                                        }
                                                        else if (clean_cnt > 0u && unclean_cnt <= 2u)
                                                        {
                                                            bool edge_ok = true;
                                                            const uint64_t sec_base_lo = bhdr.sh_offset;
                                                            const uint64_t sec_base_hi = bhdr.sh_offset + bhdr.sh_size;
                                                            for (uint32_t t = t0; edge_ok && !edge_read_failed && t <= t1; t += 1u)
                                                            {
                                                                if (!(tile_clean[t] != 0u && tile_delta[t] == want_delta))
                                                                {
                                                                    const uint64_t tile_lo = (uint64_t)t * BUSTER_LD_READ_TILE_BYTES;
                                                                    const uint64_t tile_hi = tile_lo + BUSTER_LD_READ_TILE_BYTES;
                                                                    const uint64_t b_lo = tile_lo > sec_base_lo ? tile_lo : sec_base_lo;
                                                                    const uint64_t b_hi = tile_hi < sec_base_hi ? tile_hi : sec_base_hi;
                                                                    const uint64_t clen = b_hi - b_lo;
                                                                    const uint64_t n_lo = (uint64_t)((int64_t)b_lo + want_delta);
                                                                    uint8_t* const lbuf = daemon_lane_scratch_ensure(daemon, 0u, clen, 0);
                                                                    if (lbuf == 0 || !daemon_pread_exact(fd, lbuf, clen, n_lo))
                                                                    {
                                                                        edge_read_failed = true;
                                                                        edge_ok = false;
                                                                    }
                                                                    else
                                                                    {
                                                                        edge_ok = daemon_avx_bytes_equal(lbuf, base_bytes + b_lo, clen);
                                                                    }
                                                                }
                                                            }
                                                            if (edge_ok && !edge_read_failed)
                                                            {
                                                                sec_matches_base[s] = 1u;
                                                                new_sec_ptrs[s] = base_bytes + bhdr.sh_offset;
                                                            }
                                                        }
                                                    }
                                                    if (!edge_read_failed && sec_matches_base[s] == 0u)
                                                    {
                                                        dirty_secs[dirty_sec_cnt++] = s;
                                                        dirty_sec_bytes += nhdr.sh_size;
                                                    }
                                                }
                                            }
                                            const uint64_t total_dirty_bytes = dirty_sec_bytes + (big_buf != 0 ? big_sec_size : 0ull);
                                            if (!edge_read_failed && total_dirty_bytes <= new_size / 2ull && total_dirty_bytes <= BUSTER_LD_OVERLAY_MAX_DIRTY_BYTES)
                                            {
                                                uint8_t* dirty_pool = dirty_sec_bytes != 0ull ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, dirty_sec_bytes) : 0;
                                                bool dirty_ok = dirty_sec_bytes == 0ull || dirty_pool != 0;
                                                uint64_t pool_cursor = 0ull;
                                                for (uint32_t di = 0; dirty_ok && di < dirty_sec_cnt; di += 1u)
                                                {
                                                    const uint32_t s = dirty_secs[di];
                                                    const Elf64_Shdr nhdr = nsh[s];
                                                    uint8_t* const sec_buf = dirty_pool + pool_cursor;
                                                    pool_cursor += nhdr.sh_size;
                                                    if (!daemon_pread_exact(fd, sec_buf, nhdr.sh_size, nhdr.sh_offset))
                                                    {
                                                        dirty_ok = false;
                                                    }
                                                    else
                                                    {
                                                        Elf64_Shdr bhdr;
                                                        memcpy(&bhdr, bsh_base + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(bhdr));
                                                        if (nhdr.sh_type == bhdr.sh_type && nhdr.sh_size == bhdr.sh_size &&
                                                            daemon_avx_bytes_equal(sec_buf, base_bytes + bhdr.sh_offset, nhdr.sh_size))
                                                        {
                                                            sec_matches_base[s] = 1u;
                                                            new_sec_ptrs[s] = base_bytes + bhdr.sh_offset;
                                                        }
                                                        else
                                                        {
                                                            new_sec_ptrs[s] = sec_buf;
                                                        }
                                                    }
                                                }
                                                if (dirty_ok)
                                                {
                                                    bool all_cur_equal = true;
                                                    for (uint32_t s = 1u; s < base_scnt; s += 1u)
                                                    {
                                                        const Elf64_Shdr nhdr = nsh[s];
                                                        const bool cur_ov = cin->overlay_active && cin->cur_sec_overridden[s] != 0u;
                                                        if (!cur_ov && sec_matches_base[s] != 0u)
                                                        {
                                                            pre_sec_equal[s] = 1u;
                                                        }
                                                        else
                                                        {
                                                            Elf64_Shdr cur_hdr;
                                                            if (cin->overlay_active)
                                                            {
                                                                cur_hdr = cin->cur_shdrs[s];
                                                            }
                                                            else
                                                            {
                                                                memcpy(&cur_hdr, bsh_base + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(cur_hdr));
                                                            }
                                                            if (nhdr.sh_type != cur_hdr.sh_type || nhdr.sh_size != cur_hdr.sh_size)
                                                            {
                                                                pre_sec_equal[s] = 0u;
                                                            }
                                                            else if (nhdr.sh_type == SHT_NOBITS || nhdr.sh_size == 0)
                                                            {
                                                                pre_sec_equal[s] = 1u;
                                                            }
                                                            else
                                                            {
                                                                const uint8_t* cur_ptr = 0;
                                                                if (cur_ov)
                                                                {
                                                                    cur_ptr = cin->sec_overrides[s].bytes;
                                                                }
                                                                else
                                                                {
                                                                    Elf64_Shdr bhdr;
                                                                    memcpy(&bhdr, bsh_base + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(bhdr));
                                                                    cur_ptr = base_bytes + bhdr.sh_offset;
                                                                }
                                                                pre_sec_equal[s] = daemon_avx_bytes_equal(new_sec_ptrs[s], cur_ptr, nhdr.sh_size) ? 1u : 0u;
                                                            }
                                                            if (pre_sec_equal[s] == 0u)
                                                            {
                                                                all_cur_equal = false;
                                                            }
                                                        }
                                                    }
                                                    if (cin->overlay_active && all_cur_equal && new_size == cin->size &&
                                                        memcmp(&eh, &cin->cur_ehdr, sizeof(eh)) == 0 &&
                                                        memcmp(nsh, cin->cur_shdrs, (uint64_t)base_scnt * sizeof(Elf64_Shdr)) == 0)
                                                    {
                                                        cin->dev = fdev;
                                                        cin->ino = fino;
                                                        cin->times = times;
                                                        outcome = DAEMON_RCMP_EQUAL;
                                                    }
                                                    else
                                                    {
                                                        out->overlay_mode = true;
                                                        out->new_size = new_size;
                                                        out->new_dev = fdev;
                                                        out->new_ino = fino;
                                                        out->new_times = times;
                                                        out->new_ehdr = eh;
                                                        out->new_shdrs = nsh;
                                                        out->new_shdr_count = base_scnt;
                                                        out->new_shstr_sec = eh.e_shstrndx;
                                                        out->new_sec_ptrs = new_sec_ptrs;
                                                        out->sec_matches_base = sec_matches_base;
                                                        out->pre_sec_equal = pre_sec_equal;
                                                        out->owned_sec_idx = big_buf != 0 ? big_sec : 0u;
                                                        out->owned_sec_buf = big_buf;
                                                        out->owned_sec_cap = big_buf != 0 ? big_buf_cap : 0ull;
                                                        big_buf = 0;
                                                        outcome = DAEMON_RCMP_CHANGED;
                                                    }
                                                    overlay_done = true;
                                                }
                                            }
                                        }
                                    }
                                    if (big_buf != 0)
                                    {
                                        daemon_file_cache_buf_recycle(&daemon->file_cache, big_buf, big_buf_cap);
                                        big_buf = 0;
                                    }
                                }
                            }
                        }
                        if (!overlay_done)
                        {
                            uint64_t buf_cap = 0;
                            uint8_t* buf = daemon_file_cache_buf_checkout(&daemon->file_cache, new_size, &buf_cap);
                            if (buf != 0)
                            {
                                DaemonReadCmpTask task = {
                                    .daemon = daemon,
                                    .fd = fd,
                                    .mode = BUSTER_DAEMON_RCMP_MODE_READ_ONLY,
                                    .dst = buf,
                                    .size = new_size,
                                    .tile_count = tile_count,
                                };
                                if (use_lanes > 1u)
                                {
                                    lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_READ_CMP, &task, use_lanes);
                                    daemon_read_cmp_lane(&task);
                                    lane_flow_round_end(&daemon->flow);
                                }
                                else
                                {
                                    daemon_read_cmp_lane(&task);
                                }
                                if (task.read_failed != 0)
                                {
                                    daemon_file_cache_buf_recycle(&daemon->file_cache, buf, buf_cap);
                                }
                                else
                                {
                                    DaemonFileEntry* adopted = daemon_file_cache_adopt(&daemon->file_cache, fdev, fino, new_size, buf_cap, &times, buf, true, false);
                                    if (adopted != 0)
                                    {
                                        out->preloaded = adopted;
                                        outcome = DAEMON_RCMP_CHANGED;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            close(fd);
        }
    }
    return outcome;
}

// ---------------------------------------------------------------------------------------------------------------------
// Compact Changed-Only Sets, Maps & Atom Override Helpers
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonIdSet DaemonIdSet;
struct DaemonIdSet
{
    uint32_t* slots;
    uint32_t cap;
    uint32_t count;
    uint32_t min_id;
    uint32_t max_id;
};

typedef struct DaemonIdMap DaemonIdMap;
struct DaemonIdMap
{
    uint32_t* keys;
    uint32_t* vals;
    uint32_t cap;
    uint32_t count;
};

typedef struct DaemonSymDelta DaemonSymDelta;
struct DaemonSymDelta
{
    SymbolId sym;
    uint32_t obj_sec;
    uint64_t old_val;
    uint64_t new_val;
    uint64_t old_size;
    uint64_t new_size;
    uint32_t old_ref;
    uint32_t new_ref;
    uint64_t old_dbg_addr;
    uint64_t new_dbg_addr;
    bool shifted;
};

static uint32_t daemon_mix_u32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x85ebca6bu;
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    x ^= x >> 16;
    return x;
}

static bool daemon_id_set_contains(const DaemonIdSet* set, uint32_t id)
{
    bool found = false;
    if (set->count != 0 && id >= set->min_id && id <= set->max_id && id != 0)
    {
        const uint32_t mask = set->cap - 1u;
        uint32_t pos = daemon_mix_u32(id) & mask;
        while (set->slots[pos] != 0)
        {
            if (set->slots[pos] == id)
            {
                found = true;
                break;
            }
            pos = (pos + 1u) & mask;
        }
    }
    return found;
}

static bool daemon_id_set_insert(DaemonIdSet* set, Arena* arena, uint32_t id, bool* out_inserted)
{
    bool ok = id != 0;
    bool inserted = false;
    if (ok && (set->slots == 0 || (set->count + 1u) * 2u > set->cap))
    {
        const uint32_t new_cap = set->cap == 0 ? 64u : set->cap * 2u;
        uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, new_cap);
        if (next == 0)
        {
            ok = false;
        }
        else
        {
            memset(next, 0, (uint64_t)new_cap * sizeof(uint32_t));
            const uint32_t new_mask = new_cap - 1u;
            for (uint32_t i = 0; i < set->cap; i += 1)
            {
                const uint32_t k = set->slots[i];
                if (k != 0)
                {
                    uint32_t pos = daemon_mix_u32(k) & new_mask;
                    while (next[pos] != 0)
                    {
                        pos = (pos + 1u) & new_mask;
                    }
                    next[pos] = k;
                }
            }
            set->slots = next;
            set->cap = new_cap;
        }
    }
    if (ok)
    {
        const uint32_t mask = set->cap - 1u;
        uint32_t pos = daemon_mix_u32(id) & mask;
        while (set->slots[pos] != 0)
        {
            if (set->slots[pos] == id)
            {
                break;
            }
            pos = (pos + 1u) & mask;
        }
        if (set->slots[pos] == 0)
        {
            set->slots[pos] = id;
            set->count += 1;
            if (set->count == 1)
            {
                set->min_id = id;
                set->max_id = id;
            }
            else
            {
                if (id < set->min_id)
                {
                    set->min_id = id;
                }
                if (id > set->max_id)
                {
                    set->max_id = id;
                }
            }
            inserted = true;
        }
    }
    if (out_inserted != 0)
    {
        *out_inserted = inserted;
    }
    return ok;
}

static bool daemon_id_map_find(const DaemonIdMap* map, uint32_t key, uint32_t* out_val)
{
    bool found = false;
    *out_val = 0;
    if (map->count != 0 && key != 0)
    {
        const uint32_t mask = map->cap - 1u;
        uint32_t pos = daemon_mix_u32(key) & mask;
        while (map->keys[pos] != 0)
        {
            if (map->keys[pos] == key)
            {
                *out_val = map->vals[pos];
                found = true;
                break;
            }
            pos = (pos + 1u) & mask;
        }
    }
    return found;
}

static bool daemon_id_map_put(DaemonIdMap* map, Arena* arena, uint32_t key, uint32_t val)
{
    bool ok = key != 0;
    if (ok && (map->keys == 0 || (map->count + 1u) * 2u > map->cap))
    {
        const uint32_t new_cap = map->cap == 0 ? 64u : map->cap * 2u;
        uint32_t* nk = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, new_cap);
        uint32_t* nv = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, new_cap);
        if (nk == 0 || nv == 0)
        {
            ok = false;
        }
        else
        {
            memset(nk, 0, (uint64_t)new_cap * sizeof(uint32_t));
            const uint32_t new_mask = new_cap - 1u;
            for (uint32_t i = 0; i < map->cap; i += 1)
            {
                const uint32_t k = map->keys[i];
                if (k != 0)
                {
                    uint32_t pos = daemon_mix_u32(k) & new_mask;
                    while (nk[pos] != 0)
                    {
                        pos = (pos + 1u) & new_mask;
                    }
                    nk[pos] = k;
                    nv[pos] = map->vals[i];
                }
            }
            map->keys = nk;
            map->vals = nv;
            map->cap = new_cap;
        }
    }
    if (ok)
    {
        const uint32_t mask = map->cap - 1u;
        uint32_t pos = daemon_mix_u32(key) & mask;
        while (map->keys[pos] != 0 && map->keys[pos] != key)
        {
            pos = (pos + 1u) & mask;
        }
        if (map->keys[pos] == 0)
        {
            map->keys[pos] = key;
            map->count += 1;
        }
        map->vals[pos] = val;
    }
    return ok;
}

static DaemonAtomOverride* daemon_find_atom_override(DaemonLinkEntry* entry, AtomId atom)
{
    DaemonAtomOverride* found = 0;
    if (entry->override_count != 0 && atom != 0)
    {
        if (entry->override_count <= 8u)
        {
            for (uint32_t i = 0; i < entry->override_count; i += 1)
            {
                if (entry->overrides[i].atom == atom)
                {
                    found = &entry->overrides[i];
                    break;
                }
            }
        }
        else if (entry->override_slots != 0)
        {
            const uint32_t mask = entry->override_slot_cap - 1u;
            uint32_t pos = daemon_mix_u32(atom) & mask;
            while (entry->override_slots[pos] != 0)
            {
                const uint32_t idx = entry->override_slots[pos] - 1u;
                if (entry->overrides[idx].atom == atom)
                {
                    found = &entry->overrides[idx];
                    break;
                }
                pos = (pos + 1u) & mask;
            }
        }
    }
    return found;
}

static DaemonAtomOverride* daemon_ensure_atom_override(DaemonLinkEntry* entry, AtomId atom, bool* out_is_new)
{
    DaemonAtomOverride* existing = daemon_find_atom_override(entry, atom);
    bool is_new = false;
    if (existing == 0)
    {
        if (entry->override_arena.base == 0)
        {
            entry->override_arena = arena_reserve(16ull << 20);
        }
        if (entry->override_arena.base != 0)
        {
            if (entry->overrides == 0 || entry->override_count == entry->override_capacity)
            {
                const uint32_t next_cap = entry->override_capacity == 0 ? 256u : entry->override_capacity * 2u;
                DaemonAtomOverride* next = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, DaemonAtomOverride, next_cap);
                if (next != 0)
                {
                    if (entry->override_count != 0)
                    {
                        memcpy(next, entry->overrides, (uint64_t)entry->override_count * sizeof(DaemonAtomOverride));
                    }
                    entry->overrides = next;
                    entry->override_capacity = next_cap;
                }
            }
            if (entry->overrides != 0 && entry->override_count < entry->override_capacity)
            {
                if (entry->override_slots == 0 || (entry->override_count + 1u) * 2u > entry->override_slot_cap)
                {
                    const uint32_t next_scap = entry->override_slot_cap == 0 ? 512u : entry->override_slot_cap * 2u;
                    uint32_t* nslots = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, uint32_t, next_scap);
                    if (nslots != 0)
                    {
                        memset(nslots, 0, (uint64_t)next_scap * sizeof(uint32_t));
                        const uint32_t mask = next_scap - 1u;
                        for (uint32_t i = 0; i < entry->override_count; i += 1)
                        {
                            uint32_t pos = daemon_mix_u32(entry->overrides[i].atom) & mask;
                            while (nslots[pos] != 0)
                            {
                                pos = (pos + 1u) & mask;
                            }
                            nslots[pos] = i + 1u;
                        }
                        entry->override_slots = nslots;
                        entry->override_slot_cap = next_scap;
                    }
                }
                if (entry->override_slots != 0)
                {
                    const uint32_t idx = entry->override_count++;
                    entry->overrides[idx] = (DaemonAtomOverride){ .atom = atom };
                    const uint32_t mask = entry->override_slot_cap - 1u;
                    uint32_t pos = daemon_mix_u32(atom) & mask;
                    while (entry->override_slots[pos] != 0)
                    {
                        pos = (pos + 1u) & mask;
                    }
                    entry->override_slots[pos] = idx + 1u;
                    existing = &entry->overrides[idx];
                    is_new = true;
                }
            }
        }
    }
    *out_is_new = is_new;
    return existing;
}

static void daemon_push_extra_atom(DaemonLinkEntry* entry, AtomId atom)
{
    if (entry->override_arena.base != 0)
    {
        if (entry->extra_atoms == 0 || entry->extra_atom_count == entry->extra_atom_capacity)
        {
            const uint32_t next_cap = entry->extra_atom_capacity == 0 ? 256u : entry->extra_atom_capacity * 2u;
            AtomId* next = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, AtomId, next_cap);
            if (next != 0)
            {
                if (entry->extra_atom_count != 0)
                {
                    memcpy(next, entry->extra_atoms, (uint64_t)entry->extra_atom_count * sizeof(AtomId));
                }
                entry->extra_atoms = next;
                entry->extra_atom_capacity = next_cap;
            }
        }
        if (entry->extra_atoms != 0 && entry->extra_atom_count < entry->extra_atom_capacity)
        {
            entry->extra_atoms[entry->extra_atom_count++] = atom;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Tier 3 (patch_exact & patch_inc)
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonPatchAtomData DaemonPatchAtomData;
struct DaemonPatchAtomData
{
    AtomId atom;
    uint32_t object_id;
    uint32_t section_index;
    const uint8_t* raw_bytes;
    uint64_t new_size;
    uint64_t old_size;
    uint32_t fixup_begin;
    uint32_t fixup_count;
    uint32_t* offsets;
    SymbolId* targets;
    int32_t* addends;
    uint8_t* kinds;
    const int64_t* wide_addends;
    uint32_t wide_count;
    bool reused_fixups;
};

typedef struct DaemonPatchDebugData DaemonPatchDebugData;
struct DaemonPatchDebugData
{
    uint32_t kind;
    uint32_t object_id;
    uint32_t elf_section;
    uint32_t part_index;
    const uint8_t* raw_bytes;
    uint64_t new_size;
    const uint8_t* relocations;
    uint64_t relocation_count;
    bool relocate_section;
    bool unchanged;
};

typedef struct DaemonPatchObjectPlan DaemonPatchObjectPlan;
struct DaemonPatchObjectPlan
{
    uint32_t input_index;
    uint32_t object_id;
    DaemonFileEntry* new_file;
    bool adopted_preload;
    bool sparse_in_place;
    bool sparse_applied;
    bool shdr_clean;
    const DaemonDirtyPage* dirty_pages;
    uint32_t dirty_page_count;
    const uint8_t* new_bytes;
    uint64_t new_size;
    uint64_t new_dev;
    uint64_t new_ino;
    ForeignFileTimes new_times;
    const uint8_t* old_shdrs_snap;
    String8 old_shstr_snap;
    ImportSymbols old_syms;
    const uint64_t* page_dirty;
    uint32_t page_word_count;
    bool overlay_mode;
    Elf64_Ehdr new_ehdr;
    const Elf64_Shdr* new_shdrs;
    uint32_t new_shdr_count;
    uint16_t new_shstr_sec;
    const uint8_t** new_sec_ptrs;
    const uint8_t* sec_matches_base;
    uint32_t owned_sec_idx;
    uint8_t* owned_sec_buf;
    uint64_t owned_sec_cap;
    uint8_t** pending_sec_bufs;
    uint64_t* pending_sec_caps;
    Elf64_Shdr* pending_cur_shdrs;
    uint8_t* pending_cur_overridden;
    DaemonSecOverride* pending_sec_overrides;
    ImportElf new_elf;
    ImportSymbols new_syms;
    uint32_t symtab_sec;
    uint32_t strtab_sec;
    uint32_t shndx_sec;
    uint32_t* rela_for_sec;
    uint8_t* sec_equal;
    uint32_t atom_begin;
    uint32_t atom_end;
    uint32_t debug_begin;
    uint32_t debug_end;
};

static bool daemon_bit_test(const uint64_t* bits, uint32_t idx)
{
    return bits != 0 && (bits[idx / 64] & (UINT64_C(1) << (idx % 64))) != 0;
}

// Whether a fixup that an edit brings can be patched into the kept output (#5885): the writer takes it, by the rule of its
// own walk (executable_is_refused, with `rules` the kept link's), and the output has what it reads, which only a full
// link makes: a stub for a call to a dynamic symbol or an IFUNC, a GOT slot unless the access relaxes. `consumed` is
// whether it is the call of a TLS access before it, which writes nothing. A pair of the GOT isn't known by the kind of
// its accesses, so one that reads a pair can be patched only where the atom had it (daemon_fixups_have), and so can any
// other field that takes a dynamic symbol's or an IFUNC's address.
static bool daemon_fixup_fits(const Link* link, const ExecutableCapture* cap, const ExecutableShared* rules, uint8_t kind, int64_t addend, SymbolId target, uint8_t atom_class,
                              bool consumed)
{
    ExecutableCause cause = EXECUTABLE_CAUSE_NONE;
    const bool library = rules->scope == BUSTER_EXECUTABLE_SCOPE_SHARED;
    const bool dynamic = cap->dynamic_bits != 0 && daemon_bit_test(cap->dynamic_bits, target);
    const bool indirect = dynamic || executable_is_ifunc(link, target);
    const bool slot = cap->got_slots != 0 && cap->got_slots[target] != 0;
    const bool loads = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
    const bool far = cap->far_addresses != 0 && cap->far_addresses[target] != 0;
    const bool own = cap->relaxable_bits != 0 && daemon_bit_test(cap->relaxable_bits, target);
    const bool relaxes = loads && addend == -4 && !far && own;
    // Almost every field: a symbol of the image's that nothing preempts, called or measured from the field.
    const bool plain = own && (relaxes || kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PC32);
    bool has = !indirect;
    if (plain || consumed || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL)
    {
        has = true;
    }
    else if (kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PLTOFF64)
    {
        has = !indirect || (cap->stub_bits != 0 && daemon_bit_test(cap->stub_bits, target));
    }
    else if (kind == BUSTER_LINK_FIXUP_TLSLD)
    {
        has = !library || cap->tlsld_slot != 0;
    }
    else if (kind == BUSTER_LINK_FIXUP_TLSGD)
    {
        has = !library && slot;
    }
    else if (kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC)
    {
        has = !library && !dynamic;
    }
    else if (executable_kind_reads_got(kind))
    {
        has = relaxes || slot || executable_is_got_base(link, target);
    }
    return plain || (has && !executable_is_refused(link, rules, kind, target, atom_class, &cause));
}

// Whether one of an atom's fixups is of this kind, addend and target. A patch takes such a fixup by the decision that the
// kept link made for it, which stands only while nothing that the decision read has changed:
//   - the symbol: a changed one gets here with its name, binding, type, visibility and section as they were, in an object
//     with as many symbols, so that `target` is the same symbol resolved the same way (daemon_validate_one_symbol);
//   - the link's policy: an entry is kept for one directory and one list of arguments (daemon_entry_matches_key), and
//     another option's file, or a library found elsewhere, is another link (daemon_asked_same).
// Whatever else a decision comes to read has to stay the same too, or be compared before this, or the link is a full one.
static bool daemon_fixups_have(const DaemonFixups* fixups, uint8_t kind, int64_t addend, SymbolId target)
{
    bool found = false;
    for (uint32_t i = fixups->begin; !found && i < fixups->begin + fixups->count; i += 1)
    {
        if (fixups->targets[i] == target && (fixups->kinds[i] & BUSTER_LINK_FIXUP_KIND) == kind)
        {
            const bool wide = (fixups->kinds[i] & BUSTER_LINK_FIXUP_WIDE) != 0;
            found = (wide ? fixups->wide_addends[(uint32_t)fixups->addends[i]] : (int64_t)fixups->addends[i]) == addend;
        }
    }
    return found;
}

static bool daemon_reloc_sorts_ok(const Elf64_Rela* relas, uint32_t count)
{
    bool sorted = true;
    const uint8_t* bytes = (const uint8_t*)(const void*)relas;
    const __m512i cur_first = _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0);
    const __m512i cur_last = _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0);
    const __m512i prev_shuf = _mm512_set_epi64(6, 5, 4, 3, 2, 1, 0, 7);
    uint64_t prev_tail = 0;
    uint32_t i = 0;
    while (sorted && i + 8 <= count)
    {
        const uint8_t* at = bytes + (uint64_t)i * sizeof(Elf64_Rela);
        const __m512i r0 = _mm512_loadu_si512(at);
        const __m512i r1 = _mm512_loadu_si512(at + 64);
        const __m512i r2 = _mm512_loadu_si512(at + 128);
        const __m512i cur = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(r0, cur_first, r1), cur_last, r2);
        const __m512i shifted = _mm512_permutexvar_epi64(prev_shuf, cur);
        const __m512i prev = _mm512_mask_set1_epi64(shifted, 0x01u, (long long)prev_tail);
        const __mmask8 bad = _mm512_cmpgt_epu64_mask(prev, cur);
        sorted = bad == 0;
        prev_tail = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_permutexvar_epi64(_mm512_set1_epi64(7), cur)));
        i += 8;
    }
    if (sorted)
    {
        for (; i < count; i += 1)
        {
            uint64_t cur_off = 0;
            memcpy(&cur_off, bytes + (uint64_t)i * sizeof(Elf64_Rela), sizeof(cur_off));
            if (cur_off < prev_tail)
            {
                sorted = false;
                break;
            }
            prev_tail = cur_off;
        }
    }
    return sorted;
}

static bool daemon_range_clean(const uint64_t* page_dirty, uint32_t word_count, uint64_t offset, uint64_t length)
{
    bool clean = length == 0;
    if (!clean && page_dirty != 0 && word_count != 0)
    {
        const uint64_t first_page = offset >> 12;
        const uint64_t last_page = (offset + length - 1ull) >> 12;
        const uint64_t first_word = first_page >> 4;
        const uint64_t last_word = last_page >> 4;
        if (last_word < word_count)
        {
            clean = true;
            for (uint64_t w = first_word; clean && w <= last_word; w += 1)
            {
                const uint32_t bit0 = w == first_word ? (uint32_t)(first_page & 15u) : 0u;
                const uint32_t bit1 = w == last_word ? (uint32_t)(last_page & 15u) : 15u;
                const uint64_t hi_mask = (UINT64_C(1) << (bit1 + 1u)) - 1ull;
                const uint64_t want = hi_mask & ~((UINT64_C(1) << bit0) - 1ull);
                clean = (page_dirty[w] & want) == 0;
            }
        }
    }
    return clean;
}

static uint8_t* daemon_alloc_copy(Arena* tmp, const uint8_t* src, uint64_t len)
{
    uint8_t* out = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, len != 0 ? len : 1ull);
    if (out != 0 && len != 0 && src != 0)
    {
        memcpy(out, src, len);
    }
    return out;
}

static Elf64_Shdr daemon_old_shdr(const DaemonPatchObjectPlan* plan, const ForeignObject* old_obj, uint32_t sec)
{
    Elf64_Shdr hdr;
    if (plan != 0 && plan->sparse_in_place && plan->old_shdrs_snap != 0)
    {
        memcpy(&hdr, plan->old_shdrs_snap + (uint64_t)sec * sizeof(Elf64_Shdr), sizeof(hdr));
    }
    else
    {
        hdr = import_section_header(&old_obj->elf, sec);
    }
    return hdr;
}

static bool daemon_sparse_range_equal(const DaemonPatchObjectPlan* plan, uint64_t off, uint64_t len)
{
    bool equal = true;
    if (len != 0 && plan->dirty_pages != 0 && plan->dirty_page_count != 0)
    {
        const uint64_t end = off + len;
        const uint32_t first_pg = (uint32_t)(off >> 12);
        const uint32_t last_pg = (uint32_t)((end - 1ull) >> 12);
        uint32_t lo = 0;
        uint32_t hi = plan->dirty_page_count;
        while (lo < hi)
        {
            const uint32_t mid = lo + (hi - lo) / 2u;
            if (plan->dirty_pages[mid].page_index < first_pg)
            {
                lo = mid + 1u;
            }
            else
            {
                hi = mid;
            }
        }
        for (uint32_t k = lo; equal && k < plan->dirty_page_count; k += 1)
        {
            const DaemonDirtyPage* dp = &plan->dirty_pages[k];
            if (dp->page_index > last_pg)
            {
                break;
            }
            const uint64_t p_lo = (uint64_t)dp->page_index * 4096ull;
            const uint64_t p_hi = p_lo + dp->length;
            const uint64_t cmp_lo = off > p_lo ? off : p_lo;
            const uint64_t cmp_hi = end < p_hi ? end : p_hi;
            if (cmp_hi > cmp_lo)
            {
                equal = daemon_avx_bytes_equal(dp->old_bytes + (cmp_lo - p_lo), dp->new_bytes + (cmp_lo - p_lo), cmp_hi - cmp_lo);
            }
        }
    }
    return equal;
}

static const uint8_t* daemon_old_slice(const DaemonPatchObjectPlan* plan, const ForeignObject* old_obj, uint64_t off, uint64_t len, Arena* tmp)
{
    const uint8_t* result = (const uint8_t*)old_obj->bytes.pointer + off;
    if (plan != 0 && plan->sparse_applied && len != 0)
    {
        if (daemon_range_clean(plan->page_dirty, plan->page_word_count, off, len))
        {
            result = plan->new_bytes + off;
        }
        else
        {
            uint8_t* buf = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, len);
            result = buf;
            if (buf != 0)
            {
                memcpy(buf, plan->new_bytes + off, len);
                const uint64_t end = off + len;
                const uint32_t first_pg = (uint32_t)(off >> 12);
                const uint32_t last_pg = (uint32_t)((end - 1ull) >> 12);
                uint32_t lo = 0;
                uint32_t hi = plan->dirty_page_count;
                while (lo < hi)
                {
                    const uint32_t mid = lo + (hi - lo) / 2u;
                    if (plan->dirty_pages[mid].page_index < first_pg)
                    {
                        lo = mid + 1u;
                    }
                    else
                    {
                        hi = mid;
                    }
                }
                for (uint32_t k = lo; k < plan->dirty_page_count; k += 1)
                {
                    const DaemonDirtyPage* dp = &plan->dirty_pages[k];
                    if (dp->page_index > last_pg)
                    {
                        break;
                    }
                    const uint64_t p_lo = (uint64_t)dp->page_index * 4096ull;
                    const uint64_t p_hi = p_lo + dp->length;
                    const uint64_t ov_lo = off > p_lo ? off : p_lo;
                    const uint64_t ov_hi = end < p_hi ? end : p_hi;
                    if (ov_hi > ov_lo)
                    {
                        memcpy(buf + (ov_lo - off), dp->old_bytes + (ov_lo - p_lo), ov_hi - ov_lo);
                    }
                }
            }
        }
    }
    return result;
}

static Elf64_Shdr daemon_base_shdr(const DaemonCachedInput* cin, const ForeignObject* old_obj, uint32_t s)
{
    Elf64_Shdr hdr;
    const uint64_t shdr_off = cin->overlay_active ? cin->base_shdr_off : old_obj->elf.section_offset;
    memcpy(&hdr, cin->pinned->bytes + shdr_off + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(hdr));
    return hdr;
}

static Elf64_Shdr daemon_cur_shdr(const DaemonPatchObjectPlan* plan, const DaemonCachedInput* cin, const ForeignObject* old_obj, uint32_t s)
{
    Elf64_Shdr hdr;
    if (!(plan != 0 && plan->sparse_in_place && plan->old_shdrs_snap != 0) &&
        cin != 0 && cin->overlay_active && s < cin->overlay_sec_count)
    {
        hdr = cin->cur_shdrs[s];
    }
    else
    {
        hdr = daemon_old_shdr(plan, old_obj, s);
    }
    return hdr;
}

static const uint8_t* daemon_cur_sec_ptr(const DaemonPatchObjectPlan* plan, const DaemonCachedInput* cin, const ForeignObject* old_obj, uint32_t s, const Elf64_Shdr* ohdr, Arena* tmp)
{
    const uint8_t* ptr = 0;
    if (ohdr->sh_type != SHT_NOBITS && ohdr->sh_size != 0)
    {
        if (cin != 0 && cin->overlay_active && s < cin->overlay_sec_count)
        {
            if (cin->cur_sec_overridden[s] != 0)
            {
                ptr = cin->sec_overrides[s].bytes;
            }
            else if (cin->pinned != 0)
            {
                ptr = cin->pinned->bytes + daemon_base_shdr(cin, old_obj, s).sh_offset;
            }
        }
        else
        {
            ptr = daemon_old_slice(plan, old_obj, ohdr->sh_offset, ohdr->sh_size, tmp);
        }
    }
    return ptr;
}

static Elf64_Shdr daemon_plan_new_shdr(const DaemonPatchObjectPlan* plan, uint32_t s)
{
    return plan->overlay_mode ? plan->new_shdrs[s] : import_section_header(&plan->new_elf, s);
}

static String8 daemon_plan_new_sec_bytes(const DaemonPatchObjectPlan* plan, uint32_t s, const Elf64_Shdr* nhdr)
{
    String8 res = { 0 };
    if (nhdr->sh_type != SHT_NOBITS && nhdr->sh_size != 0)
    {
        res = plan->overlay_mode
                  ? (String8){ .pointer = (char*)(uintptr_t)plan->new_sec_ptrs[s], .length = nhdr->sh_size }
                  : import_section_bytes(&plan->new_elf, nhdr);
    }
    return res;
}

static const uint8_t* daemon_cin_persistent_sec_ptr(const DaemonCachedInput* cin, uint32_t s)
{
    const uint8_t* ptr = 0;
    if (cin != 0 && cin->overlay_active && s < cin->overlay_sec_count)
    {
        const Elf64_Shdr hdr = cin->cur_shdrs[s];
        if (hdr.sh_type != SHT_NOBITS && hdr.sh_size != 0)
        {
            if (cin->cur_sec_overridden[s] != 0)
            {
                ptr = cin->sec_overrides[s].bytes;
            }
            else if (cin->pinned != 0)
            {
                Elf64_Shdr bhdr;
                memcpy(&bhdr, cin->pinned->bytes + cin->base_shdr_off + (uint64_t)s * sizeof(Elf64_Shdr), sizeof(bhdr));
                ptr = cin->pinned->bytes + bhdr.sh_offset;
            }
        }
    }
    return ptr;
}

static const DaemonPatchObjectPlan* daemon_find_plan_for_object(const DaemonPatchObjectPlan* plans, uint32_t count, uint32_t obj_id)
{
    const DaemonPatchObjectPlan* found = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (plans[i].object_id == obj_id && plans[i].sparse_applied)
        {
            found = &plans[i];
            break;
        }
    }
    return found;
}

typedef struct DaemonCmpSlice DaemonCmpSlice;
struct DaemonCmpSlice
{
    const uint8_t* a;
    const uint8_t* b;
    uint64_t len;
    uint32_t obj_idx;
    uint32_t sec_idx;
};

typedef struct DaemonCmpRangesTask DaemonCmpRangesTask;
struct DaemonCmpRangesTask
{
    const DaemonCmpSlice* slices;
    uint32_t count;
    uint8_t* equal;
};

static void daemon_cmp_ranges_lane(void* argument)
{
    DaemonCmpRangesTask* task = argument;
    const Range64 range = lane_range(task->count);
    for (uint64_t i = range.begin; i < range.end; i += 1)
    {
        const DaemonCmpSlice s = task->slices[i];
        task->equal[i] = daemon_avx_bytes_equal(s.a, s.b, s.len) ? 1u : 0u;
    }
}

static void daemon_mark_chunks_dirty(const ExecutableCapture* cap, uint8_t* dirty_chunks, uint32_t* dirty_list, uint32_t* dirty_count, uint64_t offset, uint64_t size)
{
    if (size != 0 && offset != UINT64_MAX && cap->chunk_count != 0 && dirty_chunks != 0)
    {
        const uint64_t end = offset + size;
        uint32_t lo = 0;
        uint32_t hi = cap->chunk_count;
        while (lo < hi)
        {
            const uint32_t mid = lo + (hi - lo) / 2u;
            if (cap->chunk_boundaries[mid + 1] <= offset)
            {
                lo = mid + 1u;
            }
            else
            {
                hi = mid;
            }
        }
        for (uint32_t c = lo; c < cap->chunk_count; c += 1)
        {
            if (cap->chunk_boundaries[c] >= end)
            {
                break;
            }
            if (cap->chunk_boundaries[c + 1] > offset && dirty_chunks[c] == 0)
            {
                dirty_chunks[c] = 1;
                if (dirty_list != 0 && dirty_count != 0)
                {
                    dirty_list[(*dirty_count)++] = c;
                }
            }
        }
    }
}

static bool daemon_copy_file_slice(int fd, uint64_t src_off, uint64_t dst_off, uint64_t size, uint8_t* scratch_buf, uint64_t scratch_cap)
{
    bool ok = true;
    uint64_t done = 0;
    while (ok && done < size)
    {
        const uint64_t rem = size - done;
        const size_t chunk = rem < scratch_cap ? (size_t)rem : (size_t)scratch_cap;
        ok = daemon_pread_exact(fd, scratch_buf, chunk, src_off + done) &&
             daemon_pwrite_exact(fd, scratch_buf, chunk, dst_off + done);
        done += chunk;
    }
    return ok;
}

typedef struct DaemonAtomJob DaemonAtomJob;
struct DaemonAtomJob
{
    AtomId atom;
    uint64_t foff;
    uint64_t new_size;
    uint64_t span;
    uint32_t vaddr;
    // Where the job's bytes start in the atom, by whose start its fixups' offsets are: 0 but for a run of a pooled frame.
    uint32_t from;
    const uint8_t* raw_bytes;
    uint32_t fixup_begin;
    uint32_t fixup_count;
    const uint32_t* offsets;
    const SymbolId* targets;
    const int32_t* addends;
    const uint8_t* kinds;
    const int64_t* wide_addends;
    bool is_eh_hdr;
};

typedef struct DaemonAtomSlice DaemonAtomSlice;
struct DaemonAtomSlice
{
    uint32_t job_idx;
    uint64_t byte_begin;
    uint64_t byte_end;
    uint32_t fixup_begin;
    uint32_t fixup_end;
    bool shared;
};

typedef struct DaemonPatchAtomsTask DaemonPatchAtomsTask;
struct DaemonPatchAtomsTask
{
    DaemonState* daemon;
    int fd;
    const DaemonAtomJob* jobs;
    const DaemonAtomSlice* slices;
    uint32_t slice_count;
    uint8_t* shared_buf;
    ExecutablePatch base_patch;
    uint32_t next_slice;
    uint32_t failed;
};

static void daemon_patch_atoms_lane(void* argument)
{
    DaemonPatchAtomsTask* task = argument;
    const uint32_t my_lane = lane_index();
    for (;;)
    {
        const uint32_t si = __atomic_fetch_add(&task->next_slice, 1u, __ATOMIC_RELAXED);
        if (si >= task->slice_count || __atomic_load_n(&task->failed, __ATOMIC_RELAXED) != 0)
        {
            break;
        }
        const DaemonAtomSlice sl = task->slices[si];
        const DaemonAtomJob* job = &task->jobs[sl.job_idx];
        const uint64_t slice_len = sl.byte_end - sl.byte_begin;
        uint8_t* base_ptr = 0;
        uint8_t* write_ptr = 0;
        if (sl.shared)
        {
            base_ptr = task->shared_buf;
            write_ptr = task->shared_buf + sl.byte_begin;
        }
        else
        {
            base_ptr = daemon_lane_scratch_ensure(task->daemon, my_lane, job->span, 0);
            write_ptr = base_ptr;
        }
        if (base_ptr == 0)
        {
            __atomic_store_n(&task->failed, 1u, __ATOMIC_RELAXED);
            break;
        }
        const uint64_t raw_lo = sl.byte_begin < job->new_size ? sl.byte_begin : job->new_size;
        const uint64_t raw_hi = sl.byte_end < job->new_size ? sl.byte_end : job->new_size;
        if (raw_hi > raw_lo)
        {
            memcpy(base_ptr + raw_lo, job->raw_bytes + raw_lo, raw_hi - raw_lo);
        }
        if (sl.byte_end > raw_hi)
        {
            const uint64_t z_lo = raw_hi > sl.byte_begin ? raw_hi : sl.byte_begin;
            memset(base_ptr + z_lo, 0, sl.byte_end - z_lo);
        }
        bool slice_ok = true;
        if (sl.fixup_end > sl.fixup_begin)
        {
            ExecutablePatch ap = task->base_patch;
            ap.offsets = job->offsets;
            ap.targets = job->targets;
            ap.addends = job->addends;
            ap.kinds = job->kinds;
            ap.wide_addends = job->wide_addends;
            uint8_t* atom_start = (uint8_t*)((uintptr_t)base_ptr - job->from);
            const FixupId bad = executable_patch_range(&ap, atom_start, job->vaddr - job->from, sl.fixup_begin, sl.fixup_end);
            slice_ok = bad == 0;
        }
        if (!slice_ok || (!sl.shared && !daemon_pwrite_exact(task->fd, write_ptr, slice_len, job->foff + sl.byte_begin)))
        {
            __atomic_store_n(&task->failed, 1u, __ATOMIC_RELAXED);
        }
    }
}

typedef struct DaemonDebugJob DaemonDebugJob;
struct DaemonDebugJob
{
    ExecutableDebugPart part;
    uint64_t part_file_off;
    uint32_t kind;
    bool sorted;
};

typedef struct DaemonDebugTile DaemonDebugTile;
struct DaemonDebugTile
{
    uint32_t job_idx;
    uint32_t tile_idx;
};

typedef struct DaemonPatchDebugTask DaemonPatchDebugTask;
struct DaemonPatchDebugTask
{
    DaemonState* daemon;
    int fd;
    ExecutableDebugPatch dbg_patch;
    const DaemonDebugJob* jobs;
    const DaemonDebugTile* tiles;
    uint32_t tile_count;
    uint32_t failed;
};

static void daemon_patch_debug_lane(void* argument)
{
    DaemonPatchDebugTask* task = argument;
    const uint32_t my_lane = lane_index();
    const Range64 range = lane_range(task->tile_count);
    uint32_t active_job = UINT32_MAX;
    uint64_t reloc_cursor = UINT64_MAX;
    for (uint64_t ti = range.begin; ti < range.end; ti += 1)
    {
        if (__atomic_load_n(&task->failed, __ATOMIC_RELAXED) != 0)
        {
            break;
        }
        const DaemonDebugTile dt = task->tiles[ti];
        const DaemonDebugJob* job = &task->jobs[dt.job_idx];
        if (dt.job_idx != active_job)
        {
            active_job = dt.job_idx;
            reloc_cursor = UINT64_MAX;
        }
        const uint64_t lo = job->sorted ? (uint64_t)dt.tile_idx * BUSTER_LD_DEBUG_TILE_BYTES : 0ull;
        const uint64_t hi = job->sorted ? (lo + BUSTER_LD_DEBUG_TILE_BYTES < job->part.size ? lo + BUSTER_LD_DEBUG_TILE_BYTES : job->part.size) : job->part.size;
        const uint64_t len = hi - lo;
        uint8_t* buf = daemon_lane_scratch_ensure(task->daemon, my_lane, len, 0);
        if (buf == 0)
        {
            __atomic_store_n(&task->failed, 1u, __ATOMIC_RELAXED);
            break;
        }
        memcpy(buf, job->part.bytes + lo, len);
        bool ok = true;
        if (job->part.relocation_count != 0)
        {
            if (job->sorted)
            {
                ExecutableLaneError lerr = { 0 };
                uint8_t* biased = (uint8_t*)(uintptr_t)((uintptr_t)buf - lo);
                executable_debug_apply_cursor(&task->dbg_patch, &job->part, EXECUTABLE_SECTION_DEBUG_INFO + job->kind, job->part_file_off, biased, lo, hi, &reloc_cursor, &lerr);
                ok = lerr.error == EXECUTABLE_ERROR_NONE;
            }
            else
            {
                for (uint64_t r = 0; ok && r < job->part.relocation_count; r += 1)
                {
                    Elf64_Rela rel;
                    memcpy(&rel, job->part.relocations + r * sizeof(Elf64_Rela), sizeof(rel));
                    if (ELF64_R_TYPE(rel.r_info) == R_X86_64_NONE)
                    {
                        continue;
                    }
                    SymbolId bad_sym = 0;
                    ok = executable_debug_exact(&task->dbg_patch, &job->part, EXECUTABLE_SECTION_DEBUG_INFO + job->kind, rel, buf, 0, len, &bad_sym);
                }
            }
        }
        if (!ok || !daemon_pwrite_exact(task->fd, buf, len, job->part_file_off + lo))
        {
            __atomic_store_n(&task->failed, 1u, __ATOMIC_RELAXED);
        }
    }
}

typedef struct DaemonHashChunksTask DaemonHashChunksTask;
struct DaemonHashChunksTask
{
    DaemonState* daemon;
    int fd;
    const ExecutableCapture* cap;
    const uint32_t* dirty_list;
    uint32_t dirty_count;
    uint8_t* out_hashes;
    const uint8_t* shared_buf;
    uint64_t shared_foff;
    uint64_t shared_span;
    uint32_t failed;
};

static void daemon_hash_chunks_lane(void* argument)
{
    DaemonHashChunksTask* task = argument;
    const uint32_t my_lane = lane_index();
    const ExecutableCapture* cap = task->cap;
    const uint64_t digest_off = cap->build_id_digest_offset;
    const uint64_t digest_end = digest_off + BUSTER_EXECUTABLE_BUILD_ID_BYTES;
    const Range64 range = lane_range(task->dirty_count);
    for (uint64_t idx = range.begin; idx < range.end; idx += 1)
    {
        if (__atomic_load_n(&task->failed, __ATOMIC_RELAXED) != 0)
        {
            break;
        }
        const uint32_t c = task->dirty_list[idx];
        const uint64_t b0 = cap->chunk_boundaries[c];
        const uint64_t b1 = cap->chunk_boundaries[c + 1];
        const uint64_t clen = b1 - b0;
        const bool overlaps_digest = b0 < digest_end && b1 > digest_off;
        if (task->shared_buf != 0 && task->shared_span != 0 && b0 >= task->shared_foff &&
            b1 <= task->shared_foff + task->shared_span && !overlaps_digest)
        {
            ExecutableHash ch;
            executable_hash_begin(&ch);
            executable_hash_bytes(&ch, task->shared_buf + (b0 - task->shared_foff), clen);
            executable_hash_end(&ch, task->out_hashes + idx * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
            continue;
        }
        uint8_t* buf = daemon_lane_scratch_ensure(task->daemon, my_lane, clen, 0);
        if (buf == 0 || !daemon_pread_exact(task->fd, buf, clen, b0))
        {
            __atomic_store_n(&task->failed, 1u, __ATOMIC_RELAXED);
            break;
        }
        if (overlaps_digest)
        {
            const uint64_t z0 = b0 > digest_off ? b0 : digest_off;
            const uint64_t z1 = b1 < digest_end ? b1 : digest_end;
            memset(buf + (z0 - b0), 0, z1 - z0);
        }
        ExecutableHash ch;
        executable_hash_begin(&ch);
        executable_hash_bytes(&ch, buf, clen);
        executable_hash_end(&ch, task->out_hashes + idx * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
    }
}

// Whether an atom's section may change its size in place: the link gave it a slot (foreign_driver_slot_sizes, whose
// column follows the atoms the writer moves), so that this and the layout can't disagree about which sections do.
static bool daemon_atom_has_slot(const uint64_t* slot_sizes, AtomId atom)
{
    return slot_sizes != 0 && slot_sizes[atom] != 0;
}

#define BUSTER_DAEMON_DBG_KIND(sec) ((uint32_t)((sec) - EXECUTABLE_SECTION_DEBUG_INFO))

static bool daemon_debug_kind_from_section(const ImportElf* elf, const Elf64_Shdr* hdr, uint32_t* out_kind, bool* out_is_string_only)
{
    const uint32_t kind = foreign_debug_kind(elf, hdr);
    const bool matched = kind < BUSTER_EXECUTABLE_DEBUG_KINDS;
    *out_kind = kind;
    *out_is_string_only = matched && (kind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_STR) ||
                                      kind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_LINE_STR));
    return matched;
}

static ExecutableLayout daemon_make_debug_layout(const ExecutableCapture* cap)
{
    ExecutableLayout layout = {
        .pie = cap->pie,
        .crt = cap->crt,
        .base = cap->image_base,
    };
    const uint32_t n = cap->section_count < EXECUTABLE_SECTION_COUNT ? cap->section_count : EXECUTABLE_SECTION_COUNT;
    for (uint32_t s = 0; s < n; s += 1)
    {
        layout.sections[s].offset = cap->section_offsets[s];
        layout.sections[s].address = cap->section_addresses[s];
        layout.sections[s].size = cap->section_sizes[s];
        layout.section_index[s] = cap->section_indices[s];
    }
    return layout;
}

static bool daemon_eh_frame_records_match(const uint8_t* old_bytes, const uint8_t* new_bytes, uint64_t size)
{
    bool match = true;
    uint64_t off = 0;
    while (match && off + 4 <= size)
    {
        uint32_t olen = 0;
        uint32_t nlen = 0;
        memcpy(&olen, old_bytes + off, 4);
        memcpy(&nlen, new_bytes + off, 4);
        if (olen != nlen || olen == 0xffffffffu)
        {
            match = false;
        }
        else if (olen == 0)
        {
            off += 4;
            match = off == size || daemon_avx_bytes_equal(old_bytes + off, new_bytes + off, size - off);
            off = size;
        }
        else if (off + 4 + olen > size)
        {
            match = false;
        }
        else
        {
            if (off + 8 <= size)
            {
                uint32_t oid = 0;
                uint32_t nid = 0;
                memcpy(&oid, old_bytes + off + 4, 4);
                memcpy(&nid, new_bytes + off + 4, 4);
                match = (oid == 0) == (nid == 0);
            }
            off += 4 + olen;
        }
    }
    return match && off == size;
}

// The merged section of string literals that atom `atom` was, plus 1, or 0.
static uint32_t daemon_literal_section(const ForeignLiterals* literals, AtomId atom)
{
    return literals->sections_of != 0 ? literals->sections_of[atom] : 0;
}

static bool daemon_validate_one_symbol(const Link* link, const ExecutableCapture* cap, const ForeignLiterals* literals, const ImportSymbols* old_syms, const ImportObject* imp_obj,
                                       const DaemonPatchObjectPlan* plan, uint32_t si, bool strtab_equal, const uint64_t* slot_sizes,
                                       DaemonSymDelta** deltas, uint32_t* delta_count, uint32_t* delta_cap,
                                       DaemonIdMap* delta_map, DaemonIdSet* shifted_set, Arena* tmp)
{
    const Elf64_Sym osym = import_symbol(old_syms, si);
    const Elf64_Sym nsym = import_symbol(&plan->new_syms, si);
    uint32_t osec = 0;
    uint32_t nsec = 0;
    bool valid = import_symbol_section(old_syms, si, &osym, &osec) &&
                 import_symbol_section(&plan->new_syms, si, &nsym, &nsec) &&
                 osec == nsec && osym.st_info == nsym.st_info && osym.st_other == nsym.st_other;
    if (valid && !(strtab_equal && osym.st_name == nsym.st_name))
    {
        String8 on = { 0 };
        String8 nn = { 0 };
        valid = import_string(old_syms->names, osym.st_name, &on) &&
                import_string(plan->new_syms.names, nsym.st_name, &nn) &&
                on.length == nn.length && (on.length == 0 || memcmp(on.pointer, nn.pointer, on.length) == 0);
    }
    if (valid && (osym.st_value != nsym.st_value || osym.st_size != nsym.st_size))
    {
        const SymbolId lsym = si < imp_obj->symbol_count ? imp_obj->symbols[si] : 0;
        const AtomId satom = nsec < imp_obj->section_count ? imp_obj->section_atoms[nsec] : 0;
        const bool owned_by_this_sec = lsym != 0 && satom != 0 && lsym < link->symbols.count && link->symbols.atom[lsym] == satom;
        // A symbol of a merged string is in the pool, by a map of the section's bytes, and a pooled frame is written by its records.
        const bool merged = satom != 0 && (daemon_literal_section(literals, satom) != 0 || (cap->atom_kept_sizes != 0 && link->atoms.class[satom] == BUSTER_LINK_CLASS_EH_FRAME));
        const bool abs_sym = (osym.st_shndx != SHN_XINDEX && osec == SHN_ABS) || (lsym != 0 && lsym < link->symbols.count && link->symbols.source[lsym] == BUSTER_LINK_SOURCE_ABSOLUTE);
        if (osec == SHN_COMMON || abs_sym || merged)
        {
            valid = false;
        }
        else if (lsym != 0 && owned_by_this_sec)
        {
            bool do_shift = false;
            uint64_t new_off = 0;
            if (osym.st_value != nsym.st_value)
            {
                const bool has_dyn = link->symbols.dynamic_index != 0 && link->symbols.dynamic_index[lsym] != 0;
                const bool has_got = cap->got_slots != 0 && cap->got_slots[lsym] != 0;
                const bool has_tlsgd = cap->tlsgd_slots != 0 && cap->tlsgd_slots[lsym] != 0;
                const bool has_far = cap->far_addresses != 0 && cap->far_addresses[lsym] != 0;
                if (!daemon_atom_has_slot(slot_sizes, satom) || has_dyn || has_got || has_tlsgd || has_far || ELF64_ST_TYPE(nsym.st_info) == STT_SECTION)
                {
                    valid = false;
                }
                else
                {
                    new_off = cap->atom_addresses[satom] + nsym.st_value;
                    if (new_off > (uint64_t)INT32_MAX)
                    {
                        valid = false;
                    }
                    else
                    {
                        do_shift = true;
                    }
                }
            }
            if (valid)
            {
                uint32_t existing_idx_plus1 = 0;
                if (daemon_id_map_find(delta_map, lsym, &existing_idx_plus1))
                {
                    DaemonSymDelta* d = &(*deltas)[existing_idx_plus1 - 1u];
                    d->new_size = nsym.st_size;
                    if (do_shift)
                    {
                        d->shifted = true;
                        d->obj_sec = nsec;
                        d->new_val = nsym.st_value;
                        d->new_ref = (uint32_t)new_off;
                        if (cap->debug_addresses != 0)
                        {
                            d->new_dbg_addr = cap->image_base + new_off;
                        }
                        valid = daemon_id_set_insert(shifted_set, tmp, lsym, 0);
                    }
                }
                else
                {
                    if (*delta_count == *delta_cap)
                    {
                        const uint32_t ncap = *delta_cap == 0 ? 64u : (*delta_cap) * 2u;
                        DaemonSymDelta* next = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonSymDelta, ncap);
                        if (next == 0)
                        {
                            valid = false;
                        }
                        else
                        {
                            if (*delta_count != 0)
                            {
                                memcpy(next, *deltas, (uint64_t)(*delta_count) * sizeof(DaemonSymDelta));
                            }
                            *deltas = next;
                            *delta_cap = ncap;
                        }
                    }
                    if (valid)
                    {
                        const uint32_t d_idx = (*delta_count)++;
                        (*deltas)[d_idx] = (DaemonSymDelta){
                            .sym = lsym,
                            .obj_sec = nsec,
                            .old_val = link->symbols.value[lsym],
                            .new_val = do_shift ? nsym.st_value : link->symbols.value[lsym],
                            .old_size = link->symbols.size[lsym],
                            .new_size = nsym.st_size,
                            .old_ref = link->symbols.reference[lsym],
                            .new_ref = do_shift ? (uint32_t)new_off : link->symbols.reference[lsym],
                            .old_dbg_addr = cap->debug_addresses != 0 ? cap->debug_addresses[lsym] : 0ull,
                            .new_dbg_addr = (cap->debug_addresses != 0 && do_shift) ? (cap->image_base + new_off) : (cap->debug_addresses != 0 ? cap->debug_addresses[lsym] : 0ull),
                            .shifted = do_shift,
                        };
                        valid = daemon_id_map_put(delta_map, tmp, lsym, d_idx + 1u);
                        if (valid && do_shift)
                        {
                            valid = daemon_id_set_insert(shifted_set, tmp, lsym, 0);
                        }
                    }
                }
            }
        }
    }
    return valid;
}

static bool daemon_atom_can_reuse_fixups(const Link* link, const ExecutableCapture* cap, uint32_t rcount, uint32_t fb,
                                         const uint32_t* offsets, const SymbolId* targets, const uint8_t* kinds,
                                         const uint8_t* obytes, uint64_t old_size, const uint8_t* nbytes, uint64_t new_size,
                                         bool sec_bytes_equal, bool* out_can_reuse)
{
    bool valid = true;
    bool reuse = true;
    const bool shrink = new_size < old_size;
    const __m512i low_mask = _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND);
    const __m512i v_abs64 = _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS64);
    const __m512i v_abs32 = _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS32);
    const __m512i v_abs32s = _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS32S);
    const __m512i v_got = _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPCREL);
    const __m512i v_call_got = _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL_GOT);
    const __m512i v_load_got = _mm512_set1_epi8(BUSTER_LINK_FIXUP_LOAD_GOT);
    const __m512i v_tlsgd = _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSGD);
    const __m512i v_tlsld = _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSLD);

    for (uint32_t g = 0; valid && reuse && g < rcount; g += 64u)
    {
        const uint32_t left = rcount - g;
        const __mmask64 lane_m = left >= 64u ? ~0ull : ((UINT64_C(1) << left) - 1ull);
        const __m512i raw = _mm512_maskz_loadu_epi8(lane_m, kinds + fb + g);
        const __m512i k = _mm512_and_si512(raw, low_mask);
        const uint64_t m_tls = _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_tlsgd) | _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_tlsld);
        if (m_tls != 0)
        {
            reuse = false;
            break;
        }
        const uint64_t m_abs64 = _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_abs64);
        const uint64_t m_abs = m_abs64 | _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_abs32) | _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_abs32s);
        if (m_abs != 0)
        {
            if (cap->pie)
            {
                valid = false;
                break;
            }
            for (uint64_t m = m_abs; valid && m != 0; m &= m - 1ull)
            {
                const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                const SymbolId tgt = targets[fb + g + bit];
                if (link->symbols.source[tgt] == BUSTER_LINK_SOURCE_FOREIGN_SHARED)
                {
                    valid = false;
                }
            }
        }
        if (valid && !sec_bytes_equal)
        {
            const uint64_t m_got = _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_got) |
                                   _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_call_got) |
                                   _mm512_mask_cmpeq_epi8_mask(lane_m, k, v_load_got);
            for (uint64_t m = m_got; reuse && m != 0; m &= m - 1ull)
            {
                const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                const uint32_t off = offsets[fb + g + bit];
                const uint32_t pre = off >= 3u ? 3u : off;
                if (off > old_size || off > new_size || (pre != 0 && memcmp(obytes + off - pre, nbytes + off - pre, pre) != 0))
                {
                    reuse = false;
                }
            }
        }
        if (valid && reuse && shrink)
        {
            for (uint32_t j = 0; j < left && j < 64u; j += 1)
            {
                if ((uint64_t)offsets[fb + g + j] > new_size)
                {
                    reuse = false;
                    break;
                }
            }
        }
    }
    *out_can_reuse = reuse && valid;
    return valid;
}

// An .eh_frame atom's bytes that a patch has written: where they are in the file and the image, and how many.
typedef struct DaemonFrameBytes DaemonFrameBytes;
struct DaemonFrameBytes
{
    uint64_t offset;
    uint64_t address;
    uint64_t size;
};

// Rewrites .eh_frame_hdr's entries of the FDEs in the .eh_frame atoms that a patch has written, all of them (#5873). An
// entry is its function's address and its FDE's, from the header's start, 4 bytes each: an atom's are those whose second
// half is in it, 8 entries a compare, and the FDE there has the first. The entries are in the order of the functions, and
// those of one address in their FDEs' (executable_eh_frame_sort), which a fresh link would sort again where it changes:
// that is false, as is an entry that doesn't fit, or a read or a write that fails. `changed` says whether the header was
// written.
static bool daemon_patch_frame_header(DaemonState* daemon, int fd, const ExecutableCapture* cap, const DaemonFrameBytes* frames, uint32_t frame_count, Arena* tmp, bool* changed)
{
    const uint64_t offset = cap->section_offsets[EXECUTABLE_SECTION_EH_FRAME_HDR];
    const uint64_t size = cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR];
    const int64_t address = (int64_t)(cap->image_base + cap->section_addresses[EXECUTABLE_SECTION_EH_FRAME_HDR]);
    uint8_t* header = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, size);
    bool result = header != 0 && daemon_pread_exact(fd, header, size, offset);
    uint32_t count = 0;
    if (result)
    {
        memcpy(&count, header + 8, sizeof(count));
        // A header without a table has nothing to rewrite.
        count = 12 + (uint64_t)count * 8 <= size ? count : 0;
    }
    uint8_t* entries = header != 0 ? header + 12 : 0;
    *changed = false;
    for (uint32_t f = 0; result && count != 0 && f < frame_count; f += 1)
    {
        const DaemonFrameBytes* frame = &frames[f];
        const int64_t start = (int64_t)frame->address - address;
        uint8_t* bytes = daemon_lane_scratch_ensure(daemon, 0, frame->size, tmp);
        result = bytes != 0 && start == (int32_t)start && daemon_pread_exact(fd, bytes, frame->size, frame->offset);
        const __m512i starts = _mm512_set1_epi64((int64_t)((uint64_t)(uint32_t)start << 32));
        const __m512i sizes = _mm512_set1_epi64((int64_t)frame->size);
        for (uint32_t first = 0; result && first < count; first += 8)
        {
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, count - first < 8 ? count - first : 8);
            const __m512i group = _mm512_maskz_loadu_epi64(lanes, entries + (uint64_t)first * 8);
            _Alignas(64) uint64_t record[8];
            const __m512i records = _mm512_srli_epi64(_mm512_sub_epi32(group, starts), 32);
            _mm512_store_si512(record, records);
            for (uint32_t hits = _mm512_mask_cmplt_epu64_mask(lanes, records, sizes); result && hits != 0; hits &= hits - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(hits);
                int32_t begin = 0;
                result = record[lane] + 12 <= frame->size;
                if (result)
                {
                    memcpy(&begin, bytes + record[lane] + 8, sizeof(begin));
                }
                const int64_t function = start + (int64_t)record[lane] + 8 + begin;
                const int32_t entry = (int32_t)function;
                result = result && function == entry;
                if (result)
                {
                    memcpy(entries + (uint64_t)(first + lane) * 8, &entry, sizeof(entry));
                    *changed = true;
                }
            }
        }
    }
    for (uint32_t first = 0; result && *changed && first + 1 < count; first += 8)
    {
        const uint32_t left = count - 1 - first;
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, left < 8 ? left : 8);
        // Each entry as one number, its function's address above its FDE's, both signed.
        const __m512i sign = _mm512_set1_epi64((int64_t)(1ull << 31));
        const __m512i here = _mm512_xor_si512(_mm512_rol_epi64(_mm512_maskz_loadu_epi64(lanes, entries + (uint64_t)first * 8), 32), sign);
        const __m512i next = _mm512_xor_si512(_mm512_rol_epi64(_mm512_maskz_loadu_epi64(lanes, entries + (uint64_t)first * 8 + 8), 32), sign);
        result = _mm512_mask_cmpgt_epi64_mask(lanes, here, next) == 0;
    }
    return result && (!*changed || daemon_pwrite_exact(fd, header, size, offset));
}

static bool daemon_try_patch(DaemonState* daemon, DaemonLinkEntry* entry, DaemonChangedInput* changed_inputs, uint32_t changed_count)
{
    const ExecutableCapture* cap = &entry->capture;
    const Foreign* foreign = &entry->foreign;
    Link* link = &entry->converted.link;
    // A map lists the sections' sizes, which a patch doesn't write again: with one, a size that changes relinks.
    const bool incremental = entry->driver.incremental && entry->driver.map_path == 0 && !entry->driver.print_map;
    const uint64_t* slot_sizes = incremental ? entry->slot_sizes : 0;
    // Whether the link pooled its CIEs (--dedup-unwind), and its literals' merge (--merge-strings), by which an edit of what
    // they merged is patched or not (linker/daemon_merged.c).
    const bool pooled = cap->atom_kept_sizes != 0;
    const ForeignLiterals* literals = &entry->literals;
    // An edit can split a folded class and change references in other inputs.
    bool valid = cap->captured && !entry->driver.gc && !entry->driver.icf &&
                 changed_count >= 1 && changed_count <= BUSTER_LD_MAX_PATCH_OBJECTS &&
                 entry->atom_object != 0 && entry->rev_begin != 0;
    if (valid && entry->driver.strip_all == false && cap->section_offsets[EXECUTABLE_SECTION_SYMTAB] != 0 && cap->symbol_symtab_index == 0)
    {
        valid = false;
    }

    Scratch scratch = scratch_begin(0);
    Arena* tmp = scratch.arena;

    DaemonPatchObjectPlan* obj_plans = valid ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonPatchObjectPlan, changed_count) : 0;
    valid = valid && obj_plans != 0;
    if (obj_plans != 0)
    {
        memset(obj_plans, 0, (uint64_t)changed_count * sizeof(DaemonPatchObjectPlan));
    }

    uint32_t total_patch_atoms = 0;
    uint32_t total_patch_debug = 0;
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        const DaemonChangedInput* ch = &changed_inputs[ci];
        const uint32_t in_idx = ch->input_index;
        valid = in_idx < entry->input_count && entry->inputs[in_idx].object_id != 0 &&
                !foreign->inputs[in_idx].given && foreign->inputs[in_idx].kind == FOREIGN_KIND_OBJECT;
        if (valid)
        {
            const uint32_t obj_id = entry->inputs[in_idx].object_id;
            DaemonCachedInput* cin = &entry->inputs[in_idx];
            const ForeignObject* old_obj = &foreign->objects[obj_id];
            const ImportObject* imp_obj = &entry->converted.objects[obj_id];
            const uint32_t old_scnt = cin->overlay_active ? cin->overlay_sec_count : old_obj->elf.section_count;
            valid = old_obj->member == 0 && old_obj->library == 0;
            if (valid && ch->sparse_in_place && !cin->overlay_active)
            {
                DaemonFileEntry* pinned = cin->pinned;
                const uint64_t old_pinned = pinned != 0 ? (uint64_t)(uintptr_t)pinned->bytes : 0ull;
                valid = pinned != 0 && !pinned->retired && pinned->size != 0 &&
                        old_pinned == (uint64_t)(uintptr_t)old_obj->bytes.pointer &&
                        ch->dirty_pages != 0 && ch->dirty_page_count != 0 && ch->page_dirty != 0;
                const uint8_t* old_base = valid ? (const uint8_t*)old_obj->bytes.pointer : 0;
                const uint64_t shdr_off = old_obj->elf.section_offset;
                const uint64_t shdr_len = (uint64_t)old_obj->elf.section_count * sizeof(Elf64_Shdr);
                const bool shdr_clean = valid && daemon_range_clean(ch->page_dirty, ch->page_word_count, shdr_off, shdr_len);
                const uint8_t* old_shdrs_snap = !valid ? 0 : (shdr_clean ? (old_base + shdr_off) : daemon_alloc_copy(tmp, old_base + shdr_off, shdr_len));
                const uint64_t shstr_len = old_obj->elf.section_names.length;
                const uint64_t shstr_off = shstr_len != 0 ? (uint64_t)(old_obj->elf.section_names.pointer - old_obj->bytes.pointer) : 0ull;
                const bool shstr_clean = shstr_len == 0 || (valid && daemon_range_clean(ch->page_dirty, ch->page_word_count, shstr_off, shstr_len));
                char* old_shstr_ptr = !valid ? 0 : ((shstr_clean || shstr_len == 0) ? (char*)(uintptr_t)old_obj->elf.section_names.pointer : (char*)daemon_alloc_copy(tmp, old_base + shstr_off, shstr_len));
                ImportSymbols old_syms_snap = old_obj->symbols;
                valid = valid && old_shdrs_snap != 0 && (shstr_len == 0 || old_shstr_ptr != 0);
                if (valid && old_syms_snap.entries.length != 0)
                {
                    const uint64_t sym_off = (uint64_t)(old_syms_snap.entries.pointer - old_obj->bytes.pointer);
                    if (!daemon_range_clean(ch->page_dirty, ch->page_word_count, sym_off, old_syms_snap.entries.length))
                    {
                        uint8_t* cp = daemon_alloc_copy(tmp, old_base + sym_off, old_syms_snap.entries.length);
                        old_syms_snap.entries.pointer = (char*)cp;
                        valid = cp != 0;
                    }
                }
                if (valid && old_syms_snap.names.length != 0)
                {
                    const uint64_t str_off = (uint64_t)(old_syms_snap.names.pointer - old_obj->bytes.pointer);
                    if (!daemon_range_clean(ch->page_dirty, ch->page_word_count, str_off, old_syms_snap.names.length))
                    {
                        uint8_t* cp = daemon_alloc_copy(tmp, old_base + str_off, old_syms_snap.names.length);
                        old_syms_snap.names.pointer = (char*)cp;
                        valid = cp != 0;
                    }
                }
                if (valid && old_syms_snap.extended.length != 0)
                {
                    const uint64_t ext_off = (uint64_t)(old_syms_snap.extended.pointer - old_obj->bytes.pointer);
                    if (!daemon_range_clean(ch->page_dirty, ch->page_word_count, ext_off, old_syms_snap.extended.length))
                    {
                        uint8_t* cp = daemon_alloc_copy(tmp, old_base + ext_off, old_syms_snap.extended.length);
                        old_syms_snap.extended.pointer = (char*)cp;
                        valid = cp != 0;
                    }
                }
                if (valid)
                {
                    uint32_t* rela_for_sec = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, old_obj->elf.section_count);
                    uint8_t* sec_equal = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, old_obj->elf.section_count);
                    valid = rela_for_sec != 0 && sec_equal != 0;
                    if (valid)
                    {
                        memset(rela_for_sec, 0, (uint64_t)old_obj->elf.section_count * sizeof(uint32_t));
                        memset(sec_equal, 0, old_obj->elf.section_count);
                        obj_plans[ci] = (DaemonPatchObjectPlan){
                            .input_index = in_idx,
                            .object_id = obj_id,
                            .sparse_in_place = true,
                            .dirty_pages = ch->dirty_pages,
                            .dirty_page_count = ch->dirty_page_count,
                            .new_bytes = pinned->bytes,
                            .new_size = pinned->size,
                            .new_dev = ch->new_dev,
                            .new_ino = ch->new_ino,
                            .new_times = ch->new_times,
                            .shdr_clean = shdr_clean,
                            .old_shdrs_snap = old_shdrs_snap,
                            .old_shstr_snap = (String8){ .pointer = old_shstr_ptr, .length = shstr_len },
                            .old_syms = old_syms_snap,
                            .page_dirty = ch->page_dirty,
                            .page_word_count = ch->page_word_count,
                            .rela_for_sec = rela_for_sec,
                            .sec_equal = sec_equal,
                        };
                        for (uint32_t k = 0; k < ch->dirty_page_count; k += 1)
                        {
                            const DaemonDirtyPage* dp = &ch->dirty_pages[k];
                            memcpy(pinned->bytes + (uint64_t)dp->page_index * 4096ull, dp->new_bytes, dp->length);
                        }
                        obj_plans[ci].sparse_applied = true;
                        const String8 nbytes = { .pointer = (char*)pinned->bytes, .length = pinned->size };
                        ImportElf nelf = { 0 };
                        ImportSymbols nsyms = { 0 };
                        const ImportResult r1 = import_elf(&nelf, nbytes, ET_REL, NULL);
                        const ImportResult r2 = r1.error == IMPORT_ERROR_NONE ? import_symbols(&nelf, &nsyms) : r1;
                        uint32_t new_first_global = 0;
                        uint32_t strtab_sec = 0;
                        if (r2.error == IMPORT_ERROR_NONE)
                        {
                            const Elf64_Shdr sym_hdr = import_section_header(&nelf, nsyms.section);
                            new_first_global = sym_hdr.sh_info;
                            strtab_sec = sym_hdr.sh_link;
                        }
                        valid = r2.error == IMPORT_ERROR_NONE && nelf.section_count == old_obj->elf.section_count &&
                                nsyms.count == old_obj->symbols.count && new_first_global == old_obj->first_global &&
                                strtab_sec < nelf.section_count;
                        if (valid)
                        {
                            obj_plans[ci].new_elf = nelf;
                            obj_plans[ci].new_syms = nsyms;
                            obj_plans[ci].symtab_sec = nsyms.section;
                            obj_plans[ci].strtab_sec = strtab_sec;
                            total_patch_atoms += imp_obj->section_count;
                            total_patch_debug += BUSTER_EXECUTABLE_DEBUG_KINDS;
                        }
                    }
                }
            }
            else if (valid && ch->overlay_mode)
            {
                const uint32_t scnt = ch->new_shdr_count;
                valid = cin->pinned != 0 && ch->new_shdrs != 0 && scnt == old_scnt &&
                        ch->new_sec_ptrs != 0 && ch->sec_matches_base != 0 && ch->pre_sec_equal != 0 &&
                        ch->new_shstr_sec < scnt && ch->new_shdrs[ch->new_shstr_sec].sh_type == SHT_STRTAB;
                uint32_t symtab_sec = 0;
                uint32_t symtab_count = 0;
                uint32_t shndx_sec = 0;
                for (uint32_t s = 1; valid && s < scnt; s += 1)
                {
                    if (ch->new_shdrs[s].sh_type == SHT_SYMTAB)
                    {
                        symtab_sec = s;
                        symtab_count += 1u;
                    }
                }
                valid = valid && symtab_count == 1u && symtab_sec == old_obj->symbols.section;
                uint64_t sym_entries = 0;
                uint32_t strtab_sec = 0;
                uint32_t new_first_global = 0;
                if (valid)
                {
                    const Elf64_Shdr sym_hdr = ch->new_shdrs[symtab_sec];
                    strtab_sec = sym_hdr.sh_link;
                    new_first_global = sym_hdr.sh_info;
                    valid = import_table(&sym_hdr, sizeof(Elf64_Sym), &sym_entries) && sym_entries >= 1 &&
                            sym_entries <= UINT32_MAX && sym_entries == old_obj->symbols.count &&
                            new_first_global == old_obj->first_global &&
                            strtab_sec != SHN_UNDEF && strtab_sec < scnt &&
                            ch->new_shdrs[strtab_sec].sh_type == SHT_STRTAB;
                }
                if (valid)
                {
                    uint32_t shndx_count = 0;
                    for (uint32_t s = 1; valid && s < scnt; s += 1)
                    {
                        if (ch->new_shdrs[s].sh_type == SHT_SYMTAB_SHNDX && ch->new_shdrs[s].sh_link == symtab_sec)
                        {
                            uint64_t ext_entries = 0;
                            shndx_sec = s;
                            shndx_count += 1u;
                            valid = shndx_count == 1u && import_table(&ch->new_shdrs[s], sizeof(uint32_t), &ext_entries) &&
                                    ext_entries == sym_entries;
                        }
                    }
                }
                if (valid)
                {
                    const uint8_t* sym_ptr = ch->new_sec_ptrs[symtab_sec];
                    const uint8_t* str_ptr = ch->new_sec_ptrs[strtab_sec];
                    const uint8_t* shstr_ptr = ch->new_sec_ptrs[ch->new_shstr_sec];
                    const uint8_t* ext_ptr = shndx_sec != 0 ? ch->new_sec_ptrs[shndx_sec] : 0;
                    const uint64_t shstr_len = ch->new_shdrs[ch->new_shstr_sec].sh_size;
                    const uint64_t str_len = ch->new_shdrs[strtab_sec].sh_size;
                    const uint64_t ext_len = shndx_sec != 0 ? ch->new_shdrs[shndx_sec].sh_size : 0ull;
                    valid = sym_ptr != 0 && (str_len == 0 || str_ptr != 0) && (shstr_len == 0 || shstr_ptr != 0) &&
                            (shndx_sec == 0 || ext_len == 0 || ext_ptr != 0);
                    if (valid)
                    {
                        uint32_t* rela_for_sec = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, scnt);
                        uint8_t* sec_equal = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, scnt);
                        valid = rela_for_sec != 0 && sec_equal != 0;
                        if (valid)
                        {
                            memset(rela_for_sec, 0, (uint64_t)scnt * sizeof(uint32_t));
                            memcpy(sec_equal, ch->pre_sec_equal, scnt);
                            const ImportElf nelf = {
                                .section_count = scnt,
                                .section_names = { .pointer = (char*)(uintptr_t)shstr_ptr, .length = shstr_len },
                            };
                            const ImportSymbols nsyms = {
                                .section = symtab_sec,
                                .entries = { .pointer = (char*)(uintptr_t)sym_ptr, .length = ch->new_shdrs[symtab_sec].sh_size },
                                .count = (uint32_t)sym_entries,
                                .names = { .pointer = (char*)(uintptr_t)str_ptr, .length = str_len },
                                .extended = { .pointer = (char*)(uintptr_t)ext_ptr, .length = ext_len },
                            };
                            obj_plans[ci] = (DaemonPatchObjectPlan){
                                .input_index = in_idx,
                                .object_id = obj_id,
                                .overlay_mode = true,
                                .new_size = ch->new_size,
                                .new_dev = ch->new_dev,
                                .new_ino = ch->new_ino,
                                .new_times = ch->new_times,
                                .new_ehdr = ch->new_ehdr,
                                .new_shdrs = ch->new_shdrs,
                                .new_shdr_count = scnt,
                                .new_shstr_sec = ch->new_shstr_sec,
                                .new_sec_ptrs = ch->new_sec_ptrs,
                                .sec_matches_base = ch->sec_matches_base,
                                .owned_sec_idx = ch->owned_sec_idx,
                                .owned_sec_buf = ch->owned_sec_buf,
                                .owned_sec_cap = ch->owned_sec_cap,
                                .new_elf = nelf,
                                .new_syms = nsyms,
                                .symtab_sec = symtab_sec,
                                .strtab_sec = strtab_sec,
                                .shndx_sec = shndx_sec,
                                .rela_for_sec = rela_for_sec,
                                .sec_equal = sec_equal,
                            };
                            total_patch_atoms += imp_obj->section_count;
                            total_patch_debug += BUSTER_EXECUTABLE_DEBUG_KINDS;
                        }
                    }
                }
            }
            else if (valid)
            {
                DaemonFileEntry* nf = ch->preloaded;
                bool adopted_preload = nf != 0;
                if (nf == 0)
                {
                    int map_err = 0;
                    ForeignFileIdentity fid = { 0 };
                    ForeignFileTimes times = { 0 };
                    nf = daemon_file_cache_acquire(&daemon->file_cache, cin->path.pointer, &map_err, &fid, &times, true, true);
                    if (map_err != 0)
                    {
                        if (nf != 0)
                        {
                            daemon_file_cache_unpin(&daemon->file_cache, nf);
                            nf = 0;
                        }
                    }
                }
                if (nf == 0 || nf->size == 0)
                {
                    if (nf != 0 && !adopted_preload)
                    {
                        daemon_file_cache_unpin(&daemon->file_cache, nf);
                    }
                    valid = false;
                }
                else
                {
                    const String8 nbytes = { .pointer = (char*)nf->bytes, .length = nf->size };
                    ImportElf nelf = { 0 };
                    ImportSymbols nsyms = { 0 };
                    const ImportResult r1 = import_elf(&nelf, nbytes, ET_REL, NULL);
                    const ImportResult r2 = r1.error == IMPORT_ERROR_NONE ? import_symbols(&nelf, &nsyms) : r1;
                    uint32_t new_first_global = 0;
                    uint32_t strtab_sec = 0;
                    if (r2.error == IMPORT_ERROR_NONE)
                    {
                        const Elf64_Shdr sym_hdr = import_section_header(&nelf, nsyms.section);
                        new_first_global = sym_hdr.sh_info;
                        strtab_sec = sym_hdr.sh_link;
                    }
                    valid = r2.error == IMPORT_ERROR_NONE && nelf.section_count == old_scnt &&
                            nsyms.count == old_obj->symbols.count && new_first_global == old_obj->first_global &&
                            strtab_sec < nelf.section_count;
                    if (valid)
                    {
                        const uint64_t old_pinned = cin->pinned != 0 ? (uint64_t)(uintptr_t)cin->pinned->bytes : 0ull;
                        const bool dirty_ok = !cin->overlay_active && ch->page_dirty != 0 && old_pinned == (uint64_t)(uintptr_t)old_obj->bytes.pointer;
                        uint32_t* rela_for_sec = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nelf.section_count);
                        uint8_t* sec_equal = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, nelf.section_count);
                        valid = rela_for_sec != 0 && sec_equal != 0;
                        if (valid)
                        {
                            memset(rela_for_sec, 0, (uint64_t)nelf.section_count * sizeof(uint32_t));
                            memset(sec_equal, 0, nelf.section_count);
                            obj_plans[ci] = (DaemonPatchObjectPlan){
                                .input_index = in_idx,
                                .object_id = obj_id,
                                .new_file = nf,
                                .adopted_preload = adopted_preload,
                                .new_bytes = nf->bytes,
                                .new_size = nf->size,
                                .page_dirty = dirty_ok ? ch->page_dirty : 0,
                                .page_word_count = dirty_ok ? ch->page_word_count : 0u,
                                .new_elf = nelf,
                                .new_syms = nsyms,
                                .symtab_sec = nsyms.section,
                                .strtab_sec = strtab_sec,
                                .rela_for_sec = rela_for_sec,
                                .sec_equal = sec_equal,
                            };
                            total_patch_atoms += imp_obj->section_count;
                            total_patch_debug += BUSTER_EXECUTABLE_DEBUG_KINDS;
                        }
                    }
                    if (!valid && !adopted_preload && nf != 0)
                    {
                        daemon_file_cache_unpin(&daemon->file_cache, nf);
                    }
                }
            }
        }
    }

    DaemonPatchAtomData* patch_atoms = valid && total_patch_atoms != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonPatchAtomData, total_patch_atoms) : 0;
    DaemonPatchDebugData* patch_debugs = valid && total_patch_debug != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonPatchDebugData, total_patch_debug) : 0;
    DaemonCmpSlice* cmp_slices = 0;
    uint32_t cmp_slice_count = 0;
    uint32_t cmp_slice_cap = 0;
    uint64_t total_cmp_bytes = 0;

    DaemonSymDelta* deltas = 0;
    uint32_t delta_count = 0;
    uint32_t delta_cap = 0;
    DaemonIdMap delta_map = { 0 };
    DaemonIdSet shifted_set = { 0 };
    DaemonString strings[BUSTER_LD_MAX_PATCH_STRINGS];
    uint32_t string_count = 0;

    if (valid)
    {
        valid = (total_patch_atoms == 0 || patch_atoms != 0) && (total_patch_debug == 0 || patch_debugs != 0);
    }

    // Step 1a: Vectorized section header validation and section equality slice collection.
    _Static_assert(sizeof(Elf64_Shdr) == 64 && offsetof(Elf64_Shdr, sh_name) == 0 && offsetof(Elf64_Shdr, sh_type) == 4 &&
                   offsetof(Elf64_Shdr, sh_flags) == 8 && offsetof(Elf64_Shdr, sh_addr) == 16 &&
                   offsetof(Elf64_Shdr, sh_offset) == 24 && offsetof(Elf64_Shdr, sh_size) == 32 &&
                   offsetof(Elf64_Shdr, sh_link) == 40 && offsetof(Elf64_Shdr, sh_info) == 44 &&
                   offsetof(Elf64_Shdr, sh_addralign) == 48 && offsetof(Elf64_Shdr, sh_entsize) == 56,
                   "Elf64_Shdr layout must match AVX-512 validation mask");

    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        DaemonPatchObjectPlan* plan = &obj_plans[ci];
        const DaemonCachedInput* cin = &entry->inputs[plan->input_index];
        const uint32_t obj_id = plan->object_id;
        const ForeignObject* old_obj = &foreign->objects[obj_id];
        const ImportObject* imp_obj = &entry->converted.objects[obj_id];
        const uint8_t* osh_base = plan->sparse_in_place
                                      ? plan->old_shdrs_snap
                                      : (cin->overlay_active ? (const uint8_t*)cin->cur_shdrs
                                                             : (const uint8_t*)old_obj->elf.bytes.pointer + old_obj->elf.section_offset);
        const uint8_t* nsh_base = plan->overlay_mode
                                      ? (const uint8_t*)plan->new_shdrs
                                      : (const uint8_t*)plan->new_elf.bytes.pointer + plan->new_elf.section_offset;
        ImportElf old_meta = old_obj->elf;
        if (plan->sparse_in_place)
        {
            old_meta.section_names = plan->old_shstr_snap;
        }
        else if (cin->overlay_active)
        {
            old_meta = (ImportElf){
                .section_count = cin->overlay_sec_count,
                .section_names = {
                    .pointer = (char*)(uintptr_t)daemon_cin_persistent_sec_ptr(cin, cin->cur_shstr_sec),
                    .length = cin->cur_shdrs[cin->cur_shstr_sec].sh_size,
                },
            };
        }
        const uint32_t scnt = plan->new_elf.section_count;

        bool shstr_same = old_meta.section_names.length == plan->new_elf.section_names.length;
        if (shstr_same && plan->new_elf.section_names.length != 0)
        {
            if (plan->overlay_mode)
            {
                const uint16_t old_shstr_sec = cin->overlay_active
                                                   ? cin->cur_shstr_sec
                                                   : ((const Elf64_Ehdr*)(const void*)old_obj->elf.bytes.pointer)->e_shstrndx;
                if (old_shstr_sec == plan->new_shstr_sec)
                {
                    shstr_same = plan->sec_equal[plan->new_shstr_sec] != 0;
                }
                else
                {
                    shstr_same = daemon_avx_bytes_equal((const uint8_t*)old_meta.section_names.pointer,
                                                        (const uint8_t*)plan->new_elf.section_names.pointer,
                                                        plan->new_elf.section_names.length);
                }
            }
            else if (cin->overlay_active)
            {
                shstr_same = daemon_avx_bytes_equal((const uint8_t*)old_meta.section_names.pointer,
                                                    (const uint8_t*)plan->new_elf.section_names.pointer,
                                                    plan->new_elf.section_names.length);
            }
            else
            {
                const uint64_t o_off = (uint64_t)(old_obj->elf.section_names.pointer - old_obj->bytes.pointer);
                const uint64_t n_off = (uint64_t)(plan->new_elf.section_names.pointer - plan->new_elf.bytes.pointer);
                if (plan->page_dirty != 0 && o_off == n_off && daemon_range_clean(plan->page_dirty, plan->page_word_count, n_off, plan->new_elf.section_names.length))
                {
                    shstr_same = true;
                }
                else if (plan->sparse_in_place && o_off == n_off)
                {
                    shstr_same = daemon_sparse_range_equal(plan, n_off, plan->new_elf.section_names.length);
                }
                else
                {
                    shstr_same = daemon_avx_bytes_equal((const uint8_t*)old_meta.section_names.pointer,
                                                        (const uint8_t*)plan->new_elf.section_names.pointer,
                                                        plan->new_elf.section_names.length);
                }
            }
        }

        const bool shdr_clean = plan->sparse_in_place && plan->shdr_clean;
        for (uint32_t s = 1; valid && s < scnt; s += 1)
        {
            Elf64_Shdr nhdr;
            memcpy(&nhdr, nsh_base + (uint64_t)s * 64ull, sizeof(nhdr));
            Elf64_Shdr ohdr;
            if (shdr_clean)
            {
                ohdr = nhdr;
                if (!shstr_same)
                {
                    String8 oname = { 0 };
                    String8 nname = { 0 };
                    valid = import_section_name(&old_meta, &ohdr, &oname) &&
                            import_section_name(&plan->new_elf, &nhdr, &nname) &&
                            oname.length == nname.length && (oname.length == 0 || memcmp(oname.pointer, nname.pointer, oname.length) == 0);
                    if (!valid)
                    {
                        break;
                    }
                }
            }
            else
            {
                const __m512i ov = _mm512_loadu_si512(osh_base + (uint64_t)s * 64ull);
                const __m512i nv = _mm512_loadu_si512(nsh_base + (uint64_t)s * 64ull);
                const uint64_t diff = _mm512_cmpneq_epi8_mask(ov, nv);
                memcpy(&ohdr, osh_base + (uint64_t)s * 64ull, sizeof(ohdr));
                if (!shstr_same || (diff & 0xFFFFFF000000FFFFull) != 0)
                {
                    String8 oname = { 0 };
                    String8 nname = { 0 };
                    valid = import_section_name(&old_meta, &ohdr, &oname) &&
                            import_section_name(&plan->new_elf, &nhdr, &nname) &&
                            nhdr.sh_type == ohdr.sh_type && nhdr.sh_flags == ohdr.sh_flags &&
                            nhdr.sh_addralign == ohdr.sh_addralign && nhdr.sh_entsize == ohdr.sh_entsize &&
                            nhdr.sh_link == ohdr.sh_link && nhdr.sh_info == ohdr.sh_info &&
                            oname.length == nname.length && (oname.length == 0 || memcmp(oname.pointer, nname.pointer, oname.length) == 0);
                    if (!valid)
                    {
                        break;
                    }
                }
            }
            if (nhdr.sh_type == SHT_RELA)
            {
                if (nhdr.sh_info != 0 && nhdr.sh_info < scnt)
                {
                    if (plan->rela_for_sec[nhdr.sh_info] != 0)
                    {
                        valid = false;
                        break;
                    }
                    plan->rela_for_sec[nhdr.sh_info] = s;
                }
            }
            else if (nhdr.sh_type == SHT_SYMTAB_SHNDX && nhdr.sh_link == plan->symtab_sec)
            {
                plan->shndx_sec = s;
            }

            const AtomId atom = s < imp_obj->section_count ? imp_obj->section_atoms[s] : 0;
            const bool discarded = old_obj->discarded != 0 && old_obj->discarded[s] != 0;
            if (atom != 0)
            {
                if (entry->atom_object[atom] != obj_id)
                {
                    valid = false;
                    break;
                }
                if (nhdr.sh_size != ohdr.sh_size)
                {
                    if (!daemon_atom_has_slot(slot_sizes, atom) || (nhdr.sh_size == 0) != (ohdr.sh_size == 0) || nhdr.sh_size > cap->atom_padded_sizes[atom])
                    {
                        valid = false;
                        break;
                    }
                }
                if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME && cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0 && nhdr.sh_size != ohdr.sh_size)
                {
                    valid = false;
                    break;
                }
            }
            else if (discarded && nhdr.sh_size != ohdr.sh_size)
            {
                valid = false;
                break;
            }
            else if ((nhdr.sh_flags & SHF_ALLOC) != 0 && nhdr.sh_size != ohdr.sh_size)
            {
                valid = false;
                break;
            }

            if (!plan->overlay_mode && nhdr.sh_size == ohdr.sh_size)
            {
                if (nhdr.sh_type == SHT_NOBITS || nhdr.sh_size == 0)
                {
                    plan->sec_equal[s] = 1u;
                }
                else if (!cin->overlay_active && plan->page_dirty != 0 && nhdr.sh_offset == ohdr.sh_offset &&
                         daemon_range_clean(plan->page_dirty, plan->page_word_count, nhdr.sh_offset, nhdr.sh_size))
                {
                    plan->sec_equal[s] = 1u;
                }
                else if (plan->sparse_in_place && nhdr.sh_offset == ohdr.sh_offset)
                {
                    plan->sec_equal[s] = daemon_sparse_range_equal(plan, nhdr.sh_offset, nhdr.sh_size) ? 1u : 0u;
                }
                else
                {
                    const uint8_t* ob_ptr = daemon_cur_sec_ptr(plan, cin, old_obj, s, &ohdr, tmp);
                    const String8 nb = import_section_bytes(&plan->new_elf, &nhdr);
                    if (ob_ptr == 0)
                    {
                        valid = false;
                    }
                    else if (nhdr.sh_size <= 256ull)
                    {
                        plan->sec_equal[s] = daemon_avx_bytes_equal(ob_ptr, (const uint8_t*)nb.pointer, nhdr.sh_size) ? 1u : 0u;
                    }
                    else
                    {
                        plan->sec_equal[s] = 1u;
                        const uint64_t slice_step = BUSTER_LD_READ_TILE_BYTES;
                        for (uint64_t off = 0; valid && off < nhdr.sh_size; off += slice_step)
                        {
                            const uint64_t slen = nhdr.sh_size - off < slice_step ? nhdr.sh_size - off : slice_step;
                            if (cmp_slice_count == cmp_slice_cap)
                            {
                                const uint32_t next_cap = cmp_slice_cap == 0 ? 128u : cmp_slice_cap * 2u;
                                DaemonCmpSlice* next = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonCmpSlice, next_cap);
                                if (next == 0)
                                {
                                    valid = false;
                                }
                                else
                                {
                                    if (cmp_slice_count != 0)
                                    {
                                        memcpy(next, cmp_slices, (uint64_t)cmp_slice_count * sizeof(DaemonCmpSlice));
                                    }
                                    cmp_slices = next;
                                    cmp_slice_cap = next_cap;
                                }
                            }
                            if (valid)
                            {
                                cmp_slices[cmp_slice_count++] = (DaemonCmpSlice){
                                    .a = ob_ptr + off,
                                    .b = (const uint8_t*)nb.pointer + off,
                                    .len = slen,
                                    .obj_idx = ci,
                                    .sec_idx = s,
                                };
                                total_cmp_bytes += slen;
                            }
                        }
                    }
                }
            }
        }
    }

    // Step 1b: Batch compare any dirty-page section slices in one parallel AVX-512 round, then fold checks.
    if (valid && cmp_slice_count != 0)
    {
        uint8_t* slice_eq = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, cmp_slice_count);
        if (slice_eq == 0)
        {
            valid = false;
        }
        else
        {
            DaemonCmpRangesTask cmp_task = {
                .slices = cmp_slices,
                .count = cmp_slice_count,
                .equal = slice_eq,
            };
            const uint32_t flow_lanes = lane_flow_lanes(&daemon->flow);
            if (cmp_slice_count >= 2 && total_cmp_bytes >= (256ull << 10) && flow_lanes > 1 && daemon->lane_count > 1)
            {
                uint32_t use_lanes = flow_lanes < daemon->lane_count ? flow_lanes : daemon->lane_count;
                if (cmp_slice_count < use_lanes)
                {
                    use_lanes = cmp_slice_count;
                }
                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_CMP_RANGES, &cmp_task, use_lanes);
                daemon_cmp_ranges_lane(&cmp_task);
                lane_flow_round_end(&daemon->flow);
            }
            else
            {
                daemon_cmp_ranges_lane(&cmp_task);
            }
            for (uint32_t i = 0; i < cmp_slice_count; i += 1)
            {
                if (slice_eq[i] == 0)
                {
                    obj_plans[cmp_slices[i].obj_idx].sec_equal[cmp_slices[i].sec_idx] = 0u;
                }
            }
        }
    }

    // Verify SHT_GROUP and changed .eh_frame structure using cached sec_equal.
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        const DaemonPatchObjectPlan* plan = &obj_plans[ci];
        const DaemonCachedInput* cin = &entry->inputs[plan->input_index];
        const ForeignObject* old_obj = &foreign->objects[plan->object_id];
        const ImportObject* imp_obj = &entry->converted.objects[plan->object_id];
        for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
        {
            if (plan->sec_equal[s] != 0)
            {
                continue;
            }
            const Elf64_Shdr nhdr = daemon_plan_new_shdr(plan, s);
            if (nhdr.sh_type == SHT_GROUP)
            {
                valid = false;
            }
            else
            {
                const AtomId atom = s < imp_obj->section_count ? imp_obj->section_atoms[s] : 0;
                if (atom != 0 && link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME && (cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0 || pooled))
                {
                    const Elf64_Shdr ohdr = daemon_cur_shdr(plan, cin, old_obj, s);
                    const String8 nb = daemon_plan_new_sec_bytes(plan, s, &nhdr);
                    const uint8_t* ob_ptr = daemon_cur_sec_ptr(plan, cin, old_obj, s, &ohdr, tmp);
                    valid = nhdr.sh_size == ohdr.sh_size &&
                            (nhdr.sh_size == 0 || (ob_ptr != 0 && daemon_eh_frame_records_match(ob_ptr, (const uint8_t*)nb.pointer, nhdr.sh_size)));
                }
            }
        }
    }

    // Step 2a: Vectorized symbol validation (O(0) skip when .symtab/.strtab match, AVX-512 diff-scan otherwise).
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        const DaemonPatchObjectPlan* plan = &obj_plans[ci];
        const ForeignObject* old_obj = &foreign->objects[plan->object_id];
        const ImportSymbols* old_syms = plan->sparse_in_place ? &plan->old_syms : &old_obj->symbols;
        const ImportObject* imp_obj = &entry->converted.objects[plan->object_id];
        const bool symtab_equal = plan->sec_equal[plan->symtab_sec] != 0;
        const bool strtab_equal = plan->sec_equal[plan->strtab_sec] != 0;
        const bool shndx_equal = plan->shndx_sec == 0 || plan->sec_equal[plan->shndx_sec] != 0;
        if (symtab_equal && strtab_equal && shndx_equal)
        {
            continue;
        }
        if (strtab_equal && shndx_equal && plan->new_syms.count > 1u)
        {
            const uint8_t* o_ptr = (const uint8_t*)old_syms->entries.pointer;
            const uint8_t* n_ptr = (const uint8_t*)plan->new_syms.entries.pointer;
            const uint64_t total_bytes = (uint64_t)plan->new_syms.count * sizeof(Elf64_Sym);
            uint32_t last_si = 0;
            uint64_t base = sizeof(Elf64_Sym);
            while (valid && base + 64ull <= total_bytes)
            {
                const __m512i ov = _mm512_loadu_si512(o_ptr + base);
                const __m512i nv = _mm512_loadu_si512(n_ptr + base);
                uint64_t diff = _mm512_cmpneq_epi8_mask(ov, nv);
                while (valid && diff != 0)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(diff);
                    const uint32_t si = (uint32_t)((base + bit) / sizeof(Elf64_Sym));
                    const uint64_t sym_end_byte = (uint64_t)(si + 1u) * sizeof(Elf64_Sym);
                    const uint64_t rel_end = sym_end_byte > base ? sym_end_byte - base : 0ull;
                    diff = rel_end >= 64ull ? 0ull : (diff & ~((UINT64_C(1) << rel_end) - 1ull));
                    if (si > last_si && si < plan->new_syms.count)
                    {
                        last_si = si;
                        valid = daemon_validate_one_symbol(link, cap, literals, old_syms, imp_obj, plan, si, true, slot_sizes,
                                                           &deltas, &delta_count, &delta_cap, &delta_map, &shifted_set, tmp);
                    }
                }
                base += 64ull;
            }
            if (valid && base < total_bytes)
            {
                const __mmask64 tail_m = _bzhi_u64(UINT64_MAX, total_bytes - base);
                const __m512i ov = _mm512_maskz_loadu_epi8(tail_m, o_ptr + base);
                const __m512i nv = _mm512_maskz_loadu_epi8(tail_m, n_ptr + base);
                uint64_t diff = _mm512_mask_cmpneq_epi8_mask(tail_m, ov, nv);
                while (valid && diff != 0)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(diff);
                    const uint32_t si = (uint32_t)((base + bit) / sizeof(Elf64_Sym));
                    const uint64_t sym_end_byte = (uint64_t)(si + 1u) * sizeof(Elf64_Sym);
                    const uint64_t rel_end = sym_end_byte > base ? sym_end_byte - base : 0ull;
                    diff = rel_end >= 64ull ? 0ull : (diff & ~((UINT64_C(1) << rel_end) - 1ull));
                    if (si > last_si && si < plan->new_syms.count)
                    {
                        last_si = si;
                        valid = daemon_validate_one_symbol(link, cap, literals, old_syms, imp_obj, plan, si, true, slot_sizes,
                                                           &deltas, &delta_count, &delta_cap, &delta_map, &shifted_set, tmp);
                    }
                }
            }
        }
        else
        {
            for (uint32_t si = 1; valid && si < plan->new_syms.count; si += 1)
            {
                valid = daemon_validate_one_symbol(link, cap, literals, old_syms, imp_obj, plan, si, strtab_equal, slot_sizes,
                                                   &deltas, &delta_count, &delta_cap, &delta_map, &shifted_set, tmp);
            }
        }
    }

    // Step 2b: Validate reverse-references ONLY for symbols that shifted (O(0) when shifted_set is empty).
    if (valid && shifted_set.count != 0)
    {
        for (uint32_t di = 0; valid && di < delta_count; di += 1)
        {
            if (!deltas[di].shifted)
            {
                continue;
            }
            const SymbolId s = deltas[di].sym;
            if (cap->dynamic_bits != 0 && daemon_bit_test(cap->dynamic_bits, s))
            {
                valid = false;
            }
            for (uint32_t e = entry->rev_begin[s]; valid && e < entry->rev_begin[s + 1]; e += 1)
            {
                const AtomId ra = entry->rev_atoms[e];
                if (link->atoms.class[ra] == BUSTER_LINK_CLASS_EH_FRAME && (cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0 || pooled))
                {
                    valid = false;
                }
                else
                {
                    const DaemonAtomOverride* ov = daemon_find_atom_override(entry, ra);
                    const uint32_t fb = ov != 0 ? 1u : link->atoms.fixup_begin[ra];
                    const uint32_t fe = fb + (ov != 0 ? ov->fixups.count : link->atoms.fixup_count[ra]);
                    const SymbolId* tgts = ov != 0 ? ov->fixups.targets : link->fixups.target;
                    const uint8_t* knds = ov != 0 ? ov->fixups.kinds : link->fixups.kind;
                    for (uint32_t f = fb; valid && f < fe; f += 1)
                    {
                        if (tgts[f] == s && (knds[f] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64 && cap->pie)
                        {
                            valid = false;
                        }
                    }
                }
            }
        }
    }

    uint32_t patch_atom_count = 0;
    uint32_t patch_debug_count = 0;
    uint32_t relocate_kind_mask = 0;

    // Step 3 & 4: Decode/reuse changed atoms and validate DWARF sections.
    // What the writer's rule for a refused fixup reads of the kept link.
    const ExecutableShared rules = {
        .scope = cap->scope_imports ? BUSTER_EXECUTABLE_SCOPE_IMPORTS : cap->scope_static ? BUSTER_EXECUTABLE_SCOPE_STATIC : BUSTER_EXECUTABLE_SCOPE_SHARED,
        .pie = cap->pie,
        .symbolic_mode = cap->symbolic_mode,
        .dynamic_list_bits = cap->dynamic_list_bits,
        .dynamic_list_words = cap->dynamic_list_words,
        .relaxes_tls = cap->scope_static || cap->relaxed_symbol != 0,
        .dynamic_bits = cap->dynamic_bits,
        .tlsgd_slots = cap->tlsgd_slots,
    };
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        DaemonPatchObjectPlan* plan = &obj_plans[ci];
        const DaemonCachedInput* cin = &entry->inputs[plan->input_index];
        const uint32_t obj_id = plan->object_id;
        const ForeignObject* old_obj = &foreign->objects[obj_id];
        const ImportObject* imp_obj = &entry->converted.objects[obj_id];
        plan->atom_begin = patch_atom_count;
        plan->debug_begin = patch_debug_count;

        for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
        {
            const AtomId atom = s < imp_obj->section_count ? imp_obj->section_atoms[s] : 0;
            if (atom == 0)
            {
                continue;
            }
            const Elf64_Shdr nhdr = daemon_plan_new_shdr(plan, s);
            const Elf64_Shdr ohdr = daemon_cur_shdr(plan, cin, old_obj, s);
            const String8 nbytes = daemon_plan_new_sec_bytes(plan, s, &nhdr);
            const uint32_t rela_sec = plan->rela_for_sec[s];
            const bool sec_bytes_eq = plan->sec_equal[s] != 0;
            const bool rela_unchanged = rela_sec == 0 || plan->sec_equal[rela_sec] != 0;

            bool atom_unchanged = sec_bytes_eq && rela_unchanged;
            DaemonAtomOverride* existing_ov = daemon_find_atom_override(entry, atom);
            const uint32_t old_fb = existing_ov != 0 ? 1u : link->atoms.fixup_begin[atom];
            const uint32_t old_rcount = existing_ov != 0 ? existing_ov->fixups.count : link->atoms.fixup_count[atom];
            uint32_t* old_offsets = existing_ov != 0 ? existing_ov->fixups.offsets : link->fixups.offset;
            SymbolId* old_targets = existing_ov != 0 ? existing_ov->fixups.targets : link->fixups.target;
            int32_t* old_addends = existing_ov != 0 ? existing_ov->fixups.addends : link->fixups.addend;
            uint8_t* old_kinds = existing_ov != 0 ? existing_ov->fixups.kinds : link->fixups.kind;
            const int64_t* old_wide = existing_ov != 0 ? existing_ov->fixups.wide_addends : link->fixups.wide_addends;
            if (atom_unchanged && shifted_set.count != 0)
            {
                for (uint32_t k = 0; atom_unchanged && k < old_rcount; k += 1)
                {
                    atom_unchanged = !daemon_id_set_contains(&shifted_set, old_targets[old_fb + k]);
                }
            }
            if (atom_unchanged)
            {
                continue;
            }
            const uint32_t literal = daemon_literal_section(literals, atom);
            if (literal != 0)
            {
                // The atom isn't the section's: the pool has its strings, and the changed ones are written there.
                const uint8_t* before = rela_unchanged ? daemon_cur_sec_ptr(plan, cin, old_obj, s, &ohdr, tmp) : 0;
                valid = before != 0 && daemon_changed_strings(literals, literal - 1, before, (const uint8_t*)nbytes.pointer, strings, &string_count);
                continue;
            }
            if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME)
            {
                // The atom of a pruned frame isn't the section's bytes, nor will one be whose new relocations leave an
                // orphan to prune: a full link takes both.
                const ForeignLinkUnwind* frame = foreign_link_unwind(&entry->converted, obj_id, s);
                valid = frame == 0 || frame->plan.bytes.length == frame->plan.old_length;
                if (valid && !rela_unchanged)
                {
                    const Elf64_Shdr rhdr = daemon_plan_new_shdr(plan, rela_sec);
                    valid = !foreign_unwind_orphans(daemon_plan_new_sec_bytes(plan, rela_sec, &rhdr));
                }
                if (!valid)
                {
                    continue;
                }
            }

            bool reused = false;
            uint32_t fbegin = 1u;
            uint32_t rcount = 0;
            uint32_t* offsets = 0;
            SymbolId* targets = 0;
            int32_t* addends = 0;
            uint8_t* kinds = 0;
            int64_t* wide_addends = 0;
            uint32_t wide_count = 0;

            if (rela_unchanged)
            {
                if (rela_sec != 0)
                {
                    const Elf64_Shdr rhdr = daemon_plan_new_shdr(plan, rela_sec);
                    uint64_t entries = 0;
                    valid = import_table(&rhdr, sizeof(Elf64_Rela), &entries) && entries <= UINT32_MAX && rhdr.sh_link == plan->new_syms.section;
                }
                if (valid)
                {
                    bool can_reuse = false;
                    const uint8_t* obytes_ptr = (!sec_bytes_eq && ohdr.sh_type != SHT_NOBITS && ohdr.sh_size != 0)
                                                    ? daemon_cur_sec_ptr(plan, cin, old_obj, s, &ohdr, tmp)
                                                    : 0;
                    if (!sec_bytes_eq && ohdr.sh_type != SHT_NOBITS && ohdr.sh_size != 0 && obytes_ptr == 0)
                    {
                        valid = false;
                    }
                    if (valid)
                    {
                        valid = daemon_atom_can_reuse_fixups(link, cap, old_rcount, old_fb,
                                                             old_offsets, old_targets, old_kinds,
                                                             obytes_ptr, ohdr.sh_size,
                                                             (const uint8_t*)nbytes.pointer, nhdr.sh_size,
                                                             sec_bytes_eq, &can_reuse);
                    }
                    if (valid && can_reuse)
                    {
                        reused = true;
                        fbegin = old_fb;
                        rcount = old_rcount;
                        offsets = old_offsets;
                        targets = old_targets;
                        addends = old_addends;
                        kinds = old_kinds;
                    }
                }
            }

            if (valid && !reused)
            {
                if (rela_sec != 0)
                {
                    const Elf64_Shdr rhdr = daemon_plan_new_shdr(plan, rela_sec);
                    uint64_t entries = 0;
                    valid = import_table(&rhdr, sizeof(Elf64_Rela), &entries) && entries <= UINT32_MAX && rhdr.sh_link == plan->new_syms.section;
                    if (valid && entries != 0)
                    {
                        const String8 rbytes = daemon_plan_new_sec_bytes(plan, rela_sec, &rhdr);
                        const uint32_t nrel = (uint32_t)entries;
                        offsets = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel + 1u);
                        targets = BUSTER_ARENA_PUSH_ARRAY(tmp, SymbolId, nrel + 1u);
                        addends = BUSTER_ARENA_PUSH_ARRAY(tmp, int32_t, nrel + 1u);
                        kinds = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, nrel + 1u);
                        wide_addends = BUSTER_ARENA_PUSH_ARRAY(tmp, int64_t, nrel + 1u);
                        uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel);
                        uint32_t* spare = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel);
                        if (offsets == 0 || targets == 0 || addends == 0 || kinds == 0 || wide_addends == 0 || order == 0 || spare == 0)
                        {
                            valid = false;
                        }
                        else
                        {
                            offsets[0] = 0;
                            targets[0] = 0;
                            addends[0] = 0;
                            kinds[0] = 0;
                            wide_addends[0] = 0;
                            wide_count = 1u;
                            const Elf64_Rela* raw = (const Elf64_Rela*)(const void*)rbytes.pointer;
                            const bool already_sorted = daemon_reloc_sorts_ok(raw, nrel);
                            const uint32_t* sorted = order;
                            if (!already_sorted)
                            {
                                for (uint32_t i = 0; i < nrel; i += 1)
                                {
                                    order[i] = i;
                                }
                                sorted = import_sort_relocations(rbytes, order, spare, nrel);
                            }
                            for (uint32_t i = 0; valid && i < nrel; i += 1)
                            {
                                const uint32_t idx = already_sorted ? i : sorted[i];
                                Elf64_Rela rel;
                                memcpy(&rel, rbytes.pointer + (uint64_t)idx * sizeof(Elf64_Rela), sizeof(rel));
                                const uint32_t type = (uint32_t)ELF64_R_TYPE(rel.r_info);
                                if (type == R_X86_64_NONE)
                                {
                                    continue;
                                }
                                const uint64_t sym_idx = ELF64_R_SYM(rel.r_info);
                                const uint8_t raw_kind = import_fixup_kind(type);
                                const bool within = rel.r_offset <= nbytes.length;
                                const uint8_t kind = import_got_kind(raw_kind, within ? (const uint8_t*)nbytes.pointer : 0, rel.r_offset, rel.r_addend);
                                const SymbolId target = sym_idx < plan->new_syms.count && sym_idx < imp_obj->symbol_count ? imp_obj->symbols[sym_idx] : 0;
                                if (kind == BUSTER_LINK_FIXUP_NONE || sym_idx == 0 || sym_idx >= plan->new_syms.count || target == 0 || rel.r_offset > UINT32_MAX || rel.r_offset > nhdr.sh_size)
                                {
                                    valid = false;
                                }
                                else if ((kind == BUSTER_LINK_FIXUP_ABS64 || kind == BUSTER_LINK_FIXUP_ABS32 || kind == BUSTER_LINK_FIXUP_ABS32S) &&
                                         (cap->pie || link->symbols.source[target] == BUSTER_LINK_SOURCE_FOREIGN_SHARED))
                                {
                                    valid = false;
                                }
                                else
                                {
                                    const uint8_t previous = rcount != 0 ? kinds[rcount] & BUSTER_LINK_FIXUP_KIND : BUSTER_LINK_FIXUP_NONE;
                                    const bool consumed = cap->relaxed_symbol != 0 && target == cap->relaxed_symbol &&
                                                          (previous == BUSTER_LINK_FIXUP_TLSGD || previous == BUSTER_LINK_FIXUP_TLSLD);
                                    const DaemonFixups old = {
                                        .offsets = old_offsets,
                                        .targets = old_targets,
                                        .addends = old_addends,
                                        .kinds = old_kinds,
                                        .wide_addends = old_wide,
                                        .begin = old_fb,
                                        .count = old_rcount,
                                    };
                                    valid = daemon_fixup_fits(link, cap, &rules, kind, rel.r_addend, target, link->atoms.class[atom], consumed) ||
                                            daemon_fixups_have(&old, kind, rel.r_addend, target);
                                }
                                // The pool's choice of the atoms that keep their CIEs is by the references to them.
                                valid = valid && !(pooled && link->atoms.class[link->symbols.atom[target]] == BUSTER_LINK_CLASS_EH_FRAME);
                                if (valid && literals->sections_of != 0 && (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_SECTION &&
                                    foreign_literals_linear(kind))
                                {
                                    // A merged section's own symbol is at its first string now, and the addend is from there.
                                    const Elf64_Sym own = import_symbol(&plan->new_syms, (uint32_t)sym_idx);
                                    uint32_t place = 0;
                                    valid = import_symbol_section(&plan->new_syms, (uint32_t)sym_idx, &own, &place);
                                    const uint32_t merged = valid && place < imp_obj->section_count ? daemon_literal_section(literals, imp_obj->section_atoms[place]) : 0;
                                    if (merged != 0)
                                    {
                                        const Elf64_Shdr shdr = daemon_plan_new_shdr(plan, place);
                                        int32_t addend = 0;
                                        valid = foreign_literals_addend(literals, merged - 1, (const uint8_t*)daemon_plan_new_sec_bytes(plan, place, &shdr).pointer, kind, (uint64_t)rel.r_addend, &addend);
                                        rel.r_addend = addend;
                                    }
                                }
                                if (valid)
                                {
                                    uint8_t stored_kind = kind;
                                    int32_t stored_addend = 0;
                                    if (rel.r_addend < INT32_MIN || rel.r_addend > INT32_MAX)
                                    {
                                        stored_kind |= BUSTER_LINK_FIXUP_WIDE;
                                        stored_addend = (int32_t)wide_count;
                                        wide_addends[wide_count++] = rel.r_addend;
                                    }
                                    else
                                    {
                                        stored_addend = (int32_t)rel.r_addend;
                                    }
                                    const uint32_t dst_slot = 1u + rcount;
                                    offsets[dst_slot] = (uint32_t)rel.r_offset;
                                    targets[dst_slot] = target;
                                    addends[dst_slot] = stored_addend;
                                    kinds[dst_slot] = stored_kind;
                                    rcount += 1;
                                }
                            }
                        }
                    }
                }
                if (valid && cap->pie)
                {
                    const FixupId orig_fb = link->atoms.fixup_begin[atom];
                    const FixupId orig_fe = orig_fb + link->atoms.fixup_count[atom];
                    for (FixupId f = orig_fb; valid && f < orig_fe; f += 1)
                    {
                        if ((link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64)
                        {
                            valid = false;
                        }
                    }
                }
            }

            if (valid && pooled)
            {
                // A fresh link pools the same CIEs if the unit's stay as they were, and what keeps an atom's isn't changed.
                const bool frame = link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME;
                const DaemonFixups old = {
                    .offsets = old_offsets,
                    .targets = old_targets,
                    .addends = old_addends,
                    .kinds = old_kinds,
                    .wide_addends = old_wide,
                    .begin = old_fb,
                    .count = old_rcount,
                };
                const DaemonFixups new = {
                    .offsets = offsets,
                    .targets = targets,
                    .addends = addends,
                    .kinds = kinds,
                    .wide_addends = reused ? old_wide : wide_addends,
                    .begin = fbegin,
                    .count = rcount,
                };
                const uint8_t* before = frame && !sec_bytes_eq ? daemon_cur_sec_ptr(plan, cin, old_obj, s, &ohdr, tmp) : (const uint8_t*)nbytes.pointer;
                valid = (reused || daemon_references_no_frame(link, &old)) &&
                        (!frame || nhdr.sh_size == 0 || (before != 0 && daemon_frame_keeps_cies(before, (const uint8_t*)nbytes.pointer, nhdr.sh_size, &old, &new)));
            }

            if (valid)
            {
                patch_atoms[patch_atom_count++] = (DaemonPatchAtomData){
                    .atom = atom,
                    .object_id = obj_id,
                    .section_index = s,
                    .raw_bytes = (const uint8_t*)nbytes.pointer,
                    .new_size = nhdr.sh_size,
                    .old_size = ohdr.sh_size,
                    .fixup_begin = fbegin,
                    .fixup_count = rcount,
                    .offsets = offsets,
                    .targets = targets,
                    .addends = addends,
                    .kinds = kinds,
                    .wide_addends = reused ? old_wide : wide_addends,
                    .wide_count = wide_count,
                    .reused_fixups = reused,
                };
            }
        }

        if (valid && !entry->driver.strip_all && !entry->driver.strip_debug)
        {
            for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
            {
                const Elf64_Shdr nhdr = daemon_plan_new_shdr(plan, s);
                if (nhdr.sh_type != SHT_PROGBITS || (nhdr.sh_flags & SHF_ALLOC) != 0)
                {
                    continue;
                }
                uint32_t dkind = BUSTER_EXECUTABLE_DEBUG_KINDS;
                bool is_str_only = false;
                if (!daemon_debug_kind_from_section(&plan->new_elf, &nhdr, &dkind, &is_str_only))
                {
                    continue;
                }
                if ((nhdr.sh_flags & SHF_COMPRESSED) != 0)
                {
                    valid = false;
                    break;
                }
                if (is_str_only)
                {
                    if (plan->sec_equal[s] == 0)
                    {
                        valid = false;
                    }
                    continue;
                }
                const uint32_t p_plus1 = entry->obj_debug_parts != 0 ? entry->obj_debug_parts[(uint64_t)obj_id * BUSTER_EXECUTABLE_DEBUG_KINDS + dkind] : 0;
                if (p_plus1 == 0)
                {
                    if (nhdr.sh_size != 0)
                    {
                        valid = false;
                    }
                    continue;
                }
                const uint32_t p_idx = p_plus1 - 1u;
                const ExecutableDebugPart* old_part = &entry->converted.debug.parts[p_idx];
                bool reloc_sec = false;
                if (nhdr.sh_size != old_part->size)
                {
                    const uint64_t sec_sz = cap->section_sizes[EXECUTABLE_SECTION_DEBUG_INFO + dkind];
                    const bool is_last = old_part->offset + old_part->size == sec_sz;
                    if (!incremental)
                    {
                        valid = false;
                    }
                    else if (dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_LINE) || dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_ABBREV) ||
                             dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_RNGLISTS) || dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_ADDR) ||
                             dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_STR_OFFSETS))
                    {
                        reloc_sec = true;
                        relocate_kind_mask |= (1u << dkind);
                    }
                    else if (dkind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO) && is_last)
                    {
                        reloc_sec = true;
                        relocate_kind_mask |= (1u << dkind);
                    }
                    else
                    {
                        valid = false;
                    }
                }
                if (valid)
                {
                    const String8 nbytes = daemon_plan_new_sec_bytes(plan, s, &nhdr);
                    const uint32_t d_rela = plan->rela_for_sec[s];
                    const uint8_t* rptr = 0;
                    uint64_t rcnt = 0;
                    bool rela_unchanged = true;
                    if (d_rela != 0)
                    {
                        const Elf64_Shdr rhdr = daemon_plan_new_shdr(plan, d_rela);
                        valid = import_table(&rhdr, sizeof(Elf64_Rela), &rcnt) && rhdr.sh_link == plan->new_syms.section;
                        if (valid && rcnt != 0)
                        {
                            const String8 nrbytes = daemon_plan_new_sec_bytes(plan, d_rela, &rhdr);
                            rptr = (const uint8_t*)nrbytes.pointer;
                        }
                        if (valid)
                        {
                            rela_unchanged = plan->sec_equal[d_rela] != 0;
                        }
                    }
                    const bool bytes_unchanged = !reloc_sec && plan->sec_equal[s] != 0 && rela_unchanged;
                    if (valid)
                    {
                        patch_debugs[patch_debug_count++] = (DaemonPatchDebugData){
                            .kind = dkind,
                            .object_id = obj_id,
                            .elf_section = s,
                            .part_index = p_idx,
                            .raw_bytes = (const uint8_t*)nbytes.pointer,
                            .new_size = nhdr.sh_size,
                            .relocations = rptr,
                            .relocation_count = rcnt,
                            .relocate_section = reloc_sec,
                            .unchanged = bytes_unchanged,
                        };
                    }
                }
            }
        }
        plan->atom_end = patch_atom_count;
        plan->debug_end = patch_debug_count;
    }
    valid = valid && daemon_strings_stay(literals, strings, string_count);

    uint64_t new_file_size = cap->file_size;
    uint64_t reloc_sec_new_offset[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    uint64_t reloc_sec_new_size[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    uint64_t reloc_part_new_offset[BUSTER_EXECUTABLE_DEBUG_KINDS] = { 0 };
    uint64_t new_shstrtab_off = cap->shstrtab_offset;
    uint64_t new_shoff = cap->section_headers_offset;
    if (valid && relocate_kind_mask != 0)
    {
        uint64_t cursor = cap->shstrtab_offset;
        for (uint32_t k = 0; k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
        {
            if ((relocate_kind_mask & (1u << k)) == 0)
            {
                continue;
            }
            const uint32_t sec_enum = EXECUTABLE_SECTION_DEBUG_INFO + k;
            if (cap->section_offsets[sec_enum] == 0)
            {
                valid = false;
                break;
            }
            cursor = executable_align(cursor, 16);
            reloc_sec_new_offset[k] = cursor;
            uint64_t acc = cap->section_sizes[sec_enum];
            for (uint32_t di = 0; di < patch_debug_count; di += 1)
            {
                const DaemonPatchDebugData* dd = &patch_debugs[di];
                if (dd->kind == k && dd->relocate_section)
                {
                    reloc_part_new_offset[k] = acc;
                    acc += dd->new_size;
                }
            }
            reloc_sec_new_size[k] = acc;
            cursor += acc;
        }
        new_shstrtab_off = cursor;
        cursor += cap->shstrtab_size;
        new_shoff = executable_align(cursor, 8);
        new_file_size = new_shoff + (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr);
    }

    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        DaemonPatchObjectPlan* plan = &obj_plans[ci];
        if (!plan->overlay_mode)
        {
            continue;
        }
        const DaemonCachedInput* cin = &entry->inputs[plan->input_index];
        const uint32_t scnt = plan->new_shdr_count;
        if (!cin->overlay_active)
        {
            plan->pending_cur_shdrs = malloc((uint64_t)scnt * sizeof(Elf64_Shdr));
            plan->pending_cur_overridden = calloc(scnt, 1);
            plan->pending_sec_overrides = calloc(scnt, sizeof(DaemonSecOverride));
            if (plan->pending_cur_shdrs == 0 || plan->pending_cur_overridden == 0 || plan->pending_sec_overrides == 0)
            {
                valid = false;
            }
        }
        plan->pending_sec_bufs = valid ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t*, scnt) : 0;
        plan->pending_sec_caps = valid ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, scnt) : 0;
        if (valid && (plan->pending_sec_bufs == 0 || plan->pending_sec_caps == 0))
        {
            valid = false;
        }
        else if (valid)
        {
            memset(plan->pending_sec_bufs, 0, (uint64_t)scnt * sizeof(uint8_t*));
            memset(plan->pending_sec_caps, 0, (uint64_t)scnt * sizeof(uint64_t));
        }
        for (uint32_t s = 1; valid && s < scnt; s += 1)
        {
            if (plan->sec_matches_base[s] == 0 && plan->new_shdrs[s].sh_type != SHT_NOBITS && plan->new_shdrs[s].sh_size != 0 &&
                !(plan->owned_sec_buf != 0 && s == plan->owned_sec_idx))
            {
                const uint64_t existing_cap = cin->overlay_active ? cin->sec_overrides[s].cap : 0ull;
                if (existing_cap < plan->new_shdrs[s].sh_size)
                {
                    uint64_t alloc = (plan->new_shdrs[s].sh_size + (plan->new_shdrs[s].sh_size >> 2) + 4095ull) & ~4095ull;
                    uint8_t* nbuf = malloc(alloc);
                    if (nbuf == 0)
                    {
                        alloc = plan->new_shdrs[s].sh_size;
                        nbuf = malloc(alloc);
                    }
                    if (nbuf == 0)
                    {
                        valid = false;
                    }
                    else
                    {
                        plan->pending_sec_bufs[s] = nbuf;
                        plan->pending_sec_caps[s] = alloc;
                    }
                }
            }
        }
    }

    bool patched = false;
    if (valid)
    {
        const int fd = open(entry->output_path, O_RDWR | O_CLOEXEC);
        if (fd >= 0)
        {
            struct stat fst = { 0 };
            bool file_ok = fstat(fd, &fst) == 0 && S_ISREG(fst.st_mode) &&
                           (uint64_t)fst.st_dev == entry->out_dev && (uint64_t)fst.st_ino == entry->out_ino &&
                           (uint64_t)fst.st_size == cap->file_size;
            uint8_t* shstr_copy = 0;
            Elf64_Shdr* shdr_copy = 0;
            if (file_ok && relocate_kind_mask != 0)
            {
                if (cap->shstrtab_size != 0)
                {
                    shstr_copy = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, cap->shstrtab_size);
                    file_ok = shstr_copy != 0 && daemon_pread_exact(fd, shstr_copy, cap->shstrtab_size, cap->shstrtab_offset);
                }
                if (file_ok && cap->section_header_count != 0)
                {
                    shdr_copy = BUSTER_ARENA_PUSH_ARRAY(tmp, Elf64_Shdr, cap->section_header_count);
                    file_ok = shdr_copy != 0 && daemon_pread_exact(fd, shdr_copy, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr), cap->section_headers_offset);
                }
                if (file_ok && new_file_size > cap->file_size)
                {
                    file_ok = ftruncate(fd, (off_t)new_file_size) == 0;
                }
                uint8_t* copy_buf = file_ok ? daemon_lane_scratch_ensure(daemon, 0, BUSTER_LD_DEBUG_TILE_BYTES, tmp) : 0;
                for (uint32_t k = 0; file_ok && k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
                {
                    if ((relocate_kind_mask & (1u << k)) != 0)
                    {
                        const uint32_t sec_enum = EXECUTABLE_SECTION_DEBUG_INFO + k;
                        file_ok = copy_buf != 0 && daemon_copy_file_slice(fd, cap->section_offsets[sec_enum], reloc_sec_new_offset[k],
                                                                          cap->section_sizes[sec_enum], copy_buf, BUSTER_LD_DEBUG_TILE_BYTES);
                    }
                }
            }

            if (file_ok)
            {
                uint8_t* dirty_chunks = cap->chunk_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, cap->chunk_count) : 0;
                uint32_t* dirty_list = cap->chunk_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, cap->chunk_count) : 0;
                uint32_t dirty_count = 0;
                if (dirty_chunks != 0)
                {
                    memset(dirty_chunks, 0, cap->chunk_count);
                }

                // Apply O(delta_count) symbol updates in-place with rollback on failure.
                for (uint32_t di = 0; di < delta_count; di += 1)
                {
                    const DaemonSymDelta* d = &deltas[di];
                    link->symbols.size[d->sym] = d->new_size;
                    if (d->shifted)
                    {
                        link->symbols.value[d->sym] = d->new_val;
                        link->symbols.reference[d->sym] = d->new_ref;
                        if (cap->debug_addresses != 0)
                        {
                            cap->debug_addresses[d->sym] = d->new_dbg_addr;
                        }
                    }
                }

                bool patch_ok = cap->chunk_count == 0 || (dirty_chunks != 0 && dirty_list != 0);

                // Phase 1 & 2: Collect unique changed + reverse-ref atom jobs.
                uint32_t max_jobs = patch_atom_count;
                for (uint32_t ai = 0; cap->cie_begin != 0 && ai < patch_atom_count; ai += 1)
                {
                    max_jobs += cap->cie_begin[patch_atoms[ai].atom + 1] - cap->cie_begin[patch_atoms[ai].atom];
                }
                if (shifted_set.count != 0)
                {
                    for (uint32_t di = 0; di < delta_count; di += 1)
                    {
                        if (deltas[di].shifted)
                        {
                            const SymbolId s = deltas[di].sym;
                            max_jobs += entry->rev_begin[s + 1] - entry->rev_begin[s];
                        }
                    }
                    max_jobs += entry->extra_atom_count;
                }

                DaemonAtomJob* atom_jobs = patch_ok && max_jobs != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonAtomJob, max_jobs) : 0;
                uint32_t job_count = 0;
                uint32_t total_fixups = 0;
                uint64_t total_atom_bytes = 0;
                DaemonIdSet patched_atoms_set = { 0 };
                DaemonFrameBytes* frames = patch_ok && patch_atom_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonFrameBytes, patch_atom_count) : 0;
                uint32_t frame_count = 0;
                uint8_t* shared_buf = 0;
                uint64_t shared_foff = 0;
                uint64_t shared_span = 0;
                patch_ok = patch_ok && (max_jobs == 0 || atom_jobs != 0) && (patch_atom_count == 0 || frames != 0);

                for (uint32_t ai = 0; patch_ok && ai < patch_atom_count; ai += 1)
                {
                    const DaemonPatchAtomData* pa = &patch_atoms[ai];
                    bool ins = false;
                    patch_ok = daemon_id_set_insert(&patched_atoms_set, tmp, pa->atom, &ins);
                    const uint64_t foff = cap->atom_file_offsets[pa->atom];
                    if (patch_ok && ins && foff != UINT64_MAX)
                    {
                        const bool is_eh_hdr = link->atoms.class[pa->atom] == BUSTER_LINK_CLASS_EH_FRAME && cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] >= 12;
                        // A frame that lost a CIE is the runs of its records that the output has, its FDEs pointed to their
                        // CIEs' places; any other atom is one run of all its bytes.
                        const uint32_t cie_first = cap->cie_begin != 0 ? cap->cie_begin[pa->atom] : 0;
                        const uint32_t cie_count = cap->cie_begin != 0 ? cap->cie_begin[pa->atom + 1] - cie_first : 0;
                        const uint8_t* raw_bytes = pa->raw_bytes;
                        DaemonFrameRun whole = { .from = 0, .size = (uint32_t)pa->new_size };
                        DaemonFrameRun* runs = &whole;
                        uint32_t run_count = 1;
                        uint64_t span = pa->new_size > pa->old_size ? pa->new_size : pa->old_size;
                        if (cie_count != 0)
                        {
                            uint8_t* pointed = daemon_alloc_copy(tmp, pa->raw_bytes, pa->new_size);
                            runs = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonFrameRun, (uint64_t)cie_count + 1);
                            run_count = pointed != 0 && runs != 0 ? daemon_frame_runs(cap->cies + cie_first, cie_count, (uint32_t)cap->atom_addresses[pa->atom], pointed, pa->new_size, runs) : 0;
                            raw_bytes = pointed;
                            span = cap->atom_kept_sizes[pa->atom];
                        }
                        uint64_t written = 0;
                        uint32_t fixup = pa->fixup_begin;
                        const uint32_t fixup_end = pa->fixup_begin + pa->fixup_count;
                        for (uint32_t r = 0; r < run_count; r += 1)
                        {
                            const uint64_t end = (uint64_t)runs[r].from + runs[r].size;
                            while (cie_count != 0 && fixup < fixup_end && pa->offsets[fixup] < runs[r].from)
                            {
                                fixup += 1;
                            }
                            uint32_t last = cie_count != 0 ? fixup : fixup_end;
                            while (last < fixup_end && pa->offsets[last] < end)
                            {
                                last += 1;
                            }
                            atom_jobs[job_count++] = (DaemonAtomJob){
                                .atom = pa->atom,
                                .foff = foff + written,
                                .new_size = runs[r].size,
                                .span = cie_count != 0 ? runs[r].size : span,
                                .vaddr = (uint32_t)(cap->atom_addresses[pa->atom] + written),
                                .from = runs[r].from,
                                .raw_bytes = raw_bytes + runs[r].from,
                                .fixup_begin = fixup,
                                .fixup_count = last - fixup,
                                .offsets = pa->offsets,
                                .targets = pa->targets,
                                .addends = pa->addends,
                                .kinds = pa->kinds,
                                .wide_addends = pa->wide_addends,
                                .is_eh_hdr = is_eh_hdr || cie_count != 0,
                            };
                            written += runs[r].size;
                            fixup = last;
                        }
                        patch_ok = cie_count == 0 || (run_count != 0 && written == span);
                        if (is_eh_hdr && span != 0)
                        {
                            frames[frame_count] = (DaemonFrameBytes){ .offset = foff, .address = cap->image_base + cap->atom_addresses[pa->atom], .size = span };
                            frame_count += 1;
                        }
                        total_fixups += pa->fixup_count;
                        total_atom_bytes += span;
                        daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, foff, span);
                    }
                }

                if (patch_ok && shifted_set.count != 0)
                {
                    for (uint32_t di = 0; patch_ok && di < delta_count; di += 1)
                    {
                        if (!deltas[di].shifted)
                        {
                            continue;
                        }
                        const SymbolId s = deltas[di].sym;
                        for (uint32_t e = entry->rev_begin[s]; patch_ok && e < entry->rev_begin[s + 1]; e += 1)
                        {
                            const AtomId ra = entry->rev_atoms[e];
                            if (cap->atom_file_offsets[ra] == UINT64_MAX || daemon_id_set_contains(&patched_atoms_set, ra))
                            {
                                continue;
                            }
                            const DaemonAtomOverride* ov = daemon_find_atom_override(entry, ra);
                            if (ov != 0)
                            {
                                bool refs_s = false;
                                for (uint32_t k = 1u; !refs_s && k <= ov->fixups.count; k += 1)
                                {
                                    refs_s = ov->fixups.targets[k] == s;
                                }
                                if (!refs_s)
                                {
                                    continue;
                                }
                            }
                            bool ins = false;
                            patch_ok = daemon_id_set_insert(&patched_atoms_set, tmp, ra, &ins);
                            if (patch_ok && ins)
                            {
                                const uint32_t ro = entry->atom_object[ra];
                                const uint32_t rs = entry->atom_section[ra];
                                const ForeignObject* rfo = &foreign->objects[ro];
                                const DaemonCachedInput* cin_ro = rfo->input < entry->input_count ? &entry->inputs[rfo->input] : 0;
                                const DaemonPatchObjectPlan* rplan = daemon_find_plan_for_object(obj_plans, changed_count, ro);
                                const Elf64_Shdr rhdr = daemon_cur_shdr(rplan, cin_ro, rfo, rs);
                                const uint8_t* rptr = daemon_cur_sec_ptr(rplan, cin_ro, rfo, rs, &rhdr, tmp);
                                const uint32_t fb = ov != 0 ? 1u : link->atoms.fixup_begin[ra];
                                const uint32_t fc = ov != 0 ? ov->fixups.count : link->atoms.fixup_count[ra];
                                atom_jobs[job_count++] = (DaemonAtomJob){
                                    .atom = ra,
                                    .foff = cap->atom_file_offsets[ra],
                                    .new_size = rhdr.sh_size,
                                    .span = rhdr.sh_size,
                                    .vaddr = (uint32_t)cap->atom_addresses[ra],
                                    .raw_bytes = rptr,
                                    .fixup_begin = fb,
                                    .fixup_count = fc,
                                    .offsets = ov != 0 ? ov->fixups.offsets : link->fixups.offset,
                                    .targets = ov != 0 ? ov->fixups.targets : link->fixups.target,
                                    .addends = ov != 0 ? ov->fixups.addends : link->fixups.addend,
                                    .kinds = ov != 0 ? ov->fixups.kinds : link->fixups.kind,
                                    .wide_addends = ov != 0 ? ov->fixups.wide_addends : link->fixups.wide_addends,
                                };
                                total_fixups += fc;
                                total_atom_bytes += rhdr.sh_size;
                                daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, cap->atom_file_offsets[ra], rhdr.sh_size);
                            }
                        }
                        for (uint32_t ei = 0; patch_ok && ei < entry->extra_atom_count; ei += 1)
                        {
                            const AtomId ra = entry->extra_atoms[ei];
                            if (cap->atom_file_offsets[ra] == UINT64_MAX || daemon_id_set_contains(&patched_atoms_set, ra))
                            {
                                continue;
                            }
                            const DaemonAtomOverride* ov = daemon_find_atom_override(entry, ra);
                            if (ov == 0)
                            {
                                continue;
                            }
                            bool refs_s = false;
                            for (uint32_t k = 1u; !refs_s && k <= ov->fixups.count; k += 1)
                            {
                                refs_s = ov->fixups.targets[k] == s;
                            }
                            if (refs_s)
                            {
                                bool ins = false;
                                patch_ok = daemon_id_set_insert(&patched_atoms_set, tmp, ra, &ins);
                                if (patch_ok && ins)
                                {
                                    const uint32_t ro = entry->atom_object[ra];
                                    const uint32_t rs = entry->atom_section[ra];
                                    const ForeignObject* rfo = &foreign->objects[ro];
                                    const DaemonCachedInput* cin_ro = rfo->input < entry->input_count ? &entry->inputs[rfo->input] : 0;
                                    const DaemonPatchObjectPlan* rplan = daemon_find_plan_for_object(obj_plans, changed_count, ro);
                                    const Elf64_Shdr rhdr = daemon_cur_shdr(rplan, cin_ro, rfo, rs);
                                    const uint8_t* rptr = daemon_cur_sec_ptr(rplan, cin_ro, rfo, rs, &rhdr, tmp);
                                    atom_jobs[job_count++] = (DaemonAtomJob){
                                        .atom = ra,
                                        .foff = cap->atom_file_offsets[ra],
                                        .new_size = rhdr.sh_size,
                                        .span = rhdr.sh_size,
                                        .vaddr = (uint32_t)cap->atom_addresses[ra],
                                        .raw_bytes = rptr,
                                        .fixup_begin = 1u,
                                        .fixup_count = ov->fixups.count,
                                        .offsets = ov->fixups.offsets,
                                        .targets = ov->fixups.targets,
                                        .addends = ov->fixups.addends,
                                        .kinds = ov->fixups.kinds,
                                        .wide_addends = ov->fixups.wide_addends,
                                    };
                                    total_fixups += ov->fixups.count;
                                    total_atom_bytes += rhdr.sh_size;
                                    daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, cap->atom_file_offsets[ra], rhdr.sh_size);
                                }
                            }
                        }
                    }
                }

                // Expand atom jobs into slices (safely splitting any single huge atom across lanes).
                const uint32_t flow_lanes = lane_flow_lanes(&daemon->flow);
                const uint32_t avail_lanes = flow_lanes < daemon->lane_count ? flow_lanes : daemon->lane_count;
                const uint32_t max_slices = job_count + (avail_lanes > 1 ? avail_lanes : 1u);
                DaemonAtomSlice* slices = patch_ok && job_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonAtomSlice, max_slices) : 0;
                uint32_t slice_count = 0;
                if (patch_ok && job_count != 0)
                {
                    patch_ok = slices != 0;
                    uint32_t huge_job_idx = UINT32_MAX;
                    for (uint32_t ji = 0; ji < job_count; ji += 1)
                    {
                        if (atom_jobs[ji].fixup_count >= 1024u && avail_lanes > 1u && !atom_jobs[ji].is_eh_hdr)
                        {
                            if (huge_job_idx == UINT32_MAX || atom_jobs[ji].fixup_count > atom_jobs[huge_job_idx].fixup_count)
                            {
                                huge_job_idx = ji;
                            }
                        }
                    }
                    if (huge_job_idx != UINT32_MAX)
                    {
                        shared_buf = daemon_shared_atom_buf_ensure(daemon, atom_jobs[huge_job_idx].span);
                        if (shared_buf == 0)
                        {
                            huge_job_idx = UINT32_MAX;
                        }
                    }
                    for (uint32_t ji = 0; patch_ok && ji < job_count; ji += 1)
                    {
                        const DaemonAtomJob* jb = &atom_jobs[ji];
                        if (jb->span == 0)
                        {
                            continue;
                        }
                        if (ji == huge_job_idx)
                        {
                            const uint32_t k_parts = avail_lanes;
                            uint32_t prev_f = jb->fixup_begin;
                            uint64_t prev_b = 0;
                            const uint32_t end_f = jb->fixup_begin + jb->fixup_count;
                            for (uint32_t p = 1; p < k_parts; p += 1)
                            {
                                uint32_t cand_f = jb->fixup_begin + (uint32_t)(((uint64_t)jb->fixup_count * p) / k_parts);
                                while (cand_f < end_f)
                                {
                                    const uint8_t prev_k = jb->kinds[cand_f - 1u] & BUSTER_LINK_FIXUP_KIND;
                                    const uint32_t off_cur = jb->offsets[cand_f];
                                    const uint32_t off_prev = jb->offsets[cand_f - 1u];
                                    if (prev_k != BUSTER_LINK_FIXUP_TLSGD && prev_k != BUSTER_LINK_FIXUP_TLSLD &&
                                        off_cur >= off_prev + 12u && off_cur >= 8u && (uint64_t)(off_cur - 4u) <= jb->span &&
                                        (uint64_t)(off_cur - 4u) > prev_b)
                                    {
                                        break;
                                    }
                                    cand_f += 1u;
                                }
                                if (cand_f > prev_f && cand_f < end_f)
                                {
                                    const uint64_t b = (uint64_t)(jb->offsets[cand_f] - 4u);
                                    slices[slice_count++] = (DaemonAtomSlice){
                                        .job_idx = ji,
                                        .byte_begin = prev_b,
                                        .byte_end = b,
                                        .fixup_begin = prev_f,
                                        .fixup_end = cand_f,
                                        .shared = true,
                                    };
                                    prev_f = cand_f;
                                    prev_b = b;
                                }
                            }
                            slices[slice_count++] = (DaemonAtomSlice){
                                .job_idx = ji,
                                .byte_begin = prev_b,
                                .byte_end = jb->span,
                                .fixup_begin = prev_f,
                                .fixup_end = end_f,
                                .shared = true,
                            };
                        }
                        else
                        {
                            slices[slice_count++] = (DaemonAtomSlice){
                                .job_idx = ji,
                                .byte_begin = 0ull,
                                .byte_end = jb->span,
                                .fixup_begin = jb->fixup_begin,
                                .fixup_end = jb->fixup_begin + jb->fixup_count,
                                .shared = false,
                            };
                        }
                    }
                    if (patch_ok && slice_count != 0)
                    {
                        DaemonPatchAtomsTask atask = {
                            .daemon = daemon,
                            .fd = fd,
                            .jobs = atom_jobs,
                            .slices = slices,
                            .slice_count = slice_count,
                            .shared_buf = shared_buf,
                            .base_patch = {
                                .reference = link->symbols.reference,
                                .far_addresses = cap->far_addresses,
                                .got_slots = cap->got_slots,
                                .tlsgd_slots = cap->tlsgd_slots,
                                .tlsld_slot = cap->tlsld_slot,
                                .tls_block = cap->tls_block,
                                .sizes = link->symbols.size,
                                .base = cap->image_base,
                                .got = cap->got_address,
                                .relaxed = cap->relaxed_symbol,
                                .imports = cap->scope_imports ? cap->dynamic_bits : 0,
                                .tlsdesc_local = cap->scope_static,
                                .relaxable = cap->relaxable_bits,
                                .canonical = cap->canonical_bits,
                                .zero_abs64 = cap->scope_imports && !cap->pie ? cap->dynamic_bits : 0,
                                .checked = cap->checked,
                            },
                        };
                        if (slice_count >= 2 && (total_atom_bytes >= 65536ull || total_fixups >= 1024u) && avail_lanes > 1u)
                        {
                            const uint32_t use_lanes = slice_count < avail_lanes ? slice_count : avail_lanes;
                            lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_PATCH_ATOMS, &atask, use_lanes);
                            daemon_patch_atoms_lane(&atask);
                            lane_flow_round_end(&daemon->flow);
                        }
                        else
                        {
                            daemon_patch_atoms_lane(&atask);
                        }
                        patch_ok = atask.failed == 0;
                        if (patch_ok && huge_job_idx != UINT32_MAX)
                        {
                            const DaemonAtomJob* hb = &atom_jobs[huge_job_idx];
                            shared_foff = hb->foff;
                            shared_span = hb->span;
                            patch_ok = daemon_pwrite_exact(fd, shared_buf, hb->span, hb->foff);
                        }
                    }
                }

                // The changed string literals, each in its old one's place in its pool.
                for (uint32_t i = 0; patch_ok && i < string_count; i += 1)
                {
                    const uint64_t place = cap->atom_file_offsets[literals->homes[strings[i].section]] + strings[i].place;
                    patch_ok = daemon_pwrite_exact(fd, strings[i].bytes, strings[i].length, place);
                    daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, place, strings[i].length);
                }

                // Update .eh_frame_hdr where .eh_frame atoms changed.
                if (patch_ok && frame_count != 0)
                {
                    bool header_changed = false;
                    patch_ok = daemon_patch_frame_header(daemon, fd, cap, frames, frame_count, tmp, &header_changed);
                    if (header_changed)
                    {
                        daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, cap->section_offsets[EXECUTABLE_SECTION_EH_FRAME_HDR],
                                                 cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR]);
                    }
                }

                // Phase 3: Update .symtab, .dynsym, and e_entry via targeted pread/pwrite over deltas only.
                if (patch_ok && delta_count != 0)
                {
                    const uint64_t symtab_off = cap->section_offsets[EXECUTABLE_SECTION_SYMTAB];
                    const uint64_t dynsym_off = cap->section_offsets[EXECUTABLE_SECTION_DYNSYM];
                    for (uint32_t di = 0; patch_ok && di < delta_count; di += 1)
                    {
                        const DaemonSymDelta* d = &deltas[di];
                        const SymbolId s = d->sym;
                        if (entry->entry_symbol == s && d->shifted)
                        {
                            const AtomId ea = link->symbols.atom[s];
                            const uint64_t new_entry = cap->image_base + cap->atom_addresses[ea] + d->new_val;
                            Elf64_Ehdr eh;
                            if (!daemon_pread_exact(fd, &eh, sizeof(eh), 0))
                            {
                                patch_ok = false;
                                break;
                            }
                            eh.e_entry = new_entry;
                            patch_ok = daemon_pwrite_exact(fd, &eh, sizeof(eh), 0);
                            daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, 0, sizeof(eh));
                        }
                        const AtomId sa = link->symbols.atom[s];
                        if (patch_ok && symtab_off != 0 && cap->symbol_symtab_index != 0 && cap->symbol_symtab_index[s] != 0)
                        {
                            const uint64_t entry_off = symtab_off + (uint64_t)cap->symbol_symtab_index[s] * sizeof(Elf64_Sym);
                            Elf64_Sym esym;
                            if (!daemon_pread_exact(fd, &esym, sizeof(esym), entry_off))
                            {
                                patch_ok = false;
                                break;
                            }
                            esym.st_size = d->new_size;
                            if (d->shifted && sa != 0)
                            {
                                esym.st_value = cap->image_base + cap->atom_addresses[sa] + d->new_val;
                            }
                            patch_ok = daemon_pwrite_exact(fd, &esym, sizeof(esym), entry_off);
                            daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, entry_off, sizeof(esym));
                        }
                        if (patch_ok && dynsym_off != 0 && link->symbols.dynamic_index != 0 && link->symbols.dynamic_index[s] != 0)
                        {
                            const uint64_t entry_off = dynsym_off + (uint64_t)link->symbols.dynamic_index[s] * sizeof(Elf64_Sym);
                            Elf64_Sym esym;
                            if (!daemon_pread_exact(fd, &esym, sizeof(esym), entry_off))
                            {
                                patch_ok = false;
                                break;
                            }
                            esym.st_size = d->new_size;
                            patch_ok = daemon_pwrite_exact(fd, &esym, sizeof(esym), entry_off);
                            daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, entry_off, sizeof(esym));
                        }
                    }
                }

                // Phase 4: Parallel AVX-512 DWARF patching into 256 KB L2 tiles + pwrite.
                if (patch_ok && patch_debug_count != 0)
                {
                    const bool any_sym_shifted = shifted_set.count != 0;
                    const ExecutableLayout dbg_layout = daemon_make_debug_layout(cap);
                    DaemonDebugJob* djobs = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonDebugJob, patch_debug_count);
                    uint32_t djob_count = 0;
                    uint64_t total_debug_bytes = 0;
                    uint64_t total_debug_tiles = 0;
                    patch_ok = djobs != 0;

                    for (uint32_t ci = 0; patch_ok && ci < changed_count; ci += 1)
                    {
                        const DaemonPatchObjectPlan* plan = &obj_plans[ci];
                        for (uint32_t di = plan->debug_begin; patch_ok && di < plan->debug_end; di += 1)
                        {
                            const DaemonPatchDebugData* dd = &patch_debugs[di];
                            if (dd->unchanged && !dd->relocate_section && !any_sym_shifted &&
                                (relocate_kind_mask == 0 || dd->kind != BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO)))
                            {
                                continue;
                            }
                            const ExecutableDebugPart* old_part = &entry->converted.debug.parts[dd->part_index];
                            ExecutableDebugPart part = *old_part;
                            part.bytes = dd->raw_bytes;
                            part.size = dd->new_size;
                            part.relocations = dd->relocations;
                            part.relocation_count = dd->relocation_count;
                            uint64_t part_off_in_sec = old_part->offset;
                            uint64_t sec_file_off = cap->section_offsets[EXECUTABLE_SECTION_DEBUG_INFO + dd->kind];
                            if (dd->relocate_section)
                            {
                                sec_file_off = reloc_sec_new_offset[dd->kind];
                                part_off_in_sec = reloc_part_new_offset[dd->kind];
                                part.offset = part_off_in_sec;
                            }
                            if ((relocate_kind_mask & ~(1u << dd->kind)) != 0 && dd->kind == BUSTER_DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO) && old_part->meaning_count != 0)
                            {
                                uint64_t* adj_meanings = BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, old_part->meaning_count);
                                if (adj_meanings == 0)
                                {
                                    patch_ok = false;
                                    break;
                                }
                                memcpy(adj_meanings, old_part->meanings, (uint64_t)old_part->meaning_count * sizeof(uint64_t));
                                for (uint32_t si = 1; si < plan->new_syms.count && si < old_part->meaning_count; si += 1)
                                {
                                    const Elf64_Sym sym = import_symbol(&plan->new_syms, si);
                                    uint32_t ssec = 0;
                                    if (import_symbol_section(&plan->new_syms, si, &sym, &ssec) && ssec < plan->new_elf.section_count)
                                    {
                                        for (uint32_t dj = plan->debug_begin; dj < plan->debug_end; dj += 1)
                                        {
                                            if (patch_debugs[dj].elf_section == ssec && patch_debugs[dj].relocate_section)
                                            {
                                                const uint64_t place = reloc_part_new_offset[patch_debugs[dj].kind] + sym.st_value;
                                                adj_meanings[si] = ((uint64_t)BUSTER_EXECUTABLE_DEBUG_PLACE << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT) | place;
                                            }
                                        }
                                    }
                                }
                                part.meanings = adj_meanings;
                            }
                            const uint64_t part_foff = sec_file_off + part_off_in_sec;
                            daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, part_foff, dd->new_size);
                            if (dd->new_size != 0)
                            {
                                const bool sorted = dd->relocation_count == 0 ||
                                                    (dd->relocation_count <= UINT32_MAX &&
                                                     daemon_reloc_sorts_ok((const Elf64_Rela*)(const void*)dd->relocations, (uint32_t)dd->relocation_count));
                                djobs[djob_count++] = (DaemonDebugJob){
                                    .part = part,
                                    .part_file_off = part_foff,
                                    .kind = dd->kind,
                                    .sorted = sorted,
                                };
                                total_debug_bytes += dd->new_size;
                                total_debug_tiles += sorted ? ((dd->new_size + BUSTER_LD_DEBUG_TILE_BYTES - 1ull) / BUSTER_LD_DEBUG_TILE_BYTES) : 1ull;
                            }
                        }
                    }

                    if (patch_ok && total_debug_tiles != 0)
                    {
                        DaemonDebugTile* dtiles = BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonDebugTile, total_debug_tiles);
                        patch_ok = dtiles != 0;
                        uint32_t t_cursor = 0;
                        for (uint32_t ji = 0; patch_ok && ji < djob_count; ji += 1)
                        {
                            const DaemonDebugJob* jb = &djobs[ji];
                            const uint32_t nt = jb->sorted ? (uint32_t)((jb->part.size + BUSTER_LD_DEBUG_TILE_BYTES - 1ull) / BUSTER_LD_DEBUG_TILE_BYTES) : 1u;
                            for (uint32_t t = 0; t < nt; t += 1)
                            {
                                dtiles[t_cursor++] = (DaemonDebugTile){ .job_idx = ji, .tile_idx = t };
                            }
                        }
                        if (patch_ok)
                        {
                            DaemonPatchDebugTask dtask = {
                                .daemon = daemon,
                                .fd = fd,
                                .dbg_patch = {
                                    .link = link,
                                    .layout = &dbg_layout,
                                    .debug = &entry->converted.debug,
                                    .addresses = cap->debug_addresses,
                                },
                                .jobs = djobs,
                                .tiles = dtiles,
                                .tile_count = t_cursor,
                            };
                            if (t_cursor >= 2 && total_debug_bytes >= (256ull << 10) && avail_lanes > 1u)
                            {
                                const uint32_t use_lanes = t_cursor < avail_lanes ? t_cursor : avail_lanes;
                                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_PATCH_DEBUG, &dtask, use_lanes);
                                daemon_patch_debug_lane(&dtask);
                                lane_flow_round_end(&daemon->flow);
                            }
                            else
                            {
                                daemon_patch_debug_lane(&dtask);
                            }
                            patch_ok = dtask.failed == 0;
                        }
                    }
                }

                // Phase 5: Write relocated shstrtab + updated Shdr[] + e_shoff if any debug section expanded.
                if (patch_ok && relocate_kind_mask != 0)
                {
                    Elf64_Ehdr eh;
                    patch_ok = daemon_pread_exact(fd, &eh, sizeof(eh), 0);
                    if (patch_ok && shstr_copy != 0)
                    {
                        patch_ok = daemon_pwrite_exact(fd, shstr_copy, cap->shstrtab_size, new_shstrtab_off);
                    }
                    if (patch_ok && shdr_copy != 0)
                    {
                        for (uint32_t k = 0; k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
                        {
                            if ((relocate_kind_mask & (1u << k)) != 0)
                            {
                                const uint32_t sidx = cap->section_indices[EXECUTABLE_SECTION_DEBUG_INFO + k];
                                if (sidx != 0 && sidx < cap->section_header_count)
                                {
                                    shdr_copy[sidx].sh_offset = reloc_sec_new_offset[k];
                                    shdr_copy[sidx].sh_size = reloc_sec_new_size[k];
                                }
                            }
                        }
                        // The names moved too, and the sections above may lie where they were (#5843).
                        if (eh.e_shstrndx != 0 && eh.e_shstrndx < cap->section_header_count)
                        {
                            shdr_copy[eh.e_shstrndx].sh_offset = new_shstrtab_off;
                        }
                        patch_ok = daemon_pwrite_exact(fd, shdr_copy, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr), new_shoff);
                    }
                    if (patch_ok)
                    {
                        eh.e_shoff = new_shoff;
                        patch_ok = daemon_pwrite_exact(fd, &eh, sizeof(eh), 0);
                        daemon_mark_chunks_dirty(cap, dirty_chunks, dirty_list, &dirty_count, 0, sizeof(eh));
                    }
                }

                // Phase 6: Parallel VAES-512 Build-ID chunk hashing + 16-byte digest pwrite.
                uint8_t* tmp_chunk_hashes = 0;
                uint8_t build_id[BUSTER_EXECUTABLE_BUILD_ID_BYTES] = { 0 };
                bool write_build_id = false;
                if (patch_ok && cap->has_build_id)
                {
                    if (relocate_kind_mask == 0)
                    {
                        if (dirty_count != 0)
                        {
                            tmp_chunk_hashes = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, (uint64_t)dirty_count * BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                            patch_ok = tmp_chunk_hashes != 0;
                            if (patch_ok)
                            {
                                DaemonHashChunksTask htask = {
                                    .daemon = daemon,
                                    .fd = fd,
                                    .cap = cap,
                                    .dirty_list = dirty_list,
                                    .dirty_count = dirty_count,
                                    .out_hashes = tmp_chunk_hashes,
                                    .shared_buf = shared_buf,
                                    .shared_foff = shared_foff,
                                    .shared_span = shared_span,
                                };
                                if (dirty_count >= 2 && avail_lanes > 1u)
                                {
                                    const uint32_t use_lanes = dirty_count < avail_lanes ? dirty_count : avail_lanes;
                                    lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_HASH_CHUNKS, &htask, use_lanes);
                                    daemon_hash_chunks_lane(&htask);
                                    lane_flow_round_end(&daemon->flow);
                                }
                                else
                                {
                                    daemon_hash_chunks_lane(&htask);
                                }
                                patch_ok = htask.failed == 0;
                            }
                            if (patch_ok)
                            {
                                for (uint32_t i = 0; i < dirty_count; i += 1)
                                {
                                    memcpy(cap->chunk_hashes + (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * dirty_list[i],
                                           tmp_chunk_hashes + (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * i,
                                           BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                                }
                                ExecutableHash bh;
                                executable_hash_begin(&bh);
                                executable_hash_bytes(&bh, cap->chunk_hashes, (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * cap->chunk_count);
                                executable_hash_end(&bh, build_id);
                                write_build_id = true;
                            }
                        }
                    }
                    else
                    {
                        ExecutableHash bh;
                        executable_hash_begin(&bh);
                        executable_hash_bytes(&bh, cap->chunk_hashes, (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * cap->chunk_count);
                        executable_hash_bytes(&bh, (const uint8_t*)&new_file_size, sizeof(new_file_size));
                        executable_hash_bytes(&bh, (const uint8_t*)shdr_copy, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr));
                        executable_hash_end(&bh, build_id);
                        write_build_id = true;
                    }
                    if (patch_ok && write_build_id)
                    {
                        patch_ok = daemon_pwrite_exact(fd, build_id, BUSTER_EXECUTABLE_BUILD_ID_BYTES, cap->build_id_digest_offset);
                    }
                }

                // Rollback symbol deltas on failure; commit entry state on success.
                if (!patch_ok)
                {
                    for (uint32_t di = 0; di < delta_count; di += 1)
                    {
                        const DaemonSymDelta* d = &deltas[di];
                        link->symbols.size[d->sym] = d->old_size;
                        if (d->shifted)
                        {
                            link->symbols.value[d->sym] = d->old_val;
                            link->symbols.reference[d->sym] = d->old_ref;
                            if (cap->debug_addresses != 0)
                            {
                                cap->debug_addresses[d->sym] = d->old_dbg_addr;
                            }
                        }
                    }
                }
                else
                {
                    struct stat post_st = { 0 };
                    if (fstat(fd, &post_st) == 0)
                    {
                        entry->out_dev = (uint64_t)post_st.st_dev;
                        entry->out_ino = (uint64_t)post_st.st_ino;
                        entry->out_size = (uint64_t)post_st.st_size;
                        entry->out_mtime_sec = (int64_t)post_st.st_mtim.tv_sec;
                        entry->out_mtime_nsec = (int64_t)post_st.st_mtim.tv_nsec;
                    }
                    if (relocate_kind_mask != 0)
                    {
                        for (uint32_t k = 0; k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
                        {
                            if ((relocate_kind_mask & (1u << k)) != 0)
                            {
                                entry->capture.section_offsets[EXECUTABLE_SECTION_DEBUG_INFO + k] = reloc_sec_new_offset[k];
                                entry->capture.section_sizes[EXECUTABLE_SECTION_DEBUG_INFO + k] = reloc_sec_new_size[k];
                            }
                        }
                        entry->capture.shstrtab_offset = new_shstrtab_off;
                        entry->capture.section_headers_offset = new_shoff;
                        entry->capture.file_size = new_file_size;
                    }
                    for (uint32_t i = 0; i < string_count; i += 1)
                    {
                        // The next edit's search for its strings.
                        memcpy(literals->pools[literals->pool_of[strings[i].section]]->merged + strings[i].place, strings[i].bytes, strings[i].length);
                    }
                    for (uint32_t ai = 0; ai < patch_atom_count; ai += 1)
                    {
                        const DaemonPatchAtomData* pa = &patch_atoms[ai];
                        link->atoms.size[pa->atom] = pa->new_size;
                        if (!pa->reused_fixups)
                        {
                            bool is_new_ov = false;
                            DaemonAtomOverride* ov = daemon_ensure_atom_override(entry, pa->atom, &is_new_ov);
                            if (ov != 0)
                            {
                                ov->fixups.count = pa->fixup_count;
                                ov->fixups.wide_count = pa->wide_count;
                                if (pa->fixup_count != 0)
                                {
                                    const uint32_t total_slots = pa->fixup_count + 1u;
                                    ov->fixups.offsets = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, uint32_t, total_slots);
                                    ov->fixups.targets = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, SymbolId, total_slots);
                                    ov->fixups.addends = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, int32_t, total_slots);
                                    ov->fixups.kinds = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, uint8_t, total_slots);
                                    ov->fixups.wide_addends = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, int64_t, pa->wide_count);
                                    if (ov->fixups.offsets != 0 && ov->fixups.targets != 0 && ov->fixups.addends != 0 &&
                                        ov->fixups.kinds != 0 && ov->fixups.wide_addends != 0)
                                    {
                                        memcpy(ov->fixups.offsets, pa->offsets, (uint64_t)total_slots * sizeof(uint32_t));
                                        memcpy(ov->fixups.targets, pa->targets, (uint64_t)total_slots * sizeof(SymbolId));
                                        memcpy(ov->fixups.addends, pa->addends, (uint64_t)total_slots * sizeof(int32_t));
                                        memcpy(ov->fixups.kinds, pa->kinds, total_slots);
                                        memcpy(ov->fixups.wide_addends, pa->wide_addends, (uint64_t)pa->wide_count * sizeof(int64_t));
                                        if (is_new_ov)
                                        {
                                            daemon_push_extra_atom(entry, pa->atom);
                                        }
                                    }
                                    else
                                    {
                                        ov->fixups.count = 0;
                                    }
                                }
                            }
                        }
                    }
                    for (uint32_t ci = 0; ci < changed_count; ci += 1)
                    {
                        DaemonPatchObjectPlan* plan = &obj_plans[ci];
                        DaemonCachedInput* cin = &entry->inputs[plan->input_index];
                        ForeignObject* fobj = &entry->foreign.objects[plan->object_id];
                        if (plan->sparse_in_place)
                        {
                            daemon_file_cache_update_in_place(&daemon->file_cache, cin->pinned, plan->new_dev, plan->new_ino, plan->new_times);
                            const uint32_t th_cnt = daemon_file_cache_tile_hash_count(&daemon->file_cache, cin->pinned);
                            if (th_cnt != 0)
                            {
                                uint32_t prev_tile = UINT32_MAX;
                                for (uint32_t k = 0; k < plan->dirty_page_count; k += 1)
                                {
                                    const uint32_t t = plan->dirty_pages[k].page_index >> 4;
                                    if (t != prev_tile && t < th_cnt)
                                    {
                                        prev_tile = t;
                                        const uint64_t t_off = (uint64_t)t * BUSTER_LD_READ_TILE_BYTES;
                                        const uint64_t t_rem = cin->pinned->size - t_off;
                                        const uint64_t t_len = t_rem < BUSTER_LD_READ_TILE_BYTES ? t_rem : BUSTER_LD_READ_TILE_BYTES;
                                        uint8_t digest[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
                                        daemon_hash_slice_128(cin->pinned->bytes + t_off, t_len, digest);
                                        daemon_file_cache_set_tile_hash(&daemon->file_cache, cin->pinned, t, digest);
                                    }
                                }
                            }
                            cin->dev = plan->new_dev;
                            cin->ino = plan->new_ino;
                            cin->times = plan->new_times;
                            fobj->elf = plan->new_elf;
                            fobj->symbols = plan->new_syms;
                        }
                        else if (plan->overlay_mode)
                        {
                            if (!cin->overlay_active)
                            {
                                cin->base_shdr_off = fobj->elf.section_offset;
                                cin->base_shstr_sec = ((const Elf64_Ehdr*)(const void*)fobj->elf.bytes.pointer)->e_shstrndx;
                                cin->overlay_sec_count = plan->new_shdr_count;
                                cin->cur_shdrs = plan->pending_cur_shdrs;
                                cin->cur_sec_overridden = plan->pending_cur_overridden;
                                cin->sec_overrides = plan->pending_sec_overrides;
                                plan->pending_cur_shdrs = 0;
                                plan->pending_cur_overridden = 0;
                                plan->pending_sec_overrides = 0;
                                cin->overlay_active = true;
                            }
                            memcpy(cin->cur_shdrs, plan->new_shdrs, (uint64_t)plan->new_shdr_count * sizeof(Elf64_Shdr));
                            cin->cur_ehdr = plan->new_ehdr;
                            cin->cur_shstr_sec = plan->new_shstr_sec;
                            for (uint32_t s = 1; s < plan->new_shdr_count; s += 1)
                            {
                                if (plan->sec_matches_base[s] == 0 && plan->new_shdrs[s].sh_type != SHT_NOBITS && plan->new_shdrs[s].sh_size != 0)
                                {
                                    if (plan->owned_sec_buf != 0 && s == plan->owned_sec_idx)
                                    {
                                        daemon_sec_override_release(&daemon->file_cache, &cin->sec_overrides[s]);
                                        cin->sec_overrides[s] = (DaemonSecOverride){
                                            .bytes = plan->owned_sec_buf,
                                            .cap = plan->owned_sec_cap,
                                            .size = plan->new_shdrs[s].sh_size,
                                            .pooled = true,
                                        };
                                        cin->cur_sec_overridden[s] = 1u;
                                        plan->owned_sec_buf = 0;
                                        changed_inputs[ci].owned_sec_buf = 0;
                                    }
                                    else
                                    {
                                        if (plan->pending_sec_bufs != 0 && plan->pending_sec_bufs[s] != 0)
                                        {
                                            daemon_sec_override_release(&daemon->file_cache, &cin->sec_overrides[s]);
                                            cin->sec_overrides[s].bytes = plan->pending_sec_bufs[s];
                                            cin->sec_overrides[s].cap = plan->pending_sec_caps[s];
                                            cin->sec_overrides[s].pooled = false;
                                            plan->pending_sec_bufs[s] = 0;
                                        }
                                        memcpy(cin->sec_overrides[s].bytes, plan->new_sec_ptrs[s], plan->new_shdrs[s].sh_size);
                                        cin->sec_overrides[s].size = plan->new_shdrs[s].sh_size;
                                        cin->cur_sec_overridden[s] = 1u;
                                    }
                                }
                                else
                                {
                                    cin->cur_sec_overridden[s] = 0u;
                                    cin->sec_overrides[s].size = 0ull;
                                }
                            }
                            cin->dev = plan->new_dev;
                            cin->ino = plan->new_ino;
                            cin->size = plan->new_size;
                            cin->times = plan->new_times;
                            const uint8_t* sym_ptr = daemon_cin_persistent_sec_ptr(cin, plan->symtab_sec);
                            const uint8_t* str_ptr = daemon_cin_persistent_sec_ptr(cin, plan->strtab_sec);
                            const uint8_t* ext_ptr = plan->shndx_sec != 0 ? daemon_cin_persistent_sec_ptr(cin, plan->shndx_sec) : 0;
                            fobj->symbols = (ImportSymbols){
                                .section = plan->symtab_sec,
                                .entries = { .pointer = (char*)(uintptr_t)sym_ptr, .length = plan->new_shdrs[plan->symtab_sec].sh_size },
                                .count = plan->new_syms.count,
                                .names = { .pointer = (char*)(uintptr_t)str_ptr, .length = plan->new_shdrs[plan->strtab_sec].sh_size },
                                .extended = { .pointer = (char*)(uintptr_t)ext_ptr, .length = plan->shndx_sec != 0 ? plan->new_shdrs[plan->shndx_sec].sh_size : 0ull },
                            };
                        }
                        else
                        {
                            if (cin->overlay_active)
                            {
                                for (uint32_t s = 0; s < cin->overlay_sec_count; s += 1)
                                {
                                    daemon_sec_override_release(&daemon->file_cache, &cin->sec_overrides[s]);
                                }
                                free(cin->sec_overrides);
                                free(cin->cur_shdrs);
                                free(cin->cur_sec_overridden);
                                cin->sec_overrides = 0;
                                cin->cur_shdrs = 0;
                                cin->cur_sec_overridden = 0;
                                cin->overlay_active = false;
                                cin->overlay_sec_count = 0;
                                cin->base_shdr_off = 0;
                                cin->base_shstr_sec = 0;
                                cin->cur_shstr_sec = 0;
                                cin->cur_ehdr = (Elf64_Ehdr){ 0 };
                            }
                            if (cin->pinned != 0)
                            {
                                daemon_file_cache_unpin(&daemon->file_cache, cin->pinned);
                            }
                            cin->pinned = plan->new_file;
                            plan->new_file = 0;
                            if (plan->adopted_preload)
                            {
                                changed_inputs[ci].preloaded = 0;
                            }
                            cin->dev = cin->pinned->dev;
                            cin->ino = cin->pinned->ino;
                            cin->size = cin->pinned->size;
                            cin->times = cin->pinned->times;
                            fobj->bytes = (String8){ .pointer = (char*)cin->pinned->bytes, .length = cin->pinned->size };
                            fobj->elf = plan->new_elf;
                            fobj->symbols = plan->new_syms;
                        }
                    }
                    for (uint32_t ci = 0; ci < changed_count; ci += 1)
                    {
                        const DaemonPatchObjectPlan* plan = &obj_plans[ci];
                        const DaemonCachedInput* cin = &entry->inputs[plan->input_index];
                        for (uint32_t di = plan->debug_begin; di < plan->debug_end; di += 1)
                        {
                            const DaemonPatchDebugData* dd = &patch_debugs[di];
                            ExecutableDebugPart* ep = &((ExecutableDebugPart*)entry->converted.debug.parts)[dd->part_index];
                            if (plan->overlay_mode)
                            {
                                ep->bytes = daemon_cin_persistent_sec_ptr(cin, dd->elf_section);
                                const uint32_t d_rela = plan->rela_for_sec[dd->elf_section];
                                ep->relocations = (d_rela != 0 && dd->relocation_count != 0) ? daemon_cin_persistent_sec_ptr(cin, d_rela) : 0;
                            }
                            else
                            {
                                ep->bytes = dd->raw_bytes;
                                ep->relocations = dd->relocations;
                            }
                            ep->relocation_count = dd->relocation_count;
                            if (dd->relocate_section)
                            {
                                ep->offset = reloc_part_new_offset[dd->kind];
                                ep->size = dd->new_size;
                            }
                        }
                    }
                    patched = true;
                }
            }
            close(fd);
        }
    }

    for (uint32_t ci = 0; obj_plans != 0 && ci < changed_count; ci += 1)
    {
        DaemonPatchObjectPlan* plan = &obj_plans[ci];
        if (!patched && plan->sparse_applied)
        {
            DaemonCachedInput* cin = &entry->inputs[plan->input_index];
            if (cin->pinned != 0)
            {
                for (uint32_t k = 0; k < plan->dirty_page_count; k += 1)
                {
                    const DaemonDirtyPage* dp = &plan->dirty_pages[k];
                    memcpy(cin->pinned->bytes + (uint64_t)dp->page_index * 4096ull, dp->old_bytes, dp->length);
                }
            }
        }
        free(plan->pending_cur_shdrs);
        free(plan->pending_cur_overridden);
        free(plan->pending_sec_overrides);
        if (plan->pending_sec_bufs != 0)
        {
            for (uint32_t s = 0; s < plan->new_shdr_count; s += 1)
            {
                free(plan->pending_sec_bufs[s]);
            }
        }
        if (plan->new_file != 0 && !plan->adopted_preload)
        {
            daemon_file_cache_unpin(&daemon->file_cache, plan->new_file);
            plan->new_file = 0;
        }
    }

    scratch_end(scratch);
    return patched;
}

static bool daemon_try_fast_entry(DaemonState* daemon, DaemonLinkEntry* entry, int* out_exit)
{
    bool handled = false;
    *out_exit = 0;
    if (entry->valid && entry->capture.captured && daemon_check_output_intact(entry))
    {
        Scratch scratch = scratch_begin(0);
        const uint32_t n = entry->input_count;
        uint8_t* changed = n != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, n) : 0;
        struct stat* stats = n != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, struct stat, n) : 0;
        if (n == 0 || (changed != 0 && stats != 0))
        {
            DaemonStatTask task = {
                .inputs = entry->inputs,
                .asked = entry->asked,
                .count = n,
                .asked_count = entry->asked_count,
                .changed = changed,
                .stats = stats,
            };
            const uint32_t flow_lanes = lane_flow_lanes(&daemon->flow);
            if (n + entry->asked_count >= BUSTER_LD_STAT_PARALLEL_THRESHOLD && flow_lanes > 1)
            {
                const uint32_t use_lanes = flow_lanes < daemon->lane_count ? flow_lanes : daemon->lane_count;
                lane_flow_round_begin(&daemon->flow, BUSTER_DAEMON_FLOW_STAT, &task, use_lanes);
                daemon_stat_lane(&task);
                lane_flow_round_end(&daemon->flow);
            }
            else
            {
                daemon_stat_lane(&task);
            }

            uint32_t changed_count = 0;
            uint32_t sparse_used = 0;
            DaemonChangedInput real_changed[BUSTER_LD_MAX_PATCH_OBJECTS];
            uint32_t real_count = 0;
            // Another option's file or another place that has a library is another link, whatever the inputs hold; so are
            // more changed inputs than a patch takes.
            bool relink = task.moved != 0;
            for (uint32_t i = 0; !relink && i < n; i += 1)
            {
                if (changed[i] != 0)
                {
                    changed_count += 1;
                    DaemonCachedInput* cin = &entry->inputs[i];
                    const ForeignObject* old_obj = cin->object_id != 0 && cin->object_id < entry->foreign.object_count
                                                       ? &entry->foreign.objects[cin->object_id]
                                                       : 0;
                    DaemonChangedInput cand = { .input_index = i };
                    const DaemonReadCmpOutcome out = daemon_read_and_compare(daemon, cin, old_obj, &cand, &sparse_used, scratch.arena);
                    if (out != DAEMON_RCMP_EQUAL)
                    {
                        if (real_count == BUSTER_LD_MAX_PATCH_OBJECTS)
                        {
                            if (cand.preloaded != 0)
                            {
                                daemon_file_cache_unpin(&daemon->file_cache, cand.preloaded);
                            }
                            if (cand.owned_sec_buf != 0)
                            {
                                daemon_file_cache_buf_recycle(&daemon->file_cache, cand.owned_sec_buf, cand.owned_sec_cap);
                            }
                            relink = true;
                        }
                        else
                        {
                            real_changed[real_count++] = cand;
                        }
                    }
                }
            }
            if (!relink && (changed_count == 0 || real_count == 0))
            {
                handled = true;
                *out_exit = 0;
            }
            else if (!relink && real_count > 0 && real_count <= BUSTER_LD_MAX_PATCH_OBJECTS)
            {
                if (daemon_try_patch(daemon, entry, real_changed, real_count))
                {
                    daemon_forget_output(daemon, entry, entry->out_dev, entry->out_ino);
                    handled = true;
                    *out_exit = 0;
                }
            }
            for (uint32_t ri = 0; ri < real_count; ri += 1)
            {
                if (real_changed[ri].preloaded != 0)
                {
                    daemon_file_cache_unpin(&daemon->file_cache, real_changed[ri].preloaded);
                    real_changed[ri].preloaded = 0;
                }
                if (real_changed[ri].owned_sec_buf != 0)
                {
                    daemon_file_cache_buf_recycle(&daemon->file_cache, real_changed[ri].owned_sec_buf, real_changed[ri].owned_sec_cap);
                    real_changed[ri].owned_sec_buf = 0;
                }
            }
        }
        scratch_end(scratch);
    }
    return handled;
}

// ---------------------------------------------------------------------------------------------------------------------
// Request Execution, Server Loop & Lifecycle
// ---------------------------------------------------------------------------------------------------------------------

// Goes to the client's working directory, for each request: a build directory that was deleted or moved and made again has the
// path of the old one, in which the daemon would stay (#6312). False where the path doesn't lead the daemon to the
// directory that the client is in: another took its place meanwhile, or the client sees other file systems.
static bool daemon_enter(const DaemonClient* client)
{
    struct stat directory = { 0 };
    return chdir(client->strings[DAEMON_CLIENT_DIRECTORY].pointer) == 0 && stat(".", &directory) == 0 && (uint64_t)directory.st_dev == client->device &&
           (uint64_t)directory.st_ino == client->inode;
}

// `declined` is set for a client in a directory that the daemon can't enter (daemon_enter), which runs the line itself, as it
// does where no daemon answers, and for a line with an option that prints to standard output (linker_options_prints), as -v
// prints its version, --trace its files, --print-map its map and --print-icf-sections its folds: a response doesn't carry
// that (#5844). The spelling alone decides, so that no kept link is evicted for it: an option's operand spelled so
// (-soname -v) only costs that line the cache.
static int daemon_execute_link(DaemonState* daemon, const DaemonClient* client, uint32_t raw_argc, char** raw_argv, bool* declined)
{
    int exit_code = 1;
    bool prep_valid = daemon_enter(client);
    *declined = !prep_valid;
    umask((mode_t)client->mask);

    // Build argv[0]="buster-ld" followed by normalized link args, then expand @response files safely.
    Scratch req_scratch = scratch_begin(0);
    Arena* r_arena = req_scratch.arena;
    char** tmp_argv = prep_valid ? BUSTER_ARENA_PUSH_ARRAY(r_arena, char*, (uint64_t)raw_argc + 2) : 0;
    if (prep_valid && tmp_argv == 0)
    {
        fprintf(stderr, "link-foreign: out of memory\n");
        prep_valid = false;
    }
    int exp_argc = 0;
    char** exp_argv = tmp_argv;
    if (prep_valid)
    {
        tmp_argv[0] = (char*)"buster-ld";
        uint32_t offset = 0;
        if (raw_argc > 0 && strcmp(raw_argv[0], "link-foreign") == 0)
        {
            offset = 1;
        }
        uint32_t copy_n = 0;
        for (uint32_t i = offset; i < raw_argc; i += 1)
        {
            if (strcmp(raw_argv[i], "--socket") == 0 && i + 1 < raw_argc)
            {
                i += 1;
            }
            else if (foreign_starts_with(raw_argv[i], "--socket=") || strcmp(raw_argv[i], "--daemon") == 0)
            {
            }
            else
            {
                tmp_argv[1 + copy_n] = raw_argv[i];
                copy_n += 1;
            }
        }
        exp_argc = (int)(1 + copy_n);
        tmp_argv[exp_argc] = 0;
        prep_valid = main_response_expand(&exp_argc, &exp_argv);
    }

    const uint32_t key_argc = prep_valid && exp_argc > 1 ? (uint32_t)(exp_argc - 1) : 0u;
    String8* key_argv = prep_valid && key_argc != 0 ? BUSTER_ARENA_PUSH_ARRAY(r_arena, String8, key_argc) : 0;
    if (prep_valid && key_argc != 0 && key_argv == 0)
    {
        fprintf(stderr, "link-foreign: out of memory\n");
        prep_valid = false;
    }
    for (uint32_t i = 0; prep_valid && i < key_argc; i += 1)
    {
        key_argv[i] = (String8){ .pointer = exp_argv[1 + i], .length = strlen(exp_argv[1 + i]) };
    }

    const uint64_t key_hash = prep_valid ? daemon_compute_request_key(client, key_argc, key_argv) : 0;

    DaemonLinkEntry* hit = 0;
    for (uint32_t i = 0; prep_valid && i < daemon->entry_count; i += 1)
    {
        if (daemon_entry_matches_key(&daemon->entries[i], key_hash, client, key_argc, key_argv))
        {
            hit = &daemon->entries[i];
            break;
        }
    }

    bool done = !prep_valid;
    DaemonLinkEntry* current = hit;
    if (prep_valid && hit != 0)
    {
        daemon->lru_clock += 1;
        hit->lru_stamp = daemon->lru_clock;
        done = daemon_try_fast_entry(daemon, hit, &exit_code);
    }
    const bool done_fast = hit != 0 && done;
    // No kept link has such a line, so only a miss looks for one, before it takes a slot.
    for (uint32_t i = 0; !done && hit == 0 && i < key_argc; i += 1)
    {
        *declined = *declined || linker_options_prints(key_argv[i].pointer);
    }
    done = done || *declined;

    if (!done)
    {
        // Tier 4 fallback / seed: copy key strings into new entry's key_arena so all driver/command slices stay pinned.
        const uint32_t slot = hit != 0 ? (uint32_t)(hit - daemon->entries) : daemon_pick_lru_slot(daemon);
        daemon_entry_release(daemon, &daemon->entries[slot]);
        DaemonLinkEntry* slot_entry = &daemon->entries[slot];
        current = slot_entry;

        Arena key_arena = arena_reserve(16ull << 20);
        Arena cap_arena = arena_reserve(64ull << 20);
        Arena run_arena = arena_reserve(1ull << 36);
        Arena run_names = arena_reserve(1ull << 34);
        bool prep_ok = key_arena.base != 0 && cap_arena.base != 0 && run_arena.base != 0 && run_names.base != 0;
        // Reservations that fail for want of address space take it from the least recently used entries (#5397).
        for (DaemonLinkEntry* oldest = prep_ok ? 0 : daemon_entry_oldest(daemon, 0); oldest != 0; oldest = prep_ok ? 0 : daemon_entry_oldest(daemon, 0))
        {
            daemon_entry_release(daemon, oldest);
            arena_release(&run_names);
            arena_release(&run_arena);
            arena_release(&cap_arena);
            arena_release(&key_arena);
            key_arena = arena_reserve(16ull << 20);
            cap_arena = arena_reserve(64ull << 20);
            run_arena = arena_reserve(1ull << 36);
            run_names = arena_reserve(1ull << 34);
            prep_ok = key_arena.base != 0 && cap_arena.base != 0 && run_arena.base != 0 && run_names.base != 0;
        }

        char** persisted_argv = prep_ok ? BUSTER_ARENA_PUSH_ARRAY(&key_arena, char*, (uint64_t)key_argc + 1) : 0;
        String8* persisted_key = prep_ok && key_argc != 0 ? BUSTER_ARENA_PUSH_ARRAY(&key_arena, String8, key_argc) : 0;
        DaemonClient persisted_client = *client;
        prep_ok = prep_ok && persisted_argv != 0 && (key_argc == 0 || persisted_key != 0);
        if (prep_ok)
        {
            for (uint32_t c = 0; prep_ok && c < DAEMON_CLIENT_STRINGS; c += 1)
            {
                const String8 string = client->strings[c];
                char* s = arena_push(&key_arena, string.length + 1, 1);
                prep_ok = s != 0;
                if (prep_ok)
                {
                    memcpy(s, string.pointer, string.length + 1);
                    persisted_client.strings[c] = (String8){ .pointer = s, .length = string.length };
                }
            }
            for (uint32_t i = 0; prep_ok && i < key_argc; i += 1)
            {
                char* s = arena_push(&key_arena, key_argv[i].length + 1, 1);
                prep_ok = s != 0;
                if (prep_ok)
                {
                    memcpy(s, key_argv[i].pointer, key_argv[i].length + 1);
                    persisted_argv[i] = s;
                    persisted_key[i] = (String8){ .pointer = s, .length = key_argv[i].length };
                }
            }
            if (prep_ok)
            {
                persisted_argv[key_argc] = 0;
            }
        }
        main_response_release(&main_response_arguments);

        if (!prep_ok)
        {
            arena_release(&run_names);
            arena_release(&run_arena);
            arena_release(&cap_arena);
            arena_release(&key_arena);
            fprintf(stderr, "link-foreign: out of memory\n");
            exit_code = 1;
        }
        else
        {
            ExecutableCapture new_capture = { .arena = &cap_arena };
            ForeignDriverRun run = {
                .begin = os_now_ns(),
                .arena = run_arena,
                .names = run_names,
                .flow_override = &daemon->flow,
                .cache = &daemon->file_cache,
                .cached_interpreter = daemon->cached_interpreter,
                .capture = &new_capture,
                .capture_state = true,
                .terminal = false,
                .result = 1,
            };
            run.succeeded = foreign_driver_arguments(&run.driver, (int)key_argc, persisted_argv, &run.arena);
            run.driver.command.run_path_variable = persisted_client.strings[DAEMON_CLIENT_RUN_PATH];
            run.driver.command.library_path_variable = persisted_client.strings[DAEMON_CLIENT_LIBRARY_PATH];
            if (!run.succeeded || run.driver.help)
            {
                foreign_driver_usage();
            }
            const uint32_t cpus = foreign_driver_cpus();
            const uint32_t asked = foreign_driver_asked_lanes(&run.driver);
            run.most = asked < cpus ? asked : cpus;
            if (daemon->lane_count < run.most)
            {
                run.most = daemon->lane_count != 0 ? daemon->lane_count : 1u;
            }
            run.arguments_end = os_now_ns();
            run.open_pre_end = run.arguments_end;
            run.asked_lanes = daemon->lane_count;
            run.session_lanes = daemon->lane_count;
            run.lanes_end = run.arguments_end;

            bool thp_changed = false;
            int thp_previous = 0;
            foreign_driver_thp_begin(run.most, &thp_changed, &thp_previous);
            daemon->file_cache.links += 1;
            daemon->file_cache.link = daemon->file_cache.links;
            exit_code = foreign_driver_link(&run);
            foreign_driver_thp_end(thp_changed, thp_previous);
            struct stat written = { 0 };
            if (run.succeeded && stat(run.driver.output.pointer, &written) == 0)
            {
                daemon_forget_output(daemon, 0, (uint64_t)written.st_dev, (uint64_t)written.st_ino);
            }

            // Only the host's own, which the link looked up: one that the line gave is that line's alone (#6312).
            if (run.driver.interpreter.length == 0 && run.out_driver.interpreter.length != 0 && daemon->cached_interpreter.length == 0 &&
                runtime_kind_is_dynamic_executable(run.out_driver.kind) && run.out_driver.interpreter.length < sizeof(daemon->cached_interpreter_buf))
            {
                memcpy(daemon->cached_interpreter_buf, run.out_driver.interpreter.pointer, run.out_driver.interpreter.length);
                daemon->cached_interpreter_buf[run.out_driver.interpreter.length] = 0;
                daemon->cached_interpreter = (String8){ .pointer = daemon->cached_interpreter_buf, .length = run.out_driver.interpreter.length };
            }

            if (run.out_captured && new_capture.captured && exit_code == 0)
            {
                struct stat out_st = { 0 };
                char* out_copy = arena_push(&cap_arena, run.out_driver.output.length + 1, 1);
                if (out_copy != 0)
                {
                    memcpy(out_copy, run.out_driver.output.pointer, run.out_driver.output.length);
                    out_copy[run.out_driver.output.length] = 0;
                }
                if (out_copy != 0 && stat(out_copy, &out_st) == 0 && S_ISREG(out_st.st_mode))
                {
                    daemon->lru_clock += 1;
                    *slot_entry = (DaemonLinkEntry){
                        .valid = true,
                        .key_hash = key_hash,
                        .lru_stamp = daemon->lru_clock,
                        .client = persisted_client,
                        .argc = key_argc,
                        .argv = persisted_key,
                        .key_arena = key_arena,
                        .foreign = run.out_foreign,
                        .converted = run.out_converted,
                        .driver = run.out_driver,
                        .literals = run.out_literals,
                        .arena = run.out_arena,
                        .names = run.out_names,
                        .capture = new_capture,
                        .capture_arena = cap_arena,
                        .written = run.out_written,
                        .slot_sizes = run.out_slot_sizes,
                        .slot_count = run.out_slot_count,
                        .entry_symbol = run.out_entry_symbol,
                        .output_path = out_copy,
                        .out_dev = (uint64_t)out_st.st_dev,
                        .out_ino = (uint64_t)out_st.st_ino,
                        .out_size = (uint64_t)out_st.st_size,
                        .out_mtime_sec = (int64_t)out_st.st_mtim.tv_sec,
                        .out_mtime_nsec = (int64_t)out_st.st_mtim.tv_nsec,
                    };
                    if (daemon_entry_take_asked(slot_entry))
                    {
                        daemon_build_entry_indices(daemon, slot_entry);
                        slot_entry->dropped = daemon_drop_tables(&slot_entry->literals);
                    }
                    else
                    {
                        daemon_entry_release(daemon, slot_entry);
                    }
                }
                else
                {
                    foreign_release(&run.out_foreign);
                    arena_release(&run.out_names);
                    arena_release(&run.out_arena);
                    arena_release(&cap_arena);
                    arena_release(&key_arena);
                }
            }
            else
            {
                if (run.out_captured)
                {
                    foreign_release(&run.out_foreign);
                    arena_release(&run.out_names);
                    arena_release(&run.out_arena);
                }
                arena_release(&cap_arena);
                arena_release(&key_arena);
            }
            daemon->file_cache.link = 0;
        }
    }
    else
    {
        main_response_release(&main_response_arguments);
    }
    // A declined line made and used no link: with no current one to protect, the budget could evict the last kept (#5844).
    if (!*declined)
    {
        daemon_entry_budget(daemon, current, !done_fast);
    }

    scratch_end(req_scratch);
    return exit_code;
}

static void daemon_serve_loop(DaemonState* daemon)
{
    if (daemon->err_fd >= 0)
    {
        dup2(daemon->err_fd, STDERR_FILENO);
    }
    while (!daemon->stop_requested)
    {
        int client = -1;
        do
        {
            client = accept(daemon->listen_fd, 0, 0);
        }
        while (client < 0 && errno == EINTR);
        if (client >= 0)
        {
            fcntl(client, F_SETFD, FD_CLOEXEC);
        }
        if (client < 0)
        {
            if (errno == EBADF || errno == EINVAL)
            {
                break;
            }
            continue;
        }

        DaemonWireRequest req = { 0 };
        if (daemon_read_exact(client, &req, sizeof(req)) && req.magic == BUSTER_LD_MAGIC &&
            req.payload_bytes <= BUSTER_LD_MAX_PAYLOAD && req.argc <= BUSTER_LD_MAX_ARGC)
        {
            if (req.kind == DAEMON_REQ_PING)
            {
                bool drained = true;
                if (req.payload_bytes != 0)
                {
                    uint8_t* skip = malloc(req.payload_bytes);
                    drained = skip != 0 && daemon_read_exact(client, skip, req.payload_bytes);
                    free(skip);
                }
                if (drained)
                {
                    const DaemonWireResponse resp = { .magic = BUSTER_LD_MAGIC, .exit_code = 0, .stderr_bytes = 0 };
                    daemon_write_exact(client, &resp, sizeof(resp), true);
                }
            }
            else if (req.kind == DAEMON_REQ_STOP)
            {
                if (req.payload_bytes != 0)
                {
                    uint8_t* skip = malloc(req.payload_bytes);
                    if (skip != 0)
                    {
                        daemon_read_exact(client, skip, req.payload_bytes);
                        free(skip);
                    }
                }
                daemon->stop_requested = true;
                const DaemonWireResponse resp = { .magic = BUSTER_LD_MAGIC, .exit_code = 0, .stderr_bytes = 0 };
                daemon_write_exact(client, &resp, sizeof(resp), true);
            }
            else if (req.kind == DAEMON_REQ_LINK)
            {
                Scratch wire_scratch = scratch_begin(0);
                uint8_t* payload = BUSTER_ARENA_PUSH_ARRAY(wire_scratch.arena, uint8_t, req.payload_bytes);
                char** raw_argv = BUSTER_ARENA_PUSH_ARRAY(wire_scratch.arena, char*, (uint64_t)req.argc + 1);
                if (payload != 0 && raw_argv != 0 && daemon_read_exact(client, payload, req.payload_bytes))
                {
                    size_t cursor = 0;
                    bool parse_ok = true;
                    DaemonClient asked_by = { .device = req.device, .inode = req.inode, .mask = req.mask };
                    for (uint32_t s = 0; parse_ok && s < DAEMON_CLIENT_STRINGS; s += 1)
                    {
                        parse_ok = daemon_wire_take(payload, req.payload_bytes, &cursor, &asked_by.strings[s]);
                    }
                    for (uint32_t i = 0; parse_ok && i < req.argc; i += 1)
                    {
                        String8 argument = { 0 };
                        parse_ok = daemon_wire_take(payload, req.payload_bytes, &cursor, &argument);
                        raw_argv[i] = argument.pointer;
                    }
                    raw_argv[req.argc] = 0;

                    int exit_code = 1;
                    bool declined = false;
                    uint32_t err_len = 0;
                    uint8_t* err_bytes = 0;
                    if (parse_ok)
                    {
                        exit_code = daemon_execute_link(daemon, &asked_by, req.argc, raw_argv, &declined);
                        if (daemon->err_fd >= 0)
                        {
                            fflush(stderr);
                            const off_t end = lseek(daemon->err_fd, 0, SEEK_END);
                            if (end > 0)
                            {
                                const uint64_t cap_err = (uint64_t)end > BUSTER_LD_MAX_PAYLOAD ? BUSTER_LD_MAX_PAYLOAD : (uint64_t)end;
                                err_bytes = BUSTER_ARENA_PUSH_ARRAY(wire_scratch.arena, uint8_t, cap_err);
                                if (err_bytes != 0)
                                {
                                    const ssize_t rn = pread(daemon->err_fd, err_bytes, cap_err, 0);
                                    err_len = rn > 0 ? (uint32_t)rn : 0u;
                                }
                                ftruncate(daemon->err_fd, 0);
                                lseek(daemon->err_fd, 0, SEEK_SET);
                            }
                        }
                    }
                    const DaemonWireResponse resp = {
                        .magic = BUSTER_LD_MAGIC,
                        .exit_code = exit_code,
                        .stderr_bytes = err_len,
                    };
                    // A declined request gets no response, so its client runs the line itself.
                    if (!declined && daemon_write_exact(client, &resp, sizeof(resp), true) && err_len != 0)
                    {
                        daemon_write_exact(client, err_bytes, err_len, true);
                    }
                }
                scratch_end(wire_scratch);
            }
        }
        close(client);
    }
    if (daemon->orig_stderr >= 0)
    {
        fflush(stderr);
        dup2(daemon->orig_stderr, STDERR_FILENO);
    }
}

static void daemon_session_entry(void* argument)
{
    DaemonState* daemon = argument;
    if (lane_index() == 0)
    {
        daemon->lane_count = lane_count();
        lane_flow_begin(&daemon->flow);
        daemon_serve_loop(daemon);
        lane_flow_end(&daemon->flow);
    }
    else
    {
        void* operation = 0;
        for (uint32_t round = lane_flow_next(&daemon->flow, &operation); round != FOREIGN_FLOW_END; round = lane_flow_next(&daemon->flow, &operation))
        {
            if (operation != 0)
            {
                switch (round)
                {
                    case FOREIGN_FLOW_RESOLVE: foreign_lane_main(operation); break;
                    case FOREIGN_FLOW_CONVERT: foreign_link_lane(operation); break;
                    case FOREIGN_FLOW_ICF: foreign_icf_lane(operation); break;
                    case FOREIGN_FLOW_LITERALS: foreign_literals_lane(operation); break;
                    case FOREIGN_FLOW_WRITE: foreign_driver_write_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_STAT: daemon_stat_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_READ_CMP: daemon_read_cmp_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_CMP_RANGES: daemon_cmp_ranges_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_PATCH_ATOMS: daemon_patch_atoms_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_PATCH_DEBUG: daemon_patch_debug_lane(operation); break;
                    case BUSTER_DAEMON_FLOW_HASH_CHUNKS: daemon_hash_chunks_lane(operation); break;
                    default: break;
                }
            }
            lane_widen();
        }
    }
}

int buster_ld_daemon_run(const char* socket_path, uint32_t requested_lanes, uint32_t entry_count)
{
    int result = 1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        struct sockaddr_un addr = { 0 };
        const size_t plen = strlen(socket_path);
        if (plen < sizeof(addr.sun_path))
        {
            const int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (lfd >= 0)
            {
                // Where a relative socket_path is from, since the daemon goes to its clients' directories.
                const int start = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC);
                unlink(socket_path);
                addr.sun_family = AF_UNIX;
                memcpy(addr.sun_path, socket_path, plen + 1);
                const socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + plen + 1);
                if (bind(lfd, (const struct sockaddr*)&addr, alen) == 0 && listen(lfd, 64) == 0)
                {
                    DaemonState daemon = {
                        .socket_path = socket_path,
                        .listen_fd = lfd,
                        .orig_stderr = dup(STDERR_FILENO),
                        .err_fd = (int)syscall(SYS_memfd_create, "buster-ld-err", 1u),
                        .requested_lanes = requested_lanes,
                        .entries = calloc(entry_count != 0 ? entry_count : BUSTER_LD_LINK_LRU_CAPACITY, sizeof(DaemonLinkEntry)),
                        .entry_count = entry_count != 0 ? entry_count : BUSTER_LD_LINK_LRU_CAPACITY,
                    };
                    if (daemon.entries == 0)
                    {
                        fprintf(stderr, "buster-ld: out of memory\n");
                    }
                    else if (daemon_file_cache_init(&daemon.file_cache))
                    {
                        signal(SIGPIPE, SIG_IGN);
                        const uint32_t cpus = foreign_driver_cpus();
                        const uint32_t max_ask = requested_lanes != 0 ? requested_lanes : BUSTER_FOREIGN_DRIVER_LANES;
                        const uint32_t capacity = max_ask < cpus ? max_ask : cpus;
                        const uint32_t flags = requested_lanes == 0 ? BUSTER_LANE_SESSION_PER_CORE : 0u;
                        const uint32_t ran = lane_session_run(&daemon.session, capacity, 0, daemon_session_entry, &daemon, flags);
                        result = ran != 0 ? 0 : 1;
                        for (uint32_t i = 0; i < daemon.entry_count; i += 1)
                        {
                            daemon_entry_release(&daemon, &daemon.entries[i]);
                        }
                        for (uint32_t i = 0; i < BUSTER_LD_MAX_LANES; i += 1)
                        {
                            free(daemon.lane_scratch[i].buf);
                            daemon.lane_scratch[i] = (DaemonLaneScratch){ 0 };
                        }
                        free(daemon.shared_atom_buf);
                        daemon.shared_atom_buf = 0;
                        daemon.shared_atom_cap = 0;
                        free(daemon.sparse_page_buf);
                        daemon.sparse_page_buf = 0;
                        daemon_file_cache_release_all(&daemon.file_cache);
                        arena_release(&daemon.aux_arena);
                    }
                    free(daemon.entries);
                    if (daemon.orig_stderr >= 0)
                    {
                        dup2(daemon.orig_stderr, STDERR_FILENO);
                        close(daemon.orig_stderr);
                    }
                    if (daemon.err_fd >= 0)
                    {
                        close(daemon.err_fd);
                    }
                    scratch_release();
                }
                else
                {
                    fprintf(stderr, "buster-ld: cannot bind/listen on %s: %s\n", socket_path, strerror(errno));
                }
                close(lfd);
                if (start >= 0)
                {
                    unlinkat(start, socket_path, 0);
                    close(start);
                }
                else if (socket_path[0] == '/')
                {
                    unlink(socket_path);
                }
            }
        }
    }
    else
    {
        fprintf(stderr, "buster-ld: --daemon requires --socket PATH or BUSTER_LD_SOCKET\n");
    }
    return result;
}
