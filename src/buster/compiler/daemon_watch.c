// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Sound H12 directory inotify watcher and optional statx/lstat verifier for buster-wfd (#7276 Phase 1).
//
// Tracks every searched include directory (-iquote, -I, -isystem, system, -idirafter, and #include "..."
// current-file directories), every probed header path (both positive hits and negative probes across earlier
// directories), every intermediate directory component (catching nested -I shadowing and missing-dir creation),
// and every symlink along the path (iteratively up to 40 hops, zero recursion).
//
// Invalidation rules on inotify events:
//  - IN_Q_OVERFLOW, IN_UNMOUNT, IN_DELETE_SELF, IN_MOVE_SELF, IN_IGNORED, or nameless events (ev->len == 0):
//    set full_dirty (flush VFS, header replay pool, demand index, and directory caches).
//  - Named child event (wd, name) matching any tracked path component in wd: set full_dirty.
//  - Untracked directory-membership event (IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE) on a search dir:
//    set dir_bloom_dirty (clear inc_dir_bloom/empty/absent and cur_dir_blooms while keeping VFS and hdr_pool warm).
//  - Untracked write to unrelated sibling files (such as .o/.d outputs or edited .c inputs): ignored.
//  - Any watch-table limit or inotify_add_watch failure sets unwatched_fallback (fail-closed flush before reuse).
#pragma once

#if BUSTER_WF_DAEMON

#include <limits.h>
#include <sys/inotify.h>

#define BUSTER_WF_WATCH_PATH_MAX 4096
#define BUSTER_WF_WATCH_MAX_SYMLINKS 40
#define BUSTER_WF_WATCH_MAX_DIRS 16384
#define BUSTER_WF_WATCH_MAX_NAMES 131072
#define BUSTER_WF_WATCH_MAX_PROBES 131072
#define BUSTER_WF_WATCH_MAX_STATS 131072
#define BUSTER_WF_WATCH_MAX_STR ((uint32_t)32 << 20)

#define BUSTER_WF_WATCH_MASK \
    (IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB | IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF)

#define BUSTER_WF_WATCH_DIR_EVENT_MASK (IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE)
#define BUSTER_WF_WATCH_FATAL_MASK (IN_Q_OVERFLOW | IN_UNMOUNT | IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED)

typedef struct WfWatchDir WfWatchDir;
struct WfWatchDir
{
    int wd;
    uint32_t path_off;
    uint32_t path_len;
    uint64_t path_hash;
    uint32_t next_wd;
    uint32_t next_path;
    bool is_search_dir;
};

typedef struct WfWatchName WfWatchName;
struct WfWatchName
{
    int wd;
    uint32_t name_off;
    uint32_t name_len;
    uint64_t hash;
    uint32_t next;
};

typedef struct WfWatchProbe WfWatchProbe;
struct WfWatchProbe
{
    uint32_t key_off;
    uint32_t key_len;
    uint64_t hash;
    uint32_t next;
    bool mark_leaf_search;
};

typedef struct WfWatchStat WfWatchStat;
struct WfWatchStat
{
    uint32_t path_off;
    uint32_t path_len;
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    int64_t mtime_sec;
    int64_t mtime_nsec;
    int64_t ctime_sec;
    int64_t ctime_nsec;
    uint32_t mode;
    bool existed;
    bool young;
};

struct WfDaemonWatch
{
    int fd;
    bool statx_verify;
    bool full_dirty;
    bool dir_bloom_dirty;
    bool overflowed;
    bool unwatched_fallback;
    uint64_t events_seen;
    uint64_t full_triggers;
    uint64_t bloom_triggers;
    char cwd[BUSTER_WF_WATCH_PATH_MAX];
    uint32_t cwd_len;
    char* str_pool;
    uint32_t str_used;
    uint32_t str_cap;
    WfWatchDir* dirs;
    uint32_t dir_count;
    uint32_t dir_cap;
    uint32_t* wd_buckets;
    uint32_t* path_buckets;
    uint32_t dir_bucket_mask;
    WfWatchName* names;
    uint32_t name_count;
    uint32_t name_cap;
    uint32_t* name_buckets;
    uint32_t name_bucket_mask;
    WfWatchProbe* probes;
    uint32_t probe_count;
    uint32_t probe_cap;
    uint32_t* probe_buckets;
    uint32_t probe_bucket_mask;
    WfWatchStat* stats;
    uint32_t stat_count;
    uint32_t stat_cap;
};

