// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Persistent in-memory linker daemon and client helpers for buster-ld.
// Included inside buster_ld.c after foreign_driver.c and main_response.c.

#include <limits.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>

#define BUSTER_LD_MAGIC 0x36444C42u // "BLD6"
#define BUSTER_LD_MAX_PAYLOAD (32u << 20)
#define BUSTER_LD_MAX_ARGC 131072u
#define BUSTER_LD_FILE_CACHE_BYTES (2ull << 30)
#define BUSTER_LD_FILE_CACHE_MAX_ENTRIES 16384u
#define BUSTER_LD_LINK_LRU_CAPACITY 16u
#define BUSTER_LD_MAX_PATCH_OBJECTS 16u
#define DAEMON_FLOW_STAT 100u

typedef enum DaemonRequestKind
{
    DAEMON_REQ_LINK = 0,
    DAEMON_REQ_STOP = 1,
    DAEMON_REQ_PING = 2,
} DaemonRequestKind;

typedef struct DaemonWireRequest DaemonWireRequest;
struct DaemonWireRequest
{
    uint32_t magic;
    uint32_t kind;
    uint32_t argc;
    uint32_t payload_bytes;
};

typedef struct DaemonWireResponse DaemonWireResponse;
struct DaemonWireResponse
{
    uint32_t magic;
    int32_t exit_code;
    uint32_t stderr_bytes;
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

static bool buster_ld_client_request(const char* socket_path, DaemonRequestKind kind, int argc, char** argv, int* out_exit)
{
    bool handled = false;
    *out_exit = 1;
    const int fd = daemon_connect_socket(socket_path);
    if (fd >= 0)
    {
        char cwd_buf[PATH_MAX];
        const char* cwd = getcwd(cwd_buf, sizeof(cwd_buf));
        if (cwd == 0)
        {
            cwd = ".";
        }
        const uint32_t cwd_len = (uint32_t)strlen(cwd);
        uint64_t total_payload = 4ull + cwd_len + 1ull;
        const uint32_t u_argc = argc > 0 ? (uint32_t)argc : 0u;
        bool valid = u_argc <= BUSTER_LD_MAX_ARGC;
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
                const DaemonWireRequest hdr = {
                    .magic = BUSTER_LD_MAGIC,
                    .kind = (uint32_t)kind,
                    .argc = u_argc,
                    .payload_bytes = (uint32_t)total_payload,
                };
                memcpy(wire, &hdr, sizeof(hdr));
                size_t cursor = sizeof(hdr);
                memcpy(wire + cursor, &cwd_len, 4);
                cursor += 4;
                memcpy(wire + cursor, cwd, cwd_len + 1);
                cursor += cwd_len + 1;
                for (uint32_t i = 0; i < u_argc; i += 1)
                {
                    const uint32_t alen = (uint32_t)strlen(argv[i]);
                    memcpy(wire + cursor, &alen, 4);
                    cursor += 4;
                    memcpy(wire + cursor, argv[i], alen + 1);
                    cursor += alen + 1;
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
// Thread-safe mapped file cache
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonFileEntry DaemonFileEntry;
struct DaemonFileEntry
{
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    int64_t mtime_sec;
    int64_t mtime_nsec;
    uint8_t* bytes;
    uint32_t pin_count;
    bool retired;
    uint64_t generation;
    DaemonFileEntry* hash_next;
    DaemonFileEntry* lru_prev;
    DaemonFileEntry* lru_next;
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
};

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

static void daemon_file_cache_destroy_entry(DaemonFileEntry* entry)
{
    if (entry->bytes != 0)
    {
        free(entry->bytes);
    }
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

static void daemon_file_cache_evict_locked(DaemonFileCache* cache)
{
    DaemonFileEntry* cur = cache->lru_tail;
    while (cur != 0 && (cache->total_bytes > BUSTER_LD_FILE_CACHE_BYTES || cache->entry_count > BUSTER_LD_FILE_CACHE_MAX_ENTRIES))
    {
        DaemonFileEntry* prev = cur->lru_prev;
        if (cur->pin_count == 0)
        {
            daemon_file_cache_lru_remove(cache, cur);
            daemon_file_cache_hash_unlink(cache, cur);
            cache->entry_count -= 1;
            cache->total_bytes -= cur->size;
            daemon_file_cache_destroy_entry(cur);
        }
        cur = prev;
    }
}

static DaemonFileEntry* daemon_file_cache_pin_locked(DaemonFileCache* cache, uint64_t dev, uint64_t ino, uint64_t size, int64_t mtime_sec, int64_t mtime_nsec)
{
    DaemonFileEntry* entry = daemon_file_cache_find_locked(cache, dev, ino);
    if (entry != 0 && entry->size == size && entry->mtime_sec == mtime_sec && entry->mtime_nsec == mtime_nsec)
    {
        entry->pin_count += 1;
    }
    else
    {
        entry = 0;
    }
    return entry;
}

static DaemonFileEntry* daemon_file_cache_pin(DaemonFileCache* cache, uint64_t dev, uint64_t ino, uint64_t size, int64_t mtime_sec, int64_t mtime_nsec)
{
    DaemonFileEntry* result = 0;
    if (size != 0 && cache->buckets != 0)
    {
        pthread_mutex_lock(&cache->mutex);
        result = daemon_file_cache_pin_locked(cache, dev, ino, size, mtime_sec, mtime_nsec);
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
            daemon_file_cache_destroy_entry(entry);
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

static DaemonFileEntry* daemon_file_cache_acquire(DaemonFileCache* cache, const char* path, int* error, ForeignFileIdentity* identity, int64_t* mtime_sec, int64_t* mtime_nsec, bool pin_ref, bool force_reload)
{
    DaemonFileEntry* result_entry = 0;
    *error = 0;
    *identity = (ForeignFileIdentity){ 0 };
    if (mtime_sec != 0)
    {
        *mtime_sec = 0;
    }
    if (mtime_nsec != 0)
    {
        *mtime_nsec = 0;
    }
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
        const int64_t sec = (int64_t)st.st_mtim.tv_sec;
        const int64_t nsec = (int64_t)st.st_mtim.tv_nsec;
        *identity = (ForeignFileIdentity){ .device = dev, .inode = ino };
        if (mtime_sec != 0)
        {
            *mtime_sec = sec;
        }
        if (mtime_nsec != 0)
        {
            *mtime_nsec = nsec;
        }
        if (size != 0)
        {
            pthread_mutex_lock(&cache->mutex);
            DaemonFileEntry* found = daemon_file_cache_find_locked(cache, dev, ino);
            if (!force_reload && found != 0 && found->size == size && found->mtime_sec == sec && found->mtime_nsec == nsec)
            {
                cache->generation += 1;
                found->generation = cache->generation;
                daemon_file_cache_lru_remove(cache, found);
                daemon_file_cache_lru_push_front(cache, found);
                if (pin_ref)
                {
                    found->pin_count += 1;
                }
                result_entry = found;
                pthread_mutex_unlock(&cache->mutex);
            }
            else
            {
                pthread_mutex_unlock(&cache->mutex);
                const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                if (fd < 0)
                {
                    *error = errno;
                }
                else
                {
                    struct stat fst = { 0 };
                    uint8_t* buf = 0;
                    uint64_t map_size = 0;
                    uint64_t fdev = 0;
                    uint64_t fino = 0;
                    int64_t fsec = 0;
                    int64_t fnsec = 0;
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
                        fsec = (int64_t)fst.st_mtim.tv_sec;
                        fnsec = (int64_t)fst.st_mtim.tv_nsec;
                        *identity = (ForeignFileIdentity){ .device = fdev, .inode = fino };
                        if (mtime_sec != 0)
                        {
                            *mtime_sec = fsec;
                        }
                        if (mtime_nsec != 0)
                        {
                            *mtime_nsec = fnsec;
                        }
                        if (map_size != 0)
                        {
                            buf = malloc(map_size);
                            if (buf == 0)
                            {
                                *error = ENOMEM;
                            }
                            else if (!daemon_read_file_exact(fd, buf, map_size, error))
                            {
                                free(buf);
                                buf = 0;
                            }
                        }
                    }
                    close(fd);
                    if (*error == 0 && map_size != 0)
                    {
                        DaemonFileEntry* fresh = calloc(1, sizeof(*fresh));
                        if (fresh == 0)
                        {
                            free(buf);
                            *error = ENOMEM;
                        }
                        else
                        {
                            pthread_mutex_lock(&cache->mutex);
                            DaemonFileEntry* existing = daemon_file_cache_find_locked(cache, fdev, fino);
                            if (!force_reload && existing != 0 && existing->size == map_size && existing->mtime_sec == fsec && existing->mtime_nsec == fnsec)
                            {
                                free(buf);
                                free(fresh);
                                cache->generation += 1;
                                existing->generation = cache->generation;
                                daemon_file_cache_lru_remove(cache, existing);
                                daemon_file_cache_lru_push_front(cache, existing);
                                if (pin_ref)
                                {
                                    existing->pin_count += 1;
                                }
                                result_entry = existing;
                            }
                            else
                            {
                                if (existing != 0)
                                {
                                    daemon_file_cache_lru_remove(cache, existing);
                                    daemon_file_cache_hash_unlink(cache, existing);
                                    cache->entry_count -= 1;
                                    cache->total_bytes -= existing->size;
                                    if (existing->pin_count == 0)
                                    {
                                        daemon_file_cache_destroy_entry(existing);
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
                                    .mtime_sec = fsec,
                                    .mtime_nsec = fnsec,
                                    .bytes = buf,
                                    .pin_count = pin_ref ? 1u : 0u,
                                    .generation = cache->generation,
                                };
                                const uint32_t slot = (uint32_t)(daemon_hash_identity(fdev, fino) & (cache->bucket_count - 1u));
                                fresh->hash_next = cache->buckets[slot];
                                cache->buckets[slot] = fresh;
                                daemon_file_cache_lru_push_front(cache, fresh);
                                cache->entry_count += 1;
                                cache->total_bytes += map_size;
                                daemon_file_cache_evict_locked(cache);
                                result_entry = fresh;
                            }
                            pthread_mutex_unlock(&cache->mutex);
                        }
                    }
                }
            }
        }
    }
    return result_entry;
}

static String8 daemon_cache_map(void* cache_ptr, const char* path, int* error, ForeignFileIdentity* identity, int64_t* mtime_sec, int64_t* mtime_nsec)
{
    String8 result = { 0 };
    DaemonFileCache* cache = cache_ptr;
    DaemonFileEntry* entry = daemon_file_cache_acquire(cache, path, error, identity, mtime_sec, mtime_nsec, false, false);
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
                daemon_file_cache_destroy_entry(cur);
                cur = next;
            }
        }
        DaemonFileEntry* ret = cache->retired_head;
        while (ret != 0)
        {
            DaemonFileEntry* next = ret->hash_next;
            daemon_file_cache_destroy_entry(ret);
            ret = next;
        }
        free(cache->buckets);
        cache->buckets = 0;
        pthread_mutex_destroy(&cache->mutex);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Daemon Link Entry & Parallel Stat
// ---------------------------------------------------------------------------------------------------------------------

typedef struct DaemonCachedInput DaemonCachedInput;
struct DaemonCachedInput
{
    String8 path;
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    int64_t mtime_sec;
    int64_t mtime_nsec;
    uint32_t object_id;
    DaemonFileEntry* pinned;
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

typedef struct DaemonLinkEntry DaemonLinkEntry;
struct DaemonLinkEntry
{
    bool valid;
    uint64_t key_hash;
    uint64_t lru_stamp;
    String8 cwd;
    uint32_t argc;
    String8* argv;
    Arena key_arena;

    Foreign foreign;
    ForeignLink converted;
    ForeignDriver driver;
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

    // Reverse reference CSR: target symbol -> unique referencing atoms in other objects (or any atom).
    uint32_t* rev_begin;
    AtomId* rev_atoms;
    uint32_t* atom_object;
    uint32_t* atom_section;

    // Debug part lookup [obj_id * BUSTER_EXECUTABLE_DEBUG_KINDS + kind] = part_index + 1, or 0.
    uint32_t* obj_debug_parts;

    // Per-atom overridden fixups for multi-edit chains.
    Arena override_arena;
    DaemonFixupOverride* atom_overrides;
    AtomId* extra_atoms;
    uint32_t extra_atom_count;
    uint32_t extra_atom_capacity;
};

typedef struct DaemonStatTask DaemonStatTask;
struct DaemonStatTask
{
    const DaemonCachedInput* inputs;
    uint32_t count;
    uint8_t* changed;
    struct stat* stats;
};

static void daemon_stat_lane(void* argument)
{
    DaemonStatTask* task = argument;
    const Range64 range = lane_range(task->count);
    for (uint64_t i = range.begin; i < range.end; i += 1)
    {
        const DaemonCachedInput* in = &task->inputs[i];
        struct stat st = { 0 };
        bool same = in->path.pointer != 0 && stat(in->path.pointer, &st) == 0 && S_ISREG(st.st_mode) &&
                    (uint64_t)st.st_dev == in->dev && (uint64_t)st.st_ino == in->ino &&
                    (uint64_t)st.st_size == in->size && (int64_t)st.st_mtim.tv_sec == in->mtime_sec &&
                    (int64_t)st.st_mtim.tv_nsec == in->mtime_nsec;
        task->stats[i] = st;
        task->changed[i] = same ? 0u : 1u;
    }
}

typedef struct DaemonState DaemonState;
struct DaemonState
{
    LaneSession session;
    LaneFlow flow;
    DaemonFileCache file_cache;
    DaemonLinkEntry entries[BUSTER_LD_LINK_LRU_CAPACITY];
    Arena aux_arena;
    const char* socket_path;
    int listen_fd;
    int orig_stderr;
    int err_fd;
    char current_cwd[PATH_MAX];
    char cached_interpreter_buf[PATH_MAX];
    String8 cached_interpreter;
    uint64_t lru_clock;
    uint32_t requested_lanes;
    uint32_t lane_count;
    bool stop_requested;
};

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

static uint64_t daemon_compute_request_key(String8 cwd, uint32_t argc, const String8* argv)
{
    uint64_t h = 0xcbf29ce484222325ull;
    h = daemon_hash_bytes_fnv(cwd.pointer, cwd.length, h);
    h = daemon_hash_bytes_fnv("\xff", 1, h);
    for (uint32_t i = 0; i < argc; i += 1)
    {
        h = daemon_hash_bytes_fnv(argv[i].pointer, argv[i].length, h);
        h = daemon_hash_bytes_fnv("\xfe", 1, h);
    }
    return h;
}

static bool daemon_entry_matches_key(const DaemonLinkEntry* entry, uint64_t key_hash, String8 cwd, uint32_t argc, const String8* argv)
{
    bool match = entry->valid && entry->key_hash == key_hash && entry->argc == argc && entry->cwd.length == cwd.length &&
                 (cwd.length == 0 || memcmp(entry->cwd.pointer, cwd.pointer, cwd.length) == 0);
    for (uint32_t i = 0; match && i < argc; i += 1)
    {
        match = entry->argv[i].length == argv[i].length &&
                (argv[i].length == 0 || memcmp(entry->argv[i].pointer, argv[i].pointer, argv[i].length) == 0);
    }
    return match;
}

static void daemon_entry_release(DaemonState* daemon, DaemonLinkEntry* entry)
{
    if (entry->valid)
    {
        for (uint32_t i = 0; i < entry->input_count; i += 1)
        {
            if (entry->inputs[i].pinned != 0)
            {
                daemon_file_cache_unpin(&daemon->file_cache, entry->inputs[i].pinned);
                entry->inputs[i].pinned = 0;
            }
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
    for (uint32_t i = 0; i < BUSTER_LD_LINK_LRU_CAPACITY; i += 1)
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
                pinned = daemon_file_cache_pin(&daemon->file_cache, src->identity.device, src->identity.inode, src->bytes.length, src->mtime_sec, src->mtime_nsec);
            }
            entry->inputs[i] = (DaemonCachedInput){
                .path = path_copy,
                .dev = src->identity.device,
                .ino = src->identity.inode,
                .size = src->bytes.length,
                .mtime_sec = src->mtime_sec,
                .mtime_nsec = src->mtime_nsec,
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

// ---------------------------------------------------------------------------------------------------------------------
// Tier 1 (warm0) & Tier 2 (touch1)
// ---------------------------------------------------------------------------------------------------------------------

static bool daemon_check_output_intact(const DaemonLinkEntry* entry)
{
    struct stat st = { 0 };
    return entry->output_path != 0 && stat(entry->output_path, &st) == 0 && S_ISREG(st.st_mode) &&
           (uint64_t)st.st_dev == entry->out_dev && (uint64_t)st.st_ino == entry->out_ino &&
           (uint64_t)st.st_size == entry->out_size && (int64_t)st.st_mtim.tv_sec == entry->out_mtime_sec &&
           (int64_t)st.st_mtim.tv_nsec == entry->out_mtime_nsec;
}

static bool daemon_files_byte_equal(const char* path, const uint8_t* old_bytes, uint64_t size)
{
    bool equal = false;
    if (size == 0)
    {
        equal = true;
    }
    else if (old_bytes != 0)
    {
        const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd >= 0)
        {
            struct stat st = { 0 };
            if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == size)
            {
                uint8_t buf[16384];
                uint64_t done = 0;
                bool ok = true;
                while (ok && done < size)
                {
                    const uint64_t rem = size - done;
                    const size_t want = rem < sizeof(buf) ? (size_t)rem : sizeof(buf);
                    const ssize_t n = read(fd, buf, want);
                    if (n > 0)
                    {
                        if (memcmp(buf, old_bytes + done, (size_t)n) != 0)
                        {
                            ok = false;
                        }
                        else
                        {
                            done += (uint64_t)n;
                        }
                    }
                    else if (n == 0 || errno != EINTR)
                    {
                        ok = false;
                    }
                }
                equal = ok && done == size;
            }
            close(fd);
        }
    }
    return equal;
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
    uint32_t fixup_count;
    uint32_t* offsets;
    SymbolId* targets;
    int32_t* addends;
    uint8_t* kinds;
    int64_t* wide_addends;
    uint32_t wide_count;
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
    ImportElf new_elf;
    ImportSymbols new_syms;
    uint32_t atom_begin;
    uint32_t atom_end;
    uint32_t debug_begin;
    uint32_t debug_end;
};

static bool daemon_bit_test(const uint64_t* bits, uint32_t idx)
{
    return bits != 0 && (bits[idx / 64] & (UINT64_C(1) << (idx % 64))) != 0;
}

static bool daemon_patch_needs_got(uint8_t kind)
{
    return kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_CALL_GOT ||
           kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTTPOFF ||
           kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD;
}

static bool daemon_reloc_sorts_ok(const Elf64_Rela* relas, uint32_t count)
{
    bool sorted = true;
    for (uint32_t i = 1; sorted && i < count; i += 1)
    {
        sorted = relas[i - 1].r_offset <= relas[i].r_offset;
    }
    return sorted;
}

static void daemon_mark_chunks_dirty(const ExecutableCapture* cap, uint8_t* dirty_chunks, uint64_t offset, uint64_t size)
{
    if (size != 0 && offset != UINT64_MAX && cap->chunk_count != 0)
    {
        const uint64_t end = offset + size;
        for (uint32_t c = 0; c < cap->chunk_count; c += 1)
        {
            const uint64_t b0 = cap->chunk_boundaries[c];
            const uint64_t b1 = cap->chunk_boundaries[c + 1];
            if (b0 < end && b1 > offset)
            {
                dirty_chunks[c] = 1;
            }
        }
    }
}

static bool daemon_allow_inc_class(uint8_t cls)
{
    return cls == BUSTER_LINK_CLASS_TEXT || cls == BUSTER_LINK_CLASS_RODATA ||
           cls == BUSTER_LINK_CLASS_DATA || cls == BUSTER_LINK_CLASS_BSS;
}

static bool daemon_atom_is_plain_slottable(const LinkAtoms* atoms, AtomId atom)
{
    const String8 sec = atoms->section[atom];
    const bool plain_sec = sec.length == 0 || (sec.pointer[0] == '.' && !(sec.length >= 5 && memcmp(sec.pointer, ".note", 5) == 0));
    return plain_sec && daemon_allow_inc_class(atoms->class[atom]);
}

#define DAEMON_DBG_KIND(sec) ((uint32_t)((sec) - EXECUTABLE_SECTION_DEBUG_INFO))

static bool daemon_debug_kind_from_section(const ImportElf* elf, const Elf64_Shdr* hdr, uint32_t* out_kind, bool* out_is_string_only)
{
    const uint32_t kind = foreign_debug_kind(elf, hdr);
    const bool matched = kind < BUSTER_EXECUTABLE_DEBUG_KINDS;
    *out_kind = kind;
    *out_is_string_only = matched && (kind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_STR) ||
                                      kind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_LINE_STR));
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
            match = off == size || memcmp(old_bytes + off, new_bytes + off, size - off) == 0;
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

static bool daemon_try_patch(DaemonState* daemon, DaemonLinkEntry* entry, const uint32_t* changed_inputs, uint32_t changed_count)
{
    const ExecutableCapture* cap = &entry->capture;
    const Foreign* foreign = &entry->foreign;
    Link* link = &entry->converted.link;
    const bool incremental = entry->driver.incremental;
    bool valid = cap->captured && !entry->driver.gc && !entry->driver.dedup_unwind && !entry->driver.merge_strings &&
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

    uint32_t total_patch_atoms = 0;
    uint32_t total_patch_debug = 0;
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        const uint32_t in_idx = changed_inputs[ci];
        valid = in_idx < entry->input_count && entry->inputs[in_idx].object_id != 0 &&
                !foreign->inputs[in_idx].given && foreign->inputs[in_idx].kind == FOREIGN_KIND_OBJECT;
        if (valid)
        {
            const uint32_t obj_id = entry->inputs[in_idx].object_id;
            const ForeignObject* old_obj = &foreign->objects[obj_id];
            const ImportObject* imp_obj = &entry->converted.objects[obj_id];
            valid = old_obj->member == 0 && old_obj->library == 0;
            if (valid)
            {
                int map_err = 0;
                ForeignFileIdentity fid = { 0 };
                int64_t fsec = 0;
                int64_t fnsec = 0;
                DaemonFileEntry* nf = daemon_file_cache_acquire(&daemon->file_cache, entry->inputs[in_idx].path.pointer, &map_err, &fid, &fsec, &fnsec, true, true);
                if (nf == 0 || map_err != 0 || nf->size == 0)
                {
                    if (nf != 0)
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
                    const ImportResult r1 = import_elf(&nelf, nbytes, ET_REL);
                    const ImportResult r2 = r1.error == IMPORT_ERROR_NONE ? import_symbols(&nelf, &nsyms) : r1;
                    uint32_t new_first_global = 0;
                    if (r2.error == IMPORT_ERROR_NONE)
                    {
                        const Elf64_Shdr sym_hdr = import_section_header(&nelf, nsyms.section);
                        new_first_global = sym_hdr.sh_info;
                    }
                    valid = r2.error == IMPORT_ERROR_NONE && nelf.section_count == old_obj->elf.section_count &&
                            nsyms.count == old_obj->symbols.count && new_first_global == old_obj->first_global;
                    if (valid)
                    {
                        obj_plans[ci] = (DaemonPatchObjectPlan){
                            .input_index = in_idx,
                            .object_id = obj_id,
                            .new_file = nf,
                            .new_elf = nelf,
                            .new_syms = nsyms,
                        };
                        total_patch_atoms += imp_obj->section_count;
                        total_patch_debug += BUSTER_EXECUTABLE_DEBUG_KINDS;
                    }
                    else
                    {
                        daemon_file_cache_unpin(&daemon->file_cache, nf);
                    }
                }
            }
        }
    }

    DaemonPatchAtomData* patch_atoms = valid && total_patch_atoms != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonPatchAtomData, total_patch_atoms) : 0;
    DaemonPatchDebugData* patch_debugs = valid && total_patch_debug != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, DaemonPatchDebugData, total_patch_debug) : 0;
    uint8_t* sym_changed = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, link->symbols.count) : 0;
    uint8_t* sym_shifted = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, link->symbols.count) : 0;
    uint64_t* new_sym_values = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, link->symbols.count) : 0;
    uint64_t* new_sym_sizes = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, link->symbols.count) : 0;
    uint32_t* new_sym_refs = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, link->symbols.count) : 0;
    uint64_t* new_dbg_addrs = valid && cap->debug_addresses != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint64_t, link->symbols.count) : 0;
    uint32_t* sym_obj_sec = valid && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, link->symbols.count) : 0;
    if (valid)
    {
        valid = (total_patch_atoms == 0 || patch_atoms != 0) && (total_patch_debug == 0 || patch_debugs != 0) &&
                (link->symbols.count == 0 || (sym_changed != 0 && sym_shifted != 0 && new_sym_values != 0 && new_sym_sizes != 0 && new_sym_refs != 0 && sym_obj_sec != 0)) &&
                (cap->debug_addresses == 0 || link->symbols.count == 0 || new_dbg_addrs != 0);
        if (valid && link->symbols.count != 0)
        {
            memset(sym_changed, 0, link->symbols.count);
            memset(sym_shifted, 0, link->symbols.count);
            memset(sym_obj_sec, 0, (uint64_t)link->symbols.count * sizeof(uint32_t));
            memcpy(new_sym_values, link->symbols.value, (uint64_t)link->symbols.count * sizeof(uint64_t));
            memcpy(new_sym_sizes, link->symbols.size, (uint64_t)link->symbols.count * sizeof(uint64_t));
            memcpy(new_sym_refs, link->symbols.reference, (uint64_t)link->symbols.count * sizeof(uint32_t));
            if (new_dbg_addrs != 0)
            {
                memcpy(new_dbg_addrs, cap->debug_addresses, (uint64_t)link->symbols.count * sizeof(uint64_t));
            }
        }
    }

    uint32_t patch_atom_count = 0;
    uint32_t patch_debug_count = 0;
    uint32_t relocate_kind_mask = 0;

    // Validate sections, symbols, relocations, and debug sections for each changed object.
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        DaemonPatchObjectPlan* plan = &obj_plans[ci];
        const uint32_t obj_id = plan->object_id;
        const ForeignObject* old_obj = &foreign->objects[obj_id];
        const ImportObject* imp_obj = &entry->converted.objects[obj_id];
        plan->atom_begin = patch_atom_count;
        plan->debug_begin = patch_debug_count;

        uint32_t* rela_for_sec = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, plan->new_elf.section_count);
        if (rela_for_sec == 0)
        {
            valid = false;
        }
        else
        {
            memset(rela_for_sec, 0, (uint64_t)plan->new_elf.section_count * sizeof(uint32_t));
        }

        // 1. Validate sections and collect relocation mappings.
        for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
        {
            const Elf64_Shdr ohdr = import_section_header(&old_obj->elf, s);
            const Elf64_Shdr nhdr = import_section_header(&plan->new_elf, s);
            String8 oname = { 0 };
            String8 nname = { 0 };
            valid = import_section_name(&old_obj->elf, &ohdr, &oname) &&
                    import_section_name(&plan->new_elf, &nhdr, &nname) &&
                    nhdr.sh_type == ohdr.sh_type && nhdr.sh_flags == ohdr.sh_flags &&
                    nhdr.sh_addralign == ohdr.sh_addralign && nhdr.sh_entsize == ohdr.sh_entsize &&
                    nhdr.sh_link == ohdr.sh_link && nhdr.sh_info == ohdr.sh_info &&
                    oname.length == nname.length && (oname.length == 0 || memcmp(oname.pointer, nname.pointer, oname.length) == 0);
            if (!valid)
            {
                break;
            }
            if (nhdr.sh_type == SHT_GROUP)
            {
                const String8 ob = import_section_bytes(&old_obj->elf, &ohdr);
                const String8 nb = import_section_bytes(&plan->new_elf, &nhdr);
                valid = nhdr.sh_size == ohdr.sh_size && (nhdr.sh_size == 0 || memcmp(ob.pointer, nb.pointer, nhdr.sh_size) == 0);
            }
            else if (nhdr.sh_type == SHT_RELA)
            {
                if (nhdr.sh_info != 0 && nhdr.sh_info < plan->new_elf.section_count)
                {
                    if (rela_for_sec[nhdr.sh_info] != 0)
                    {
                        valid = false;
                    }
                    else
                    {
                        rela_for_sec[nhdr.sh_info] = s;
                    }
                }
            }
            const AtomId atom = s < imp_obj->section_count ? imp_obj->section_atoms[s] : 0;
            const bool discarded = old_obj->discarded != 0 && old_obj->discarded[s] != 0;
            if (atom != 0)
            {
                if (entry->atom_object[atom] != obj_id)
                {
                    valid = false;
                }
                else if (nhdr.sh_size != ohdr.sh_size)
                {
                    if (!incremental || !daemon_atom_is_plain_slottable(link->atoms.class ? &link->atoms : 0, atom) ||
                        (nhdr.sh_size == 0) != (ohdr.sh_size == 0) || nhdr.sh_size > cap->atom_padded_sizes[atom])
                    {
                        valid = false;
                    }
                }
                if (valid && link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME && cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0)
                {
                    const String8 ob = import_section_bytes(&old_obj->elf, &ohdr);
                    const String8 nb = import_section_bytes(&plan->new_elf, &nhdr);
                    if (nhdr.sh_size != ohdr.sh_size ||
                        (nhdr.sh_size != 0 && !daemon_eh_frame_records_match((const uint8_t*)ob.pointer, (const uint8_t*)nb.pointer, nhdr.sh_size)))
                    {
                        valid = false;
                    }
                }
            }
            else if (discarded && nhdr.sh_size != ohdr.sh_size)
            {
                valid = false;
            }
            else if ((nhdr.sh_flags & SHF_ALLOC) != 0 && nhdr.sh_size != ohdr.sh_size)
            {
                valid = false;
            }
        }

        // 2. Validate symbols and compute value/size changes.
        for (uint32_t si = 1; valid && si < plan->new_syms.count; si += 1)
        {
            const Elf64_Sym osym = import_symbol(&old_obj->symbols, si);
            const Elf64_Sym nsym = import_symbol(&plan->new_syms, si);
            uint32_t osec = 0;
            uint32_t nsec = 0;
            valid = import_symbol_section(&old_obj->symbols, si, &osym, &osec) &&
                    import_symbol_section(&plan->new_syms, si, &nsym, &nsec) &&
                    osec == nsec && osym.st_info == nsym.st_info && osym.st_other == nsym.st_other;
            if (valid)
            {
                String8 on = { 0 };
                String8 nn = { 0 };
                valid = import_string(old_obj->symbols.names, osym.st_name, &on) &&
                        import_string(plan->new_syms.names, nsym.st_name, &nn) &&
                        on.length == nn.length && (on.length == 0 || memcmp(on.pointer, nn.pointer, on.length) == 0);
            }
            if (valid && (osym.st_value != nsym.st_value || osym.st_size != nsym.st_size))
            {
                const SymbolId lsym = si < imp_obj->symbol_count ? imp_obj->symbols[si] : 0;
                const AtomId satom = nsec < imp_obj->section_count ? imp_obj->section_atoms[nsec] : 0;
                const bool owned_by_this_sec = lsym != 0 && satom != 0 && lsym < link->symbols.count && link->symbols.atom[lsym] == satom;
                if (osec == SHN_COMMON)
                {
                    valid = false;
                }
                else if (lsym != 0 && owned_by_this_sec)
                {
                    if (osym.st_value != nsym.st_value)
                    {
                        const uint8_t cls = link->atoms.class[satom];
                        const bool plain_slottable = incremental && daemon_atom_is_plain_slottable(&link->atoms, satom);
                        const bool has_dyn = link->symbols.dynamic_index != 0 && link->symbols.dynamic_index[lsym] != 0;
                        const bool has_got = cap->got_slots != 0 && cap->got_slots[lsym] != 0;
                        const bool has_tlsgd = cap->tlsgd_slots != 0 && cap->tlsgd_slots[lsym] != 0;
                        const bool has_far = cap->far_addresses != 0 && cap->far_addresses[lsym] != 0;
                        if (!plain_slottable || has_dyn || has_got || has_tlsgd || has_far || ELF64_ST_TYPE(nsym.st_info) == STT_SECTION)
                        {
                            valid = false;
                        }
                        else if (cls == BUSTER_LINK_CLASS_TEXT || cls == BUSTER_LINK_CLASS_RODATA || cls == BUSTER_LINK_CLASS_DATA || cls == BUSTER_LINK_CLASS_BSS)
                        {
                            const uint64_t new_off = cap->atom_addresses[satom] + nsym.st_value;
                            if (new_off > (uint64_t)INT32_MAX)
                            {
                                valid = false;
                            }
                            else
                            {
                                sym_shifted[lsym] = 1;
                                sym_changed[lsym] = 1;
                                new_sym_values[lsym] = nsym.st_value;
                                new_sym_sizes[lsym] = nsym.st_size;
                                new_sym_refs[lsym] = (uint32_t)new_off;
                                sym_obj_sec[lsym] = nsec;
                                if (new_dbg_addrs != 0)
                                {
                                    new_dbg_addrs[lsym] = cap->image_base + new_off;
                                }
                            }
                        }
                        else
                        {
                            valid = false;
                        }
                    }
                    else
                    {
                        sym_changed[lsym] = 1;
                        new_sym_sizes[lsym] = nsym.st_size;
                    }
                }
                else if (lsym != 0 && link->symbols.atom[lsym] != 0 && satom == 0 && osym.st_value != nsym.st_value)
                {
                    // Defined in another object/atom; value change here ignored unless strong dup checked earlier.
                }
            }
        }

        // Check reverse-references of shifted symbols don't hit PIE ABS64, .eh_frame, or unowned dynamic tables.
        for (SymbolId s = 1; valid && s < link->symbols.count; s += 1)
        {
            if (sym_shifted[s] == 0)
            {
                continue;
            }
            if (cap->dynamic_bits != 0 && daemon_bit_test(cap->dynamic_bits, s))
            {
                valid = false;
            }
            for (uint32_t e = entry->rev_begin[s]; valid && e < entry->rev_begin[s + 1]; e += 1)
            {
                const AtomId ra = entry->rev_atoms[e];
                if (link->atoms.class[ra] == BUSTER_LINK_CLASS_EH_FRAME && cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0)
                {
                    valid = false;
                }
                else
                {
                    const FixupId fb = link->atoms.fixup_begin[ra];
                    const FixupId fe = fb + link->atoms.fixup_count[ra];
                    for (FixupId f = fb; valid && f < fe; f += 1)
                    {
                        if (link->fixups.target[f] == s && (link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64 && cap->pie)
                        {
                            valid = false;
                        }
                    }
                }
            }
        }

        // 3. Decode atoms + relocations of this changed object.
        for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
        {
            const AtomId atom = s < imp_obj->section_count ? imp_obj->section_atoms[s] : 0;
            if (atom == 0)
            {
                continue;
            }
            const Elf64_Shdr nhdr = import_section_header(&plan->new_elf, s);
            const Elf64_Shdr ohdr = import_section_header(&old_obj->elf, s);
            const String8 nbytes = nhdr.sh_type == SHT_NOBITS ? (String8){ 0 } : import_section_bytes(&plan->new_elf, &nhdr);
            const String8 obytes = ohdr.sh_type == SHT_NOBITS ? (String8){ 0 } : import_section_bytes(&old_obj->elf, &ohdr);
            const uint32_t rela_sec = rela_for_sec[s];
            bool atom_unchanged = nhdr.sh_size == ohdr.sh_size &&
                                  (nhdr.sh_type == SHT_NOBITS || nhdr.sh_size == 0 || memcmp(nbytes.pointer, obytes.pointer, nhdr.sh_size) == 0);
            if (atom_unchanged && rela_sec != 0)
            {
                const Elf64_Shdr orhdr = import_section_header(&old_obj->elf, rela_sec);
                const Elf64_Shdr nrhdr = import_section_header(&plan->new_elf, rela_sec);
                const String8 orbytes = import_section_bytes(&old_obj->elf, &orhdr);
                const String8 nrbytes = import_section_bytes(&plan->new_elf, &nrhdr);
                atom_unchanged = nrhdr.sh_size == orhdr.sh_size && (nrhdr.sh_size == 0 || memcmp(orbytes.pointer, nrbytes.pointer, nrhdr.sh_size) == 0);
            }
            if (atom_unchanged)
            {
                if (entry->atom_overrides != 0 && entry->atom_overrides[atom].count != 0)
                {
                    const DaemonFixupOverride* ov = &entry->atom_overrides[atom];
                    for (uint32_t k = 0; atom_unchanged && k < ov->count; k += 1)
                    {
                        atom_unchanged = ov->targets[k] >= link->symbols.count || sym_shifted[ov->targets[k]] == 0;
                    }
                }
                else
                {
                    const FixupId old_fb = link->atoms.fixup_begin[atom];
                    const FixupId old_fe = old_fb + link->atoms.fixup_count[atom];
                    for (FixupId f = old_fb; atom_unchanged && f < old_fe; f += 1)
                    {
                        const SymbolId t = link->fixups.target[f];
                        atom_unchanged = t >= link->symbols.count || sym_shifted[t] == 0;
                    }
                }
            }
            if (atom_unchanged)
            {
                continue;
            }
            uint32_t rcount = 0;
            uint32_t* offsets = 0;
            SymbolId* targets = 0;
            int32_t* addends = 0;
            uint8_t* kinds = 0;
            int64_t* wide_addends = 0;
            uint32_t wide_count = 0;
            if (rela_sec != 0)
            {
                const Elf64_Shdr rhdr = import_section_header(&plan->new_elf, rela_sec);
                uint64_t entries = 0;
                valid = import_table(&rhdr, sizeof(Elf64_Rela), &entries) && entries <= UINT32_MAX && rhdr.sh_link == plan->new_syms.section;
                if (valid && entries != 0)
                {
                    const String8 rbytes = import_section_bytes(&plan->new_elf, &rhdr);
                    const uint32_t nrel = (uint32_t)entries;
                    offsets = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel);
                    targets = BUSTER_ARENA_PUSH_ARRAY(tmp, SymbolId, nrel);
                    addends = BUSTER_ARENA_PUSH_ARRAY(tmp, int32_t, nrel);
                    kinds = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, nrel);
                    wide_addends = BUSTER_ARENA_PUSH_ARRAY(tmp, int64_t, nrel + 1);
                    uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel);
                    uint32_t* spare = BUSTER_ARENA_PUSH_ARRAY(tmp, uint32_t, nrel);
                    if (offsets == 0 || targets == 0 || addends == 0 || kinds == 0 || wide_addends == 0 || order == 0 || spare == 0)
                    {
                        valid = false;
                    }
                    else
                    {
                        wide_addends[0] = 0;
                        wide_count = 1;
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
                            else if (daemon_patch_needs_got(kind))
                            {
                                const bool has_got = cap->got_slots != 0 && cap->got_slots[target] != 0;
                                const bool is_relaxable = cap->relaxable_bits != 0 && daemon_bit_test(cap->relaxable_bits, target);
                                if (!has_got && !is_relaxable && kind != BUSTER_LINK_FIXUP_TLSLD)
                                {
                                    valid = false;
                                }
                                else if (kind == BUSTER_LINK_FIXUP_TLSGD && (cap->tlsgd_slots == 0 || cap->tlsgd_slots[target] == 0) && !cap->pie)
                                {
                                    // Local-exec relaxed TLSGD allowed in non-shared executables if matching relaxed symbol.
                                }
                                else if (kind == BUSTER_LINK_FIXUP_TLSGD && cap->tlsgd_slots != 0 && cap->tlsgd_slots[target] == 0)
                                {
                                    valid = false;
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
                                offsets[rcount] = (uint32_t)rel.r_offset;
                                targets[rcount] = target;
                                addends[rcount] = stored_addend;
                                kinds[rcount] = stored_kind;
                                rcount += 1;
                            }
                        }
                    }
                }
            }
            if (valid)
            {
                // Also verify no old ABS64 relocation disappeared from a PIE atom that emits .rela.dyn/.relr.dyn.
                if (cap->pie)
                {
                    const FixupId old_fb = link->atoms.fixup_begin[atom];
                    const FixupId old_fe = old_fb + link->atoms.fixup_count[atom];
                    for (FixupId f = old_fb; valid && f < old_fe; f += 1)
                    {
                        if ((link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64)
                        {
                            valid = false;
                        }
                    }
                }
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
                    .fixup_count = rcount,
                    .offsets = offsets,
                    .targets = targets,
                    .addends = addends,
                    .kinds = kinds,
                    .wide_addends = wide_addends,
                    .wide_count = wide_count,
                };
            }
        }

        // 4. Validate DWARF debug sections when present.
        if (valid && !entry->driver.strip_all && !entry->driver.strip_debug)
        {
            for (uint32_t s = 1; valid && s < plan->new_elf.section_count; s += 1)
            {
                const Elf64_Shdr nhdr = import_section_header(&plan->new_elf, s);
                const Elf64_Shdr ohdr = import_section_header(&old_obj->elf, s);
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
                const String8 nbytes = import_section_bytes(&plan->new_elf, &nhdr);
                const String8 obytes = import_section_bytes(&old_obj->elf, &ohdr);
                if (is_str_only)
                {
                    if (nhdr.sh_size != ohdr.sh_size || (nhdr.sh_size != 0 && memcmp(obytes.pointer, nbytes.pointer, nhdr.sh_size) != 0))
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
                const uint32_t p_idx = p_plus1 - 1;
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
                    else if (dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_LINE) || dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_ABBREV) ||
                             dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_RNGLISTS) || dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_ADDR) ||
                             dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_STR_OFFSETS))
                    {
                        reloc_sec = true;
                        relocate_kind_mask |= (1u << dkind);
                    }
                    else if (dkind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO) && is_last)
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
                    const uint32_t d_rela = rela_for_sec[s];
                    const uint8_t* rptr = 0;
                    uint64_t rcnt = 0;
                    bool rela_unchanged = true;
                    if (d_rela != 0)
                    {
                        const Elf64_Shdr rhdr = import_section_header(&plan->new_elf, d_rela);
                        const Elf64_Shdr orhdr = import_section_header(&old_obj->elf, d_rela);
                        valid = import_table(&rhdr, sizeof(Elf64_Rela), &rcnt) && rhdr.sh_link == plan->new_syms.section;
                        if (valid && rcnt != 0)
                        {
                            const String8 nrbytes = import_section_bytes(&plan->new_elf, &rhdr);
                            const String8 orbytes = import_section_bytes(&old_obj->elf, &orhdr);
                            rptr = (const uint8_t*)nrbytes.pointer;
                            rela_unchanged = rhdr.sh_size == orhdr.sh_size && memcmp(orbytes.pointer, nrbytes.pointer, rhdr.sh_size) == 0;
                        }
                        else if (valid)
                        {
                            rela_unchanged = rhdr.sh_size == orhdr.sh_size;
                        }
                    }
                    const bool bytes_unchanged = !reloc_sec && nhdr.sh_size == ohdr.sh_size &&
                                                 (nhdr.sh_size == 0 || memcmp(obytes.pointer, nbytes.pointer, nhdr.sh_size) == 0) &&
                                                 rela_unchanged;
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

    // Multiple relocated debug sections in one file aren't common; keep single-file/clean layout support intact.
    if (valid && relocate_kind_mask != 0 && !cap->has_build_id)
    {
        // Still OK.
    }

    // Check total file expansion for any relocated DWARF sections in incremental mode.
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
            uint8_t* shdr_copy = 0;
            if (file_ok && relocate_kind_mask != 0)
            {
                if (cap->shstrtab_size != 0)
                {
                    shstr_copy = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, cap->shstrtab_size);
                }
                if (cap->section_header_count != 0)
                {
                    shdr_copy = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr));
                }
                if ((cap->shstrtab_size != 0 && shstr_copy == 0) || (cap->section_header_count != 0 && shdr_copy == 0) ||
                    (new_file_size > cap->file_size && ftruncate(fd, (off_t)new_file_size) != 0))
                {
                    file_ok = false;
                }
            }
            if (file_ok)
            {
                uint8_t* mapped = mmap(0, new_file_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                if (mapped != MAP_FAILED)
                {
                    if (relocate_kind_mask != 0)
                    {
                        if (shstr_copy != 0)
                        {
                            memcpy(shstr_copy, mapped + cap->shstrtab_offset, cap->shstrtab_size);
                        }
                        if (shdr_copy != 0)
                        {
                            memcpy(shdr_copy, mapped + cap->section_headers_offset, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr));
                        }
                        for (uint32_t k = 0; k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
                        {
                            if ((relocate_kind_mask & (1u << k)) != 0)
                            {
                                const uint32_t sec_enum = EXECUTABLE_SECTION_DEBUG_INFO + k;
                                memcpy(mapped + reloc_sec_new_offset[k], mapped + cap->section_offsets[sec_enum], cap->section_sizes[sec_enum]);
                            }
                        }
                    }

                    uint8_t* dirty_chunks = cap->chunk_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, cap->chunk_count) : 0;
                    if (dirty_chunks != 0)
                    {
                        memset(dirty_chunks, 0, cap->chunk_count);
                    }

                    // Temporarily apply updated symbol vectors into link so debug/symtab/patch helpers use updated targets.
                    uint64_t* saved_val = link->symbols.value;
                    uint64_t* saved_sz = link->symbols.size;
                    uint32_t* saved_ref = link->symbols.reference;
                    link->symbols.value = new_sym_values;
                    link->symbols.size = new_sym_sizes;
                    link->symbols.reference = new_sym_refs;

                    // 1. Patch changed atoms directly.
                    ExecutablePatch base_patch = {
                        .reference = new_sym_refs,
                        .far_addresses = cap->far_addresses,
                        .got_slots = cap->got_slots,
                        .tlsgd_slots = cap->tlsgd_slots,
                        .tlsld_slot = cap->tlsld_slot,
                        .tls_block = cap->tls_block,
                        .sizes = new_sym_sizes,
                        .base = cap->image_base,
                        .got = cap->got_address,
                        .relaxed = cap->relaxed_symbol,
                        .imports = cap->scope_imports ? cap->dynamic_bits : 0,
                        .relaxable = cap->relaxable_bits,
                        .zero_abs64 = cap->scope_imports && !cap->pie ? cap->dynamic_bits : 0,
                        .checked = cap->checked,
                    };

                    uint8_t* atom_patched = BUSTER_ARENA_PUSH_ARRAY(tmp, uint8_t, link->atoms.count);
                    if (atom_patched != 0)
                    {
                        memset(atom_patched, 0, link->atoms.count);
                    }
                    bool patch_ok = atom_patched != 0;

                    for (uint32_t ai = 0; patch_ok && ai < patch_atom_count; ai += 1)
                    {
                        const DaemonPatchAtomData* pa = &patch_atoms[ai];
                        const uint64_t foff = cap->atom_file_offsets[pa->atom];
                        if (foff != UINT64_MAX)
                        {
                            if (pa->new_size != 0)
                            {
                                memcpy(mapped + foff, pa->raw_bytes, pa->new_size);
                            }
                            if (pa->old_size > pa->new_size)
                            {
                                memset(mapped + foff + pa->new_size, 0, pa->old_size - pa->new_size);
                            }
                            if (pa->fixup_count != 0)
                            {
                                ExecutablePatch ap = base_patch;
                                ap.offsets = pa->offsets;
                                ap.targets = pa->targets;
                                ap.addends = pa->addends;
                                ap.kinds = pa->kinds;
                                ap.wide_addends = pa->wide_addends;
                                const FixupId bad = executable_patch_range(&ap, mapped + foff, (uint32_t)cap->atom_addresses[pa->atom], 0, pa->fixup_count);
                                patch_ok = bad == 0;
                            }
                            const uint64_t span = pa->new_size > pa->old_size ? pa->new_size : pa->old_size;
                            daemon_mark_chunks_dirty(cap, dirty_chunks, foff, span);
                            if (patch_ok && link->atoms.class[pa->atom] == BUSTER_LINK_CLASS_EH_FRAME && cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR] >= 12)
                            {
                                const uint64_t hdr_off = cap->section_offsets[EXECUTABLE_SECTION_EH_FRAME_HDR];
                                const uint64_t hdr_addr = cap->image_base + cap->section_addresses[EXECUTABLE_SECTION_EH_FRAME_HDR];
                                const uint64_t hdr_size = cap->section_sizes[EXECUTABLE_SECTION_EH_FRAME_HDR];
                                uint32_t fde_count = 0;
                                memcpy(&fde_count, mapped + hdr_off + 8, 4);
                                if (12ull + (uint64_t)fde_count * 8ull <= hdr_size)
                                {
                                    const uint64_t eh_atom_addr = cap->image_base + cap->atom_addresses[pa->atom];
                                    uint64_t rec_off = 0;
                                    while (rec_off + 4 <= pa->new_size)
                                    {
                                        uint32_t rec_len = 0;
                                        memcpy(&rec_len, mapped + foff + rec_off, 4);
                                        if (rec_len == 0 || rec_len == 0xffffffffu || rec_off + 4 + rec_len > pa->new_size)
                                        {
                                            break;
                                        }
                                        if (rec_off + 12 <= pa->new_size)
                                        {
                                            uint32_t cie_id = 0;
                                            memcpy(&cie_id, mapped + foff + rec_off + 4, 4);
                                            if (cie_id != 0)
                                            {
                                                int32_t pc_rel = 0;
                                                memcpy(&pc_rel, mapped + foff + rec_off + 8, 4);
                                                const int64_t fde_rel_64 = (int64_t)(eh_atom_addr + rec_off) - (int64_t)hdr_addr;
                                                const int64_t init_vaddr = (int64_t)(eh_atom_addr + rec_off + 8) + (int64_t)pc_rel;
                                                const int64_t new_init_64 = init_vaddr - (int64_t)hdr_addr;
                                                if (fde_rel_64 < INT32_MIN || fde_rel_64 > INT32_MAX || new_init_64 < INT32_MIN || new_init_64 > INT32_MAX)
                                                {
                                                    patch_ok = false;
                                                    break;
                                                }
                                                const int32_t fde_rel = (int32_t)fde_rel_64;
                                                const int32_t new_init_rel = (int32_t)new_init_64;
                                                for (uint32_t ti = 0; ti < fde_count; ti += 1)
                                                {
                                                    int32_t pair[2];
                                                    const uint64_t pair_off = hdr_off + 12 + (uint64_t)ti * 8;
                                                    memcpy(pair, mapped + pair_off, 8);
                                                    if (pair[1] == fde_rel)
                                                    {
                                                        pair[0] = new_init_rel;
                                                        memcpy(mapped + pair_off, pair, 8);
                                                        daemon_mark_chunks_dirty(cap, dirty_chunks, pair_off, 8);
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                        rec_off += 4 + rec_len;
                                    }
                                    int32_t prev_init = INT32_MIN;
                                    for (uint32_t ti = 0; patch_ok && ti < fde_count; ti += 1)
                                    {
                                        int32_t pair[2];
                                        memcpy(pair, mapped + hdr_off + 12 + (uint64_t)ti * 8, 8);
                                        if (ti > 0 && pair[0] < prev_init)
                                        {
                                            patch_ok = false;
                                        }
                                        prev_init = pair[0];
                                    }
                                }
                            }
                        }
                        atom_patched[pa->atom] = 1;
                    }

                    // 2. Patch all reverse-referenced atoms whose target symbols shifted!
                    for (SymbolId s = 1; patch_ok && s < link->symbols.count; s += 1)
                    {
                        if (sym_shifted[s] == 0)
                        {
                            continue;
                        }
                        for (uint32_t e = entry->rev_begin[s]; patch_ok && e < entry->rev_begin[s + 1]; e += 1)
                        {
                            const AtomId ra = entry->rev_atoms[e];
                            if (atom_patched[ra] != 0)
                            {
                                continue;
                            }
                            const uint64_t foff = cap->atom_file_offsets[ra];
                            if (foff != UINT64_MAX)
                            {
                                const uint32_t ro = entry->atom_object[ra];
                                const uint32_t rs = entry->atom_section[ra];
                                const ForeignObject* rfo = &foreign->objects[ro];
                                const Elf64_Shdr rhdr = import_section_header(&rfo->elf, rs);
                                const String8 rraw = import_section_bytes(&rfo->elf, &rhdr);
                                if (rhdr.sh_size != 0)
                                {
                                    memcpy(mapped + foff, rraw.pointer, rhdr.sh_size);
                                }
                                ExecutablePatch rp = base_patch;
                                if (entry->atom_overrides != 0 && entry->atom_overrides[ra].count != 0)
                                {
                                    const DaemonFixupOverride* ov = &entry->atom_overrides[ra];
                                    rp.offsets = ov->offsets;
                                    rp.targets = ov->targets;
                                    rp.addends = ov->addends;
                                    rp.kinds = ov->kinds;
                                    rp.wide_addends = ov->wide_addends;
                                    patch_ok = executable_patch_range(&rp, mapped + foff, (uint32_t)cap->atom_addresses[ra], 0, ov->count) == 0;
                                }
                                else
                                {
                                    rp.offsets = link->fixups.offset;
                                    rp.targets = link->fixups.target;
                                    rp.addends = link->fixups.addend;
                                    rp.kinds = link->fixups.kind;
                                    rp.wide_addends = link->fixups.wide_addends;
                                    const FixupId fb = link->atoms.fixup_begin[ra];
                                    const FixupId fe = fb + link->atoms.fixup_count[ra];
                                    patch_ok = executable_patch_range(&rp, mapped + foff, (uint32_t)cap->atom_addresses[ra], fb, fe) == 0;
                                }
                                daemon_mark_chunks_dirty(cap, dirty_chunks, foff, rhdr.sh_size);
                            }
                            atom_patched[ra] = 1;
                        }
                        for (uint32_t ei = 0; patch_ok && ei < entry->extra_atom_count; ei += 1)
                        {
                            const AtomId ra = entry->extra_atoms[ei];
                            if (atom_patched[ra] != 0 || cap->atom_file_offsets[ra] == UINT64_MAX)
                            {
                                continue;
                            }
                            const DaemonFixupOverride* ov = &entry->atom_overrides[ra];
                            bool refs_s = false;
                            for (uint32_t k = 0; !refs_s && k < ov->count; k += 1)
                            {
                                refs_s = ov->targets[k] == s;
                            }
                            if (refs_s)
                            {
                                const uint64_t foff = cap->atom_file_offsets[ra];
                                const uint32_t ro = entry->atom_object[ra];
                                const uint32_t rs = entry->atom_section[ra];
                                const ForeignObject* rfo = &foreign->objects[ro];
                                const Elf64_Shdr rhdr = import_section_header(&rfo->elf, rs);
                                const String8 rraw = import_section_bytes(&rfo->elf, &rhdr);
                                if (rhdr.sh_size != 0)
                                {
                                    memcpy(mapped + foff, rraw.pointer, rhdr.sh_size);
                                }
                                ExecutablePatch rp = base_patch;
                                rp.offsets = ov->offsets;
                                rp.targets = ov->targets;
                                rp.addends = ov->addends;
                                rp.kinds = ov->kinds;
                                rp.wide_addends = ov->wide_addends;
                                patch_ok = executable_patch_range(&rp, mapped + foff, (uint32_t)cap->atom_addresses[ra], 0, ov->count) == 0;
                                daemon_mark_chunks_dirty(cap, dirty_chunks, foff, rhdr.sh_size);
                                atom_patched[ra] = 1;
                            }
                        }
                    }

                    // 3. Update .symtab, .dynsym, and e_entry if changed.
                    if (patch_ok && entry->entry_symbol != 0 && sym_shifted[entry->entry_symbol] != 0)
                    {
                        const AtomId ea = link->symbols.atom[entry->entry_symbol];
                        const uint64_t new_entry = cap->image_base + cap->atom_addresses[ea] + new_sym_values[entry->entry_symbol];
                        Elf64_Ehdr eh;
                        memcpy(&eh, mapped, sizeof(eh));
                        eh.e_entry = new_entry;
                        memcpy(mapped, &eh, sizeof(eh));
                        daemon_mark_chunks_dirty(cap, dirty_chunks, 0, sizeof(eh));
                    }
                    if (patch_ok)
                    {
                        const uint64_t symtab_off = cap->section_offsets[EXECUTABLE_SECTION_SYMTAB];
                        const uint64_t dynsym_off = cap->section_offsets[EXECUTABLE_SECTION_DYNSYM];
                        for (SymbolId s = 1; s < link->symbols.count; s += 1)
                        {
                            if (sym_changed[s] == 0)
                            {
                                continue;
                            }
                            const AtomId sa = link->symbols.atom[s];
                            if (symtab_off != 0 && cap->symbol_symtab_index != 0 && cap->symbol_symtab_index[s] != 0)
                            {
                                const uint64_t entry_off = symtab_off + (uint64_t)cap->symbol_symtab_index[s] * sizeof(Elf64_Sym);
                                Elf64_Sym esym;
                                memcpy(&esym, mapped + entry_off, sizeof(esym));
                                esym.st_size = new_sym_sizes[s];
                                if (sym_shifted[s] != 0 && sa != 0)
                                {
                                    esym.st_value = cap->image_base + cap->atom_addresses[sa] + new_sym_values[s];
                                }
                                memcpy(mapped + entry_off, &esym, sizeof(esym));
                                daemon_mark_chunks_dirty(cap, dirty_chunks, entry_off, sizeof(esym));
                            }
                            if (dynsym_off != 0 && link->symbols.dynamic_index != 0 && link->symbols.dynamic_index[s] != 0)
                            {
                                const uint64_t entry_off = dynsym_off + (uint64_t)link->symbols.dynamic_index[s] * sizeof(Elf64_Sym);
                                Elf64_Sym esym;
                                memcpy(&esym, mapped + entry_off, sizeof(esym));
                                esym.st_size = new_sym_sizes[s];
                                memcpy(mapped + entry_off, &esym, sizeof(esym));
                                daemon_mark_chunks_dirty(cap, dirty_chunks, entry_off, sizeof(esym));
                            }
                        }
                    }

                    // 4. Patch DWARF debug parts (exact in-place or relocated incremental sections).
                    if (patch_ok && patch_debug_count != 0)
                    {
                        bool any_sym_shifted = false;
                        for (SymbolId s = 1; !any_sym_shifted && s < link->symbols.count; s += 1)
                        {
                            any_sym_shifted = sym_shifted[s] != 0;
                        }
                        const ExecutableLayout dbg_layout = daemon_make_debug_layout(cap);
                        const ExecutableDebugPatch dbg_patch = {
                            .link = link,
                            .layout = &dbg_layout,
                            .debug = &entry->converted.debug,
                            .addresses = new_dbg_addrs != 0 ? new_dbg_addrs : cap->debug_addresses,
                        };
                        for (uint32_t ci = 0; patch_ok && ci < changed_count; ci += 1)
                        {
                            const DaemonPatchObjectPlan* plan = &obj_plans[ci];
                            // If any debug sections in this object relocated, build updated scratch meanings table.
                            for (uint32_t di = plan->debug_begin; patch_ok && di < plan->debug_end; di += 1)
                            {
                                const DaemonPatchDebugData* dd = &patch_debugs[di];
                                if (dd->unchanged && !dd->relocate_section && !any_sym_shifted &&
                                    (relocate_kind_mask == 0 || dd->kind != DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO)))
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
                                if ((relocate_kind_mask & ~(1u << dd->kind)) != 0 && dd->kind == DAEMON_DBG_KIND(EXECUTABLE_SECTION_DEBUG_INFO) && old_part->meaning_count != 0)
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
                                                    adj_meanings[si] = ((uint64_t)EXECUTABLE_DEBUG_PLACE << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT) | place;
                                                }
                                            }
                                        }
                                    }
                                    part.meanings = adj_meanings;
                                }
                                uint8_t* dest = mapped + sec_file_off + part_off_in_sec;
                                if (dd->new_size != 0)
                                {
                                    memcpy(dest, dd->raw_bytes, dd->new_size);
                                }
                                for (uint64_t r = 0; patch_ok && r < dd->relocation_count; r += 1)
                                {
                                    Elf64_Rela rel;
                                    memcpy(&rel, dd->relocations + r * sizeof(Elf64_Rela), sizeof(rel));
                                    if (ELF64_R_TYPE(rel.r_info) == R_X86_64_NONE)
                                    {
                                        continue;
                                    }
                                    SymbolId bad_sym = 0;
                                    if (!executable_debug_exact(&dbg_patch, &part, dd->kind, rel, dest, 0, dd->new_size, &bad_sym))
                                    {
                                        patch_ok = false;
                                    }
                                }
                                daemon_mark_chunks_dirty(cap, dirty_chunks, sec_file_off + part_off_in_sec, dd->new_size);
                            }
                        }
                    }

                    // 5. Write trailing relocated shstrtab + updated Shdr[] if any debug section expanded.
                    if (patch_ok && relocate_kind_mask != 0)
                    {
                        if (shstr_copy != 0)
                        {
                            memcpy(mapped + new_shstrtab_off, shstr_copy, cap->shstrtab_size);
                        }
                        if (shdr_copy != 0)
                        {
                            for (uint32_t k = 0; k < BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
                            {
                                if ((relocate_kind_mask & (1u << k)) != 0)
                                {
                                    const uint32_t sidx = cap->section_indices[EXECUTABLE_SECTION_DEBUG_INFO + k];
                                    if (sidx != 0 && sidx < cap->section_header_count)
                                    {
                                        Elf64_Shdr* sh = (Elf64_Shdr*)(void*)(shdr_copy + (uint64_t)sidx * sizeof(Elf64_Shdr));
                                        sh->sh_offset = reloc_sec_new_offset[k];
                                        sh->sh_size = reloc_sec_new_size[k];
                                    }
                                }
                            }
                            memcpy(mapped + new_shoff, shdr_copy, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr));
                        }
                        Elf64_Ehdr eh;
                        memcpy(&eh, mapped, sizeof(eh));
                        eh.e_shoff = new_shoff;
                        memcpy(mapped, &eh, sizeof(eh));
                        daemon_mark_chunks_dirty(cap, dirty_chunks, 0, sizeof(eh));
                    }

                    // 6. Recompute chunk hashes & Build-ID.
                    if (patch_ok && cap->has_build_id)
                    {
                        if (relocate_kind_mask == 0)
                        {
                            uint8_t build_id[BUSTER_EXECUTABLE_BUILD_ID_BYTES] = { 0 };
                            bool digest_dirty = false;
                            for (uint32_t c = 0; !digest_dirty && c < cap->chunk_count; c += 1)
                            {
                                if (dirty_chunks[c] != 0 &&
                                    cap->chunk_boundaries[c] < cap->build_id_digest_offset + BUSTER_EXECUTABLE_BUILD_ID_BYTES &&
                                    cap->chunk_boundaries[c + 1] > cap->build_id_digest_offset)
                                {
                                    digest_dirty = true;
                                }
                            }
                            if (digest_dirty)
                            {
                                memset(mapped + cap->build_id_digest_offset, 0, BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                            }
                            for (uint32_t c = 0; c < cap->chunk_count; c += 1)
                            {
                                if (dirty_chunks[c] != 0)
                                {
                                    const uint64_t b0 = cap->chunk_boundaries[c];
                                    const uint64_t b1 = cap->chunk_boundaries[c + 1];
                                    ExecutableHash ch;
                                    executable_hash_begin(&ch);
                                    executable_hash_bytes(&ch, mapped + b0, b1 - b0);
                                    executable_hash_end(&ch, cap->chunk_hashes + (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * c);
                                }
                            }
                            ExecutableHash bh;
                            executable_hash_begin(&bh);
                            executable_hash_bytes(&bh, cap->chunk_hashes, (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * cap->chunk_count);
                            executable_hash_end(&bh, build_id);
                            memcpy(mapped + cap->build_id_digest_offset, build_id, BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                        }
                        else
                        {
                            uint8_t build_id[BUSTER_EXECUTABLE_BUILD_ID_BYTES] = { 0 };
                            ExecutableHash bh;
                            executable_hash_begin(&bh);
                            executable_hash_bytes(&bh, cap->chunk_hashes, (uint64_t)BUSTER_EXECUTABLE_BUILD_ID_BYTES * cap->chunk_count);
                            executable_hash_bytes(&bh, (const uint8_t*)&new_file_size, sizeof(new_file_size));
                            executable_hash_bytes(&bh, mapped + new_shoff, (uint64_t)cap->section_header_count * sizeof(Elf64_Shdr));
                            executable_hash_end(&bh, build_id);
                            memcpy(mapped + cap->build_id_digest_offset, build_id, BUSTER_EXECUTABLE_BUILD_ID_BYTES);
                        }
                    }

                    // Restore link arrays if failed, or commit updated state on success.
                    if (!patch_ok)
                    {
                        link->symbols.value = saved_val;
                        link->symbols.size = saved_sz;
                        link->symbols.reference = saved_ref;
                    }
                    munmap(mapped, new_file_size);

                    if (patch_ok)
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
                        // Commit in-place vectors back to link->symbols & capture.
                        memcpy(saved_val, new_sym_values, (uint64_t)link->symbols.count * sizeof(uint64_t));
                        memcpy(saved_sz, new_sym_sizes, (uint64_t)link->symbols.count * sizeof(uint64_t));
                        memcpy(saved_ref, new_sym_refs, (uint64_t)link->symbols.count * sizeof(uint32_t));
                        link->symbols.value = saved_val;
                        link->symbols.size = saved_sz;
                        link->symbols.reference = saved_ref;
                        if (new_dbg_addrs != 0)
                        {
                            memcpy(cap->debug_addresses, new_dbg_addrs, (uint64_t)link->symbols.count * sizeof(uint64_t));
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

                        // Persist per-atom overrides and swap pinned input files cleanly.
                        if (entry->override_arena.base == 0)
                        {
                            entry->override_arena = arena_reserve(64ull << 20);
                        }
                        if (entry->atom_overrides == 0 && entry->override_arena.base != 0)
                        {
                            entry->atom_overrides = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, DaemonFixupOverride, link->atoms.count);
                            entry->extra_atom_capacity = link->atoms.count;
                            entry->extra_atoms = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, AtomId, entry->extra_atom_capacity);
                        }
                        for (uint32_t ai = 0; ai < patch_atom_count; ai += 1)
                        {
                            const DaemonPatchAtomData* pa = &patch_atoms[ai];
                            link->atoms.size[pa->atom] = pa->new_size;
                            if (entry->atom_overrides != 0 && entry->override_arena.base != 0)
                            {
                                DaemonFixupOverride* ov = &entry->atom_overrides[pa->atom];
                                const bool first_override = ov->count == 0;
                                ov->count = pa->fixup_count;
                                ov->wide_count = pa->wide_count;
                                if (pa->fixup_count != 0)
                                {
                                    ov->offsets = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, uint32_t, pa->fixup_count);
                                    ov->targets = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, SymbolId, pa->fixup_count);
                                    ov->addends = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, int32_t, pa->fixup_count);
                                    ov->kinds = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, uint8_t, pa->fixup_count);
                                    ov->wide_addends = BUSTER_ARENA_PUSH_ARRAY(&entry->override_arena, int64_t, pa->wide_count);
                                    if (ov->offsets != 0 && ov->targets != 0 && ov->addends != 0 && ov->kinds != 0 && ov->wide_addends != 0)
                                    {
                                        memcpy(ov->offsets, pa->offsets, (uint64_t)pa->fixup_count * sizeof(uint32_t));
                                        memcpy(ov->targets, pa->targets, (uint64_t)pa->fixup_count * sizeof(SymbolId));
                                        memcpy(ov->addends, pa->addends, (uint64_t)pa->fixup_count * sizeof(int32_t));
                                        memcpy(ov->kinds, pa->kinds, pa->fixup_count);
                                        memcpy(ov->wide_addends, pa->wide_addends, (uint64_t)pa->wide_count * sizeof(int64_t));
                                        if (first_override && entry->extra_atoms != 0 && entry->extra_atom_count < entry->extra_atom_capacity)
                                        {
                                            entry->extra_atoms[entry->extra_atom_count++] = pa->atom;
                                        }
                                    }
                                    else
                                    {
                                        ov->count = 0;
                                    }
                                }
                            }
                        }
                        for (uint32_t di = 0; di < patch_debug_count; di += 1)
                        {
                            const DaemonPatchDebugData* dd = &patch_debugs[di];
                            if (dd->relocate_section)
                            {
                                ((ExecutableDebugPart*)entry->converted.debug.parts)[dd->part_index].offset = reloc_part_new_offset[dd->kind];
                                ((ExecutableDebugPart*)entry->converted.debug.parts)[dd->part_index].size = dd->new_size;
                            }
                        }
                        for (uint32_t ci = 0; ci < changed_count; ci += 1)
                        {
                            DaemonPatchObjectPlan* plan = &obj_plans[ci];
                            DaemonCachedInput* cin = &entry->inputs[plan->input_index];
                            ForeignObject* fobj = &entry->foreign.objects[plan->object_id];
                            if (cin->pinned != 0)
                            {
                                daemon_file_cache_unpin(&daemon->file_cache, cin->pinned);
                            }
                            cin->pinned = plan->new_file;
                            plan->new_file = 0;
                            cin->dev = cin->pinned->dev;
                            cin->ino = cin->pinned->ino;
                            cin->size = cin->pinned->size;
                            cin->mtime_sec = cin->pinned->mtime_sec;
                            cin->mtime_nsec = cin->pinned->mtime_nsec;
                            fobj->bytes = (String8){ .pointer = (char*)cin->pinned->bytes, .length = cin->pinned->size };
                            fobj->elf = plan->new_elf;
                            fobj->symbols = plan->new_syms;
                        }
                        patched = true;
                    }
                }
            }
            close(fd);
        }
    }

    // Unpin any unused new mappings if patch did not commit.
    for (uint32_t ci = 0; valid && ci < changed_count; ci += 1)
    {
        if (obj_plans[ci].new_file != 0)
        {
            daemon_file_cache_unpin(&daemon->file_cache, obj_plans[ci].new_file);
            obj_plans[ci].new_file = 0;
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
                .count = n,
                .changed = changed,
                .stats = stats,
            };
            const uint32_t flow_lanes = lane_flow_lanes(&daemon->flow);
            if (n >= 128 && flow_lanes > 1)
            {
                const uint32_t use_lanes = flow_lanes < daemon->lane_count ? flow_lanes : daemon->lane_count;
                lane_flow_round_begin(&daemon->flow, DAEMON_FLOW_STAT, &task, use_lanes);
                daemon_stat_lane(&task);
                lane_flow_round_end(&daemon->flow);
            }
            else
            {
                daemon_stat_lane(&task);
            }

            uint32_t changed_count = 0;
            uint32_t* real_changed = n != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, n) : 0;
            uint32_t real_count = 0;
            for (uint32_t i = 0; i < n; i += 1)
            {
                if (changed[i] != 0)
                {
                    changed_count += 1;
                    // Check Tier 2 (touch1) inline per changed input.
                    DaemonCachedInput* cin = &entry->inputs[i];
                    const bool same_size_file = S_ISREG(stats[i].st_mode) && (uint64_t)stats[i].st_size == cin->size &&
                                                daemon_files_byte_equal(cin->path.pointer, cin->pinned != 0 ? cin->pinned->bytes : 0, cin->size);
                    if (same_size_file)
                    {
                        cin->dev = (uint64_t)stats[i].st_dev;
                        cin->ino = (uint64_t)stats[i].st_ino;
                        cin->mtime_sec = (int64_t)stats[i].st_mtim.tv_sec;
                        cin->mtime_nsec = (int64_t)stats[i].st_mtim.tv_nsec;
                    }
                    else if (real_changed != 0)
                    {
                        real_changed[real_count++] = i;
                    }
                }
            }
            if (changed_count == 0 || real_count == 0)
            {
                handled = true;
                *out_exit = 0;
            }
            else if (real_count <= BUSTER_LD_MAX_PATCH_OBJECTS)
            {
                if (daemon_try_patch(daemon, entry, real_changed, real_count))
                {
                    handled = true;
                    *out_exit = 0;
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

static int daemon_execute_link(DaemonState* daemon, const char* req_cwd, uint32_t raw_argc, char** raw_argv)
{
    int exit_code = 1;
    bool prep_valid = true;
    // Update cwd only when changed.
    if (strcmp(daemon->current_cwd, req_cwd) != 0)
    {
        if (chdir(req_cwd) == 0)
        {
            const size_t len = strlen(req_cwd);
            if (len < sizeof(daemon->current_cwd))
            {
                memcpy(daemon->current_cwd, req_cwd, len + 1);
            }
        }
        else
        {
            fprintf(stderr, "link-foreign: cannot chdir to %s: %s\n", req_cwd, strerror(errno));
            prep_valid = false;
        }
    }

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
        const size_t l = strlen(exp_argv[1 + i]);
        char* copy = arena_push(r_arena, l + 1, 1);
        if (copy == 0)
        {
            fprintf(stderr, "link-foreign: out of memory\n");
            prep_valid = false;
        }
        else
        {
            memcpy(copy, exp_argv[1 + i], l + 1);
            key_argv[i] = (String8){ .pointer = copy, .length = l };
        }
    }
    main_response_release(&main_response_arguments);

    const String8 cwd_str = { .pointer = (char*)req_cwd, .length = strlen(req_cwd) };
    const uint64_t key_hash = prep_valid ? daemon_compute_request_key(cwd_str, key_argc, key_argv) : 0;

    DaemonLinkEntry* hit = 0;
    for (uint32_t i = 0; prep_valid && i < BUSTER_LD_LINK_LRU_CAPACITY; i += 1)
    {
        if (daemon_entry_matches_key(&daemon->entries[i], key_hash, cwd_str, key_argc, key_argv))
        {
            hit = &daemon->entries[i];
            break;
        }
    }

    bool done = !prep_valid;
    if (prep_valid && hit != 0)
    {
        daemon->lru_clock += 1;
        hit->lru_stamp = daemon->lru_clock;
        done = daemon_try_fast_entry(daemon, hit, &exit_code);
    }

    if (!done)
    {
        // Tier 4 fallback / seed: copy key strings into new entry's key_arena so all driver/command slices stay pinned.
        const uint32_t slot = hit != 0 ? (uint32_t)(hit - daemon->entries) : daemon_pick_lru_slot(daemon);
        daemon_entry_release(daemon, &daemon->entries[slot]);
        DaemonLinkEntry* slot_entry = &daemon->entries[slot];

        Arena key_arena = arena_reserve(16ull << 20);
        Arena cap_arena = arena_reserve(64ull << 20);
        Arena run_arena = arena_reserve(1ull << 36);
        Arena run_names = arena_reserve(1ull << 34);
        bool prep_ok = key_arena.base != 0 && cap_arena.base != 0 && run_arena.base != 0 && run_names.base != 0;

        char** persisted_argv = prep_ok ? BUSTER_ARENA_PUSH_ARRAY(&key_arena, char*, (uint64_t)key_argc + 1) : 0;
        String8* persisted_key = prep_ok && key_argc != 0 ? BUSTER_ARENA_PUSH_ARRAY(&key_arena, String8, key_argc) : 0;
        char* persisted_cwd = prep_ok ? arena_push(&key_arena, cwd_str.length + 1, 1) : 0;
        prep_ok = prep_ok && persisted_argv != 0 && (key_argc == 0 || persisted_key != 0) && persisted_cwd != 0;
        if (prep_ok)
        {
            memcpy(persisted_cwd, cwd_str.pointer, cwd_str.length + 1);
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
                .begin = foreign_driver_now(),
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
            if (!run.succeeded || run.driver.help)
            {
                foreign_driver_usage();
            }
            const uint32_t cpus = foreign_driver_cpus();
            const uint32_t asked = run.driver.lanes != 0 ? run.driver.lanes : BUSTER_FOREIGN_DRIVER_LANES;
            run.most = asked < cpus ? asked : cpus;
            if (daemon->lane_count < run.most)
            {
                run.most = daemon->lane_count != 0 ? daemon->lane_count : 1u;
            }
            run.arguments_end = foreign_driver_now();
            run.open_pre_end = run.arguments_end;
            run.asked_lanes = daemon->lane_count;
            run.session_lanes = daemon->lane_count;
            run.lanes_end = run.arguments_end;

            bool thp_changed = false;
            int thp_previous = 0;
            foreign_driver_thp_begin(run.most, &thp_changed, &thp_previous);
            exit_code = foreign_driver_link(&run);
            foreign_driver_thp_end(thp_changed, thp_previous);

            if (run.out_driver.interpreter.length != 0 && daemon->cached_interpreter.length == 0 &&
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
                        .cwd = (String8){ .pointer = persisted_cwd, .length = cwd_str.length },
                        .argc = key_argc,
                        .argv = persisted_key,
                        .key_arena = key_arena,
                        .foreign = run.out_foreign,
                        .converted = run.out_converted,
                        .driver = run.out_driver,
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
                    daemon_build_entry_indices(daemon, slot_entry);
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
        }
    }

    scratch_end(req_scratch);
    return exit_code;
}

static void daemon_serve_loop(DaemonState* daemon)
{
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
                // Drain payload if any, then answer 0.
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
            else if (req.kind == DAEMON_REQ_LINK && req.payload_bytes >= 5)
            {
                Scratch wire_scratch = scratch_begin(0);
                uint8_t* payload = BUSTER_ARENA_PUSH_ARRAY(wire_scratch.arena, uint8_t, req.payload_bytes);
                char** raw_argv = BUSTER_ARENA_PUSH_ARRAY(wire_scratch.arena, char*, (uint64_t)req.argc + 1);
                if (payload != 0 && raw_argv != 0 && daemon_read_exact(client, payload, req.payload_bytes))
                {
                    size_t cursor = 0;
                    uint32_t cwd_len = 0;
                    memcpy(&cwd_len, payload, 4);
                    cursor += 4;
                    bool parse_ok = cursor + (size_t)cwd_len + 1 <= req.payload_bytes && payload[cursor + cwd_len] == 0;
                    const char* req_cwd = parse_ok ? (const char*)(payload + cursor) : "";
                    cursor += (size_t)cwd_len + 1;
                    for (uint32_t i = 0; parse_ok && i < req.argc; i += 1)
                    {
                        parse_ok = cursor + 4 <= req.payload_bytes;
                        if (parse_ok)
                        {
                            uint32_t alen = 0;
                            memcpy(&alen, payload + cursor, 4);
                            cursor += 4;
                            parse_ok = cursor + (size_t)alen + 1 <= req.payload_bytes && payload[cursor + alen] == 0;
                            if (parse_ok)
                            {
                                raw_argv[i] = (char*)(payload + cursor);
                                cursor += (size_t)alen + 1;
                            }
                        }
                    }
                    raw_argv[req.argc] = 0;

                    int exit_code = 1;
                    uint32_t err_len = 0;
                    uint8_t* err_bytes = 0;
                    if (parse_ok)
                    {
                        if (daemon->err_fd >= 0)
                        {
                            dup2(daemon->err_fd, STDERR_FILENO);
                        }
                        exit_code = daemon_execute_link(daemon, req_cwd, req.argc, raw_argv);
                        fflush(stderr);
                        if (daemon->err_fd >= 0)
                        {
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
                            dup2(daemon->orig_stderr, STDERR_FILENO);
                        }
                    }
                    const DaemonWireResponse resp = {
                        .magic = BUSTER_LD_MAGIC,
                        .exit_code = exit_code,
                        .stderr_bytes = err_len,
                    };
                    if (daemon_write_exact(client, &resp, sizeof(resp), true) && err_len != 0)
                    {
                        daemon_write_exact(client, err_bytes, err_len, true);
                    }
                }
                scratch_end(wire_scratch);
            }
        }
        close(client);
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
                    case FOREIGN_FLOW_WRITE: foreign_driver_write_lane(operation); break;
                    case DAEMON_FLOW_STAT: daemon_stat_lane(operation); break;
                    default: break;
                }
            }
            lane_widen();
        }
    }
}

