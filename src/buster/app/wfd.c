// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Persistent 1-core warm Wavefront C17 compilation daemon (#7276 Phase 1, #5249).
//
// Serves single-unit, multi-unit, and batch-manifest -O0 compilations over a Linux abstract ('@name') or
// filesystem AF_UNIX socket with persistent keepalive connections, blocking epoll_wait/accept4 (no --spin-us),
// pre-faulted 2 MiB THP warm arenas, LRU engine-slot cache with RSS cap, exact H15 request keying
// (normalized WfCli + cwd + SOURCE_DATE_EPOCH + TZ + tile_target + demand), and H12 parent + include-dir
// inotify invalidation (plus optional --statx-verify).
//
// Produces byte-identical .o and .d outputs compared to cold buster-cc while keeping strict 0C binaries
// (buster-cc, buster-opt, buster-cxx) untouched (+0 B via #if BUSTER_WF_DAEMON).

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef BUSTER_WF_DAEMON
#define BUSTER_WF_DAEMON 1
#endif
#ifndef BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_ENABLE_TRACE 0
#endif

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include <buster/compiler/unit.c>
#define BUSTER_WF_CC_TOOL "buster-cc"
#include <buster/compiler/cli.c>
#pragma clang diagnostic pop
#include <buster/compiler/daemon_wire.h>
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/cpu.c>
#pragma clang attribute pop

#include <signal.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>

#define BUSTER_WF_DAEMON_DEFAULT_SLOTS 4
#define BUSTER_WF_DAEMON_DEFAULT_RSS_MB 512
#define BUSTER_WF_DAEMON_MIN_RSS_MB 16
#define BUSTER_WF_DAEMON_EPOLL_EVENTS 32
#define BUSTER_WF_DAEMON_TAG_LISTEN UINT64_C(0)
#define BUSTER_WF_DAEMON_TAG_WATCH_BASE UINT64_C(0x10000000)
#define BUSTER_WF_DAEMON_TAG_CLIENT_BASE UINT64_C(0x20000000)

static volatile sig_atomic_t wf_daemon_sig_stop;

static void wf_daemon_on_signal(int sig)
{
    BUSTER_UNUSED(sig);
    wf_daemon_sig_stop = 1;
}

typedef struct WfDaemonKey WfDaemonKey;
struct WfDaemonKey
{
    uint64_t hash;
    uint64_t cwd_dev;
    uint64_t cwd_ino;
    uint32_t cwd_len;
    uint32_t sde_len;
    uint32_t tz_len;
    uint32_t dir_count;
    uint32_t define_count;
    uint32_t undef_count;
    uint32_t include_count;
    uint32_t tile_target;
    bool has_sde;
    bool has_tz;
    bool nostdinc;
    bool strict_ansi;
    bool inhibit_warnings;
    bool freestanding;
    bool pthread;
    bool target_cx16;
    bool dep_track;
    bool dep_user_only;
    bool demand;
    uint8_t c_std;
    uint8_t allowed_conversions;
    uint8_t diag_pedantic;
    int8_t cx16_override;
    uint8_t dir_kinds[BUSTER_WF_MAX_INC_DIRS];
    char* storage;
    uint32_t storage_len;
    const char* cwd;
    const char* sde;
    const char* tz;
    const char* march;
    const char* dirs[BUSTER_WF_MAX_INC_DIRS];
    const char* defines[BUSTER_WF_MAX_CLI_DEFS];
    const char* undefs[BUSTER_WF_CLI_MAX_UNDEFS];
    const char* includes[BUSTER_WF_CLI_MAX_INCLUDES];
};

typedef struct WfDaemonSlot WfDaemonSlot;
struct WfDaemonSlot
{
    WfEngine eng;
    WfDaemonWatch watch;
    WfDaemonKey key;
    uint64_t last_used;
    bool initialized;
    bool has_key;
    bool watch_in_epoll;
};

typedef struct WfDaemonStats WfDaemonStats;
struct WfDaemonStats
{
    uint64_t requests;
    uint64_t hits;
    uint64_t misses;
    uint64_t watch_flushes;
    uint64_t bloom_clears;
    uint64_t rss_evictions;
    uint64_t declined;
};

typedef struct WfDaemonClientCtx WfDaemonClientCtx;
struct WfDaemonClientCtx
{
    const char* strings[WF_DAEMON_CLIENT_STRINGS];
    uint32_t lens[WF_DAEMON_CLIENT_STRINGS];
    uint32_t flags;
    uint32_t mask;
    uint64_t device;
    uint64_t inode;
};

typedef struct WfDaemon WfDaemon;
struct WfDaemon
{
    const char* socket_path;
    int listen_fd;
    int epoll_fd;
    int err_fd;
    int out_fd;
    int orig_stderr;
    int orig_stdout;
    int orig_cwd_fd;
    int statm_fd;
    mode_t orig_umask;
    uint64_t page_size;
    uint64_t rss_cap_bytes;
    uint64_t lru_clock;
    uint32_t max_slots;
    bool statx_verify;
    bool stop_requested;
    WfDaemonSlot* slots;
    int client_fds[BUSTER_WF_DAEMON_MAX_CLIENTS];
    uint32_t client_count;
    uint8_t* wire_buf;
    size_t wire_cap;
    uint8_t* capture_buf;
    size_t capture_cap;
    char cur_cwd[BUSTER_WF_WATCH_PATH_MAX];
    uint64_t cur_cwd_dev;
    uint64_t cur_cwd_ino;
    bool cur_cwd_valid;
    char cur_tz[512];
    bool cur_tz_set;
    bool cur_tz_valid;
    WfDaemonStats stats;
};

static bool wf_daemon_parse_u32(const char* text, uint32_t* out)
{
    uint64_t val = 0;
    bool ok = text != NULL && text[0] != '\0';
    for (const char* p = text; ok && *p != '\0'; p += 1)
    {
        ok = *p >= '0' && *p <= '9';
        val = val * 10 + (uint64_t)(*p - '0');
        ok = ok && val <= UINT32_MAX;
    }
    if (ok)
    {
        *out = (uint32_t)val;
    }
    return ok;
}