static inline uint64_t wf_watch_hash_bytes(const char* data, uint32_t len, uint64_t seed)
{
    uint64_t h = seed;
    for (uint32_t i = 0; i < len; i += 1)
    {
        h ^= (uint64_t)(uint8_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static inline uint64_t wf_watch_hash_wd_name(int wd, const char* name, uint32_t len)
{
    const uint64_t seed = UINT64_C(1469598103934665603) ^ ((uint64_t)(uint32_t)wd * UINT64_C(0x9e3779b97f4a7c15));
    return wf_watch_hash_bytes(name, len, seed);
}

static inline uint32_t wf_watch_wd_slot(int wd, uint32_t mask)
{
    uint64_t x = (uint64_t)(uint32_t)wd;
    x ^= x >> 16;
    x *= UINT64_C(0x45d9f3b);
    x ^= x >> 16;
    return (uint32_t)x & mask;
}

BUSTER_WF_COLD
static bool wf_watch_str_put(WfDaemonWatch* w, const char* data, uint32_t len, uint32_t* out_off)
{
    bool ok = true;
    const uint64_t need = (uint64_t)w->str_used + (uint64_t)len + 1;
    if (need > BUSTER_WF_WATCH_MAX_STR)
    {
        w->unwatched_fallback = true;
        ok = false;
    }
    else if (need > w->str_cap)
    {
        uint64_t next_cap = w->str_cap != 0 ? (uint64_t)w->str_cap * 2 : 16384;
        while (next_cap < need)
        {
            next_cap *= 2;
        }
        if (next_cap > BUSTER_WF_WATCH_MAX_STR)
        {
            next_cap = BUSTER_WF_WATCH_MAX_STR;
        }
        char* const grown = (char*)realloc(w->str_pool, (size_t)next_cap);
        if (grown == NULL)
        {
            w->unwatched_fallback = true;
            ok = false;
        }
        else
        {
            w->str_pool = grown;
            w->str_cap = (uint32_t)next_cap;
        }
    }
    if (ok)
    {
        const uint32_t off = w->str_used;
        if (len != 0)
        {
            memcpy(w->str_pool + off, data, len);
        }
        w->str_pool[off + len] = '\0';
        w->str_used = off + len + 1;
        *out_off = off;
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_watch_grow_dirs(WfDaemonWatch* w)
{
    bool ok = w->dir_cap < BUSTER_WF_WATCH_MAX_DIRS;
    if (ok)
    {
        const uint32_t next_cap = w->dir_cap != 0 ? w->dir_cap * 2 : 64;
        const uint32_t capped = next_cap <= BUSTER_WF_WATCH_MAX_DIRS ? next_cap : BUSTER_WF_WATCH_MAX_DIRS;
        const uint32_t next_buckets = capped * 2;
        WfWatchDir* const dirs = (WfWatchDir*)realloc(w->dirs, (size_t)capped * sizeof(WfWatchDir));
        if (dirs == NULL)
        {
            ok = false;
        }
        else
        {
            w->dirs = dirs;
            w->dir_cap = capped;
            uint32_t* const wb = (uint32_t*)calloc(next_buckets, sizeof(uint32_t));
            uint32_t* const pb = (uint32_t*)calloc(next_buckets, sizeof(uint32_t));
            if (wb == NULL || pb == NULL)
            {
                free(wb);
                free(pb);
                ok = false;
            }
            else
            {
                free(w->wd_buckets);
                free(w->path_buckets);
                w->wd_buckets = wb;
                w->path_buckets = pb;
                w->dir_bucket_mask = next_buckets - 1;
                for (uint32_t i = 0; i < w->dir_count; i += 1)
                {
                    WfWatchDir* const d = &w->dirs[i];
                    const uint32_t ws = wf_watch_wd_slot(d->wd, w->dir_bucket_mask);
                    d->next_wd = wb[ws];
                    wb[ws] = i + 1;
                    const uint32_t ps = (uint32_t)d->path_hash & w->dir_bucket_mask;
                    d->next_path = pb[ps];
                    pb[ps] = i + 1;
                }
            }
        }
    }
    if (!ok)
    {
        w->unwatched_fallback = true;
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_watch_grow_names(WfDaemonWatch* w)
{
    bool ok = w->name_cap < BUSTER_WF_WATCH_MAX_NAMES;
    if (ok)
    {
        const uint32_t next_cap = w->name_cap != 0 ? w->name_cap * 2 : 256;
        const uint32_t capped = next_cap <= BUSTER_WF_WATCH_MAX_NAMES ? next_cap : BUSTER_WF_WATCH_MAX_NAMES;
        const uint32_t next_buckets = capped * 2;
        WfWatchName* const names = (WfWatchName*)realloc(w->names, (size_t)capped * sizeof(WfWatchName));
        if (names == NULL)
        {
            ok = false;
        }
        else
        {
            w->names = names;
            w->name_cap = capped;
            uint32_t* const nb = (uint32_t*)calloc(next_buckets, sizeof(uint32_t));
            if (nb == NULL)
            {
                ok = false;
            }
            else
            {
                free(w->name_buckets);
                w->name_buckets = nb;
                w->name_bucket_mask = next_buckets - 1;
                for (uint32_t i = 0; i < w->name_count; i += 1)
                {
                    WfWatchName* const n = &w->names[i];
                    const uint32_t slot = (uint32_t)n->hash & w->name_bucket_mask;
                    n->next = nb[slot];
                    nb[slot] = i + 1;
                }
            }
        }
    }
    if (!ok)
    {
        w->unwatched_fallback = true;
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_watch_grow_probes(WfDaemonWatch* w)
{
    bool ok = w->probe_cap < BUSTER_WF_WATCH_MAX_PROBES;
    if (ok)
    {
        const uint32_t next_cap = w->probe_cap != 0 ? w->probe_cap * 2 : 256;
        const uint32_t capped = next_cap <= BUSTER_WF_WATCH_MAX_PROBES ? next_cap : BUSTER_WF_WATCH_MAX_PROBES;
        const uint32_t next_buckets = capped * 2;
        WfWatchProbe* const probes = (WfWatchProbe*)realloc(w->probes, (size_t)capped * sizeof(WfWatchProbe));
        if (probes == NULL)
        {
            ok = false;
        }
        else
        {
            w->probes = probes;
            w->probe_cap = capped;
            uint32_t* const pb = (uint32_t*)calloc(next_buckets, sizeof(uint32_t));
            if (pb == NULL)
            {
                ok = false;
            }
            else
            {
                free(w->probe_buckets);
                w->probe_buckets = pb;
                w->probe_bucket_mask = next_buckets - 1;
                for (uint32_t i = 0; i < w->probe_count; i += 1)
                {
                    WfWatchProbe* const p = &w->probes[i];
                    const uint32_t slot = (uint32_t)p->hash & w->probe_bucket_mask;
                    p->next = pb[slot];
                    pb[slot] = i + 1;
                }
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static WfWatchDir* wf_watch_find_by_wd(WfDaemonWatch* w, int wd)
{
    WfWatchDir* found = NULL;
    if (w->wd_buckets != NULL && wd >= 0)
    {
        uint32_t idx = w->wd_buckets[wf_watch_wd_slot(wd, w->dir_bucket_mask)];
        while (idx != 0 && found == NULL)
        {
            WfWatchDir* const d = &w->dirs[idx - 1];
            if (d->wd == wd)
            {
                found = d;
            }
            idx = d->next_wd;
        }
    }
    return found;
}

BUSTER_WF_COLD
static WfWatchDir* wf_watch_find_by_path(WfDaemonWatch* w, const char* path, uint32_t len, uint64_t hash)
{
    WfWatchDir* found = NULL;
    if (w->path_buckets != NULL)
    {
        uint32_t idx = w->path_buckets[(uint32_t)hash & w->dir_bucket_mask];
        while (idx != 0 && found == NULL)
        {
            WfWatchDir* const d = &w->dirs[idx - 1];
            if (d->path_hash == hash && d->path_len == len && memcmp(w->str_pool + d->path_off, path, len) == 0)
            {
                found = d;
            }
            idx = d->next_path;
        }
    }
    return found;
}

BUSTER_WF_COLD
static bool wf_watch_has_name(const WfDaemonWatch* w, int wd, const char* name, uint32_t len)
{
    bool found = false;
    if (w->name_buckets != NULL && wd >= 0 && len != 0)
    {
        const uint64_t hash = wf_watch_hash_wd_name(wd, name, len);
        uint32_t idx = w->name_buckets[(uint32_t)hash & w->name_bucket_mask];
        while (idx != 0 && !found)
        {
            const WfWatchName* const n = &w->names[idx - 1];
            if (n->wd == wd && n->hash == hash && n->name_len == len && memcmp(w->str_pool + n->name_off, name, len) == 0)
            {
                found = true;
            }
            idx = n->next;
        }
    }
    return found;
}

BUSTER_WF_COLD
static void wf_watch_add_name(WfDaemonWatch* w, int wd, const char* name, uint32_t len)
{
    if (wd >= 0 && len != 0 && !wf_watch_has_name(w, wd, name, len))
    {
        bool ready = w->name_count < w->name_cap || wf_watch_grow_names(w);
        uint32_t off = 0;
        ready = ready && wf_watch_str_put(w, name, len, &off);
        if (ready)
        {
            const uint64_t hash = wf_watch_hash_wd_name(wd, name, len);
            const uint32_t idx = w->name_count;
            w->name_count += 1;
            const uint32_t slot = (uint32_t)hash & w->name_bucket_mask;
            w->names[idx] = (WfWatchName){
                .wd = wd,
                .name_off = off,
                .name_len = len,
                .hash = hash,
                .next = w->name_buckets[slot],
            };
            w->name_buckets[slot] = idx + 1;
        }
    }
}

BUSTER_WF_COLD
static int wf_watch_add_dir(WfDaemonWatch* w, const char* path, uint32_t len, bool is_search_dir)
{
    int result = -1;
    if (w->fd >= 0 && len != 0)
    {
        const uint64_t hash = wf_watch_hash_bytes(path, len, UINT64_C(1469598103934665603));
        WfWatchDir* const existing = wf_watch_find_by_path(w, path, len, hash);
        if (existing != NULL)
        {
            if (is_search_dir)
            {
                existing->is_search_dir = true;
            }
            result = existing->wd;
        }
        else
        {
            const int wd = inotify_add_watch(w->fd, path, BUSTER_WF_WATCH_MASK | IN_ONLYDIR);
            if (wd < 0)
            {
                w->unwatched_fallback = true;
            }
            else
            {
                WfWatchDir* const by_wd = wf_watch_find_by_wd(w, wd);
                if (by_wd != NULL)
                {
                    if (is_search_dir)
                    {
                        by_wd->is_search_dir = true;
                    }
                    result = wd;
                }
                else
                {
                    bool ready = w->dir_count < w->dir_cap || wf_watch_grow_dirs(w);
                    uint32_t off = 0;
                    ready = ready && wf_watch_str_put(w, path, len, &off);
                    if (ready)
                    {
                        const uint32_t idx = w->dir_count;
                        w->dir_count += 1;
                        const uint32_t ws = wf_watch_wd_slot(wd, w->dir_bucket_mask);
                        const uint32_t ps = (uint32_t)hash & w->dir_bucket_mask;
                        w->dirs[idx] = (WfWatchDir){
                            .wd = wd,
                            .path_off = off,
                            .path_len = len,
                            .path_hash = hash,
                            .next_wd = w->wd_buckets[ws],
                            .next_path = w->path_buckets[ps],
                            .is_search_dir = is_search_dir,
                        };
                        w->wd_buckets[ws] = idx + 1;
                        w->path_buckets[ps] = idx + 1;
                        result = wd;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static void wf_watch_record_stat(WfDaemonWatch* w, const char* path, uint32_t len, bool existed, const struct stat* st)
{
    if (w->statx_verify && w->stat_count < BUSTER_WF_WATCH_MAX_STATS)
    {
        bool ready = true;
        if (w->stat_count >= w->stat_cap)
        {
            const uint32_t next_cap = w->stat_cap != 0 ? w->stat_cap * 2 : 128;
            const uint32_t capped = next_cap <= BUSTER_WF_WATCH_MAX_STATS ? next_cap : BUSTER_WF_WATCH_MAX_STATS;
            WfWatchStat* const grown = (WfWatchStat*)realloc(w->stats, (size_t)capped * sizeof(WfWatchStat));
            if (grown == NULL)
            {
                w->unwatched_fallback = true;
                ready = false;
            }
            else
            {
                w->stats = grown;
                w->stat_cap = capped;
            }
        }
        uint32_t off = 0;
        if (ready && wf_watch_str_put(w, path, len, &off))
        {
            bool young = false;
            if (existed)
            {
                struct timespec now = { 0 };
                (void)clock_gettime(CLOCK_REALTIME, &now);
                const int64_t m_sec = (int64_t)st->st_mtim.tv_sec;
                const int64_t c_sec = (int64_t)st->st_ctim.tv_sec;
                const bool coarse_m = st->st_mtim.tv_nsec == 0 && now.tv_sec - m_sec <= 1;
                const bool coarse_c = st->st_ctim.tv_nsec == 0 && now.tv_sec - c_sec <= 1;
                young = coarse_m || coarse_c || m_sec > now.tv_sec || c_sec > now.tv_sec;
            }
            w->stats[w->stat_count] = (WfWatchStat){
                .path_off = off,
                .path_len = len,
                .dev = existed ? (uint64_t)st->st_dev : 0,
                .ino = existed ? (uint64_t)st->st_ino : 0,
                .size = existed ? (uint64_t)st->st_size : 0,
                .mtime_sec = existed ? (int64_t)st->st_mtim.tv_sec : 0,
                .mtime_nsec = existed ? (int64_t)st->st_mtim.tv_nsec : 0,
                .ctime_sec = existed ? (int64_t)st->st_ctim.tv_sec : 0,
                .ctime_nsec = existed ? (int64_t)st->st_ctim.tv_nsec : 0,
                .mode = existed ? (uint32_t)st->st_mode : 0,
                .existed = existed,
                .young = young,
            };
            w->stat_count += 1;
        }
    }
    else if (w->statx_verify)
    {
        w->unwatched_fallback = true;
    }
}

// Returns true if (key, mark_leaf_search) was already recorded; otherwise inserts it and returns false.
BUSTER_WF_COLD
static bool wf_watch_probe_seen(WfDaemonWatch* w, const char* key, uint32_t len, bool mark_leaf_search)
{
    bool seen = false;
    const uint64_t hash = wf_watch_hash_bytes(key, len, UINT64_C(1469598103934665603));
    if (w->probe_buckets != NULL)
    {
        uint32_t idx = w->probe_buckets[(uint32_t)hash & w->probe_bucket_mask];
        while (idx != 0 && !seen)
        {
            WfWatchProbe* const p = &w->probes[idx - 1];
            if (p->hash == hash && p->key_len == len && memcmp(w->str_pool + p->key_off, key, len) == 0)
            {
                if (!mark_leaf_search || p->mark_leaf_search)
                {
                    seen = true;
                }
                else
                {
                    p->mark_leaf_search = true;
                }
            }
            idx = p->next;
        }
    }
    if (!seen && (w->probe_count < w->probe_cap || wf_watch_grow_probes(w)))
    {
        uint32_t off = 0;
        if (wf_watch_str_put(w, key, len, &off))
        {
            const uint32_t idx = w->probe_count;
            w->probe_count += 1;
            const uint32_t slot = (uint32_t)hash & w->probe_bucket_mask;
            w->probes[idx] = (WfWatchProbe){
                .key_off = off,
                .key_len = len,
                .hash = hash,
                .next = w->probe_buckets[slot],
                .mark_leaf_search = mark_leaf_search,
            };
            w->probe_buckets[slot] = idx + 1;
        }
    }
    return seen;
}

BUSTER_WF_COLD
static uint32_t wf_watch_join_abs(const WfDaemonWatch* w, const char* base, uint32_t base_len, const char* rel, uint32_t rel_len, char* out, uint32_t cap)
{
    uint32_t used = 0;
    bool ok = true;
    if (rel_len != 0 && rel[0] == '/')
    {
        ok = rel_len < cap;
        if (ok)
        {
            memcpy(out, rel, rel_len);
            used = rel_len;
        }
    }
    else
    {
        if (base_len == 0 || base[0] != '/')
        {
            ok = w->cwd_len != 0 && w->cwd_len < cap;
            if (ok)
            {
                memcpy(out, w->cwd, w->cwd_len);
                used = w->cwd_len;
            }
        }
        if (ok && base_len != 0 && !(base_len == 1 && base[0] == '.'))
        {
            if (used != 0 && out[used - 1] != '/')
            {
                ok = used + 1 < cap;
                if (ok)
                {
                    out[used] = '/';
                    used += 1;
                }
            }
            ok = ok && used + base_len < cap;
            if (ok)
            {
                memcpy(out + used, base, base_len);
                used += base_len;
            }
        }
        if (ok && rel_len != 0)
        {
            if (used != 0 && out[used - 1] != '/')
            {
                ok = used + 1 < cap;
                if (ok)
                {
                    out[used] = '/';
                    used += 1;
                }
            }
            ok = ok && used + rel_len < cap;
            if (ok)
            {
                memcpy(out + used, rel, rel_len);
                used += rel_len;
            }
        }
    }
    if (ok && used != 0)
    {
        out[used] = '\0';
    }
    else
    {
        out[0] = '\0';
        used = 0;
    }
    return used;
}

// Walks every component of ABS_PATH iteratively (zero recursion), watching every traversed directory,
// tracking every (wd, component) edge, and following symlinks up to BUSTER_WF_WATCH_MAX_SYMLINKS hops.
BUSTER_WF_COLD
static void wf_watch_walk_abs(WfDaemonWatch* w, const char* abs_path, uint32_t abs_len, bool mark_leaf_search_dir)
{
    if (w != NULL && w->fd >= 0 && abs_len != 0 && abs_path[0] == '/' && abs_len < BUSTER_WF_WATCH_PATH_MAX &&
        !wf_watch_probe_seen(w, abs_path, abs_len, mark_leaf_search_dir))
    {
        char work[BUSTER_WF_WATCH_PATH_MAX];
        char next_work[BUSTER_WF_WATCH_PATH_MAX];
        char prefix[BUSTER_WF_WATCH_PATH_MAX];
        char link_buf[BUSTER_WF_WATCH_PATH_MAX];
        memcpy(work, abs_path, abs_len + 1);
        uint32_t work_len = abs_len;
        uint32_t hops = 0;
        bool done = false;

        while (!done && hops < BUSTER_WF_WATCH_MAX_SYMLINKS)
        {
            prefix[0] = '/';
            prefix[1] = '\0';
            uint32_t prefix_len = 1;
            int cur_wd = wf_watch_add_dir(w, "/", 1, work_len == 1 && mark_leaf_search_dir);
            uint32_t pos = 0;
            bool restarted = false;

            while (!done && !restarted && pos < work_len)
            {
                while (pos < work_len && work[pos] == '/')
                {
                    pos += 1;
                }
                if (pos >= work_len)
                {
                    break;
                }
                const uint32_t start = pos;
                while (pos < work_len && work[pos] != '/')
                {
                    pos += 1;
                }
                const uint32_t clen = pos - start;
                const char* const comp = work + start;
                uint32_t rest_pos = pos;
                while (rest_pos < work_len && work[rest_pos] == '/')
                {
                    rest_pos += 1;
                }
                const bool is_last = rest_pos >= work_len;

                if (clen == 1 && comp[0] == '.')
                {
                    if (is_last && mark_leaf_search_dir)
                    {
                        (void)wf_watch_add_dir(w, prefix, prefix_len, true);
                    }
                    continue;
                }
                if (clen == 2 && comp[0] == '.' && comp[1] == '.')
                {
                    if (prefix_len > 1)
                    {
                        uint32_t cut = prefix_len;
                        while (cut > 1 && prefix[cut - 1] != '/')
                        {
                            cut -= 1;
                        }
                        prefix_len = cut > 1 ? cut - 1 : 1;
                        prefix[prefix_len] = '\0';
                    }
                    cur_wd = wf_watch_add_dir(w, prefix, prefix_len, is_last && mark_leaf_search_dir);
                    continue;
                }

                wf_watch_add_name(w, cur_wd, comp, clen);
                const uint32_t parent_len = prefix_len;
                const uint32_t sep = prefix_len > 1 ? 1 : 0;
                if (prefix_len + sep + clen >= BUSTER_WF_WATCH_PATH_MAX)
                {
                    w->unwatched_fallback = true;
                    done = true;
                    break;
                }
                if (sep != 0)
                {
                    prefix[prefix_len] = '/';
                    prefix_len += 1;
                }
                memcpy(prefix + prefix_len, comp, clen);
                prefix_len += clen;
                prefix[prefix_len] = '\0';

                struct stat st;
                const int lrc = lstat(prefix, &st);
                if (lrc != 0)
                {
                    wf_watch_record_stat(w, prefix, prefix_len, false, NULL);
                    if (errno != ENOENT && errno != ENOTDIR)
                    {
                        w->unwatched_fallback = true;
                    }
                    done = true;
                }
                else
                {
                    wf_watch_record_stat(w, prefix, prefix_len, true, &st);
                    if (S_ISLNK(st.st_mode))
                    {
                        const ssize_t rlen = readlink(prefix, link_buf, sizeof(link_buf) - 1);
                        if (rlen <= 0 || hops + 1 >= BUSTER_WF_WATCH_MAX_SYMLINKS)
                        {
                            w->unwatched_fallback = true;
                            done = true;
                        }
                        else
                        {
                            link_buf[rlen] = '\0';
                            uint32_t nw = 0;
                            bool fit = true;
                            if (link_buf[0] == '/')
                            {
                                fit = (uint32_t)rlen < sizeof(next_work);
                                if (fit)
                                {
                                    memcpy(next_work, link_buf, (size_t)rlen);
                                    nw = (uint32_t)rlen;
                                }
                            }
                            else
                            {
                                fit = parent_len + 1 + (uint32_t)rlen < sizeof(next_work);
                                if (fit)
                                {
                                    memcpy(next_work, prefix, parent_len);
                                    nw = parent_len;
                                    if (nw > 0 && next_work[nw - 1] != '/')
                                    {
                                        next_work[nw] = '/';
                                        nw += 1;
                                    }
                                    memcpy(next_work + nw, link_buf, (size_t)rlen);
                                    nw += (uint32_t)rlen;
                                }
                            }
                            if (fit && !is_last)
                            {
                                const uint32_t tail_len = work_len - rest_pos;
                                fit = nw + 1 + tail_len < sizeof(next_work);
                                if (fit)
                                {
                                    if (nw > 0 && next_work[nw - 1] != '/')
                                    {
                                        next_work[nw] = '/';
                                        nw += 1;
                                    }
                                    memcpy(next_work + nw, work + rest_pos, tail_len);
                                    nw += tail_len;
                                }
                            }
                            if (!fit)
                            {
                                w->unwatched_fallback = true;
                                done = true;
                            }
                            else
                            {
                                next_work[nw] = '\0';
                                memcpy(work, next_work, nw + 1);
                                work_len = nw;
                                hops += 1;
                                restarted = true;
                            }
                        }
                    }
                    else if (S_ISDIR(st.st_mode))
                    {
                        cur_wd = wf_watch_add_dir(w, prefix, prefix_len, is_last && mark_leaf_search_dir);
                        if (is_last)
                        {
                            done = true;
                        }
                    }
                    else
                    {
                        done = true;
                    }
                }
            }
            if (!restarted)
            {
                done = true;
            }
        }
    }
}

BUSTER_WF_COLD
static bool wf_daemon_watch_init(WfDaemonWatch* w, bool statx_verify)
{
    memset(w, 0, sizeof(*w));
    w->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    w->statx_verify = statx_verify;
    return w->fd >= 0;
}

BUSTER_WF_COLD
static void wf_daemon_watch_destroy(WfDaemonWatch* w)
{
    if (w != NULL)
    {
        if (w->fd >= 0)
        {
            (void)close(w->fd);
            w->fd = -1;
        }
        free(w->str_pool);
        free(w->dirs);
        free(w->wd_buckets);
        free(w->path_buckets);
        free(w->names);
        free(w->name_buckets);
        free(w->probes);
        free(w->probe_buckets);
        free(w->stats);
        memset(w, 0, sizeof(*w));
        w->fd = -1;
    }
}

BUSTER_WF_COLD
static bool wf_daemon_watch_reset(WfDaemonWatch* w)
{
    bool ok = false;
    if (w != NULL)
    {
        if (w->fd >= 0)
        {
            (void)close(w->fd);
        }
        w->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        w->str_used = 0;
        w->dir_count = 0;
        w->name_count = 0;
        w->probe_count = 0;
        w->stat_count = 0;
        if (w->wd_buckets != NULL)
        {
            memset(w->wd_buckets, 0, (size_t)(w->dir_bucket_mask + 1) * sizeof(uint32_t));
        }
        if (w->path_buckets != NULL)
        {
            memset(w->path_buckets, 0, (size_t)(w->dir_bucket_mask + 1) * sizeof(uint32_t));
        }
        if (w->name_buckets != NULL)
        {
            memset(w->name_buckets, 0, (size_t)(w->name_bucket_mask + 1) * sizeof(uint32_t));
        }
        if (w->probe_buckets != NULL)
        {
            memset(w->probe_buckets, 0, (size_t)(w->probe_bucket_mask + 1) * sizeof(uint32_t));
        }
        w->full_dirty = false;
        w->dir_bloom_dirty = false;
        w->overflowed = false;
        w->unwatched_fallback = w->fd < 0;
        ok = w->fd >= 0;
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_daemon_watch_set_cwd(WfDaemonWatch* w, const char* cwd, uint32_t cwd_len)
{
    if (w != NULL && cwd != NULL && cwd_len != 0 && cwd_len < BUSTER_WF_WATCH_PATH_MAX)
    {
        memcpy(w->cwd, cwd, cwd_len);
        w->cwd[cwd_len] = '\0';
        w->cwd_len = cwd_len;
        wf_watch_walk_abs(w, w->cwd, w->cwd_len, false);
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_note_dir(WfDaemonWatch* w, const char* dir)
{
    if (w != NULL && dir != NULL && dir[0] != '\0')
    {
        char abs[BUSTER_WF_WATCH_PATH_MAX];
        const uint32_t alen = wf_watch_join_abs(w, dir, (uint32_t)strlen(dir), NULL, 0, abs, (uint32_t)sizeof(abs));
        if (alen != 0)
        {
            wf_watch_walk_abs(w, abs, alen, true);
        }
        else
        {
            w->unwatched_fallback = true;
        }
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_note_path(WfDaemonWatch* w, const char* path)
{
    if (w != NULL && path != NULL && path[0] != '\0')
    {
        char abs[BUSTER_WF_WATCH_PATH_MAX];
        const uint32_t alen = wf_watch_join_abs(w, NULL, 0, path, (uint32_t)strlen(path), abs, (uint32_t)sizeof(abs));
        if (alen != 0)
        {
            wf_watch_walk_abs(w, abs, alen, false);
        }
        else
        {
            w->unwatched_fallback = true;
        }
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_note_probe_len(WfDaemonWatch* w, const char* dir, uint32_t dir_len, const char* name)
{
    if (w != NULL && name != NULL && name[0] != '\0')
    {
        char abs[BUSTER_WF_WATCH_PATH_MAX];
        if (dir != NULL && dir_len != 0)
        {
            const uint32_t dlen = wf_watch_join_abs(w, dir, dir_len, NULL, 0, abs, (uint32_t)sizeof(abs));
            if (dlen != 0)
            {
                wf_watch_walk_abs(w, abs, dlen, true);
            }
            else
            {
                w->unwatched_fallback = true;
            }
        }
        const uint32_t plen = wf_watch_join_abs(w, dir, dir_len, name, (uint32_t)strlen(name), abs, (uint32_t)sizeof(abs));
        if (plen != 0)
        {
            wf_watch_walk_abs(w, abs, plen, false);
        }
        else
        {
            w->unwatched_fallback = true;
        }
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_note_probe(WfDaemonWatch* w, const char* dir, const char* name)
{
    if (w != NULL && name != NULL && name[0] != '\0')
    {
        const uint32_t dir_len = dir != NULL ? (uint32_t)strlen(dir) : 0;
        wf_daemon_watch_note_probe_len(w, dir, dir_len, name);
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_drain(WfDaemonWatch* w)
{
    if (w != NULL && w->fd >= 0)
    {
        uint8_t buf[16384] __attribute__((aligned(__alignof__(struct inotify_event))));
        for (;;)
        {
            const long n = wf_sys_read_raw(w->fd, buf, sizeof(buf));
            if (n == -EINTR)
            {
                continue;
            }
            if (n <= 0)
            {
                if (n != -EAGAIN && n != -EWOULDBLOCK && n != 0)
                {
                    w->full_dirty = true;
                }
                break;
            }
            long off = 0;
            while (off + (long)sizeof(struct inotify_event) <= n)
            {
                const struct inotify_event* const ev = (const struct inotify_event*)(const void*)(buf + off);
                const long step = (long)sizeof(struct inotify_event) + (long)ev->len;
                if (step <= 0 || off + step > n)
                {
                    w->full_dirty = true;
                    break;
                }
                w->events_seen += 1;
                if ((ev->mask & IN_Q_OVERFLOW) != 0)
                {
                    w->overflowed = true;
                    w->full_dirty = true;
                    w->full_triggers += 1;
                }
                else if ((ev->mask & BUSTER_WF_WATCH_FATAL_MASK) != 0 || ev->len == 0)
                {
                    w->full_dirty = true;
                    w->full_triggers += 1;
                }
                else
                {
                    const uint32_t nlen = (uint32_t)strnlen(ev->name, ev->len);
                    if (nlen == 0 || wf_watch_has_name(w, ev->wd, ev->name, nlen))
                    {
                        w->full_dirty = true;
                        w->full_triggers += 1;
                    }
                    else if ((ev->mask & BUSTER_WF_WATCH_DIR_EVENT_MASK) != 0)
                    {
                        const WfWatchDir* const d = wf_watch_find_by_wd(w, ev->wd);
                        if (d != NULL && d->is_search_dir)
                        {
                            w->dir_bloom_dirty = true;
                            w->bloom_triggers += 1;
                        }
                    }
                }
                off += step;
            }
        }
    }
    if (w != NULL && w->unwatched_fallback)
    {
        w->full_dirty = true;
    }
}

BUSTER_WF_COLD
static void wf_daemon_watch_verify_statx(WfDaemonWatch* w)
{
    if (w != NULL && w->statx_verify && !w->full_dirty)
    {
        for (uint32_t i = 0; i < w->stat_count && !w->full_dirty; i += 1)
        {
            const WfWatchStat* const ws = &w->stats[i];
            if (ws->young)
            {
                w->full_dirty = true;
                w->full_triggers += 1;
            }
            else
            {
                struct stat st;
                const char* const path = w->str_pool + ws->path_off;
                const bool exists = lstat(path, &st) == 0;
                const bool same = exists == ws->existed &&
                                  (!exists ||
                                   ((uint64_t)st.st_dev == ws->dev && (uint64_t)st.st_ino == ws->ino &&
                                    (uint32_t)st.st_mode == ws->mode && (uint64_t)st.st_size == ws->size &&
                                    (int64_t)st.st_mtim.tv_sec == ws->mtime_sec && (int64_t)st.st_mtim.tv_nsec == ws->mtime_nsec &&
                                    (int64_t)st.st_ctim.tv_sec == ws->ctime_sec && (int64_t)st.st_ctim.tv_nsec == ws->ctime_nsec));
                if (!same)
                {
                    w->full_dirty = true;
                    w->full_triggers += 1;
                }
            }
        }
    }
}

#endif