static int buster_ld_daemon_run(const char* socket_path, uint32_t requested_lanes)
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
                    };
                    if (getcwd(daemon.current_cwd, sizeof(daemon.current_cwd)) == 0)
                    {
                        daemon.current_cwd[0] = 0;
                    }
                    if (daemon_file_cache_init(&daemon.file_cache))
                    {
                        signal(SIGPIPE, SIG_IGN);
                        const uint32_t cpus = foreign_driver_cpus();
                        const uint32_t max_ask = requested_lanes != 0 ? requested_lanes : BUSTER_FOREIGN_DRIVER_LANES;
                        const uint32_t capacity = max_ask < cpus ? max_ask : cpus;
                        const uint32_t flags = requested_lanes == 0 ? BUSTER_LANE_SESSION_PER_CORE : 0u;
                        const uint32_t ran = lane_session_run(&daemon.session, capacity, 0, daemon_session_entry, &daemon, flags);
                        result = ran != 0 ? 0 : 1;
                        for (uint32_t i = 0; i < BUSTER_LD_LINK_LRU_CAPACITY; i += 1)
                        {
                            daemon_entry_release(&daemon, &daemon.entries[i]);
                        }
                        daemon_file_cache_release_all(&daemon.file_cache);
                        arena_release(&daemon.aux_arena);
                    }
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
                unlink(socket_path);
            }
        }
    }
    else
    {
        fprintf(stderr, "buster-ld: --daemon requires --socket PATH or BUSTER_LD_SOCKET\n");
    }
    return result;
}