static bool wf_daemon_read_exact(int fd, void* dst, size_t len)
{
    uint8_t* out = (uint8_t*)dst;
    size_t got = 0;
    bool ok = true;
    while (ok && got < len)
    {
        const long n = wf_sys_read_raw(fd, out + got, len - got);
        if (n > 0)
        {
            got += (size_t)n;
        }
        else if (n != -EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool wf_daemon_write_exact(int fd, const void* src, size_t len, bool is_socket)
{
    const uint8_t* in = (const uint8_t*)src;
    size_t sent = 0;
    bool ok = true;
    while (ok && sent < len)
    {
        const ssize_t n = is_socket ? send(fd, in + sent, len - sent, MSG_NOSIGNAL)
                                    : (ssize_t)wf_sys_write_raw(fd, in + sent, len - sent);
        if (n > 0)
        {
            sent += (size_t)n;
        }
        else if (is_socket ? (n == 0 || errno != EINTR) : (n != -EINTR))
        {
            ok = false;
        }
    }
    return ok;
}

static bool wf_daemon_wire_take(uint8_t* payload, size_t bytes, size_t* cursor, const char** out_ptr, uint32_t* out_len)
{
    uint32_t length = 0;
    bool ok = *cursor + sizeof(length) <= bytes;
    if (ok)
    {
        memcpy(&length, payload + *cursor, sizeof(length));
        const size_t begin = *cursor + sizeof(length);
        ok = begin + (size_t)length + 1 <= bytes && payload[begin + length] == 0;
        if (ok)
        {
            *out_ptr = (const char*)(payload + begin);
            if (out_len != NULL)
            {
                *out_len = length;
            }
            *cursor = begin + length + 1;
        }
    }
    return ok;
}

static bool wf_daemon_ensure_buf(uint8_t** buf, size_t* cap, size_t need)
{
    bool ok = need <= *cap;
    if (!ok)
    {
        size_t next_cap = *cap != 0 ? *cap : 65536;
        while (next_cap < need)
        {
            next_cap *= 2;
        }
        uint8_t* const grown = (uint8_t*)realloc(*buf, next_cap);
        if (grown != NULL)
        {
            *buf = grown;
            *cap = next_cap;
            ok = true;
        }
    }
    return ok;
}

static uint64_t wf_daemon_hash_u64(uint64_t h, uint64_t v)
{
    h ^= v;
    h *= UINT64_C(1099511628211);
    return h;
}

static uint64_t wf_daemon_hash_str(uint64_t h, const char* s)
{
    if (s != NULL)
    {
        for (const uint8_t* p = (const uint8_t*)s; *p != 0; p += 1)
        {
            h ^= (uint64_t)*p;
            h *= UINT64_C(1099511628211);
        }
    }
    return wf_daemon_hash_u64(h, UINT64_C(0xff));
}

static void wf_daemon_key_destroy(WfDaemonKey* key)
{
    free(key->storage);
    memset(key, 0, sizeof(*key));
}

static bool wf_daemon_key_build(WfDaemonKey* out, const WfDaemonClientCtx* client, const WfCli* cli,
                                bool dep_track, uint32_t tile_target, bool demand)
{
    memset(out, 0, sizeof(*out));
    const char* const cwd = client->strings[WF_DAEMON_CLIENT_DIRECTORY];
    const char* const sde = client->strings[WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH];
    const char* const tz = client->strings[WF_DAEMON_CLIENT_TZ];
    const bool has_sde = (client->flags & BUSTER_WF_DAEMON_FLAG_HAS_SDE) != 0;
    const bool has_tz = (client->flags & BUSTER_WF_DAEMON_FLAG_HAS_TZ) != 0;
    const char* const march = cli->march != NULL ? cli->march : "";

    size_t total = (size_t)client->lens[WF_DAEMON_CLIENT_DIRECTORY] + 1 +
                   (size_t)client->lens[WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH] + 1 +
                   (size_t)client->lens[WF_DAEMON_CLIENT_TZ] + 1 +
                   strlen(march) + 1;
    for (uint32_t i = 0; i < cli->dir_count; i += 1)
    {
        total += strlen(cli->dirs[i]) + 1;
    }
    for (uint32_t i = 0; i < cli->define_count; i += 1)
    {
        total += strlen(cli->defines[i]) + 1;
    }
    for (uint32_t i = 0; i < cli->undef_count; i += 1)
    {
        total += strlen(cli->undefs[i]) + 1;
    }
    for (uint32_t i = 0; i < cli->include_count; i += 1)
    {
        total += strlen(cli->includes[i]) + 1;
    }

    char* const storage = (char*)malloc(total);
    bool ok = storage != NULL;
    if (ok)
    {
        size_t pos = 0;
        out->storage = storage;
        out->storage_len = (uint32_t)total;
        out->cwd_dev = client->device;
        out->cwd_ino = client->inode;
        out->cwd_len = client->lens[WF_DAEMON_CLIENT_DIRECTORY];
        out->sde_len = client->lens[WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH];
        out->tz_len = client->lens[WF_DAEMON_CLIENT_TZ];
        out->has_sde = has_sde;
        out->has_tz = has_tz;
        out->nostdinc = cli->nostdinc;
        out->c_std = wf_c_std_effective(cli->c_std);
        out->strict_ansi = cli->strict_ansi;
        out->allowed_conversions = cli->allowed_conversions;
        out->inhibit_warnings = cli->inhibit_warnings;
        out->freestanding = cli->freestanding;
        out->pthread = cli->pthread;
        out->target_cx16 = cli->cx16_override != 0 ? (cli->cx16_override > 0) : cli->arch_cx16;
        out->cx16_override = cli->cx16_override;
        out->diag_pedantic = cli->diag_pedantic;
        out->dep_track = dep_track;
        out->dep_user_only = cli->dep_user_only;
        out->tile_target = tile_target;
        out->demand = demand;
        out->dir_count = cli->dir_count;
        out->define_count = cli->define_count;
        out->undef_count = cli->undef_count;
        out->include_count = cli->include_count;

        out->cwd = storage + pos;
        memcpy(storage + pos, cwd, (size_t)out->cwd_len + 1);
        pos += (size_t)out->cwd_len + 1;

        out->sde = storage + pos;
        memcpy(storage + pos, sde, (size_t)out->sde_len + 1);
        pos += (size_t)out->sde_len + 1;

        out->tz = storage + pos;
        memcpy(storage + pos, tz, (size_t)out->tz_len + 1);
        pos += (size_t)out->tz_len + 1;

        const size_t mlen = strlen(march);
        out->march = cli->march != NULL ? (storage + pos) : NULL;
        memcpy(storage + pos, march, mlen + 1);
        pos += mlen + 1;

        uint64_t h = UINT64_C(1469598103934665603);
        h = wf_daemon_hash_u64(h, out->cwd_dev);
        h = wf_daemon_hash_u64(h, out->cwd_ino);
        h = wf_daemon_hash_str(h, out->cwd);
        h = wf_daemon_hash_u64(h, (uint64_t)has_sde | ((uint64_t)has_tz << 1) | ((uint64_t)out->nostdinc << 2) |
                                      ((uint64_t)out->strict_ansi << 3) | ((uint64_t)out->inhibit_warnings << 4) |
                                      ((uint64_t)out->freestanding << 5) | ((uint64_t)out->pthread << 6) |
                                      ((uint64_t)out->target_cx16 << 7) | ((uint64_t)out->dep_track << 8) |
                                      ((uint64_t)out->dep_user_only << 9) | ((uint64_t)out->demand << 10) |
                                      ((uint64_t)out->c_std << 16) | ((uint64_t)out->allowed_conversions << 24) |
                                      ((uint64_t)out->diag_pedantic << 32) | ((uint64_t)(uint8_t)out->cx16_override << 40));
        h = wf_daemon_hash_u64(h, out->tile_target);
        h = wf_daemon_hash_str(h, has_sde ? out->sde : NULL);
        h = wf_daemon_hash_str(h, has_tz ? out->tz : NULL);
        h = wf_daemon_hash_str(h, out->march);
        h = wf_daemon_hash_u64(h, out->dir_count);
        for (uint32_t i = 0; i < out->dir_count; i += 1)
        {
            const size_t len = strlen(cli->dirs[i]);
            out->dirs[i] = storage + pos;
            out->dir_kinds[i] = cli->dir_kinds[i];
            memcpy(storage + pos, cli->dirs[i], len + 1);
            pos += len + 1;
            h = wf_daemon_hash_u64(h, out->dir_kinds[i]);
            h = wf_daemon_hash_str(h, out->dirs[i]);
        }
        h = wf_daemon_hash_u64(h, out->define_count);
        for (uint32_t i = 0; i < out->define_count; i += 1)
        {
            const size_t len = strlen(cli->defines[i]);
            out->defines[i] = storage + pos;
            memcpy(storage + pos, cli->defines[i], len + 1);
            pos += len + 1;
            h = wf_daemon_hash_str(h, out->defines[i]);
        }
        h = wf_daemon_hash_u64(h, out->undef_count);
        for (uint32_t i = 0; i < out->undef_count; i += 1)
        {
            const size_t len = strlen(cli->undefs[i]);
            out->undefs[i] = storage + pos;
            memcpy(storage + pos, cli->undefs[i], len + 1);
            pos += len + 1;
            h = wf_daemon_hash_str(h, out->undefs[i]);
        }
        h = wf_daemon_hash_u64(h, out->include_count);
        for (uint32_t i = 0; i < out->include_count; i += 1)
        {
            const size_t len = strlen(cli->includes[i]);
            out->includes[i] = storage + pos;
            memcpy(storage + pos, cli->includes[i], len + 1);
            pos += len + 1;
            h = wf_daemon_hash_str(h, out->includes[i]);
        }
        out->hash = h;
    }
    return ok;
}

static bool wf_daemon_key_equal(const WfDaemonKey* a, const WfDaemonKey* b)
{
    bool same = a->hash == b->hash && a->cwd_dev == b->cwd_dev && a->cwd_ino == b->cwd_ino &&
                a->cwd_len == b->cwd_len && a->sde_len == b->sde_len && a->tz_len == b->tz_len &&
                a->has_sde == b->has_sde && a->has_tz == b->has_tz && a->nostdinc == b->nostdinc &&
                a->c_std == b->c_std && a->strict_ansi == b->strict_ansi &&
                a->allowed_conversions == b->allowed_conversions && a->inhibit_warnings == b->inhibit_warnings &&
                a->freestanding == b->freestanding && a->pthread == b->pthread &&
                a->target_cx16 == b->target_cx16 && a->cx16_override == b->cx16_override &&
                a->diag_pedantic == b->diag_pedantic && a->dep_track == b->dep_track &&
                a->dep_user_only == b->dep_user_only && a->tile_target == b->tile_target &&
                a->demand == b->demand && a->dir_count == b->dir_count && a->define_count == b->define_count &&
                a->undef_count == b->undef_count && a->include_count == b->include_count &&
                (a->march == NULL) == (b->march == NULL);
    if (same)
    {
        same = memcmp(a->cwd, b->cwd, a->cwd_len) == 0 &&
               (!a->has_sde || memcmp(a->sde, b->sde, a->sde_len) == 0) &&
               (!a->has_tz || memcmp(a->tz, b->tz, a->tz_len) == 0) &&
               (a->march == NULL || strcmp(a->march, b->march) == 0);
    }
    for (uint32_t i = 0; same && i < a->dir_count; i += 1)
    {
        same = a->dir_kinds[i] == b->dir_kinds[i] && strcmp(a->dirs[i], b->dirs[i]) == 0;
    }
    for (uint32_t i = 0; same && i < a->define_count; i += 1)
    {
        same = strcmp(a->defines[i], b->defines[i]) == 0;
    }
    for (uint32_t i = 0; same && i < a->undef_count; i += 1)
    {
        same = strcmp(a->undefs[i], b->undefs[i]) == 0;
    }
    for (uint32_t i = 0; same && i < a->include_count; i += 1)
    {
        same = strcmp(a->includes[i], b->includes[i]) == 0;
    }
    return same;
}

static void wf_daemon_prefault_hdr_pool(WfEngine* eng)
{
    WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(eng);
    if (pool != NULL)
    {
        const uint64_t huge = eng->batch_large ? 2 * BUSTER_WF_HUGE_PAGE : BUSTER_WF_HUGE_PAGE;
        (void)madvise(pool, (size_t)huge, BUSTER_WF_MADV_POPULATE_WRITE);
    }
}

static void wf_daemon_prefault_engine(WfEngine* eng)
{
    if (eng->hot_slab.base != NULL && eng->hot_slab.size != 0)
    {
        (void)madvise(eng->hot_slab.base, (size_t)eng->hot_slab.size, MADV_HUGEPAGE);
        (void)madvise(eng->hot_slab.base, (size_t)eng->hot_slab.size, BUSTER_WF_MADV_POPULATE_WRITE);
    }
    if (eng->src_arena != NULL && eng->vfs_floor != 0)
    {
        uint8_t* const shared = eng->src_arena + BUSTER_WF_VFS_BASE(eng);
        const uint64_t shared_bytes = ((uint64_t)eng->vfs_floor + BUSTER_WF_HUGE_PAGE - 1) & ~(BUSTER_WF_HUGE_PAGE - 1);
        (void)madvise(shared, (size_t)shared_bytes, MADV_HUGEPAGE);
        (void)madvise(shared, (size_t)shared_bytes, BUSTER_WF_MADV_POPULATE_WRITE);
    }
    if (eng->elf_slab_out != NULL &&
        ((uintptr_t)eng->elf_slab_out & (BUSTER_WF_HUGE_PAGE - 1)) == 0 &&
        eng->elf_out_cap >= BUSTER_WF_HUGE_PAGE)
    {
        (void)madvise(eng->elf_slab_out, (size_t)BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
        (void)madvise(eng->elf_slab_out, (size_t)BUSTER_WF_HUGE_PAGE, BUSTER_WF_MADV_POPULATE_WRITE);
    }
    wf_daemon_prefault_hdr_pool(eng);
}

static void wf_daemon_watch_epoll_del(WfDaemon* daemon, WfDaemonSlot* slot)
{
    if (slot->watch_in_epoll && daemon->epoll_fd >= 0 && slot->watch.fd >= 0)
    {
        (void)epoll_ctl(daemon->epoll_fd, EPOLL_CTL_DEL, slot->watch.fd, NULL);
    }
    slot->watch_in_epoll = false;
}

static void wf_daemon_watch_epoll_add(WfDaemon* daemon, uint32_t slot_idx)
{
    WfDaemonSlot* const slot = &daemon->slots[slot_idx];
    if (!slot->watch_in_epoll && daemon->epoll_fd >= 0 && slot->watch.fd >= 0)
    {
        struct epoll_event ev = {
            .events = EPOLLIN,
            .data.u64 = BUSTER_WF_DAEMON_TAG_WATCH_BASE + slot_idx,
        };
        if (epoll_ctl(daemon->epoll_fd, EPOLL_CTL_ADD, slot->watch.fd, &ev) == 0)
        {
            slot->watch_in_epoll = true;
        }
        else
        {
            slot->watch.unwatched_fallback = true;
        }
    }
}

static bool wf_daemon_slot_init(WfDaemon* daemon, uint32_t slot_idx)
{
    WfDaemonSlot* const slot = &daemon->slots[slot_idx];
    memset(slot, 0, sizeof(*slot));
    slot->watch.fd = -1;
    const uint32_t init_flags = BUSTER_WF_INIT_ALREADY_ZERO | BUSTER_WF_INIT_BATCH | BUSTER_WF_INIT_BATCH_LARGE;
    bool ok = wf_engine_init_ex(&slot->eng, BUSTER_WF_SLAB_BYTES, init_flags);
    if (ok)
    {
        slot->eng.batch_mode = true;
        slot->eng.elf_direct_data = true;
        wf_daemon_prefault_engine(&slot->eng);
        ok = wf_daemon_watch_init(&slot->watch, daemon->statx_verify);
        if (ok)
        {
            slot->eng.daemon_watch = &slot->watch;
            slot->initialized = true;
            wf_daemon_watch_epoll_add(daemon, slot_idx);
        }
        else
        {
            wf_engine_destroy(&slot->eng);
        }
    }
    return ok;
}

static void wf_daemon_slot_destroy(WfDaemon* daemon, WfDaemonSlot* slot)
{
    if (slot->initialized)
    {
        wf_daemon_watch_epoll_del(daemon, slot);
        slot->eng.daemon_watch = NULL;
        wf_daemon_watch_destroy(&slot->watch);
        wf_engine_destroy(&slot->eng);
        wf_daemon_key_destroy(&slot->key);
        slot->initialized = false;
        slot->has_key = false;
    }
}

static void wf_daemon_close_per_req_dirs(WfEngine* eng)
{
    for (uint32_t i = 0; i < 8; i += 1)
    {
        if (eng->src_dir_fd[i] > 0)
        {
            (void)close(eng->src_dir_fd[i]);
            eng->src_dir_fd[i] = 0;
            eng->src_dir_len[i] = 0;
        }
        if (eng->out_dir_fd[i] > 0)
        {
            (void)close(eng->out_dir_fd[i]);
            eng->out_dir_fd[i] = 0;
            eng->out_dir_len[i] = 0;
            eng->out_dir_eexist[i] = 0;
        }
        wf_cli_dep_dir_eexist[i] = 0;
        wf_cli_dep_dir_fd_seen[i] = 0;
    }
    eng->src_dir_next = 0;
    eng->out_dir_next = 0;
    eng->out_cwd_eexist = 0;
    wf_cli_dep_cwd_eexist = 0;
}

static void wf_daemon_slot_close_search_dirs(WfEngine* eng)
{
    if (eng->pp_sys_dirs_inited)
    {
        for (uint32_t d = 0; d < eng->inc_dir_count; d += 1)
        {
            if (eng->inc_dir_fds[d] >= 0)
            {
                (void)close(eng->inc_dir_fds[d]);
            }
            eng->inc_dir_fds[d] = -2;
            eng->inc_dir_has_bloom[d] = false;
            eng->inc_dir_empty[d] = false;
            eng->inc_dir_misses[d] = 0;
            eng->inc_dir_list_at[d] = 0;
            eng->inc_dir_absent[d] = 0;
            eng->inc_dir_missed[d] = 0;
        }
        eng->pp_sys_dirs_inited = false;
    }
    if (eng->cur_dir_blooms != NULL)
    {
        for (uint32_t i = 0; i <= eng->cur_dir_mask; i += 1)
        {
            if (eng->cur_dir_blooms[i].state != 0 && eng->cur_dir_blooms[i].dfd >= 0)
            {
                (void)close(eng->cur_dir_blooms[i].dfd);
            }
        }
        memset(eng->cur_dir_blooms, 0, ((size_t)eng->cur_dir_mask + 1) * sizeof(WfCurDirBloom));
        eng->cur_dir_count = 0;
        eng->cur_dir_canon_next = 0;
        eng->cur_dir_has_dotdot = false;
    }
    wf_daemon_close_per_req_dirs(eng);
}

static void wf_daemon_slot_clear_blooms(WfEngine* eng)
{
    if (eng->pp_sys_dirs_inited)
    {
        for (uint32_t d = 0; d < eng->inc_dir_count; d += 1)
        {
            eng->inc_dir_has_bloom[d] = false;
            eng->inc_dir_misses[d] = 0;
            eng->inc_dir_absent[d] = 0;
            eng->inc_dir_missed[d] = 0;
            // Keep inc_dir_empty true for deduplicated repeated directories (inc_dir_fds[d] == -1, #6574).
            if (eng->inc_dir_fds[d] >= 0)
            {
                (void)lseek(eng->inc_dir_fds[d], 0, SEEK_SET);
                eng->inc_dir_empty[d] = false;
            }
        }
    }
    if (eng->cur_dir_blooms != NULL)
    {
        for (uint32_t i = 0; i <= eng->cur_dir_mask; i += 1)
        {
            if (eng->cur_dir_blooms[i].state == 1 || eng->cur_dir_blooms[i].state == 2)
            {
                if (eng->cur_dir_blooms[i].dfd >= 0)
                {
                    (void)lseek(eng->cur_dir_blooms[i].dfd, 0, SEEK_SET);
                }
                eng->cur_dir_blooms[i].state = 4;
                eng->cur_dir_blooms[i].misses = 0;
            }
        }
    }
}

static void wf_daemon_slot_apply_key(WfDaemonSlot* slot)
{
    WfEngine* const eng = &slot->eng;
    const WfDaemonKey* const key = &slot->key;
    eng->pp_nostdinc = key->nostdinc;
    eng->pp_c_std = key->c_std;
    eng->pp_strict_ansi = key->strict_ansi;
    eng->allowed_conversions = key->allowed_conversions;
    eng->pp_allowed = key->allowed_conversions;
    eng->pragma_pack = (uint8_t)(key->allowed_conversions << BUSTER_WF_PRAGMA_ALLOW_SHIFT);
    eng->pp_inhibit_warnings = key->inhibit_warnings;
    eng->dep_track = key->dep_track;
    eng->target_cx16 = key->target_cx16;
    eng->tu_target_mask = wf_cli_tu_target_mask_cold(key->march, key->cx16_override);
    eng->diag_pedantic = key->diag_pedantic;
    eng->tile_target = key->tile_target;
    eng->demand_off = !key->demand;

    uint32_t dir_count = 0;
    for (uint32_t kind = 0; kind < BUSTER_WF_CLI_DIR_KINDS; kind += 1)
    {
        for (uint32_t d = 0; d < key->dir_count; d += 1)
        {
            if (key->dir_kinds[d] == kind)
            {
                eng->inc_dirs[dir_count] = key->dirs[d];
                dir_count += 1;
            }
        }
    }
    eng->inc_dir_count = dir_count;
    eng->inc_quote_count = 0;
    eng->inc_isystem_count = 0;
    eng->inc_after_count = 0;
    for (uint32_t d = 0; d < key->dir_count; d += 1)
    {
        eng->inc_quote_count += key->dir_kinds[d] == BUSTER_WF_CLI_DIR_QUOTE ? 1 : 0;
        eng->inc_isystem_count += key->dir_kinds[d] == BUSTER_WF_CLI_DIR_SYSTEM ? 1 : 0;
        eng->inc_after_count += key->dir_kinds[d] == BUSTER_WF_CLI_DIR_AFTER ? 1 : 0;
    }

    uint32_t define_count = 0;
    if (key->freestanding)
    {
        eng->cli_defines[define_count] = "__STDC_HOSTED__=0";
        define_count += 1;
    }
    if (key->pthread)
    {
        eng->cli_defines[define_count] = "_REENTRANT";
        define_count += 1;
    }
    for (uint32_t i = 0; i < key->define_count; i += 1)
    {
        eng->cli_defines[define_count] = key->defines[i];
        define_count += 1;
    }
    eng->cli_define_count = define_count;
    for (uint32_t i = 0; i < key->undef_count; i += 1)
    {
        eng->cli_undefs[i] = key->undefs[i];
    }
    eng->cli_undef_count = key->undef_count;
    for (uint32_t i = 0; i < key->include_count; i += 1)
    {
        eng->cli_includes[i] = key->includes[i];
    }
    eng->cli_include_count = key->include_count;
    wf_daemon_watch_set_cwd(&slot->watch, key->cwd, key->cwd_len);
}

// Flushes VFS, header replay pool, demand index, directory caches, and watches while keeping the
// pre-faulted 2 MiB THP main arenas intact.
static void wf_daemon_slot_flush_cache(WfDaemon* daemon, uint32_t slot_idx)
{
    WfDaemonSlot* const slot = &daemon->slots[slot_idx];
    WfEngine* const eng = &slot->eng;
    wf_daemon_watch_epoll_del(daemon, slot);
    (void)wf_daemon_watch_reset(&slot->watch);
    wf_daemon_watch_epoll_add(daemon, slot_idx);
    wf_daemon_slot_close_search_dirs(eng);

    if (eng->vfs_count != 0)
    {
        eng->vfs_count = 0;
        memset(eng->vfs_cr_done, 0, sizeof(eng->vfs_cr_done));
        eng->vfs_dirty = eng->vfs_used > eng->vfs_dirty ? eng->vfs_used : eng->vfs_dirty;
        eng->vfs_used = eng->vfs_floor;
        memset(eng->vfs_ht, 0, ((size_t)eng->vfs_ht_mask + 1) * sizeof(uint16_t));
        memset(eng->vfs_ino_ht, 0, ((size_t)eng->vfs_ht_mask + 1) * sizeof(uint16_t));
    }
    eng->vfs_inc_hash = 0;
    eng->vfs_inc_print = 0;
    if (eng->hdr_pool != NULL)
    {
        (void)munmap(eng->hdr_pool->map_raw, eng->hdr_pool->map_sz);
        eng->hdr_pool = NULL;
        eng->dm = NULL;
    }
    wf_daemon_prefault_hdr_pool(eng);
    if (eng->predef_snap != NULL)
    {
        eng->predef_snap->valid = false;
    }
    eng->batch_ident_persist = false;
    wf_engine_reset_warm(eng);
}

static uint64_t wf_daemon_read_rss_bytes(const WfDaemon* daemon)
{
    uint64_t rss = 0;
    if (daemon->statm_fd >= 0)
    {
        char buf[128];
        const long n = wf_sys_pread_raw(daemon->statm_fd, buf, sizeof(buf) - 1, 0);
        if (n > 0)
        {
            buf[n] = '\0';
            const char* p = buf;
            while (*p != '\0' && *p != ' ')
            {
                p += 1;
            }
            while (*p == ' ')
            {
                p += 1;
            }
            uint64_t pages = 0;
            while (*p >= '0' && *p <= '9')
            {
                pages = pages * 10 + (uint64_t)(*p - '0');
                p += 1;
            }
            rss = pages * daemon->page_size;
        }
    }
    return rss;
}

static void wf_daemon_enforce_rss_cap(WfDaemon* daemon, uint32_t current_idx)
{
    uint64_t rss = wf_daemon_read_rss_bytes(daemon);
    bool keep_checking = rss > daemon->rss_cap_bytes;
    while (keep_checking)
    {
        uint32_t victim = UINT32_MAX;
        for (uint32_t i = 0; i < daemon->max_slots; i += 1)
        {
            const WfDaemonSlot* const s = &daemon->slots[i];
            if (i != current_idx && s->initialized &&
                (victim == UINT32_MAX || s->last_used < daemon->slots[victim].last_used))
            {
                victim = i;
            }
        }
        if (victim != UINT32_MAX)
        {
            wf_daemon_slot_destroy(daemon, &daemon->slots[victim]);
            daemon->stats.rss_evictions += 1;
            rss = wf_daemon_read_rss_bytes(daemon);
            keep_checking = rss > daemon->rss_cap_bytes;
        }
        else
        {
            // Only the current slot remains above the RSS cap: reclaim its pools/arenas cleanly.
            if (current_idx < daemon->max_slots && daemon->slots[current_idx].initialized)
            {
                wf_daemon_slot_destroy(daemon, &daemon->slots[current_idx]);
                (void)wf_daemon_slot_init(daemon, current_idx);
                daemon->stats.rss_evictions += 1;
            }
            keep_checking = false;
        }
    }
    // Also guard against a single slot's header replay pool exhausting its virtual reservation.
    if (current_idx < daemon->max_slots && daemon->slots[current_idx].initialized &&
        daemon->slots[current_idx].eng.hdr_pool != NULL)
    {
        const WfHdrReplayPool* const pool = daemon->slots[current_idx].eng.hdr_pool;
        const uint64_t pool_live = pool->arena_used + (pool->behind_used > pool->rows_at ? pool->behind_used - pool->rows_at : 0);
        const uint64_t pool_cap = daemon->rss_cap_bytes / 2;
        if (pool_live > pool_cap)
        {
            wf_daemon_slot_flush_cache(daemon, current_idx);
            if (daemon->slots[current_idx].has_key)
            {
                wf_daemon_slot_apply_key(&daemon->slots[current_idx]);
            }
            daemon->stats.rss_evictions += 1;
        }
    }
}

static bool wf_daemon_opt_takes_operand(const char* a)
{
    static const char* const exact[] = {
        "--tile-target",
        "--lanes",
        "--lane-cpus",
        "--manifest",
        "--manifest-report",
        "-o",
        "-I",
        "-D",
        "-U",
        "-MF",
        "-MT",
        "-MQ",
        "-iquote",
        "-isystem",
        "-idirafter",
        "-include",
        "-x",
    };
    bool takes = wf_cli_in_list(a, exact, (uint32_t)(sizeof(exact) / sizeof(exact[0])), false);
    for (uint32_t i = 0; !takes && i < (uint32_t)(sizeof(wf_cli_operand_rejected) / sizeof(wf_cli_operand_rejected[0])); i += 1)
    {
        const char* const name = wf_cli_operand_rejected[i];
        const size_t len = strlen(name);
        if (name[len - 1] == '=')
        {
            takes = strncmp(a, name, len - 1) == 0 && a[len - 1] == '\0';
        }
        else
        {
            takes = strcmp(a, name) == 0;
        }
    }
    return takes;
}

static bool wf_daemon_path_needs_client_fds(const char* path)
{
    return path != NULL &&
           ((path[0] == '-' && path[1] == '\0') ||
            strncmp(path, "/dev/fd/", 8) == 0 ||
            strncmp(path, "/proc/self/fd/", 14) == 0 ||
            strcmp(path, "/dev/stdin") == 0 ||
            strcmp(path, "/dev/stdout") == 0 ||
            strcmp(path, "/dev/stderr") == 0);
}

// Returns true when this request must be declined so buster-wfc executes sibling buster-cc directly
// (e.g. --wf-opt, --wf-pipe, stdin/stdout/fd paths).
static bool wf_daemon_should_decline_args(int argc, char** argv)
{
    bool decline = false;
    for (int i = 1; !decline && i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--wf-opt") == 0 || strcmp(a, "--wf-pipe") == 0 || strcmp(a, "@-") == 0 || strcmp(a, "--manifest=-") == 0 ||
            strcmp(a, "--manifest-report=-") == 0 || strcmp(a, "-o-") == 0)
        {
            decline = true;
        }
        else if ((strcmp(a, "-o") == 0 || strcmp(a, "--manifest") == 0 || strcmp(a, "--manifest-report") == 0) && i + 1 < argc)
        {
            i += 1;
            decline = wf_daemon_path_needs_client_fds(argv[i]);
        }
        else if (wf_daemon_opt_takes_operand(a) && i + 1 < argc)
        {
            i += 1;
        }
        else if (wf_daemon_path_needs_client_fds(a))
        {
            decline = true;
        }
    }
    return decline;
}

static bool wf_daemon_apply_cwd(WfDaemon* daemon, const WfDaemonClientCtx* client)
{
    const char* const cwd = client->strings[WF_DAEMON_CLIENT_DIRECTORY];
    bool ok = cwd != NULL && cwd[0] == '/';
    if (ok)
    {
        struct stat st;
        ok = stat(cwd, &st) == 0 && (uint64_t)st.st_dev == client->device && (uint64_t)st.st_ino == client->inode;
        if (ok)
        {
            const bool need_chdir = !daemon->cur_cwd_valid || daemon->cur_cwd_dev != client->device ||
                                    daemon->cur_cwd_ino != client->inode || strcmp(daemon->cur_cwd, cwd) != 0;
            if (need_chdir)
            {
                ok = chdir(cwd) == 0;
                if (ok)
                {
                    const uint32_t clen = client->lens[WF_DAEMON_CLIENT_DIRECTORY];
                    if (clen < sizeof(daemon->cur_cwd))
                    {
                        memcpy(daemon->cur_cwd, cwd, clen + 1);
                        daemon->cur_cwd_dev = client->device;
                        daemon->cur_cwd_ino = client->inode;
                        daemon->cur_cwd_valid = true;
                    }
                    else
                    {
                        daemon->cur_cwd_valid = false;
                    }
                }
            }
        }
    }
    return ok;
}

static void wf_daemon_apply_tz(WfDaemon* daemon, const WfDaemonClientCtx* client)
{
    const bool want_set = (client->flags & BUSTER_WF_DAEMON_FLAG_HAS_TZ) != 0;
    const char* const want_tz = client->strings[WF_DAEMON_CLIENT_TZ];
    const bool same = daemon->cur_tz_valid && daemon->cur_tz_set == want_set &&
                      (!want_set || strcmp(daemon->cur_tz, want_tz) == 0);
    if (!same)
    {
        if (want_set)
        {
            (void)setenv("TZ", want_tz, 1);
        }
        else
        {
            (void)unsetenv("TZ");
        }
        tzset();
        daemon->cur_tz_set = want_set;
        const uint32_t tlen = client->lens[WF_DAEMON_CLIENT_TZ];
        if (!want_set)
        {
            daemon->cur_tz[0] = '\0';
            daemon->cur_tz_valid = true;
        }
        else if (tlen < sizeof(daemon->cur_tz))
        {
            memcpy(daemon->cur_tz, want_tz, tlen + 1);
            daemon->cur_tz_valid = true;
        }
        else
        {
            daemon->cur_tz_valid = false;
        }
    }
}

static uint32_t wf_daemon_acquire_slot(WfDaemon* daemon, const WfDaemonKey* key, bool* out_hit)
{
    uint32_t chosen = UINT32_MAX;
    *out_hit = false;

    for (uint32_t i = 0; i < daemon->max_slots && chosen == UINT32_MAX; i += 1)
    {
        WfDaemonSlot* const s = &daemon->slots[i];
        if (s->initialized && s->has_key && wf_daemon_key_equal(&s->key, key))
        {
            chosen = i;
            *out_hit = true;
        }
    }

    if (chosen == UINT32_MAX)
    {
        // Prefer an already-initialized pre-warmed standby slot (e.g. Slot 0 at startup).
        for (uint32_t i = 0; i < daemon->max_slots && chosen == UINT32_MAX; i += 1)
        {
            if (daemon->slots[i].initialized && !daemon->slots[i].has_key)
            {
                chosen = i;
            }
        }
    }

    if (chosen == UINT32_MAX)
    {
        // Otherwise initialize a free slot up to max_slots.
        for (uint32_t i = 0; i < daemon->max_slots && chosen == UINT32_MAX; i += 1)
        {
            if (!daemon->slots[i].initialized && wf_daemon_slot_init(daemon, i))
            {
                chosen = i;
            }
        }
    }

    if (chosen == UINT32_MAX)
    {
        // Evict the least-recently-used slot, reusing its pre-faulted 2 MiB THP arenas.
        for (uint32_t i = 0; i < daemon->max_slots; i += 1)
        {
            if (daemon->slots[i].initialized &&
                (chosen == UINT32_MAX || daemon->slots[i].last_used < daemon->slots[chosen].last_used))
            {
                chosen = i;
            }
        }
    }
    return chosen;
}

static int wf_daemon_execute_compile(WfDaemon* daemon, const WfDaemonClientCtx* client, int argc, char** argv, bool* declined)
{
    int result = 1;
    *declined = false;
    daemon->stats.requests += 1;

    if (wf_daemon_should_decline_args(argc, argv) || !wf_daemon_apply_cwd(daemon, client))
    {
        *declined = true;
        daemon->stats.declined += 1;
    }
    else
    {
        WfCli cli = { 0 };
        cli.tool = "buster-cc";
        uint32_t tile_target = 0;
        bool demand = true;
        bool demand_stats = false;

        for (int i = 1; i < argc; i += 1)
        {
            const char* const a = argv[i];
            if (wf_cli_is(a, "--tile-target") && i + 1 < argc)
            {
                tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
            }
            else if (wf_cli_is(a, "--no-demand"))
            {
                demand = false;
            }
            else if (wf_cli_is(a, "--demand-stats"))
            {
                demand_stats = true;
            }
            else if ((wf_cli_is(a, "--lanes") || wf_cli_is(a, "--lane-cpus")) && i + 1 < argc)
            {
                i += 1;
            }
            else
            {
                wf_cli_take(&cli, argc, argv, &i);
            }
        }

        if (!wf_cli_check(&cli))
        {
            fprintf(stderr, "usage: buster-cc [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] -c input.c [-o output.o] [@manifest]\n");
            result = 1;
        }
        else
        {
            WfManifest manifest = { 0 };
            bool manifest_loaded = false;
            bool inputs_ok = true;
            if (cli.manifest_path != NULL)
            {
                manifest_loaded = wf_manifest_load(&cli, &manifest);
                inputs_ok = manifest_loaded;
            }
            else
            {
                for (uint32_t fi = 0; inputs_ok && fi < cli.in_count; fi += 1)
                {
                    if (wf_path_is_special_input(cli.in_files[fi]))
                    {
                        *declined = true;
                        daemon->stats.declined += 1;
                        inputs_ok = false;
                    }
                }
            }

            if (inputs_ok)
            {
                const bool dep_track = cli.dep_write || (manifest_loaded && manifest.any_dep);
                WfDaemonKey req_key = { 0 };
                if (!wf_daemon_key_build(&req_key, client, &cli, dep_track, tile_target, demand))
                {
                    *declined = true;
                    daemon->stats.declined += 1;
                }
                else
                {
                    bool is_hit = false;
                    const uint32_t slot_idx = wf_daemon_acquire_slot(daemon, &req_key, &is_hit);
                    if (slot_idx == UINT32_MAX)
                    {
                        wf_daemon_key_destroy(&req_key);
                        *declined = true;
                        daemon->stats.declined += 1;
                    }
                    else
                    {
                        WfDaemonSlot* const slot = &daemon->slots[slot_idx];
                        WfEngine* const eng = &slot->eng;
                        daemon->lru_clock += 1;
                        slot->last_used = daemon->lru_clock;

                        if (is_hit)
                        {
                            daemon->stats.hits += 1;
                            wf_daemon_key_destroy(&req_key);
                            wf_daemon_watch_drain(&slot->watch);
                            if (daemon->statx_verify)
                            {
                                wf_daemon_watch_verify_statx(&slot->watch);
                            }
                            if (slot->watch.full_dirty)
                            {
                                daemon->stats.watch_flushes += 1;
                                wf_daemon_slot_flush_cache(daemon, slot_idx);
                                wf_daemon_slot_apply_key(slot);
                            }
                            else
                            {
                                if (slot->watch.dir_bloom_dirty)
                                {
                                    daemon->stats.bloom_clears += 1;
                                    wf_daemon_slot_clear_blooms(eng);
                                    slot->watch.dir_bloom_dirty = false;
                                }
                                wf_engine_reset_warm(eng);
                            }
                        }
                        else
                        {
                            daemon->stats.misses += 1;
                            wf_daemon_slot_flush_cache(daemon, slot_idx);
                            wf_daemon_key_destroy(&slot->key);
                            slot->key = req_key;
                            slot->has_key = true;
                            wf_daemon_slot_apply_key(slot);
                        }

                        // Construct per-request envp (SOURCE_DATE_EPOCH) and apply client TZ + umask.
                        char sde_entry[256];
                        char* req_envp[2] = { NULL, NULL };
                        if ((client->flags & BUSTER_WF_DAEMON_FLAG_HAS_SDE) != 0)
                        {
                            const int n = snprintf(sde_entry, sizeof(sde_entry), "SOURCE_DATE_EPOCH=%s", client->strings[WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH]);
                            if (n > 0 && (size_t)n < sizeof(sde_entry))
                            {
                                req_envp[0] = sde_entry;
                            }
                        }
                        eng->envp = req_envp;
                        eng->batch_mode = true;
                        eng->elf_direct_data = true;
                        eng->in_files = cli.in_files;
                        eng->in_file_count = cli.in_count;
                        eng->in_doubt = cli.in_count > 1 ? BUSTER_WF_IN_NAMES_UNREAD | BUSTER_WF_IN_LINKS_UNKNOWN : BUSTER_WF_IN_NAMES_UNREAD;
                        wf_daemon_apply_tz(daemon, client);
                        (void)umask((mode_t)client->mask);

                        result = 0;
                        if (manifest_loaded)
                        {
                            if (!wf_manifest_run(eng, &cli, &manifest))
                            {
                                result = 1;
                            }
                        }
                        else
                        {
                            char obuf[1024];
                            for (uint32_t fi = 0; result == 0 && fi < cli.in_count; fi += 1)
                            {
                                if (fi != 0)
                                {
                                    wf_engine_reset_warm(eng);
                                }
                                const char* dst_o = cli.out_path;
                                if (dst_o == NULL)
                                {
                                    const char* const slash = strrchr(cli.in_files[fi], '/');
                                    const char* const base = slash != NULL ? slash + 1 : cli.in_files[fi];
                                    size_t blen = strlen(base);
                                    if (blen >= 2 && base[blen - 2] == '.' && base[blen - 1] == 'c')
                                    {
                                        blen -= 2;
                                    }
                                    (void)wf_str_put(obuf, (uint32_t)sizeof(obuf),
                                                     wf_str_put(obuf, (uint32_t)sizeof(obuf), 0, base, (uint32_t)blen),
                                                     ".o", 2);
                                    dst_o = obuf;
                                }
                                const bool built = wf_compile_unit(eng, cli.in_files[fi], false);
                                wf_cli_publish_warnings(eng, cli.in_files[fi], NULL);
                                if (!built || (cli.dep_write && !wf_cli_write_depfile(&cli, eng, cli.in_files[fi], dst_o)) ||
                                    !wf_write_elf_file(eng, dst_o))
                                {
                                    if (eng->elf_map != NULL)
                                    {
                                        wf_elf_map_abort_cold(eng, true);
                                    }
                                    wf_cli_remove_failed_unit(&cli, dst_o);
                                    wf_cli_report_failure(eng, cli.in_files[fi], eng->fail_reason, NULL);
                                    result = 1;
                                }
                            }
                        }

                        if (result == 0 && demand_stats)
                        {
                            wf_dm_report_cold(eng->dm);
                        }

                        (void)umask(daemon->orig_umask);
                        wf_unmap_source(eng);
                        if (eng->in_ids != NULL)
                        {
                            (void)munmap(eng->in_ids, ((size_t)eng->in_file_count + 7) / 8 * sizeof(__m512i));
                            eng->in_ids = NULL;
                        }
                        eng->in_files = NULL;
                        eng->in_file_count = 0;
                        eng->in_doubt = 0;
                        eng->envp = NULL;
                        wf_daemon_close_per_req_dirs(eng);
                        wf_daemon_enforce_rss_cap(daemon, slot_idx);
                    }
                }
            }
            if (manifest_loaded)
            {
                wf_manifest_destroy(&manifest);
            }
        }
    }
    return result;
}

static uint32_t wf_daemon_drain_memfd(WfDaemon* daemon, int fd, size_t offset)
{
    uint32_t got = 0;
    if (fd >= 0)
    {
        const off_t end = lseek(fd, 0, SEEK_END);
        if (end > 0)
        {
            const uint64_t capped = (uint64_t)end > BUSTER_WF_DAEMON_MAX_PAYLOAD ? BUSTER_WF_DAEMON_MAX_PAYLOAD : (uint64_t)end;
            if (wf_daemon_ensure_buf(&daemon->capture_buf, &daemon->capture_cap, offset + (size_t)capped))
            {
                const long n = wf_sys_pread_raw(fd, daemon->capture_buf + offset, (size_t)capped, 0);
                got = n > 0 ? (uint32_t)n : 0;
            }
            (void)ftruncate(fd, 0);
            (void)lseek(fd, 0, SEEK_SET);
        }
    }
    return got;
}

// Processes one framed request on CLIENT_FD. Returns true if the connection should stay open (keepalive).
static bool wf_daemon_service_one(WfDaemon* daemon, int client_fd)
{
    bool keep_open = false;
    WfDaemonWireRequest req = { 0 };
    if (wf_daemon_read_exact(client_fd, &req, sizeof(req)) &&
        req.magic == BUSTER_WF_DAEMON_MAGIC &&
        req.payload_bytes <= BUSTER_WF_DAEMON_MAX_PAYLOAD &&
        req.argc <= BUSTER_WF_DAEMON_MAX_ARGC)
    {
        const bool want_close = (req.flags & BUSTER_WF_DAEMON_FLAG_CLOSE) != 0;
        bool payload_ok = true;
        if (req.payload_bytes != 0)
        {
            payload_ok = wf_daemon_ensure_buf(&daemon->wire_buf, &daemon->wire_cap, req.payload_bytes) &&
                         wf_daemon_read_exact(client_fd, daemon->wire_buf, req.payload_bytes);
        }
        if (payload_ok)
        {
            if (req.kind == WF_DAEMON_REQ_PING)
            {
                const WfDaemonWireResponse resp = {
                    .magic = BUSTER_WF_DAEMON_MAGIC,
                    .exit_code = 0,
                    .stdout_bytes = 0,
                    .stderr_bytes = 0,
                };
                keep_open = wf_daemon_write_exact(client_fd, &resp, sizeof(resp), true) && !want_close;
            }
            else if (req.kind == WF_DAEMON_REQ_STOP)
            {
                daemon->stop_requested = true;
                const WfDaemonWireResponse resp = {
                    .magic = BUSTER_WF_DAEMON_MAGIC,
                    .exit_code = 0,
                    .stdout_bytes = 0,
                    .stderr_bytes = 0,
                };
                (void)wf_daemon_write_exact(client_fd, &resp, sizeof(resp), true);
            }
            else if (req.kind == WF_DAEMON_REQ_STATS)
            {
                uint32_t active = 0;
                for (uint32_t i = 0; i < daemon->max_slots; i += 1)
                {
                    if (daemon->slots[i].initialized && daemon->slots[i].has_key)
                    {
                        active += 1;
                    }
                }
                char stats_buf[512];
                const int slen = snprintf(
                    stats_buf, sizeof(stats_buf),
                    "requests=%llu hits=%llu misses=%llu watch_flushes=%llu bloom_clears=%llu rss_evictions=%llu declined=%llu active_slots=%u rss_bytes=%llu\n",
                    (unsigned long long)daemon->stats.requests, (unsigned long long)daemon->stats.hits,
                    (unsigned long long)daemon->stats.misses, (unsigned long long)daemon->stats.watch_flushes,
                    (unsigned long long)daemon->stats.bloom_clears, (unsigned long long)daemon->stats.rss_evictions,
                    (unsigned long long)daemon->stats.declined, active,
                    (unsigned long long)wf_daemon_read_rss_bytes(daemon));
                const uint32_t out_n = slen > 0 && (size_t)slen < sizeof(stats_buf) ? (uint32_t)slen : 0;
                const WfDaemonWireResponse resp = {
                    .magic = BUSTER_WF_DAEMON_MAGIC,
                    .exit_code = 0,
                    .stdout_bytes = out_n,
                    .stderr_bytes = 0,
                };
                bool sent = wf_daemon_write_exact(client_fd, &resp, sizeof(resp), true);
                if (sent && out_n != 0)
                {
                    sent = wf_daemon_write_exact(client_fd, stats_buf, out_n, true);
                }
                keep_open = sent && !want_close;
            }
            else if (req.kind == WF_DAEMON_REQ_COMPILE)
            {
                char** const argv = (char**)malloc(((size_t)req.argc + 2) * sizeof(char*));
                if (argv != NULL)
                {
                    size_t cursor = 0;
                    bool parse_ok = true;
                    WfDaemonClientCtx client = {
                        .flags = req.flags,
                        .mask = req.mask,
                        .device = req.device,
                        .inode = req.inode,
                    };
                    for (uint32_t s = 0; parse_ok && s < WF_DAEMON_CLIENT_STRINGS; s += 1)
                    {
                        parse_ok = wf_daemon_wire_take(daemon->wire_buf, req.payload_bytes, &cursor, &client.strings[s], &client.lens[s]);
                    }
                    argv[0] = (char*)"buster-cc";
                    for (uint32_t i = 0; parse_ok && i < req.argc; i += 1)
                    {
                        const char* arg_ptr = NULL;
                        parse_ok = wf_daemon_wire_take(daemon->wire_buf, req.payload_bytes, &cursor, &arg_ptr, NULL);
                        argv[i + 1] = (char*)(uintptr_t)arg_ptr;
                    }
                    argv[req.argc + 1] = NULL;

                    if (parse_ok)
                    {
                        bool declined = false;
                        const int exit_code = wf_daemon_execute_compile(daemon, &client, (int)req.argc + 1, argv, &declined);
                        (void)fflush(stdout);
                        (void)fflush(stderr);
                        const uint32_t out_len = wf_daemon_drain_memfd(daemon, daemon->out_fd, 0);
                        const uint32_t err_len = wf_daemon_drain_memfd(daemon, daemon->err_fd, out_len);
                        if (!declined)
                        {
                            const WfDaemonWireResponse resp = {
                                .magic = BUSTER_WF_DAEMON_MAGIC,
                                .exit_code = exit_code,
                                .stdout_bytes = out_len,
                                .stderr_bytes = err_len,
                            };
                            bool sent = wf_daemon_write_exact(client_fd, &resp, sizeof(resp), true);
                            if (sent && out_len != 0)
                            {
                                sent = wf_daemon_write_exact(client_fd, daemon->capture_buf, out_len, true);
                            }
                            if (sent && err_len != 0)
                            {
                                sent = wf_daemon_write_exact(client_fd, daemon->capture_buf + out_len, err_len, true);
                            }
                            keep_open = sent && !want_close;
                        }
                    }
                    free(argv);
                }
            }
        }
    }
    return keep_open;
}

static void wf_daemon_client_remove(WfDaemon* daemon, uint32_t idx)
{
    if (idx < BUSTER_WF_DAEMON_MAX_CLIENTS && daemon->client_fds[idx] >= 0)
    {
        const int fd = daemon->client_fds[idx];
        if (daemon->epoll_fd >= 0)
        {
            (void)epoll_ctl(daemon->epoll_fd, EPOLL_CTL_DEL, fd, NULL);
        }
        (void)close(fd);
        daemon->client_fds[idx] = -1;
        if (daemon->client_count != 0)
        {
            daemon->client_count -= 1;
        }
    }
}

static uint32_t wf_daemon_client_find_free(const WfDaemon* daemon)
{
    uint32_t slot = BUSTER_WF_DAEMON_MAX_CLIENTS;
    for (uint32_t i = 0; i < BUSTER_WF_DAEMON_MAX_CLIENTS && slot == BUSTER_WF_DAEMON_MAX_CLIENTS; i += 1)
    {
        if (daemon->client_fds[i] < 0)
        {
            slot = i;
        }
    }
    return slot;
}

static void wf_daemon_accept_pending(WfDaemon* daemon)
{
    for (;;)
    {
        const int cfd = accept4(daemon->listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            break;
        }
        const struct timeval tv = {
            .tv_sec = 10,
            .tv_usec = 0,
        };
        (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        // Fast path: if the request header is already queued (e.g. single-shot buster-wfc), service immediately
        // without an extra epoll_ctl round trip; keepalive clients register into epoll afterward.
        WfDaemonWireRequest peek_req = { 0 };
        bool keep_open = true;
        const ssize_t peeked = recv(cfd, &peek_req, sizeof(peek_req), MSG_DONTWAIT | MSG_PEEK);
        if (peeked == (ssize_t)sizeof(peek_req))
        {
            keep_open = wf_daemon_service_one(daemon, cfd) && !daemon->stop_requested && !wf_daemon_sig_stop;
        }
        const uint32_t idx = keep_open ? wf_daemon_client_find_free(daemon) : BUSTER_WF_DAEMON_MAX_CLIENTS;
        if (idx < BUSTER_WF_DAEMON_MAX_CLIENTS)
        {
            struct epoll_event ev = {
                .events = EPOLLIN,
                .data.u64 = BUSTER_WF_DAEMON_TAG_CLIENT_BASE + idx,
            };
            if (epoll_ctl(daemon->epoll_fd, EPOLL_CTL_ADD, cfd, &ev) == 0)
            {
                daemon->client_fds[idx] = cfd;
                daemon->client_count += 1;
            }
            else
            {
                (void)close(cfd);
            }
        }
        else
        {
            (void)close(cfd);
        }
        if (daemon->stop_requested || wf_daemon_sig_stop)
        {
            break;
        }
    }
}

static int wf_daemon_bind_socket(const char* socket_path)
{
    int lfd = -1;
    if (socket_path != NULL && socket_path[0] != '\0')
    {
        const size_t len = strlen(socket_path);
        const bool is_abstract = socket_path[0] == '@';
        struct sockaddr_un addr = { 0 };
        const bool fits = is_abstract ? (len > 1 && len <= sizeof(addr.sun_path)) : (len < sizeof(addr.sun_path));
        if (fits)
        {
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = AF_UNIX;
                socklen_t alen = 0;
                if (is_abstract)
                {
                    addr.sun_path[0] = '\0';
                    memcpy(addr.sun_path + 1, socket_path + 1, len - 1);
                    alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
                }
                else
                {
                    (void)unlink(socket_path);
                    memcpy(addr.sun_path, socket_path, len + 1);
                    alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
                }
                if (bind(fd, (const struct sockaddr*)&addr, alen) == 0 && listen(fd, 128) == 0)
                {
                    lfd = fd;
                }
                else
                {
                    (void)close(fd);
                }
            }
        }
    }
    return lfd;
}

static void wf_daemon_serve_loop(WfDaemon* daemon)
{
    if (daemon->err_fd >= 0)
    {
        (void)dup2(daemon->err_fd, STDERR_FILENO);
    }
    if (daemon->out_fd >= 0)
    {
        (void)dup2(daemon->out_fd, STDOUT_FILENO);
    }

    struct epoll_event events[BUSTER_WF_DAEMON_EPOLL_EVENTS];
    while (!daemon->stop_requested && !wf_daemon_sig_stop)
    {
        // Strictly blocking epoll_wait: zero user-space busy spinning (no --spin-us).
        const int n = epoll_wait(daemon->epoll_fd, events, BUSTER_WF_DAEMON_EPOLL_EVENTS, -1);
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            break;
        }
        // Pass 1: drain all pending inotify events before servicing any compile request.
        for (int i = 0; i < n; i += 1)
        {
            const uint64_t tag = events[i].data.u64;
            if (tag >= BUSTER_WF_DAEMON_TAG_WATCH_BASE && tag < BUSTER_WF_DAEMON_TAG_CLIENT_BASE)
            {
                const uint32_t sidx = (uint32_t)(tag - BUSTER_WF_DAEMON_TAG_WATCH_BASE);
                if (sidx < daemon->max_slots && daemon->slots[sidx].initialized)
                {
                    wf_daemon_watch_drain(&daemon->slots[sidx].watch);
                }
            }
        }
        // Pass 2: accept incoming connections (and fast-path already-queued single-shot requests).
        for (int i = 0; i < n && !daemon->stop_requested && !wf_daemon_sig_stop; i += 1)
        {
            if (events[i].data.u64 == BUSTER_WF_DAEMON_TAG_LISTEN)
            {
                wf_daemon_accept_pending(daemon);
            }
        }
        // Pass 3: service readable keepalive clients.
        for (int i = 0; i < n && !daemon->stop_requested && !wf_daemon_sig_stop; i += 1)
        {
            const uint64_t tag = events[i].data.u64;
            if (tag >= BUSTER_WF_DAEMON_TAG_CLIENT_BASE)
            {
                const uint32_t cidx = (uint32_t)(tag - BUSTER_WF_DAEMON_TAG_CLIENT_BASE);
                if (cidx < BUSTER_WF_DAEMON_MAX_CLIENTS && daemon->client_fds[cidx] >= 0)
                {
                    const int cfd = daemon->client_fds[cidx];
                    if ((events[i].events & (EPOLLERR | EPOLLHUP)) != 0 && (events[i].events & EPOLLIN) == 0)
                    {
                        wf_daemon_client_remove(daemon, cidx);
                    }
                    else if (!wf_daemon_service_one(daemon, cfd))
                    {
                        wf_daemon_client_remove(daemon, cidx);
                    }
                }
            }
        }
    }

    (void)fflush(stdout);
    (void)fflush(stderr);
    if (daemon->orig_stderr >= 0)
    {
        (void)dup2(daemon->orig_stderr, STDERR_FILENO);
    }
    if (daemon->orig_stdout >= 0)
    {
        (void)dup2(daemon->orig_stdout, STDOUT_FILENO);
    }
}

static int wf_wfd_main(int argc, char** argv)
{
    int result = 1;
    const char* socket_path = getenv("BUSTER_WF_SOCKET");
    uint32_t max_slots = BUSTER_WF_DAEMON_DEFAULT_SLOTS;
    uint32_t rss_cap_mb = BUSTER_WF_DAEMON_DEFAULT_RSS_MB;
    int ready_fd = -1;
    bool statx_verify = false;
    bool valid = true;

    for (int i = 1; valid && i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--socket") == 0)
        {
            valid = i + 1 < argc && argv[i + 1][0] != '\0';
            if (valid)
            {
                socket_path = argv[++i];
            }
        }
        else if (strncmp(a, "--socket=", 9) == 0)
        {
            socket_path = a + 9;
            valid = socket_path[0] != '\0';
        }
        else if (strcmp(a, "--slots") == 0)
        {
            valid = i + 1 < argc && wf_daemon_parse_u32(argv[i + 1], &max_slots) && max_slots >= 1 && max_slots <= BUSTER_WF_DAEMON_MAX_SLOTS;
            i += 1;
        }
        else if (strncmp(a, "--slots=", 8) == 0)
        {
            valid = wf_daemon_parse_u32(a + 8, &max_slots) && max_slots >= 1 && max_slots <= BUSTER_WF_DAEMON_MAX_SLOTS;
        }
        else if (strcmp(a, "--rss-cap-mb") == 0)
        {
            valid = i + 1 < argc && wf_daemon_parse_u32(argv[i + 1], &rss_cap_mb) && rss_cap_mb >= BUSTER_WF_DAEMON_MIN_RSS_MB;
            i += 1;
        }
        else if (strncmp(a, "--rss-cap-mb=", 13) == 0)
        {
            valid = wf_daemon_parse_u32(a + 13, &rss_cap_mb) && rss_cap_mb >= BUSTER_WF_DAEMON_MIN_RSS_MB;
        }
        else if (strcmp(a, "--ready-fd") == 0)
        {
            uint32_t fd_val = 0;
            valid = i + 1 < argc && wf_daemon_parse_u32(argv[i + 1], &fd_val) && fd_val <= (uint32_t)INT32_MAX;
            ready_fd = valid ? (int)fd_val : -1;
            i += 1;
        }
        else if (strncmp(a, "--ready-fd=", 11) == 0)
        {
            uint32_t fd_val = 0;
            valid = wf_daemon_parse_u32(a + 11, &fd_val) && fd_val <= (uint32_t)INT32_MAX;
            ready_fd = valid ? (int)fd_val : -1;
        }
        else if (strcmp(a, "--statx-verify") == 0)
        {
            statx_verify = true;
        }
        else if (strcmp(a, "--spin-us") == 0 || strncmp(a, "--spin-us=", 10) == 0)
        {
            fprintf(stderr, "buster-wfd: error: --spin-us is forbidden (strictly blocking epoll/accept4)\n");
            valid = false;
        }
        else
        {
            fprintf(stderr, "buster-wfd: error: unknown option '%s'\n", a);
            valid = false;
        }
    }

    if (!valid || socket_path == NULL || socket_path[0] == '\0')
    {
        if (valid)
        {
            fprintf(stderr, "usage: buster-wfd --socket @NAME|PATH [--slots N] [--rss-cap-mb N] [--statx-verify] [--ready-fd FD]\n");
        }
    }
    else
    {
        struct sigaction sa = { 0 };
        sa.sa_handler = wf_daemon_on_signal;
        (void)sigaction(SIGINT, &sa, NULL);
        (void)sigaction(SIGTERM, &sa, NULL);
        (void)signal(SIGPIPE, SIG_IGN);

        WfDaemon daemon = {
            .socket_path = socket_path,
            .listen_fd = -1,
            .epoll_fd = -1,
            .err_fd = -1,
            .out_fd = -1,
            .orig_stderr = dup(STDERR_FILENO),
            .orig_stdout = dup(STDOUT_FILENO),
            .orig_cwd_fd = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC),
            .statm_fd = open("/proc/self/statm", O_RDONLY | O_CLOEXEC),
            .page_size = (uint64_t)sysconf(_SC_PAGESIZE),
            .rss_cap_bytes = (uint64_t)rss_cap_mb << 20,
            .max_slots = max_slots,
            .statx_verify = statx_verify,
        };
        if (daemon.page_size == 0)
        {
            daemon.page_size = 4096;
        }
        daemon.orig_umask = umask(0);
        (void)umask(daemon.orig_umask);
        for (uint32_t i = 0; i < BUSTER_WF_DAEMON_MAX_CLIENTS; i += 1)
        {
            daemon.client_fds[i] = -1;
        }

        const size_t slots_bytes = (size_t)max_slots * sizeof(WfDaemonSlot);
        void* slots_mem = NULL;
        if (posix_memalign(&slots_mem, 64, slots_bytes) == 0 && slots_mem != NULL)
        {
            memset(slots_mem, 0, slots_bytes);
            daemon.slots = (WfDaemonSlot*)slots_mem;
        }
        daemon.epoll_fd = epoll_create1(EPOLL_CLOEXEC);
        daemon.err_fd = (int)syscall(SYS_memfd_create, "buster-wfd-err", 1);
        daemon.out_fd = (int)syscall(SYS_memfd_create, "buster-wfd-out", 1);

        bool setup_ok = daemon.slots != NULL && daemon.epoll_fd >= 0 && daemon.err_fd >= 0 && daemon.out_fd >= 0 &&
                        wf_daemon_slot_init(&daemon, 0);
        if (setup_ok)
        {
            daemon.listen_fd = wf_daemon_bind_socket(socket_path);
            setup_ok = daemon.listen_fd >= 0;
            if (!setup_ok)
            {
                fprintf(stderr, "buster-wfd: error: cannot bind/listen on '%s'\n", socket_path);
            }
        }
        if (setup_ok)
        {
            struct epoll_event lev = {
                .events = EPOLLIN,
                .data.u64 = BUSTER_WF_DAEMON_TAG_LISTEN,
            };
            setup_ok = epoll_ctl(daemon.epoll_fd, EPOLL_CTL_ADD, daemon.listen_fd, &lev) == 0;
        }

        if (setup_ok)
        {
            if (ready_fd >= 0)
            {
                static const char ready_msg[] = "ready\n";
                (void)wf_daemon_write_exact(ready_fd, ready_msg, sizeof(ready_msg) - 1, false);
                (void)close(ready_fd);
                ready_fd = -1;
            }
            wf_daemon_serve_loop(&daemon);
            result = 0;
        }

        for (uint32_t i = 0; i < BUSTER_WF_DAEMON_MAX_CLIENTS; i += 1)
        {
            wf_daemon_client_remove(&daemon, i);
        }
        if (daemon.slots != NULL)
        {
            for (uint32_t i = 0; i < daemon.max_slots; i += 1)
            {
                wf_daemon_slot_destroy(&daemon, &daemon.slots[i]);
            }
            free(daemon.slots);
        }
        free(daemon.wire_buf);
        free(daemon.capture_buf);
        if (daemon.listen_fd >= 0)
        {
            (void)close(daemon.listen_fd);
            if (socket_path[0] != '@')
            {
                if (daemon.orig_cwd_fd >= 0)
                {
                    (void)unlinkat(daemon.orig_cwd_fd, socket_path, 0);
                }
                else if (socket_path[0] == '/')
                {
                    (void)unlink(socket_path);
                }
            }
        }
        if (daemon.epoll_fd >= 0)
        {
            (void)close(daemon.epoll_fd);
        }
        if (daemon.err_fd >= 0)
        {
            (void)close(daemon.err_fd);
        }
        if (daemon.out_fd >= 0)
        {
            (void)close(daemon.out_fd);
        }
        if (daemon.orig_stderr >= 0)
        {
            (void)close(daemon.orig_stderr);
        }
        if (daemon.orig_stdout >= 0)
        {
            (void)close(daemon.orig_stdout);
        }
        if (daemon.orig_cwd_fd >= 0)
        {
            (void)close(daemon.orig_cwd_fd);
        }
        if (daemon.statm_fd >= 0)
        {
            (void)close(daemon.statm_fd);
        }
        if (ready_fd >= 0)
        {
            (void)close(ready_fd);
        }
    }
    return result;
}

BUSTER_HOST_BASELINE int main(int argc, char** argv)
{
    int result = 1;
    bool forced = false;
    const HostTier tier = host_tier_start("buster-wfd", argc, argv, &forced);
#if defined(__AVX512F__)
    const bool ok = tier == HOST_TIER_ZEN5;
#else
    const bool ok = tier == HOST_TIER_V3 || tier == HOST_TIER_ZEN5;
#endif
    if (ok)
    {
        if (forced)
        {
            argv[1] = argv[0];
        }
        result = wf_wfd_main(forced ? argc - 1 : argc, forced ? argv + 1 : argv);
    }
    else if (tier == HOST_TIER_V3)
    {
        host_tier_unbuilt("buster-wfd");
    }
    return result;
}
