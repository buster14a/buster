// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft driver (docs/commands/graft.md): -c compiles that keep what the previous compile of the unit already made.
#define BUSTER_WF_ENABLE_TRACE 0
#define BUSTER_WF_GRAFT 1
#include "buster/compiler/c_wavefront.c"
#include "buster/compiler/c_wavefront_graft_cache.c"
#include "buster/compiler/c_wavefront_graft_build.c"
#include "buster/compiler/c_wavefront_graft_link.c"
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>

#define WFG_BUILD_STAMP "graft-3 " __DATE__ " " __TIME__

typedef struct WfgArgs WfgArgs;
struct WfgArgs
{
    const char* inc_dirs[BUSTER_WF_MAX_INC_DIRS];
    const char* cli_defines[BUSTER_WF_MAX_CLI_DEFS];
    const char* cli_undefs[64];
    const char* cli_includes[16];
    uint32_t inc_dir_count;
    uint32_t cli_define_count;
    uint32_t cli_undef_count;
    uint32_t cli_include_count;
    uint32_t tile_target;
    bool pp_nostdinc;
    bool pp_strict_ansi;
};

static WfEngine eng;
static WfgArgs wfg_args;
static WfgConfig wfg_cfg;

static uint64_t wfg_prof[8];  // batch profile: prepare, read, compile, write object, finalize, write index, refresh, manifest
static bool wfg_engine_ready; // the engine has compiled in this process: the next compile starts with a warm reset
static bool wfg_serving;      // this process is a server: it checks, patches, and compiles nothing but reduced units
static bool wfg_serve_tainted; // a reduced unit did not end in a patch: the server starts over before its next build
static WfgHash wfg_cur_sig;   // the current command's flags and directory (its key base)
static WfgHash wfg_engine_sig; // the same, for the command the engine was set up with

#define WFG_RUN_ONESHOT 1000 // a server's answer to itself: this build needs a compile; run the command in a process of its own
static bool wfg_index_only;   // --graft-index: record the unit's index beside the object that is there; write no object
static bool wfg_defer_index;  // --graft-defer-index: a server asked for this compile and records later: compile plainly
static bool wfg_last_single;  // the last command had one unit, whose index would be at wfg_last_idx
static char wfg_last_idx[1100];
static bool wfg_last_needs_full; // ... and the check against its index said: compile it from scratch

// A string the engine may keep for as long as it lives. In a server the command's own bytes go away with the
// request, so the engine gets a copy that never does (one small copy per string, once per engine).
static const char* wfg_engine_string(const char* s)
{
    const char* kept = s;
    if (wfg_serving && s != NULL)
    {
        const size_t n = strlen(s) + 1u;
        char* const copy = (char*)malloc(n);
        if (copy != NULL)
        {
            memcpy(copy, s, n);
            kept = copy;
        }
    }
    return kept;
}

static void wfg_apply_args(WfEngine* e, const WfgArgs* a)
{
    e->pp_nostdinc = a->pp_nostdinc;
    e->pp_strict_ansi = a->pp_strict_ansi;
    e->tile_target = a->tile_target;
    e->batch_mode = false;
    for (uint32_t i = 0u; i < a->inc_dir_count; i += 1u) e->inc_dirs[i] = wfg_engine_string(a->inc_dirs[i]);
    e->inc_dir_count = a->inc_dir_count;
    for (uint32_t i = 0u; i < a->cli_define_count; i += 1u) e->cli_defines[i] = wfg_engine_string(a->cli_defines[i]);
    e->cli_define_count = a->cli_define_count;
    for (uint32_t i = 0u; i < a->cli_undef_count; i += 1u) e->cli_undefs[i] = wfg_engine_string(a->cli_undefs[i]);
    e->cli_undef_count = a->cli_undef_count;
    for (uint32_t i = 0u; i < a->cli_include_count; i += 1u) e->cli_includes[i] = wfg_engine_string(a->cli_includes[i]);
    e->cli_include_count = a->cli_include_count;
}

// The engine, ready for one more compile. Every compile here runs as a unit of its own (never in the engine's batch
// mode, whose header replay the recorder does not follow), so what it emits is what a fresh process would emit.
static bool wfg_engine_prepare(uint32_t init_flags)
{
    bool ok = true;
    if (!wfg_engine_ready)
    {
        ok = wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, init_flags);
        wfg_engine_ready = ok;
        wfg_engine_sig = wfg_cur_sig;
        if (ok) wfg_apply_args(&eng, &wfg_args);
    }
    else
    {
        wf_engine_reset_warm(&eng);
    }
    return ok;
}

// The object lives in one place: the output path. The index remembers which file it left there (device, inode, size
// and both times), and trusts the object only while that still holds.
static void wfg_record_output(WfgHeader* h, const struct stat* st)
{
    h->out_dev = (uint64_t)st->st_dev;
    h->out_ino = (uint64_t)st->st_ino;
    h->out_size = (uint64_t)st->st_size;
    h->out_mtime_ns = (int64_t)st->st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_mtim.tv_nsec;
    h->out_ctime_ns = (int64_t)st->st_ctim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_ctim.tv_nsec;
}

static bool wfg_output_matches(const WfgHeader* h, const struct stat* st)
{
    return (uint64_t)st->st_dev == h->out_dev && (uint64_t)st->st_ino == h->out_ino && (uint64_t)st->st_size == h->out_size &&
           h->out_size == h->obj_size &&
           (int64_t)st->st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_mtim.tv_nsec == h->out_mtime_ns &&
           (int64_t)st->st_ctim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_ctim.tv_nsec == h->out_ctime_ns;
}

static bool wfg_output_is_current(const WfgHeader* h, const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && wfg_output_matches(h, &st);
}

// Transparent huge pages cost a build that touches little memory more than they save it: the first byte written to
// a fresh 2 MB range has the kernel clear all of it. A build that uses the cache runs without them; a compile from
// scratch keeps the engine's own choice.
#define WFG_RENAME_EXCHANGE 2u // renameat2's RENAME_EXCHANGE: the two names swap files in one step
#define WFG_MADV_POPULATE_READ 22 // MADV_POPULATE_READ (Linux 5.14); older kernels refuse it, which is fine

static void wfg_huge_pages(bool on)
{
    (void)prctl(PR_SET_THP_DISABLE, on ? 0 : 1, 0, 0, 0);
}

static const char* wfg_patch_how; // how the last patch reached the object: "place", "copy" or "file"

static void wfg_print_stats(const char* mode, const WfgPlan* plan, const char* why)
{
    if (wfg_cfg.stats)
    {
        const uint64_t end = wfg_now();
        fprintf(stderr, "graft: %s total=%.1fus open=%.1f verify=%.1f load=%.1f plan=%.1f mini=%.1f relink=%.1f write=%.1f update=%.1f targets=%u env_items=%u mini_bytes=%llu%s%s%s%s\n",
                mode, (double)(end - wfg_times.t0) / 1e3, (double)wfg_times.open / 1e3, (double)wfg_times.verify / 1e3, (double)wfg_times.load / 1e3,
                (double)wfg_times.plan / 1e3, (double)wfg_times.mini / 1e3, (double)wfg_times.relink / 1e3, (double)wfg_times.write / 1e3,
                (double)wfg_times.update / 1e3, plan != NULL ? plan->ntargets : 0u, plan != NULL ? plan->env_items : 0u,
                plan != NULL ? (unsigned long long)plan->mini_len : 0ull, wfg_patch_how != NULL ? " how=" : "", wfg_patch_how != NULL ? wfg_patch_how : "",
                why != NULL ? " why=" : "", why != NULL ? why : "");
    }
}

// --- What a server keeps between builds ------------------------------------------------------------------------------
// The index and the object of the unit it built last stay mapped, and with them where every item's bytes start in the
// object. The next build of that unit finds them as it left them, after checking that they are still the files' own:
// the index by its file and its generation count (anyone who patches it counts one up), the object by the identity
// the index recorded for it. Whatever else happens to the unit (a refusal, a compile from scratch, another process),
// all of it is let go and read again from the files.
typedef struct WfgKept WfgKept;
struct WfgKept
{
    bool have_index;
    char idx_path[1100];
    uint64_t idx_dev;
    uint64_t idx_ino;
    uint32_t generation; // the index's, when this server last finished with it
    WfgCache cache;
    bool have_geo;       // geo and item_at are those of `generation`
    WfgGeo geo;
    uint32_t* geo_mem;
    uint32_t* item_at;
    uint32_t geo_cap;    // positions there is room for
    uint8_t* obj;        // the object, mapped to be written: `obj_room` bytes of mapping
    uint64_t obj_room;
    int obj_fd;
    uint64_t obj_dev;
    uint64_t obj_ino;
};

static WfgKept wfg_kept;

static void wfg_kept_drop_object(void)
{
    if (wfg_kept.obj != NULL)
    {
        (void)munmap(wfg_kept.obj, (size_t)wfg_kept.obj_room);
        (void)close(wfg_kept.obj_fd);
        wfg_kept.obj = NULL;
        wfg_kept.obj_fd = -1;
    }
}

static void wfg_kept_drop(void)
{
    wfg_kept_drop_object();
    if (wfg_kept.have_index)
    {
        (void)munmap(wfg_kept.cache.base, (size_t)wfg_kept.cache.size);
        if (wfg_kept.cache.fd >= 0) (void)close(wfg_kept.cache.fd);
        wfg_kept.have_index = false;
        wfg_cache_kept_base = NULL;
    }
    wfg_kept.have_geo = false;
}

// The index for a build: in a server the mapping kept from the last build of the unit, when it is still the file's.
static bool wfg_cache_attach(WfgCache* c, const char* idx_path, WfgHash key)
{
    bool ok = false;
    if (wfg_serving && wfg_kept.have_index && strcmp(wfg_kept.idx_path, idx_path) == 0)
    {
        struct stat st;
        const WfgHeader* const h = wfg_kept.cache.h;
        ok = stat(idx_path, &st) == 0 && (uint64_t)st.st_dev == wfg_kept.idx_dev && (uint64_t)st.st_ino == wfg_kept.idx_ino &&
             (uint64_t)st.st_size == wfg_kept.cache.size && h->magic == WFG_CACHE_MAGIC && h->version == WFG_CACHE_VERSION && h->dirty == 0u &&
             h->generation == wfg_kept.generation && wfg_hash_equal(h->key, key);
        if (ok)
        {
            *c = wfg_kept.cache;
            c->geo = wfg_kept.have_geo ? &wfg_kept.geo : NULL;
            c->item_at = wfg_kept.have_geo ? wfg_kept.item_at : NULL;
        }
    }
    if (!ok)
    {
        if (wfg_serving) wfg_kept_drop();
        ok = wfg_cache_open(c, idx_path, key);
        struct stat st;
        if (ok && wfg_serving && strlen(idx_path) < sizeof(wfg_kept.idx_path) && fstat(c->fd, &st) == 0)
        {
            memcpy(wfg_kept.idx_path, idx_path, strlen(idx_path) + 1u);
            wfg_kept.idx_dev = (uint64_t)st.st_dev;
            wfg_kept.idx_ino = (uint64_t)st.st_ino;
            wfg_kept.generation = c->h->generation;
            wfg_kept.cache = *c;
            wfg_kept.have_index = true;
            wfg_cache_kept_base = c->base;
        }
    }
    return ok;
}

// After a build that left the unit in order: the index as it is now is the one kept.
static void wfg_kept_settle(const WfgCache* c)
{
    if (wfg_kept.have_index && c->base == wfg_kept.cache.base)
    {
        if (wfg_kept.generation != c->h->generation) wfg_kept.have_geo = false;
        wfg_kept.cache = *c;
        wfg_kept.cache.geo = NULL;
        wfg_kept.cache.item_at = NULL;
        wfg_kept.generation = c->h->generation;
    }
}

// Where every item's bytes start, for the kept index as it is now: worked out when the server has nothing to answer.
static void wfg_kept_geometry(void)
{
    if (wfg_kept.have_index && !wfg_kept.have_geo)
    {
        const WfgCache* const c = &wfg_kept.cache;
        const uint32_t n = c->nitems + c->h->inline_emitted;
        if (n + 1u > wfg_kept.geo_cap)
        {
            free(wfg_kept.geo_mem);
            free(wfg_kept.item_at);
            wfg_kept.geo_cap = n + 1u + n / 8u;
            wfg_kept.geo_mem = (uint32_t*)malloc((size_t)wfg_kept.geo_cap * 7u * sizeof(uint32_t));
            wfg_kept.item_at = (uint32_t*)malloc((size_t)wfg_kept.geo_cap * sizeof(uint32_t));
            if (wfg_kept.geo_mem == NULL || wfg_kept.item_at == NULL) wfg_kept.geo_cap = 0u;
        }
        if (wfg_kept.geo_cap != 0u)
        {
            wfg_item_positions(c, wfg_kept.item_at);
            wfg_kept.have_geo = wfg_geo_build(c, &wfg_kept.geo, wfg_kept.item_at, NULL, NULL, NULL, wfg_kept.geo_mem);
        }
    }
}

// The object, mapped to be written, with room to grow. `st` is what the path holds now.
static bool wfg_kept_object(const char* obj_path, const struct stat* st, uint64_t need)
{
    bool ok = wfg_kept.obj != NULL && wfg_kept.obj_dev == (uint64_t)st->st_dev && wfg_kept.obj_ino == (uint64_t)st->st_ino && need <= wfg_kept.obj_room;
    if (!ok)
    {
        wfg_kept_drop_object();
        const int fd = open(obj_path, O_RDWR);
        struct stat fst;
        if (fd >= 0 && fstat(fd, &fst) == 0 && fst.st_dev == st->st_dev && fst.st_ino == st->st_ino && fst.st_size == st->st_size)
        {
            const uint64_t room = (need * 2u + (UINT64_C(4) << 20) + 4095u) & ~UINT64_C(4095);
            void* const m = mmap(NULL, (size_t)room, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (m != MAP_FAILED)
            {
                (void)madvise(m, (size_t)st->st_size, WFG_MADV_POPULATE_READ);
                wfg_kept.obj = (uint8_t*)m;
                wfg_kept.obj_room = room;
                wfg_kept.obj_fd = fd;
                wfg_kept.obj_dev = (uint64_t)st->st_dev;
                wfg_kept.obj_ino = (uint64_t)st->st_ino;
                ok = true;
            }
        }
        if (!ok && fd >= 0) (void)close(fd);
    }
    return ok;
}

// A server's patch: the object is edited where it lies, through the mapping the server keeps of it. From the first
// byte written until the index is brought up to date, the index says so (its dirty mark), and a build that finds
// it so compiles from scratch.
static bool wfg_patch_kept(WfgCache* c, WfgPlan* plan, const char* obj_path)
{
    bool ok = false;
    uint64_t t0 = wfg_now();
    struct stat st;
    static WfgRelink rl;
    if (stat(obj_path, &st) != 0 || !wfg_output_matches(c->h, &st))
    {
        plan->why = "the object is not the one the last build left";
    }
    else if (!wfg_kept_object(obj_path, &st, (uint64_t)st.st_size))
    {
        plan->why = "the object cannot be mapped";
    }
    else
    {
        if (c->geo == NULL)
        {
            // The first patch since the index was mapped: the geometry is worked out now, in scratch memory.
            uint32_t* const item_at = (uint32_t*)wfg_alloc_raw((uint64_t)(c->nitems + c->h->inline_emitted + 1u) * sizeof(uint32_t));
            WfgGeo* const geo = (WfgGeo*)wfg_alloc(sizeof(WfgGeo));
            if (item_at != NULL && geo != NULL)
            {
                wfg_item_positions(c, item_at);
                if (wfg_geo_build(c, geo, item_at, NULL, NULL, NULL, NULL))
                {
                    c->geo = geo;
                    c->item_at = item_at;
                }
            }
        }
        const uint64_t old_size = (uint64_t)st.st_size;
        c->h->dirty = 1u;
        int placed = wfg_patch_in_place(c, plan, wfg_kept.obj, old_size, wfg_kept.obj_room, wfg_kept.obj_fd, &rl);
        wfg_patch_how = "place";
        if (placed == WFG_PLACE_OTHER)
        {
            // Any other edit: the whole new object is made in memory from the old one, then copied over it.
            wfg_patch_how = "copy";
            uint64_t cap = old_size + 4096u;
            for (uint32_t t = 0u; t < plan->nlink; t += 1u)
            {
                const WfgFrag* const fr = &plan->link[t]->frag;
                cap += (uint64_t)fr->text_len + fr->rod_len + fr->dat_len + 64u + (uint64_t)(fr->nrel + fr->ndrel) * sizeof(Elf64_Rela);
                for (uint32_t f = 0u; f < fr->nsyms; f += 1u) cap += sizeof(Elf64_Sym) + fr->syms[f].str_len + 1u;
            }
            uint8_t* const mem = (uint8_t*)wfg_alloc_raw(cap);
            if (mem == NULL)
            {
                plan->why = "out of memory";
            }
            else if (wfg_relink(c, plan, wfg_kept.obj, old_size, -1, mem, cap, false, &rl))
            {
                // Nothing of the object has been written yet. It grows before the copy and shrinks after it.
                placed = WFG_PLACE_REFUSED;
                plan->why = "the object could not be written";
                if ((rl.out_size <= wfg_kept.obj_room || wfg_kept_object(obj_path, &st, rl.out_size)) &&
                    (rl.out_size <= old_size || ftruncate(wfg_kept.obj_fd, (off_t)rl.out_size) == 0))
                {
                    memcpy(wfg_kept.obj, mem, (size_t)rl.out_size);
                    if (rl.out_size >= old_size || ftruncate(wfg_kept.obj_fd, (off_t)rl.out_size) == 0)
                    {
                        placed = WFG_PLACE_DONE;
                        plan->why = NULL;
                    }
                }
            }
        }
        wfg_times.relink = wfg_now() - t0;
        t0 = wfg_now();
        struct stat ost;
        if (placed == WFG_PLACE_DONE)
        {
            // The object's times are set here: a write through a mapping does not reliably move them.
            if (futimens(wfg_kept.obj_fd, NULL) == 0 && fstat(wfg_kept.obj_fd, &ost) == 0)
            {
                wfg_times.write = wfg_now() - t0;
                t0 = wfg_now();
                if (wfg_cache_update(c, plan, &rl))
                {
                    c->h->obj_hash = (WfgHash){ 0u, 0u }; // none taken: a server trusts the object by its identity
                    wfg_record_output(c->h, &ost);
                }
                else
                {
                    // The object is written and right; the index could not follow it: drop the index.
                    c->h->magic = 0u;
                }
                ok = true;
                wfg_times.update = wfg_now() - t0;
            }
            else
            {
                plan->why = "the object's times could not be set";
            }
        }
        else if (placed == WFG_PLACE_OTHER)
        {
            // Refused before a byte of the object was written: the index still describes it.
            c->h->dirty = 0u;
        }
    }
    return ok;
}

// Compiles the reduced unit and patches the cached object. False means: compile the unit from scratch.
static bool wfg_rebuild(WfgCache* c, WfgPlan* plan, const char* obj_path, const char* spare_path)
{
    uint64_t t0 = wfg_now();
    if (!wfg_plan_lines(c, plan) || !wfg_plan_environment(c, plan) || !wfg_plan_write_mini(c, plan)) return false;
    wfg_times.plan = wfg_now() - t0;
    if (getenv("WFG_KEEP_MINI") != NULL)
    {
        const int fd = open(getenv("WFG_KEEP_MINI"), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
        {
            (void)wfg_write_all(fd, plan->mini, plan->mini_len, 0u);
            (void)close(fd);
        }
    }

    t0 = wfg_now();
    const uint32_t init_flags = BUSTER_WF_INIT_ALREADY_ZERO |
                                (plan->mini_len < 65536u && !wfg_serving ? BUSTER_WF_INIT_MEDIUM_UNIT : BUSTER_WF_INIT_LARGE_SINGLE);
    if (!wfg_engine_prepare(init_flags))
    {
        plan->why = "engine init failed";
        return false;
    }
    WfGraft* const g = wfg_recorder_create(&eng);
    if (g == NULL)
    {
        plan->why = "recorder init failed";
        return false;
    }
    g->want_body_uses = true;
    const char* const main_path = (const char*)(c->text + c->files[0].path_off);
    if (!wf_load_source_buf_into_slab(&eng, main_path, plan->mini, plan->mini_len))
    {
        plan->why = "the reduced unit does not fit";
        return false;
    }
    wfg_recorder_begin(&eng);
    if (!wf_compile_memory(&eng, false))
    {
        plan->why = eng.fail_reason != NULL ? eng.fail_reason : "the reduced unit failed to compile";
        return false;
    }
    const int ex = wfg_extract(&eng, c, plan);
    wfg_times.mini = wfg_now() - t0;
    plan->retry = ex == WFG_EXTRACT_RETRY;
    if (ex != WFG_EXTRACT_OK) return false;
    if (wfg_serving) return wfg_patch_kept(c, plan, obj_path);

    // The new object is made from the old one, which stays in place until the new one is whole. Where the cache and
    // the output share a filesystem, the new one is written over a spare file the cache keeps (the object before
    // last: its pages are already there) and the two files swap names in one step; elsewhere it is written beside
    // the output and renamed over it.
    t0 = wfg_now();
    bool ok = false;
    static char tmp_path[1200];
    snprintf(tmp_path, sizeof(tmp_path), "%s.graft-%ld", obj_path, (long)getpid());
    const int ofd = open(obj_path, O_RDONLY);
    struct stat st;
    if (ofd < 0 || fstat(ofd, &st) != 0 || !wfg_output_matches(c->h, &st))
    {
        plan->why = "the object is not the one the last build left";
    }
    else
    {
        void* const m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, ofd, 0);
        struct stat cst;
        bool spare = m != MAP_FAILED && stat(wfg_cfg.cache_dir, &cst) == 0 && cst.st_dev == st.st_dev;
        int nfd = spare ? open(spare_path, O_WRONLY | O_CREAT, 0644) : -1;
        if (nfd < 0)
        {
            spare = false;
            nfd = m != MAP_FAILED ? open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
        }
        if (nfd >= 0)
        {
            const uint8_t* const old = (const uint8_t*)m;
            const bool hashed = !wfg_cfg.trust_stat;
            // A hash of all zeros is none: the last build trusted stat and took none.
            const bool known = (c->h->obj_hash.lo | c->h->obj_hash.hi) != 0u;
            static WfgRelink rl;
            if (hashed && known && !wfg_hash_equal(wfg_hash_bytes(old, (uint64_t)st.st_size, NULL), c->h->obj_hash))
            {
                plan->why = "the object changed on disk";
            }
            else if (wfg_relink(c, plan, old, (uint64_t)st.st_size, nfd, NULL, 0u, hashed, &rl))
            {
                wfg_patch_how = "file";
                wfg_times.relink = wfg_now() - t0;
                t0 = wfg_now();
                struct stat ost;
                bool placed = false;
                if (spare)
                {
                    placed = ftruncate(nfd, (off_t)rl.out_size) == 0 &&
                             (syscall(SYS_renameat2, AT_FDCWD, spare_path, AT_FDCWD, obj_path, WFG_RENAME_EXCHANGE) == 0 || rename(spare_path, obj_path) == 0);
                }
                else
                {
                    placed = rename(tmp_path, obj_path) == 0;
                }
                if (placed && fstat(nfd, &ost) == 0)
                {
                    wfg_times.write = wfg_now() - t0;
                    t0 = wfg_now();
                    if (wfg_cache_update(c, plan, &rl))
                    {
                        c->h->obj_hash = hashed ? rl.out_hash : (WfgHash){ 0u, 0u };
                        wfg_record_output(c->h, &ost);
                    }
                    else
                    {
                        // The object is written and right; the index could not follow it: drop the index.
                        c->h->magic = 0u;
                    }
                    ok = true;
                    wfg_times.update = wfg_now() - t0;
                }
                else
                {
                    plan->why = "cannot put the new object in place";
                }
            }
            if (!ok && !spare) (void)unlink(tmp_path);
            (void)close(nfd);
        }
        else
        {
            plan->why = "cannot write beside the object";
        }
        if (m != MAP_FAILED) (void)munmap(m, (size_t)st.st_size);
    }
    if (ofd >= 0) (void)close(ofd);
    return ok;
}

static int wfg_full_compile(const char* idx_path, WfgHash key)
{
    const bool record = idx_path != NULL;
    uint64_t tp = wfg_now();
    if (!wfg_engine_ready) wfg_huge_pages(true);
    if (!wfg_engine_prepare(BUSTER_WF_INIT_ALREADY_ZERO | BUSTER_WF_INIT_LARGE_SINGLE))
    {
        fprintf(stderr, "fatal error: wavefront engine init failed\n");
        return 1;
    }
    // A check, not a feature: what the engine emits must not depend on the numbers it gives structs, array types and
    // identifiers, since a reduced unit numbers them differently. WFG_STRUCT_BASE=N, WFG_ARRAY_BASE=N and
    // WFG_IDENT_BASE=N start a numbering N higher; the object must not change.
    if (getenv("WFG_STRUCT_BASE") != NULL) eng.struct_count += (uint32_t)strtoul(getenv("WFG_STRUCT_BASE"), NULL, 10);
    if (getenv("WFG_ARRAY_BASE") != NULL) eng.arr_count += (uint32_t)strtoul(getenv("WFG_ARRAY_BASE"), NULL, 10);
    if (getenv("WFG_IDENT_BASE") != NULL) eng.ident_count += (uint32_t)strtoul(getenv("WFG_IDENT_BASE"), NULL, 10);
    if (record) (void)wfg_recorder_create(&eng);
    wfg_prof[0] += wfg_now() - tp;
    tp = wfg_now();
    if (!wf_read_source_into_slab(&eng, wfg_cfg.in_path))
    {
        fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot read source file\n", wfg_cfg.in_path);
        return 1;
    }
    if (record) wfg_recorder_begin(&eng);
    wfg_prof[1] += wfg_now() - tp;
    tp = wfg_now();
    const bool compiled = wf_compile_memory(&eng, false);
    wfg_prof[2] += wfg_now() - tp;
    tp = wfg_now();
    bool written = false;
    if (compiled && wfg_index_only)
    {
        // The object at the output path must be this compile's, byte for byte: then the index describes it. If the
        // sources changed since it was written, it is not, and nothing is recorded.
        const int ofd = open(wfg_cfg.out_path, O_RDONLY);
        struct stat est;
        bool equal = false;
        if (ofd >= 0 && fstat(ofd, &est) == 0 && (uint64_t)est.st_size == eng.elf_out_size && eng.elf_out_size != 0u)
        {
            void* const m = mmap(NULL, (size_t)est.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, ofd, 0);
            if (m != MAP_FAILED)
            {
                equal = memcmp(m, eng.elf_out, (size_t)est.st_size) == 0;
                (void)munmap(m, (size_t)est.st_size);
            }
        }
        if (ofd >= 0) (void)close(ofd);
        if (!equal)
        {
            (void)unlink(idx_path);
            return 0;
        }
        written = true;
    }
    else
    {
        written = compiled && wf_write_elf_file(&eng, wfg_cfg.out_path);
    }
    wfg_prof[3] += wfg_now() - tp;
    if (!written)
    {
        fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", wfg_cfg.in_path, eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
        if (record) (void)unlink(idx_path);
        return 1;
    }
    if (record)
    {
        static WfgOut out;
        struct stat ost;
        tp = wfg_now();
        const bool ok = wfg_out_create(&out) && wfg_finalize(&eng, &out) && stat(wfg_cfg.out_path, &ost) == 0;
        wfg_prof[4] += wfg_now() - tp;
        tp = wfg_now();
        if (ok)
        {
            out.h.key = key;
            out.h.obj_size = eng.elf_out_size;
            out.h.obj_hash = wfg_cfg.trust_stat ? (WfgHash){ 0u, 0u } : wfg_hash_bytes(eng.elf_out, eng.elf_out_size, NULL);
            out.h.time_pin = wfg_time_now();
            wfg_record_output(&out.h, &ost);
            if (!wfg_cache_write(idx_path, &out)) (void)unlink(idx_path);
        }
        else
        {
            (void)unlink(idx_path);
        }
        wfg_prof[5] += wfg_now() - tp;
    }
    return 0;
}

enum
{
    WFG_TRY_DONE = 0,    // the object is current: nothing had changed, or it was patched
    WFG_TRY_FULL = 1,    // compile the unit from scratch (the engine was not used)
    WFG_TRY_RETRY = 2,   // the engine was used; one more try, with the names in plan->extra, may patch it
    WFG_TRY_REFUSED = 3, // the engine was used; compile the unit from scratch in a fresh process
};

// A unit with an index: its inputs are checked against it, and when only function bodies changed the object is
// patched. wfg_cfg.out_path is the unit's object. Nothing is printed and the process goes on either way.
static int wfg_unit_try(WfgCache* cache, WfgPlan* plan, const char* idx_path, WfgHash key, const char* extra_names, const char** why, bool* patched)
{
    int result = WFG_TRY_FULL;
    *patched = false;
    uint64_t t0 = wfg_now();
    wfg_patch_how = NULL;
    const bool opened = wfg_cache_attach(cache, idx_path, key);
    wfg_times.open = wfg_now() - t0;
    if (opened)
    {
        t0 = wfg_now();
        const int v = wfg_verify(cache, &wfg_cfg, plan);
        wfg_times.verify = wfg_now() - t0;
        if (v == WFG_VERIFY_SAME)
        {
            t0 = wfg_now();
            const bool ok = wfg_output_is_current(cache->h, wfg_cfg.out_path);
            wfg_times.write = wfg_now() - t0;
            if (ok) result = WFG_TRY_DONE;
            else *why = "the object is not the one the last build left";
        }
        else if (v == WFG_VERIFY_EDITS)
        {
            // A patch reads most of the index: map it all in one call instead of a fault for every few pages. (A
            // server's kept mapping has been through this.)
            if (cache->geo == NULL) (void)madvise(cache->base, (size_t)cache->size, WFG_MADV_POPULATE_READ);
            // Names an earlier try of this compile found missing from its environment.
            if (extra_names != NULL && extra_names[0] != '\0')
            {
                plan->extra = (uint32_t*)wfg_alloc(((uint64_t)cache->h->sec[WFG_S_NAMES].cap + 64u) * sizeof(uint32_t));
                const char* q = extra_names;
                while (plan->extra != NULL && *q != '\0')
                {
                    const char* const comma = strchr(q, ',');
                    const size_t n = comma != NULL ? (size_t)(comma - q) : strlen(q);
                    const uint32_t name = n != 0u ? wfg_cache_find_name(cache, (const uint8_t*)q, (uint32_t)n) : 0u;
                    if (name != 0u) plan->extra[plan->extra_n++] = name;
                    q += n + (comma != NULL ? 1u : 0u);
                }
            }
            static char spare_path[1024];
            snprintf(spare_path, sizeof(spare_path), "%s/%016llx%016llx.obj", wfg_cfg.cache_dir, (unsigned long long)key.hi, (unsigned long long)key.lo);
            if (wfg_rebuild(cache, plan, wfg_cfg.out_path, spare_path))
            {
                *patched = true;
                result = WFG_TRY_DONE;
            }
            else
            {
                *why = plan->why != NULL ? plan->why : "the patch was refused";
                result = plan->retry && plan->extra_n != 0u ? WFG_TRY_RETRY : WFG_TRY_REFUSED;
            }
        }
        else
        {
            *why = plan->why;
        }
    }
    else
    {
        *why = "no usable cache";
    }
    // A server keeps the unit's mappings only past a build that left it in order.
    if (wfg_serving && result == WFG_TRY_DONE) wfg_kept_settle(cache);
    return result;
}

// Cache keys. A command's base is this build of the compiler, the working directory, and every argument that is
// neither an input, the output, nor one of graft's own. A unit's key is the base with its input; a batch's is the
// base with every input: a unit compiled alone and the same unit in a batch share one index.
static WfgHash wfg_key_base(int argc, char** argv, const int* in_arg, uint32_t in_count)
{
    static uint8_t keybuf[1 << 17];
    static uint8_t is_input[1 << 16];
    uint64_t kn = 0u;
    memset(is_input, 0, (size_t)(argc < (int)sizeof(is_input) ? argc + 1 : (int)sizeof(is_input)));
    kn += (uint64_t)snprintf((char*)keybuf, sizeof(keybuf), "%s%c", WFG_BUILD_STAMP, 0);
    if (getcwd((char*)keybuf + kn, sizeof(keybuf) - kn - 1u) != NULL) kn += strlen((char*)keybuf + kn) + 1u;
    for (uint32_t k = 0u; k < in_count; k += 1u)
    {
        if (in_arg[k] >= 0 && in_arg[k] < (int)sizeof(is_input)) is_input[in_arg[k]] = 1u;
    }
    for (int i = 1; i < argc; i += 1)
    {
        const char* const arg = argv[i];
        if ((strcmp(arg, "-o") == 0 || strcmp(arg, "--graft-dir") == 0) && i + 1 < argc) { i += 1; continue; }
        if (strncmp(arg, "--graft-", 8u) == 0) continue;
        if (i < (int)sizeof(is_input) && is_input[i] != 0u) continue;
        const size_t n = strlen(arg);
        if (kn + n + 2u < sizeof(keybuf))
        {
            memcpy(keybuf + kn, arg, n + 1u);
            kn += n + 1u;
        }
    }
    return wfg_hash_bytes(keybuf, kn, NULL);
}

static WfgHash wfg_key_unit(WfgHash base, const char* in_path)
{
    return wfg_hash_mix(base, wfg_hash_bytes((const uint8_t*)in_path, strlen(in_path), NULL));
}

// --- Batches: several units in one process ---------------------------------------------------------------------------
// `-c a.c b.c ...` writes a.o b.o ... into the working directory, as buster-wf-cc does. A manifest for the command
// lists every input file of every unit once, with a hash of the whole file: a build in which nothing changed reads
// each file once, compares, checks that the objects are in place, and opens no unit's index.

#define WFG_MAN_MAGIC UINT64_C(0x314e414d47465757)
#define WFG_MAN_VERSION 2u
#define WFG_MAN_FILE_SHARED 1u // some unit includes it: every unit without an index is taken to depend on it
#define WFG_MAN_FILE_FRESH 2u  // within one build: its hash and size are of the bytes this build compiled
#define WFG_MAN_UNIT_INDEXED 1u // the unit has an index: its file list is exact
#define WFG_MAN_UNIT_PLAIN 2u   // compiled without one: its list is its own file, and it depends on every shared file

typedef struct WfgManHeader WfgManHeader;
struct WfgManHeader
{
    uint64_t magic;
    uint32_t version;
    uint32_t nunits;
    uint32_t nfiles;
    uint32_t nids;
    uint64_t text_size;
    uint64_t total_size;
    WfgHash key;
};

typedef struct WfgManFile WfgManFile;
struct WfgManFile
{
    uint32_t path_off;
    uint32_t path_len;
    uint64_t size;
    int64_t mtime_ns;
    uint64_t ino;
    uint64_t dev;
    WfgHash hash;
    uint32_t hashed; // the hash is of this size and time's content
    uint32_t flags;
};

typedef struct WfgManUnit WfgManUnit;
struct WfgManUnit
{
    WfgHash key;
    uint32_t id0;
    uint32_t id_n;
    uint32_t valid;
    uint32_t pad;
    uint64_t out_dev;
    uint64_t out_ino;
    uint64_t out_size;
    int64_t out_mtime_ns;
};

typedef struct WfgBatchUnit WfgBatchUnit;
struct WfgBatchUnit
{
    const char* in_path;
    char out_path[512];
    char idx_path[1024];
    WfgHash key;
    bool dirty;
    bool plain;   // to be compiled without an index
    uint8_t mode; // 0 same by the manifest, 1 same by its index, 2 patched, 3 compiled and recorded, 4 compiled plainly
};

typedef struct WfgMan WfgMan;
struct WfgMan
{
    WfgManUnit* units;
    WfgManFile* files;
    uint32_t* ids;
    uint8_t* text;
    uint32_t nunits;
    uint32_t nfiles;
    uint32_t nids;
    uint64_t text_size;
    uint32_t* ht; // path -> file index + 1
    uint32_t ht_cap;
    bool changed;
};

static WfgCache wfg_bcache;
static WfgPlan wfg_bplan;
static WfgCache wfg_ucache; // a single unit's
static WfgPlan wfg_uplan;
static bool wfg_release_due; // a server's build is answered first, and what it held is let go after
static int64_t wfg_batch_start_ns;

static int64_t wfg_stat_mtime_ns(const struct stat* st)
{
    return (int64_t)st->st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_mtim.tv_nsec;
}

// The hash of a whole file, read once.
static bool wfg_hash_file(const char* path, WfgHash* out, struct stat* out_st)
{
    static uint8_t* buf;
    static uint64_t buf_cap;
    bool ok = false;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
        {
            const uint64_t size = (uint64_t)st.st_size;
            if (size >= (UINT64_C(1) << 18))
            {
                // A large file is hashed where the page cache holds it.
                void* const m = mmap(NULL, (size_t)size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
                if (m != MAP_FAILED)
                {
                    *out = wfg_hash_bytes((const uint8_t*)m, size, NULL);
                    *out_st = st;
                    ok = true;
                    (void)munmap(m, (size_t)size);
                }
            }
            else if (size + 64u > buf_cap)
            {
                buf_cap = (size + 64u + (UINT64_C(1) << 20)) & ~((UINT64_C(1) << 20) - 1u);
                buf = (uint8_t*)wfg_reserve(buf_cap);
            }
            uint64_t got = 0u;
            while (!ok && buf != NULL && got < size)
            {
                const ssize_t r = read(fd, buf + got, (size_t)(size - got));
                if (r <= 0) break;
                got += (uint64_t)r;
            }
            if (!ok && buf != NULL && got == size)
            {
                *out = wfg_hash_bytes(buf, size, NULL);
                *out_st = st;
                ok = true;
            }
        }
        (void)close(fd);
    }
    return ok;
}

static uint32_t wfg_man_file(WfgMan* m, const uint8_t* path, uint32_t len)
{
    uint32_t slot = wfg_name_hash(path, len) & (m->ht_cap - 1u);
    uint32_t found = UINT32_MAX;
    while (m->ht[slot] != 0u && found == UINT32_MAX)
    {
        const WfgManFile* const f = &m->files[m->ht[slot] - 1u];
        if (f->path_len == len && memcmp(m->text + f->path_off, path, len) == 0) found = m->ht[slot] - 1u;
        else slot = (slot + 1u) & (m->ht_cap - 1u);
    }
    if (found == UINT32_MAX && (uint64_t)(m->nfiles + 1u) * 2u <= m->ht_cap)
    {
        found = m->nfiles++;
        WfgManFile* const f = &m->files[found];
        memset(f, 0, sizeof(*f));
        f->path_off = (uint32_t)m->text_size;
        f->path_len = len;
        memcpy(m->text + m->text_size, path, len);
        m->text[m->text_size + len] = 0u;
        m->text_size += len + 1u;
        m->ht[slot] = found + 1u;
    }
    return found;
}

static bool wfg_man_create(WfgMan* m, uint32_t nunits)
{
    // The tables are reserved once a process (a server builds many manifests) and emptied for each.
    static WfgMan tables;
    if (tables.ht == NULL)
    {
        tables.ht_cap = 1u << 18;
        tables.units = (WfgManUnit*)wfg_reserve((uint64_t)2049u * sizeof(WfgManUnit));
        tables.files = (WfgManFile*)wfg_reserve((uint64_t)(tables.ht_cap / 2u) * sizeof(WfgManFile));
        tables.ids = (uint32_t*)wfg_reserve(UINT64_C(1) << 30);
        tables.text = (uint8_t*)wfg_reserve(UINT64_C(1) << 30);
        tables.ht = (uint32_t*)wfg_reserve((uint64_t)tables.ht_cap * sizeof(uint32_t));
    }
    else if (tables.ht != NULL && tables.units != NULL)
    {
        memset(tables.ht, 0, (size_t)tables.ht_cap * sizeof(uint32_t));
        memset(tables.units, 0, (size_t)2049u * sizeof(WfgManUnit));
    }
    *m = tables;
    m->nunits = nunits;
    m->nfiles = 0u;
    m->nids = 0u;
    m->text_size = 0u;
    m->changed = false;
    return nunits <= 2048u && m->units != NULL && m->files != NULL && m->ids != NULL && m->text != NULL && m->ht != NULL;
}

// Reads a manifest written for exactly these units.
static bool wfg_man_load(WfgMan* m, const char* path, WfgHash key, const WfgBatchUnit* units, uint32_t nunits)
{
    bool ok = false;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && (uint64_t)st.st_size >= sizeof(WfgManHeader))
        {
            void* const map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
            if (map != MAP_FAILED)
            {
                const WfgManHeader* const h = (const WfgManHeader*)map;
                const uint64_t need = sizeof(WfgManHeader) + (uint64_t)h->nunits * sizeof(WfgManUnit) + (uint64_t)h->nfiles * sizeof(WfgManFile) +
                                      (uint64_t)h->nids * sizeof(uint32_t) + h->text_size;
                if (h->magic == WFG_MAN_MAGIC && h->version == WFG_MAN_VERSION && h->nunits == nunits && wfg_hash_equal(h->key, key) &&
                    h->total_size == (uint64_t)st.st_size && need == h->total_size && (uint64_t)h->nfiles * 2u <= m->ht_cap)
                {
                    const uint8_t* q = (const uint8_t*)map + sizeof(WfgManHeader);
                    memcpy(m->units, q, (size_t)h->nunits * sizeof(WfgManUnit));
                    q += (uint64_t)h->nunits * sizeof(WfgManUnit);
                    memcpy(m->files, q, (size_t)h->nfiles * sizeof(WfgManFile));
                    q += (uint64_t)h->nfiles * sizeof(WfgManFile);
                    memcpy(m->ids, q, (size_t)h->nids * sizeof(uint32_t));
                    q += (uint64_t)h->nids * sizeof(uint32_t);
                    memcpy(m->text, q, (size_t)h->text_size);
                    m->nfiles = h->nfiles;
                    m->nids = h->nids;
                    m->text_size = h->text_size;
                    ok = true;
                    for (uint32_t u = 0u; u < nunits && ok; u += 1u) ok = wfg_hash_equal(m->units[u].key, units[u].key);
                    for (uint32_t f = 0u; f < m->nfiles && ok; f += 1u)
                    {
                        const WfgManFile* const mf = &m->files[f];
                        uint32_t slot = wfg_name_hash(m->text + mf->path_off, mf->path_len) & (m->ht_cap - 1u);
                        while (m->ht[slot] != 0u) slot = (slot + 1u) & (m->ht_cap - 1u);
                        m->ht[slot] = f + 1u;
                    }
                }
                (void)munmap(map, (size_t)st.st_size);
            }
        }
        (void)close(fd);
    }
    if (!ok)
    {
        memset(m->units, 0, (size_t)nunits * sizeof(WfgManUnit));
        memset(m->ht, 0, (size_t)m->ht_cap * sizeof(uint32_t));
        m->nfiles = 0u;
        m->nids = 0u;
        m->text_size = 0u;
    }
    return ok;
}

static bool wfg_man_write(WfgMan* m, const char* path, WfgHash key)
{
    // Unit file lists were appended as units were refreshed: written back, each unit's list stands once, and a file
    // that no list holds and no unit includes is dropped.
    static uint32_t* packed;
    static uint32_t* remap;
    if (packed == NULL) packed = (uint32_t*)wfg_reserve(UINT64_C(1) << 30);
    if (remap == NULL) remap = (uint32_t*)wfg_reserve((uint64_t)(m->ht_cap / 2u + 1u) * sizeof(uint32_t));
    if (packed != NULL && remap != NULL)
    {
        for (uint32_t f = 0u; f < m->nfiles; f += 1u) remap[f] = (m->files[f].flags & WFG_MAN_FILE_SHARED) != 0u ? 1u : 0u;
        for (uint32_t u = 0u; u < m->nunits; u += 1u)
        {
            const WfgManUnit* const mu = &m->units[u];
            for (uint32_t k = 0u; mu->valid != 0u && k < mu->id_n; k += 1u) remap[m->ids[mu->id0 + k]] = 1u;
        }
        uint32_t nf = 0u;
        for (uint32_t f = 0u; f < m->nfiles; f += 1u)
        {
            if (remap[f] == 0u)
            {
                remap[f] = UINT32_MAX;
                continue;
            }
            m->files[nf] = m->files[f];
            remap[f] = nf++;
        }
        m->nfiles = nf;
        uint32_t n = 0u;
        for (uint32_t u = 0u; u < m->nunits; u += 1u)
        {
            WfgManUnit* const mu = &m->units[u];
            if (mu->valid == 0u)
            {
                mu->id0 = 0u;
                mu->id_n = 0u;
                continue;
            }
            for (uint32_t k = 0u; k < mu->id_n; k += 1u) packed[n + k] = remap[m->ids[mu->id0 + k]];
            mu->id0 = n;
            n += mu->id_n;
        }
        memcpy(m->ids, packed, (size_t)n * sizeof(uint32_t));
        m->nids = n;
    }
    WfgManHeader h;
    memset(&h, 0, sizeof(h));
    h.magic = WFG_MAN_MAGIC;
    h.version = WFG_MAN_VERSION;
    h.nunits = m->nunits;
    h.nfiles = m->nfiles;
    h.nids = m->nids;
    h.text_size = m->text_size;
    h.key = key;
    h.total_size = sizeof(h) + (uint64_t)m->nunits * sizeof(WfgManUnit) + (uint64_t)m->nfiles * sizeof(WfgManFile) +
                   (uint64_t)m->nids * sizeof(uint32_t) + m->text_size;
    char tmp[1100];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    bool ok = false;
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        uint64_t off = 0u;
        ok = wfg_write_all(fd, &h, sizeof(h), off);
        off += sizeof(h);
        ok = ok && wfg_write_all(fd, m->units, (uint64_t)m->nunits * sizeof(WfgManUnit), off);
        off += (uint64_t)m->nunits * sizeof(WfgManUnit);
        ok = ok && wfg_write_all(fd, m->files, (uint64_t)m->nfiles * sizeof(WfgManFile), off);
        off += (uint64_t)m->nfiles * sizeof(WfgManFile);
        ok = ok && wfg_write_all(fd, m->ids, (uint64_t)m->nids * sizeof(uint32_t), off);
        off += (uint64_t)m->nids * sizeof(uint32_t);
        ok = ok && wfg_write_all(fd, m->text, m->text_size, off);
        if (close(fd) != 0) ok = false;
        if (ok) ok = rename(tmp, path) == 0;
        if (!ok) (void)unlink(tmp);
    }
    return ok;
}

// One unit of a batch that has, or is to get, an index: compiled by this driver in a process of its own, exactly as
// if it had been named alone on a command line. (The engine is not carried from one such unit to the next: a
// gate found units compiled with an earlier unit's macro state that way.)
static int wfg_batch_child(WfgBatchUnit* u, int argc, char** argv, const uint8_t* is_input, int own_arg)
{
    static char* cv[4096];
    int cn = 0;
    cv[cn++] = (char*)"/proc/self/exe";
    for (int i = 1; i < argc && cn < 4080; i += 1)
    {
        if (is_input[i] != 0u && i != own_arg) continue;
        if (strcmp(argv[i], "--graft-stats") == 0 || strcmp(argv[i], "--graft-record-all") == 0 || strcmp(argv[i], "--graft-defer-index") == 0) continue;
        cv[cn++] = argv[i];
    }
    cv[cn++] = (char*)"--graft-stats";
    cv[cn++] = (char*)"--graft-unit";
    cv[cn++] = (char*)"-o";
    cv[cn++] = u->out_path;
    cv[cn] = NULL;
    int pfd[2];
    if (pipe(pfd) != 0) return 1;
    const pid_t pid = fork();
    if (pid == 0)
    {
        (void)dup2(pfd[1], 2);
        (void)close(pfd[0]);
        (void)close(pfd[1]);
        (void)unsetenv("WFG_EXTRA_NAMES");
        (void)unsetenv("WFG_RETRY");
        execv(cv[0], cv);
        _exit(127);
    }
    (void)close(pfd[1]);
    static char err[1 << 15];
    size_t got = 0u;
    while (pid > 0)
    {
        const ssize_t r = read(pfd[0], err + got, sizeof(err) - 1u - got);
        if (r <= 0) break;
        got += (size_t)r;
        if (got + 1u >= sizeof(err)) break;
    }
    err[got] = '\0';
    (void)close(pfd[0]);
    int status = 1;
    if (pid > 0)
    {
        int st = 0;
        if (waitpid(pid, &st, 0) == pid && WIFEXITED(st)) status = WEXITSTATUS(st);
    }
    // The last line of the child's statistics says how it ended (a refused patch is followed by a full compile).
    u->mode = 3u;
    const char* last = NULL;
    for (const char* q = err; (q = strstr(q, "graft: ")) != NULL; q += 7) last = q;
    if (last != NULL)
    {
        if (strncmp(last, "graft: same", 11u) == 0) u->mode = 1u;
        else if (strncmp(last, "graft: splice", 13u) == 0) u->mode = 2u;
    }
    if (status != 0)
    {
        // Pass the compiler's own message on.
        for (const char* q = err; *q != '\0';)
        {
            const char* const e = strchr(q, '\n');
            const size_t n = e != NULL ? (size_t)(e - q) + 1u : strlen(q);
            if (strncmp(q, "graft: ", 7u) != 0) (void)fwrite(q, 1u, n, stderr);
            q += n;
        }
    }
    return status;
}

// After a unit was compiled or patched: its files and its object's identity, from its index, into the manifest.
static bool wfg_batch_refresh(WfgMan* m, uint32_t ui, const WfgBatchUnit* u)
{
    WfgCache* const c = &wfg_bcache;
    wfg_unit_release(c, &wfg_bplan);
    bool ok = wfg_cache_open(c, u->idx_path, u->key);
    WfgManUnit* const mu = &m->units[ui];
    mu->key = u->key;
    mu->valid = 0u;
    if (ok)
    {
        mu->id0 = m->nids;
        for (uint32_t f = 0u; f < c->nfiles && ok; f += 1u)
        {
            const WfgFile* const cf = &c->files[f];
            const uint32_t gid = wfg_man_file(m, c->text + cf->path_off, cf->path_len);
            if (gid == UINT32_MAX)
            {
                ok = false;
                break;
            }
            WfgManFile* const mf = &m->files[gid];
            if (mf->size != cf->size || mf->mtime_ns != cf->mtime_ns || mf->ino != cf->ino || mf->dev != cf->dev)
            {
                mf->size = cf->size;
                mf->mtime_ns = cf->mtime_ns;
                mf->ino = cf->ino;
                mf->dev = cf->dev;
                mf->hashed = 0u;
            }
            m->ids[m->nids++] = gid;
        }
        mu->id_n = m->nids - mu->id0;
        mu->out_dev = c->h->out_dev;
        mu->out_ino = c->h->out_ino;
        mu->out_size = c->h->out_size;
        mu->out_mtime_ns = c->h->out_mtime_ns;
        mu->valid = ok ? 1u : 0u;
    }
    wfg_unit_release(c, &wfg_bplan);
    m->changed = true;
    return ok;
}

// Units that have no index and are not being edited: compiled one after another in the engine's batch mode, as
// buster-wf-cc compiles several inputs, with nothing recorded. In the manifest such a unit lists its own file and
// depends on every file any unit of the batch includes: what the engine opened across the pass.
// A file a plain compile read, with its bytes as the engine holds them: hashed once a build, where they lie.
static void wfg_man_fresh(WfgManFile* mf, const uint8_t* bytes, uint64_t size)
{
    if ((mf->flags & WFG_MAN_FILE_FRESH) == 0u)
    {
        mf->flags |= WFG_MAN_FILE_FRESH;
        mf->hashed = 0u;
        mf->size = size;
        if (!wfg_cfg.trust_stat) mf->hash = wfg_hash_bytes(bytes, size, NULL);
    }
}

static int wfg_batch_plain(WfgMan* m, WfgBatchUnit* units, uint32_t nunits, uint32_t nplain)
{
    int rc = 0;
    WfGraft* const recorder = eng.graft;
    bool first = !wfg_engine_ready;
    if (first)
    {
        // One unit gets the engine the production driver would give it.
        uint32_t init_flags = BUSTER_WF_INIT_ALREADY_ZERO;
        if (nunits == 1u)
        {
            struct stat ist;
            init_flags |= stat(units[0].in_path, &ist) == 0 && ist.st_size < 65536 ? BUSTER_WF_INIT_MEDIUM_UNIT : BUSTER_WF_INIT_LARGE_SINGLE;
        }
        wfg_huge_pages(true);
        if (!wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, init_flags))
        {
            fprintf(stderr, "fatal error: wavefront engine init failed\n");
            return 1;
        }
        wfg_engine_ready = true;
        wfg_apply_args(&eng, &wfg_args);
    }
    eng.graft = NULL;
    eng.batch_mode = nplain > 1u;
    uint32_t nlazy = 0u;
    for (uint32_t u = 0u; u < nunits; u += 1u) nlazy += (units[u].plain || m->units[u].valid == WFG_MAN_UNIT_PLAIN) ? 1u : 0u;
    // Every header the pass opens is shared. When the pass compiles every unit that has no index, the shared set is
    // exactly that; otherwise the files it opens are added to it.
    if (nplain == nlazy)
    {
        for (uint32_t f = 0u; f < m->nfiles; f += 1u) m->files[f].flags &= ~WFG_MAN_FILE_SHARED;
    }
    for (uint32_t u = 0u; u < nunits && rc == 0; u += 1u)
    {
        WfgBatchUnit* const bu = &units[u];
        if (!bu->dirty || !bu->plain) continue;
        const uint64_t t0 = wfg_now();
        if (!first) wf_engine_reset_warm(&eng);
        first = false;
        wfg_prof[0] += wfg_now() - t0;
        // As the production driver compiles a batch's unit: through the engine's preamble pool, which gives a unit
        // whose leading #include block an earlier unit of this batch had the state that block leaves.
        uint64_t t1 = wfg_now();
        const bool compiled = wf_compile_unit_pooled(&eng, bu->in_path, false);
        wfg_prof[2] += wfg_now() - t1;
        t1 = wfg_now();
        struct stat ost;
        if (!compiled || !wf_write_elf_file(&eng, bu->out_path) || stat(bu->out_path, &ost) != 0)
        {
            fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", bu->in_path, eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
            m->units[u].valid = 0u;
            m->changed = true;
            rc = 1;
            break;
        }
        wfg_prof[3] += wfg_now() - t1;
        bu->mode = 4u;
        // The unit's own file, as the engine named it.
        WfgManUnit* const mu = &m->units[u];
        const uint32_t gid = wfg_man_file(m, eng.src + eng.inc_stack[0].file_path_off, eng.inc_stack[0].file_path_len);
        mu->key = bu->key;
        mu->valid = 0u;
        // Every other file it opened: shared. This is the list that also holds a file reached by #include_next, of
        // which the engine keeps no copy for later units.
        for (uint32_t hc = 0u; hc < eng.hdr_cache_count && rc == 0; hc += 1u)
        {
            const WfHdrCacheEntry* const ce = &eng.hdr_cache[hc];
            const uint32_t hid = wfg_man_file(m, eng.src + ce->path_off, ce->path_len);
            if (hid == UINT32_MAX)
            {
                rc = 1;
                break;
            }
            m->files[hid].flags |= WFG_MAN_FILE_SHARED;
            wfg_man_fresh(&m->files[hid], eng.src + ce->src_start, ce->src_end - ce->src_start);
        }
        if (gid != UINT32_MAX) wfg_man_fresh(&m->files[gid], eng.src + eng.inc_stack[0].src_start, (uint64_t)eng.src_len);
        if (gid != UINT32_MAX)
        {
            mu->id0 = m->nids;
            m->ids[m->nids++] = gid;
            mu->id_n = 1u;
            mu->out_dev = (uint64_t)ost.st_dev;
            mu->out_ino = (uint64_t)ost.st_ino;
            mu->out_size = (uint64_t)ost.st_size;
            mu->out_mtime_ns = wfg_stat_mtime_ns(&ost);
            mu->valid = WFG_MAN_UNIT_PLAIN;
        }
        m->changed = true;
    }
    if (rc == 0)
    {
        for (uint32_t v = 0u; v < eng.vfs_count; v += 1u)
        {
            const WfVfsEntry* const ve = &eng.vfs_entries[v];
            const uint32_t gid = wfg_man_file(m, eng.src + ve->path_off, ve->path_len);
            if (gid == UINT32_MAX)
            {
                rc = 1;
                break;
            }
            m->files[gid].flags |= WFG_MAN_FILE_SHARED;
            wfg_man_fresh(&m->files[gid], eng.src + ve->src_start, ve->src_end - ve->src_start);
        }
    }
    // What a file is now is what was compiled, unless it was written so close to the build that it could have
    // changed while it was compiled: then it gets no identity, and the next build compiles again. The hash is of the
    // bytes the engine read, which for a settled file of the same size are the file's.
    for (uint32_t f = 0u; f < m->nfiles; f += 1u)
    {
        WfgManFile* const mf = &m->files[f];
        struct stat st;
        const bool fresh = (mf->flags & WFG_MAN_FILE_FRESH) != 0u;
        mf->flags &= ~WFG_MAN_FILE_FRESH;
        if ((fresh || mf->hashed == 0u) && stat((const char*)(m->text + mf->path_off), &st) == 0)
        {
            const bool settled = wfg_stat_mtime_ns(&st) + INT64_C(10000000) < wfg_batch_start_ns;
            mf->hashed = fresh && settled && !wfg_cfg.trust_stat && (uint64_t)st.st_size == mf->size ? 1u : 0u;
            mf->size = (uint64_t)st.st_size;
            mf->mtime_ns = settled ? wfg_stat_mtime_ns(&st) : 0;
            mf->ino = (uint64_t)st.st_ino;
            mf->dev = (uint64_t)st.st_dev;
        }
        else if (fresh)
        {
            mf->hashed = 0u;
        }
    }
    eng.batch_mode = false;
    eng.graft = recorder;
    return rc;
}

static int wfg_batch_main(const char** in_files, const int* in_arg, uint32_t in_count, int argc, char** argv)
{
    {
        struct timespec now;
        (void)clock_gettime(CLOCK_REALTIME, &now);
        wfg_batch_start_ns = (int64_t)now.tv_sec * INT64_C(1000000000) + (int64_t)now.tv_nsec;
    }
    static WfgBatchUnit units[2048];
    const WfgHash base_key = wfg_key_base(argc, argv, in_arg, in_count);
    WfgHash batch_key = base_key;
    for (uint32_t u = 0u; u < in_count; u += 1u)
    {
        WfgBatchUnit* const bu = &units[u];
        const WfgHash key = wfg_key_unit(base_key, in_files[u]);
        batch_key = wfg_hash_mix(batch_key, key);
        bu->in_path = in_files[u];
        bu->key = key;
        const char* const slash = strrchr(in_files[u], '/');
        const char* const base = slash != NULL ? slash + 1 : in_files[u];
        size_t blen = strlen(base);
        if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
        if (in_count == 1u && wfg_cfg.out_path != NULL) snprintf(bu->out_path, sizeof(bu->out_path), "%s", wfg_cfg.out_path);
        else snprintf(bu->out_path, sizeof(bu->out_path), "%.*s.o", (int)blen, base);
        snprintf(bu->idx_path, sizeof(bu->idx_path), "%s/%016llx%016llx.idx", wfg_cfg.cache_dir, (unsigned long long)key.hi, (unsigned long long)key.lo);
        bu->dirty = true;
    }
    static char man_path[1024];
    snprintf(man_path, sizeof(man_path), "%s/%016llx%016llx.man", wfg_cfg.cache_dir, (unsigned long long)batch_key.hi, (unsigned long long)batch_key.lo);

    static WfgMan man;
    if (!wfg_man_create(&man, in_count))
    {
        fprintf(stderr, "fatal error: graft batch: out of memory\n");
        return 1;
    }
    uint32_t n_changed_files = 0u;
    static uint8_t file_changed[1 << 17];
    const bool have_man = getenv("WFG_FORCE_FULL") == NULL && wfg_man_load(&man, man_path, batch_key, units, in_count);
    if (have_man)
    {
        // Every input file of the batch, once.
        bool shared_changed = false;
        for (uint32_t f = 0u; f < man.nfiles; f += 1u)
        {
            WfgManFile* const mf = &man.files[f];
            const char* const path = (const char*)(man.text + mf->path_off);
            bool same = false;
            struct stat st;
            if (wfg_cfg.trust_stat)
            {
                same = stat(path, &st) == 0 && (uint64_t)st.st_size == mf->size && wfg_stat_mtime_ns(&st) == mf->mtime_ns &&
                       (uint64_t)st.st_ino == mf->ino && (uint64_t)st.st_dev == mf->dev;
            }
            else
            {
                WfgHash hash;
                if (mf->hashed != 0u && wfg_hash_file(path, &hash, &st) && wfg_hash_equal(hash, mf->hash))
                {
                    same = true;
                    if ((uint64_t)st.st_size != mf->size || wfg_stat_mtime_ns(&st) != mf->mtime_ns || (uint64_t)st.st_ino != mf->ino ||
                        (uint64_t)st.st_dev != mf->dev)
                    {
                        // The same bytes under a new time: remembered, so that a build that trusts stat agrees.
                        mf->size = (uint64_t)st.st_size;
                        mf->mtime_ns = wfg_stat_mtime_ns(&st);
                        mf->ino = (uint64_t)st.st_ino;
                        mf->dev = (uint64_t)st.st_dev;
                        man.changed = true;
                    }
                }
            }
            file_changed[f] = same ? 0u : 1u;
            n_changed_files += same ? 0u : 1u;
            if (!same && (mf->flags & WFG_MAN_FILE_SHARED) != 0u) shared_changed = true;
            if (!same)
            {
                // Every unit that reads it is rebuilt below: what the manifest held for it names bytes no object
                // comes from any more. It gets a hash again once its new identity is settled.
                mf->hashed = 0u;
                mf->mtime_ns = 0;
                mf->ino = 0u;
                man.changed = true;
            }
        }
        for (uint32_t u = 0u; u < in_count; u += 1u)
        {
            const WfgManUnit* const mu = &man.units[u];
            bool own_changed = false;
            for (uint32_t k = 0u; k < mu->id_n; k += 1u) own_changed = own_changed || file_changed[man.ids[mu->id0 + k]] != 0u;
            bool dirty = mu->valid == 0u || own_changed || (mu->valid == WFG_MAN_UNIT_PLAIN && shared_changed);
            if (!dirty)
            {
                struct stat st;
                dirty = !(stat(units[u].out_path, &st) == 0 && (uint64_t)st.st_dev == mu->out_dev && (uint64_t)st.st_ino == mu->out_ino &&
                          (uint64_t)st.st_size == mu->out_size && wfg_stat_mtime_ns(&st) == mu->out_mtime_ns);
            }
            units[u].dirty = dirty;
            // A unit gets an index when its own file is edited: the next edit there is then a patch. An index is
            // used when the unit's own file is all that changed for it. A unit that is rebuilt for a header, or
            // for the first time, is compiled plainly, as fast as a batch can be, and an index it had is dropped.
            bool other_changed = false;
            for (uint32_t k = 1u; k < mu->id_n; k += 1u) other_changed = other_changed || file_changed[man.ids[mu->id0 + k]] != 0u;
            const bool main_changed = mu->id_n != 0u && file_changed[man.ids[mu->id0]] != 0u;
            if (mu->valid == WFG_MAN_UNIT_INDEXED) units[u].plain = dirty && other_changed;
            else units[u].plain = dirty && !(mu->valid == WFG_MAN_UNIT_PLAIN && main_changed && !shared_changed);
            if (wfg_cfg.record_all && dirty && mu->valid != WFG_MAN_UNIT_INDEXED) units[u].plain = false;
            // A command with one unit is somebody's edit loop on that unit: whatever changed, it gets its index now,
            // unless a server asked for this compile: then it is plain, and the server records once it has answered.
            if (in_count == 1u && dirty && mu->valid != 0u) units[u].plain = wfg_defer_index;
        }
    }
    else
    {
        for (uint32_t u = 0u; u < in_count; u += 1u)
        {
            units[u].dirty = true;
            units[u].plain = !wfg_cfg.record_all;
        }
    }
    // Many units to give or keep an index at once is not somebody editing a file: all of them are compiled plainly.
    {
        uint32_t nrec = 0u;
        for (uint32_t u = 0u; u < in_count; u += 1u) nrec += (units[u].dirty && !units[u].plain) ? 1u : 0u;
        if (nrec > 8u && !wfg_cfg.record_all)
        {
            for (uint32_t u = 0u; u < in_count; u += 1u)
            {
                if (units[u].dirty) units[u].plain = true;
            }
        }
    }
    if (wfg_serving)
    {
        // A server compiles nothing but reduced units. It settles a build in which nothing changed, and one in which
        // a single unit with an index changed; anything else is a command of its own.
        uint32_t nd = 0u;
        uint32_t only = 0u;
        for (uint32_t u = 0u; u < in_count; u += 1u)
        {
            if (units[u].dirty)
            {
                nd += 1u;
                only = u;
            }
        }
        if (nd > 1u || (nd == 1u && (units[only].plain || !have_man))) return WFG_RUN_ONESHOT;
        // A command's one unit that changed and has no index (its recording was overtaken by another edit): compiled
        // plainly by a command of its own, and recorded once the answer is out, like any first build.
        if (nd == 1u && in_count == 1u && man.units[only].valid != WFG_MAN_UNIT_INDEXED) return WFG_RUN_ONESHOT;
    }
    static uint8_t is_input[1 << 16];
    memset(is_input, 0, (size_t)(argc < (int)sizeof(is_input) ? argc + 1 : (int)sizeof(is_input)));
    for (uint32_t u = 0u; u < in_count; u += 1u)
    {
        if (in_arg[u] >= 0 && in_arg[u] < (int)sizeof(is_input)) is_input[in_arg[u]] = 1u;
        if (units[u].dirty && units[u].plain)
        {
            // No index stands for an object compiled plainly.
            (void)unlink(units[u].idx_path);
        }
    }

    int rc = 0;
    uint32_t counts[5] = { 0u, 0u, 0u, 0u, 0u };
    uint32_t nplain = 0u;
    for (uint32_t u = 0u; u < in_count; u += 1u)
    {
        if (!units[u].dirty) counts[0] += 1u;
        else if (units[u].plain) nplain += 1u;
    }
    // Units with an index, or about to get one: each in a process of its own, where what it compiles is what a
    // command for it alone would. One exception saves that process: when a single unit of the batch changed and it
    // has an index, the check and the patch happen here (this process's engine is still unused), and the unit gets
    // its own process only if that does not settle it.
    uint32_t ndirty = 0u;
    for (uint32_t u = 0u; u < in_count; u += 1u) ndirty += units[u].dirty ? 1u : 0u;
    for (uint32_t u = 0u; u < in_count && rc == 0; u += 1u)
    {
        if (!units[u].dirty || units[u].plain) continue;
        bool settled = false;
        if (ndirty == 1u && have_man && man.units[u].valid == WFG_MAN_UNIT_INDEXED && (!wfg_engine_ready || wfg_serving) &&
            getenv("WFG_BATCH_CHILD") == NULL)
        {
            const char* const saved_in = wfg_cfg.in_path;
            const char* const saved_out = wfg_cfg.out_path;
            wfg_cfg.in_path = units[u].in_path;
            wfg_cfg.out_path = units[u].out_path;
            const char* why = NULL;
            bool patched = false;
            wfg_unit_release(&wfg_bcache, &wfg_bplan);
            const int r = wfg_unit_try(&wfg_bcache, &wfg_bplan, units[u].idx_path, units[u].key, NULL, &why, &patched);
            wfg_unit_release(&wfg_bcache, &wfg_bplan);
            if (wfg_serving && r != WFG_TRY_DONE) wfg_kept_drop();
            wfg_cfg.in_path = saved_in;
            wfg_cfg.out_path = saved_out;
            if (r == WFG_TRY_DONE)
            {
                units[u].mode = patched ? 2u : 1u;
                settled = true;
            }
            else if (r != WFG_TRY_FULL)
            {
                wfg_serve_tainted = true;
            }
        }
        if (!settled)
        {
            if (wfg_serving) wfg_kept_drop(); // the unit's own process may write what is kept mapped here
            rc = wfg_batch_child(&units[u], argc, argv, is_input, in_arg[u]);
        }
        if (rc == 0)
        {
            counts[units[u].mode] += 1u;
            const uint64_t tr = wfg_now();
            (void)wfg_batch_refresh(&man, u, &units[u]);
            wfg_prof[6] += wfg_now() - tr;
        }
        else
        {
            man.units[u].valid = 0u;
            man.changed = true;
        }
    }
    // The rest: one after another in the engine's batch mode, with no recording.
    if (nplain != 0u && rc == 0)
    {
        rc = wfg_batch_plain(&man, units, in_count, nplain);
        counts[4] += nplain;
    }
    const uint64_t tm = wfg_now();
    if (man.changed)
    {
        // Whole-file hashes are filled in for files that are new or changed.
        if (!wfg_cfg.trust_stat)
        {
            for (uint32_t f = 0u; f < man.nfiles; f += 1u)
            {
                WfgManFile* const mf = &man.files[f];
                if (mf->hashed != 0u) continue;
                struct stat st;
                WfgHash hash;
                if (wfg_hash_file((const char*)(man.text + mf->path_off), &hash, &st) && (uint64_t)st.st_size == mf->size &&
                    wfg_stat_mtime_ns(&st) == mf->mtime_ns)
                {
                    mf->hash = hash;
                    mf->hashed = 1u;
                }
            }
        }
        if (!wfg_man_write(&man, man_path, batch_key)) (void)unlink(man_path);
    }
    wfg_prof[7] += wfg_now() - tm;
    if (wfg_cfg.stats && getenv("WFG_PROFILE") != NULL)
    {
        fprintf(stderr, "graft: batch profile us: prepare=%.0f read=%.0f compile=%.0f object=%.0f finalize=%.0f index=%.0f refresh=%.0f manifest=%.0f\n",
                (double)wfg_prof[0] / 1e3, (double)wfg_prof[1] / 1e3, (double)wfg_prof[2] / 1e3, (double)wfg_prof[3] / 1e3, (double)wfg_prof[4] / 1e3,
                (double)wfg_prof[5] / 1e3, (double)wfg_prof[6] / 1e3, (double)wfg_prof[7] / 1e3);
        if (nplain > 1u) wf_pre_pool_report(&eng, stderr);
    }
    if (wfg_cfg.stats)
    {
        fprintf(stderr, "graft: batch total=%.1fus units=%u same=%u same-by-index=%u patched=%u recorded=%u plain=%u files=%u changed-files=%u\n",
                (double)(wfg_now() - wfg_times.t0) / 1e3, in_count, counts[0], counts[1], counts[2], counts[3], counts[4], man.nfiles, n_changed_files);
    }
    return rc;
}

// One command. In a server it returns WFG_RUN_ONESHOT for whatever needs a compile that is not a reduced unit's, and
// otherwise leaves nothing mapped or open behind it.
static int wfg_run(int argc, char** argv)
{
    WfgArgs* const a = &wfg_args;
    static const char* in_files[2048];
    static int in_arg[2048];
    uint32_t in_count = 0u;
    wfg_patch_how = NULL;
    if (wfg_serving)
    {
        memset(&wfg_args, 0, sizeof(wfg_args));
        memset(&wfg_cfg, 0, sizeof(wfg_cfg));
        memset(wfg_prof, 0, sizeof(wfg_prof));
        const uint64_t t0 = wfg_times.t0;
        memset(&wfg_times, 0, sizeof(wfg_times));
        wfg_times.t0 = t0;
    }
    bool graft_off = !wfg_serving && getenv("BUSTER_GRAFT_OFF") != NULL;
    bool force_full = !wfg_serving && getenv("WFG_FORCE_FULL") != NULL;
    bool graft_info = false;
    bool graft_census = false;
    bool graft_unit = false; // this process is one unit's own: it records or uses the unit's index
    wfg_cfg.cache_dir = getenv("BUSTER_GRAFT_DIR");
    wfg_cfg.argc = argc;
    wfg_cfg.argv = argv;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const arg = argv[i];
        if (strcmp(arg, "-c") == 0 || strcmp(arg, "-pipe") == 0 || strcmp(arg, "-pthread") == 0 || strcmp(arg, "-MMD") == 0 ||
            strcmp(arg, "-MD") == 0 || strcmp(arg, "-MP") == 0)
        {
            continue;
        }
        else if (strcmp(arg, "--graft-dir") == 0 && i + 1 < argc) wfg_cfg.cache_dir = argv[++i];
        else if (strcmp(arg, "--graft-trust-stat") == 0) wfg_cfg.trust_stat = true;
        else if (strcmp(arg, "--graft-stats") == 0) wfg_cfg.stats = true;
        else if (strcmp(arg, "--graft-unit") == 0) graft_unit = true;
        else if (strcmp(arg, "--graft-index") == 0) wfg_index_only = true;
        else if (strcmp(arg, "--graft-defer-index") == 0) wfg_defer_index = true;
        else if (strcmp(arg, "--graft-no-splice") == 0) wfg_cfg.no_splice = true;
        else if (strcmp(arg, "--graft-record-all") == 0) wfg_cfg.record_all = true;
        else if (strcmp(arg, "--graft-off") == 0) graft_off = true;
        else if (strcmp(arg, "--graft-info") == 0) graft_info = true;
        else if (strcmp(arg, "--graft-census") == 0) graft_census = true;
        else if (strcmp(arg, "-nostdinc") == 0) a->pp_nostdinc = true;
        else if (strcmp(arg, "-o") == 0 && i + 1 < argc) wfg_cfg.out_path = argv[++i];
        else if (strcmp(arg, "--tile-target") == 0 && i + 1 < argc) a->tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if ((strcmp(arg, "-MF") == 0 || strcmp(arg, "-MT") == 0 || strcmp(arg, "-MQ") == 0 || strcmp(arg, "-x") == 0) && i + 1 < argc) i += 1;
        else if (strncmp(arg, "-I", 2u) == 0)
        {
            const char* dir = arg[2] != '\0' ? (arg + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (dir != NULL && a->inc_dir_count < BUSTER_WF_MAX_INC_DIRS) a->inc_dirs[a->inc_dir_count++] = dir;
        }
        else if ((strcmp(arg, "-isystem") == 0 || strcmp(arg, "-iquote") == 0) && i + 1 < argc)
        {
            if (a->inc_dir_count < BUSTER_WF_MAX_INC_DIRS) a->inc_dirs[a->inc_dir_count++] = argv[++i];
        }
        else if (strncmp(arg, "-D", 2u) == 0)
        {
            const char* def = arg[2] != '\0' ? (arg + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (def != NULL && a->cli_define_count < BUSTER_WF_MAX_CLI_DEFS) a->cli_defines[a->cli_define_count++] = def;
        }
        else if (strncmp(arg, "-U", 2u) == 0)
        {
            const char* ud = arg[2] != '\0' ? (arg + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (ud != NULL && a->cli_undef_count < 64u) a->cli_undefs[a->cli_undef_count++] = ud;
        }
        else if (strcmp(arg, "-include") == 0 && i + 1 < argc)
        {
            if (a->cli_include_count < 16u) a->cli_includes[a->cli_include_count++] = argv[++i];
        }
        else if (strncmp(arg, "-std=c", 6u) == 0) a->pp_strict_ansi = true;
        else if (arg[0] == '-') continue;
        else if (in_count < 2048u)
        {
            in_arg[in_count] = i;
            in_files[in_count++] = arg;
        }
    }
    const bool cached = !graft_off && wfg_cfg.cache_dir != NULL && wfg_cfg.cache_dir[0] != '\0';
    if (cached) wfg_huge_pages(false);
    // A unit's own process is there to record or use its index: nothing is put off in it.
    if (graft_unit) wfg_defer_index = false;
    if (wfg_serving)
    {
        // What a server leaves to a command of its own without looking further: anything that is not a plain cached
        // build, and a command with other flags than the one its engine was set up with.
        if (!cached || graft_info || graft_census || graft_unit || wfg_cfg.record_all || wfg_cfg.no_splice || in_count == 0u || wfg_index_only)
        {
            return WFG_RUN_ONESHOT;
        }
        wfg_cur_sig = wfg_key_base(argc, argv, in_arg, in_count);
        if (wfg_engine_ready && !wfg_hash_equal(wfg_cur_sig, wfg_engine_sig)) return WFG_RUN_ONESHOT;
    }
    if (in_count > 1u && wfg_cfg.out_path == NULL && cached && !graft_info && !graft_census)
    {
        return wfg_batch_main(in_files, in_arg, in_count, argc, argv);
    }
    wfg_last_single = false;
    wfg_last_needs_full = false;
    if (in_count == 1u && cached)
    {
        const WfgHash k = wfg_key_unit(wfg_key_base(argc, argv, in_arg, in_count), in_files[0]);
        snprintf(wfg_last_idx, sizeof(wfg_last_idx), "%s/%016llx%016llx.idx", wfg_cfg.cache_dir, (unsigned long long)k.hi, (unsigned long long)k.lo);
        wfg_last_single = true;
    }
    if (in_count == 1u && cached && !graft_info && !graft_census && !graft_unit && !force_full && !wfg_cfg.record_all && !wfg_index_only)
    {
        // One unit with no index yet is a batch of one: its first build records nothing (it costs what the engine
        // costs), and the unit gets its index when its own file is first edited.
        if (access(wfg_last_idx, F_OK) != 0) return wfg_batch_main(in_files, in_arg, in_count, argc, argv);
    }
    if (in_count != 1u)
    {
        if (wfg_serving) return WFG_RUN_ONESHOT;
        fprintf(stderr, "usage: buster-wf-graft [--graft-dir DIR] [--graft-trust-stat] [--graft-stats] [-I dir] [-D NAME[=VAL]] -c input.c [-o output.o]\n");
        return 1;
    }
    wfg_cfg.in_path = in_files[0];
    static char obuf[1024];
    if (wfg_cfg.out_path == NULL)
    {
        const char* slash = strrchr(wfg_cfg.in_path, '/');
        const char* base = slash != NULL ? slash + 1 : wfg_cfg.in_path;
        size_t blen = strlen(base);
        if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
        snprintf(obuf, sizeof(obuf), "%.*s.o", (int)blen, base);
        wfg_cfg.out_path = obuf;
    }
    if (graft_off || wfg_cfg.cache_dir == NULL || wfg_cfg.cache_dir[0] == '\0')
    {
        const int rc = wfg_full_compile(NULL, (WfgHash){ 0u, 0u });
        wfg_print_stats("off", NULL, NULL);
        return rc;
    }

    const WfgHash key = wfg_key_unit(wfg_key_base(argc, argv, in_arg, in_count), in_files[0]);
    static char idx_path[1024];
    snprintf(idx_path, sizeof(idx_path), "%s/%016llx%016llx.idx", wfg_cfg.cache_dir, (unsigned long long)key.hi, (unsigned long long)key.lo);

    WfgCache* const cache = &wfg_ucache;
    WfgPlan* const plan = &wfg_uplan;
    const char* why = NULL;
    if (graft_info)
    {
        // What the index holds for this command, for records and for the curious.
        if (!wfg_cache_open(cache, idx_path, key))
        {
            fprintf(stderr, "graft: no usable index at %s\n", idx_path);
            return 1;
        }
        uint32_t nfunc = 0u, ninline = 0u, nseg = 0u, ntarget = 0u, nline = 0u, nflag[16] = { 0 };
        for (uint32_t i = 0u; i < cache->nitems; i += 1u)
        {
            const WfgItem* const it = &cache->items[i];
            if (it->kind != WFG_ITEM_FUNC && it->kind != WFG_ITEM_INLINE) continue;
            if (it->kind == WFG_ITEM_FUNC) nfunc += 1u;
            else ninline += 1u;
            if (it->seg != WFG_NO_ITEM) nseg += 1u;
            if (it->seg != WFG_NO_ITEM && (it->flags & WFG_F_BLOCKS_TARGET) == 0u) ntarget += 1u;
            if ((it->flags & WFG_F_LINE) != 0u) nline += 1u;
            for (uint32_t b = 0u; b < 16u; b += 1u) nflag[b] += (it->flags >> b) & 1u;
        }
        uint32_t line_segs = 0u;
        uint64_t bytes = 0u;
        for (uint32_t q = 0u; q < cache->nsegs; q += 1u)
        {
            if (cache->segs[q].item == WFG_NO_ITEM && (cache->segs[q].flags & WFG_SEG_DYN_LINE) != 0u) line_segs += 1u;
            bytes += cache->segs[q].len;
        }
        printf("index %s\n", idx_path);
        printf("  unit flags 0x%x%s; generation %u; index %llu bytes; object %llu bytes\n", cache->h->unit_flags,
               (cache->h->unit_flags & WFG_UNIT_NO_SPLICE) != 0u ? " (not patched by function)" : "", cache->h->generation,
               (unsigned long long)cache->size, (unsigned long long)cache->h->obj_size);
        printf("  files %u (%llu bytes); segments %u; items %u; names %u; macro events %u; symbols %u; leaks %u\n", cache->nfiles,
               (unsigned long long)bytes, cache->nsegs, cache->nitems, cache->nnames, cache->nmacros, cache->nsyms, cache->nleaks);
        printf("  functions %u + %u deferred inline; with a body segment %u; can be compiled alone %u\n", nfunc, ninline, nseg, ntarget);
        printf("  bodies that use __LINE__ %u; text outside bodies that uses __LINE__ %u segments\n", nline, line_segs);
        printf("  blocked by: counter %u time %u leaky %u irregular %u knr %u raw %u directive %u extern %u noenv %u unknown-dyn %u shadow %u undeclared %u\n",
               nflag[1], nflag[2], nflag[4], nflag[5], nflag[6], nflag[7], nflag[8], nflag[10], nflag[11], nflag[12], nflag[13], nflag[14]);
        return 0;
    }
    if (graft_census)
    {
        // For every function body: would an edit inside it be patched, and if not, why not? Nothing is compiled.
        if (!wfg_cache_open(cache, idx_path, key) || wfg_verify(cache, &wfg_cfg, plan) != WFG_VERIFY_SAME)
        {
            fprintf(stderr, "graft: the census needs an index that matches the sources (%s)\n", plan->why != NULL ? plan->why : "none");
            return 1;
        }
        enum { WFG_CENSUS_REASONS = 24 };
        const char* reasons[WFG_CENSUS_REASONS] = { NULL };
        uint32_t counts[WFG_CENSUS_REASONS] = { 0 };
        uint64_t bytes[WFG_CENSUS_REASONS] = { 0 };
        uint32_t nbody = 0u;
        uint64_t body_bytes = 0u;
        uint64_t env_items = 0u;
        uint32_t nok = 0u;
        uint32_t with_support = 0u;
        uint64_t support_total = 0u;
        uint64_t support_bytes_total = 0u;
        uint32_t support_max = 0u;
        uint64_t support_bytes_max = 0u;
        for (uint32_t i = 0u; i < cache->nitems; i += 1u)
        {
            const WfgItem* const it = &cache->items[i];
            if ((it->kind != WFG_ITEM_FUNC && it->kind != WFG_ITEM_INLINE) || it->seg == WFG_NO_ITEM) continue;
            const WfgSeg* const seg = &cache->segs[it->seg];
            nbody += 1u;
            body_bytes += seg->len;
            const char* r = NULL;
            plan->why_name = 0u;
            if ((it->flags & WFG_F_BLOCKS_TARGET) != 0u || (cache->files[it->file].flags & WFG_FILE_MULTI) != 0u)
            {
                r = "the function cannot be compiled alone";
            }
            else
            {
                plan->ntargets = 0u;
                plan->why = NULL;
                plan->why_name = 0u;
                plan->env_items = 0u;
                if (plan->item_in_env != NULL) memset(plan->item_in_env, 0, cache->nitems);
                WfgTarget* const t = wfg_plan_add_target(plan);
                t->item = i;
                t->file = it->file;
                t->seg = it->seg;
                t->body = plan->files[it->file].data + plan->seg_pos[it->seg];
                t->body_len = seg->len;
                t->edited = true;
                t->is_inline = it->kind == WFG_ITEM_INLINE;
                t->emits = it->order != UINT32_MAX;
                t->has_define = (it->flags & WFG_F_DIR_DEFINE) != 0u;
                if (!wfg_plan_environment(cache, plan)) r = plan->why != NULL ? plan->why : "refused";
                else
                {
                    env_items += plan->env_items;
                    nok += 1u;
                    if (plan->nsupport != 0u)
                    {
                        with_support += 1u;
                        support_total += plan->nsupport;
                        support_bytes_total += plan->support_bytes;
                        if (plan->nsupport > support_max) support_max = plan->nsupport;
                        if (plan->support_bytes > support_bytes_max) support_bytes_max = plan->support_bytes;
                        if (getenv("WFG_DEBUG") != NULL)
                        {
                            fprintf(stderr, "census: %.*s bytes=%u support=%u support_bytes=%llu\n", (int)cache->names[it->name].str_len,
                                    (const char*)(cache->text + cache->names[it->name].str_off), seg->len, plan->nsupport,
                                    (unsigned long long)plan->support_bytes);
                        }
                    }
                }
            }
            if (r != NULL && getenv("WFG_DEBUG") != NULL)
            {
                fprintf(stderr, "census: %.*s flags=%x bytes=%u: %s%s%.*s\n", (int)cache->names[it->name].str_len,
                        (const char*)(cache->text + cache->names[it->name].str_off), it->flags, seg->len, r, plan->why_name != 0u ? " " : "",
                        plan->why_name != 0u ? (int)cache->names[plan->why_name].str_len : 0,
                        plan->why_name != 0u ? (const char*)(cache->text + cache->names[plan->why_name].str_off) : "");
            }
            const char* const key_reason = r != NULL ? r : "patched";
            uint32_t k = 0u;
            while (k < WFG_CENSUS_REASONS - 1u && reasons[k] != NULL && strcmp(reasons[k], key_reason) != 0) k += 1u;
            reasons[k] = key_reason;
            counts[k] += 1u;
            bytes[k] += seg->len;
        }
        printf("census: %u function bodies, %llu bytes; mean environment %.1f items\n", nbody, (unsigned long long)body_bytes,
               nok != 0u ? (double)env_items / (double)nok : 0.0);
        for (uint32_t k = 0u; k < WFG_CENSUS_REASONS && reasons[k] != NULL; k += 1u)
        {
            printf("  %6u bodies %10llu bytes %5.1f%%  %s\n", counts[k], (unsigned long long)bytes[k],
                   body_bytes != 0u ? 100.0 * (double)bytes[k] / (double)body_bytes : 0.0, reasons[k]);
        }
        printf("  %u of the patched bodies need earlier bodies compiled with them: mean %.1f bodies and %.0f bytes, most %u bodies, %llu bytes\n",
               with_support, with_support != 0u ? (double)support_total / (double)with_support : 0.0,
               with_support != 0u ? (double)support_bytes_total / (double)with_support : 0.0, support_max,
               (unsigned long long)support_bytes_max);
        return 0;
    }
    if (!force_full && !wfg_index_only)
    {
        bool patched = false;
        const int r = wfg_unit_try(cache, plan, idx_path, key, getenv("WFG_EXTRA_NAMES"), &why, &patched);
        if (r == WFG_TRY_DONE)
        {
            wfg_print_stats(patched ? "splice" : "same", plan, NULL);
            if (!wfg_serving) _exit(0);
            // What the build mapped and took is let go once the answer is out.
            wfg_release_due = true;
            return 0;
        }
        if (wfg_serving)
        {
            if (r != WFG_TRY_FULL) wfg_serve_tainted = true;
            if (r != WFG_TRY_FULL) wfg_print_stats(r == WFG_TRY_RETRY ? "retry" : "refused", plan, why);
            wfg_last_needs_full = r == WFG_TRY_FULL;
            wfg_unit_release(cache, plan);
            wfg_kept_drop();
            return WFG_RUN_ONESHOT;
        }
        // The engine has been used: start over in a fresh process, for another try with the names the environment
        // lacked (twice at most), or else for the full compile.
        const char* const tries = getenv("WFG_RETRY");
        const int ntries = tries != NULL ? atoi(tries) : 0;
        if (r == WFG_TRY_RETRY && ntries < 2)
        {
            static char names[1 << 16];
            size_t used = 0u;
            for (uint32_t x = 0u; x < plan->extra_n; x += 1u)
            {
                const WfgName* const nm = &cache->names[plan->extra[x]];
                if (used + nm->str_len + 2u >= sizeof(names)) break;
                memcpy(names + used, cache->text + nm->str_off, nm->str_len);
                used += nm->str_len;
                names[used++] = ',';
            }
            names[used] = '\0';
            wfg_print_stats("retry", plan, why);
            (void)setenv("WFG_EXTRA_NAMES", names, 1);
            (void)setenv("WFG_RETRY", ntries == 0 ? "1" : "2", 1);
            (void)execv("/proc/self/exe", argv);
            return 1;
        }
        if (r == WFG_TRY_RETRY || r == WFG_TRY_REFUSED)
        {
            wfg_print_stats("refused", plan, why);
            (void)setenv("WFG_FORCE_FULL", "1", 1);
            wfg_huge_pages(true);
            (void)execv("/proc/self/exe", argv);
            return 1;
        }
    }
    if (wfg_index_only && !force_full)
    {
        // Only a unit with no usable index is recorded here; one that has an index is left as it is.
        if (access(idx_path, F_OK) == 0 && why == NULL) return 0;
    }
    if (wfg_defer_index && !wfg_index_only)
    {
        // A server asked for this compile: plain now (the index goes), recorded once the server has answered.
        (void)unlink(idx_path);
        return wfg_batch_main(in_files, in_arg, in_count, argc, argv);
    }
    const int rc = wfg_full_compile(idx_path, key);
    wfg_print_stats("full", NULL, why);
    return rc;
}

// --- The server ------------------------------------------------------------------------------------------------------
// `buster-wf-graft --graft-serve DIR` listens on DIR/server.sock and takes one command at a time from
// buster-wf-graft-client (tools/wavefront/wf_graft_client.c), which sends its directory and arguments and gets back
// the exit code and what went to stderr. One thread does everything, one build after another. What a build saves by
// it is everything that does not depend on the edit: starting and ending a process that maps the index and sets up
// an engine. The server itself only checks inputs and compiles reduced units, with an engine it keeps; any other
// compile is run as a command of its own (this executable, as if the client had run it), so that what gets compiled
// from scratch is compiled exactly as without a server. After a reduced unit that did not end in a patch the
// server starts over as a fresh process before its next build: only successful compiles are ever followed by
// another in the same engine.

#define WFG_SERVE_ASK UINT32_C(0x51474657)
#define WFG_SERVE_ANSWER UINT32_C(0x41474657)
#define WFG_SERVE_MAX_REQUEST (UINT32_C(1) << 24)

static bool wfg_fd_read(int fd, void* buf, size_t n)
{
    size_t got = 0u;
    while (got < n)
    {
        const ssize_t r = read(fd, (uint8_t*)buf + got, n - got);
        if (r > 0) got += (size_t)r;
        else if (r == 0 || errno != EINTR) break;
    }
    return got == n;
}

static bool wfg_fd_write(int fd, const void* buf, size_t n)
{
    size_t put = 0u;
    while (put < n)
    {
        const ssize_t w = write(fd, (const uint8_t*)buf + put, n - put);
        if (w > 0) put += (size_t)w;
        else if (w == 0 || errno != EINTR) break;
    }
    return put == n;
}

// The command as a process of its own: this executable, the client's arguments and one more option, the server's
// current directory.
static int wfg_serve_oneshot(char** argv, uint32_t argc, const char* option, bool from_scratch)
{
    int code = 1;
    char** const full = (char**)malloc(((size_t)argc + 2u) * sizeof(char*));
    if (full != NULL)
    {
        // When the server's own check already said "compile from scratch", the command is told so and does not
        // read every input again to find that out.
        if (from_scratch) (void)setenv("WFG_FORCE_FULL", "1", 1);
        // The option goes right after the program's name: before any -c, so it is never taken for an input.
        full[0] = argv[0];
        full[1] = (char*)(uintptr_t)option;
        for (uint32_t i = 1u; i < argc; i += 1u) full[i + 1u] = argv[i];
        full[argc + 1u] = NULL;
        const pid_t pid = vfork();
        if (pid == 0)
        {
            execv("/proc/self/exe", full);
            _exit(127);
        }
        int st = 0;
        if (pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st)) code = WEXITSTATUS(st);
        if (from_scratch) (void)unsetenv("WFG_FORCE_FULL");
        free(full);
    }
    return code;
}

static int wfg_serve(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: buster-wf-graft --graft-serve DIR\n");
        return 2;
    }
    // The directory by its full name: the server changes its working directory to each command's.
    static char dir_full[4096];
    const char* const dir = realpath(argv[2], dir_full) != NULL ? dir_full : argv[2];
    int lfd = argc >= 4 ? atoi(argv[3]) : -1;
    static char sock_path[4200];
    snprintf(sock_path, sizeof(sock_path), "%s/server.sock", dir);
    wfg_serving = true;
    wfg_huge_pages(false);
    (void)signal(SIGPIPE, SIG_IGN);
    if (lfd < 0)
    {
        struct sockaddr_un sa;
        memset(&sa, 0, sizeof(sa));
        sa.sun_family = AF_UNIX;
        if (strlen(sock_path) >= sizeof(sa.sun_path)) return 2;
        memcpy(sa.sun_path, sock_path, strlen(sock_path) + 1u);
        lfd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (lfd < 0) return 2;
        if (bind(lfd, (const struct sockaddr*)&sa, sizeof(sa)) != 0)
        {
            // The path is taken: by a live server (leave it to that one), or by one that is gone.
            const int probe = socket(AF_UNIX, SOCK_STREAM, 0);
            const bool live = probe >= 0 && connect(probe, (const struct sockaddr*)&sa, sizeof(sa)) == 0;
            if (probe >= 0) (void)close(probe);
            if (live) return 0;
            (void)unlink(sock_path);
            if (bind(lfd, (const struct sockaddr*)&sa, sizeof(sa)) != 0) return 2;
        }
        if (listen(lfd, 64) != 0) return 2;
    }
    struct stat mine;
    if (stat(sock_path, &mine) != 0) return 2;
    const int errfd = (int)syscall(SYS_memfd_create, "graft-stderr", 0u);
    if (errfd < 0 || dup2(errfd, 2) < 0) return 2;
    const char* const idle_env = getenv("BUSTER_GRAFT_SERVER_IDLE_MS");
    const uint64_t idle_limit = (idle_env != NULL ? strtoull(idle_env, NULL, 10) : UINT64_C(600000)) * UINT64_C(1000000);
    uint64_t last = wfg_now();
    uint32_t served = 0u;
    static char cur_dir[4096];
    int result = 0;
    bool running = true;
    // A command whose one unit was compiled with no index: recorded here once its answer has gone out.
    char** record_argv = NULL;
    uint32_t record_argc = 0u;
    uint8_t* record_body = NULL;
    uint32_t record_len = 0u;
    while (running)
    {
        struct pollfd pfd = { .fd = lfd, .events = POLLIN, .revents = 0 };
        const int ready = poll(&pfd, 1u, 200);
        if (ready <= 0)
        {
            // Idle: is the socket still this server's, and has it been idle too long?
            struct stat now;
            const bool ours = stat(sock_path, &now) == 0 && now.st_ino == mine.st_ino && now.st_dev == mine.st_dev;
            if (!ours) running = false;
            else if (wfg_now() - last > idle_limit)
            {
                (void)unlink(sock_path);
                running = false;
            }
            continue;
        }
        const int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        const uint64_t trace_accept = wfg_now();
        uint64_t trace_run0 = 0u;
        uint64_t trace_run1 = 0u;
        uint32_t head[2] = { 0u, 0u };
        uint8_t* body = NULL;
        int code = 1;
        bool understood = false;
        bool warm = false; // set the engine up once this answer has gone out, with this command's flags
        bool ran = false;  // the command was run (it was not a request to wait)
        char** request_argv = NULL;
        if (wfg_fd_read(cfd, head, sizeof(head)) && head[0] == WFG_SERVE_ASK && head[1] >= 12u && head[1] <= WFG_SERVE_MAX_REQUEST)
        {
            body = (uint8_t*)malloc((size_t)head[1] + 16u);
            if (body != NULL && wfg_fd_read(cfd, body, head[1]))
            {
                // argc, directory, SOURCE_DATE_EPOCH (or nothing), then each argument: a length and bytes that end in 0.
                uint32_t at = 0u;
                uint32_t rargc = 0u;
                uint32_t dir_len = 0u;
                uint32_t epoch_len = 0u;
                memcpy(&rargc, body + at, 4u); at += 4u;
                memcpy(&dir_len, body + at, 4u); at += 4u;
                const char* const rdir = (const char*)(body + at);
                bool ok = dir_len != 0u && (uint64_t)at + dir_len + 4u <= head[1] && body[at + dir_len - 1u] == 0u;
                if (ok)
                {
                    at += dir_len;
                    memcpy(&epoch_len, body + at, 4u); at += 4u;
                }
                const char* const repoch = (const char*)(body + at);
                ok = ok && (uint64_t)at + epoch_len <= head[1] && (epoch_len == 0u || body[at + epoch_len - 1u] == 0u) && rargc != 0u && rargc < 65536u;
                if (ok) at += epoch_len;
                char** const rargv = ok ? (char**)malloc(((size_t)rargc + 1u) * sizeof(char*)) : NULL;
                ok = ok && rargv != NULL;
                for (uint32_t i = 0u; i < rargc && ok; i += 1u)
                {
                    uint32_t len = 0u;
                    ok = (uint64_t)at + 4u <= head[1];
                    if (ok)
                    {
                        memcpy(&len, body + at, 4u);
                        at += 4u;
                        ok = len != 0u && (uint64_t)at + len <= head[1] && body[at + len - 1u] == 0u;
                    }
                    if (ok)
                    {
                        rargv[i] = (char*)(body + at);
                        at += len;
                    }
                }
                if (ok)
                {
                    rargv[rargc] = NULL;
                    understood = true;
                    if (strcmp(cur_dir, rdir) != 0)
                    {
                        if (chdir(rdir) == 0 && strlen(rdir) < sizeof(cur_dir)) memcpy(cur_dir, rdir, strlen(rdir) + 1u);
                        else understood = false;
                    }
                    if (epoch_len != 0u) (void)setenv("SOURCE_DATE_EPOCH", repoch, 1);
                    else (void)unsetenv("SOURCE_DATE_EPOCH");
                    bool sync = false;
                    for (uint32_t i = 1u; i < rargc; i += 1u) sync = sync || strcmp(rargv[i], "--graft-sync") == 0;
                    (void)ftruncate(errfd, 0);
                    (void)lseek(errfd, 0, SEEK_SET);
                    if (understood && sync)
                    {
                        // Nothing to do: a request is only read once the server is idle, which is what was asked.
                        code = 0;
                    }
                    else if (understood)
                    {
                        ran = true;
                        wfg_times.t0 = wfg_now();
                        trace_run0 = wfg_times.t0;
                        code = wfg_run((int)rargc, rargv);
                        trace_run1 = wfg_now();
                        if (code == WFG_RUN_ONESHOT)
                        {
                            wfg_kept_drop(); // the command may write what is kept mapped here
                            code = wfg_serve_oneshot(rargv, rargc, "--graft-defer-index", wfg_last_single && wfg_last_needs_full);
                            // One unit, compiled, and no index for it: this server records it once it has answered.
                            if (code == 0 && wfg_last_single && access(wfg_last_idx, F_OK) != 0 && record_argv == NULL)
                            {
                                record_argv = rargv;
                                record_argc = rargc;
                                record_body = body;
                                record_len = head[1];
                            }
                        }
                    }
                }
                warm = ok && understood && ran && !wfg_engine_ready && !wfg_serve_tainted && wfg_cfg.cache_dir != NULL;
                request_argv = rargv;
            }
        }
        // The answer: the exit code and what went to stderr; a request that was not understood gets no answer, and
        // the client runs the command itself.
        if (understood)
        {
            const off_t err_len = lseek(errfd, 0, SEEK_CUR);
            uint32_t answer[3] = { WFG_SERVE_ANSWER, (uint32_t)code, err_len > 0 ? (uint32_t)err_len : 0u };
            static uint8_t err_buf[1 << 16];
            const uint32_t n = answer[2] < sizeof(err_buf) ? answer[2] : (uint32_t)sizeof(err_buf);
            answer[2] = n;
            const ssize_t got = n != 0u ? pread(errfd, err_buf, n, 0) : 0;
            if (got >= 0)
            {
                answer[2] = (uint32_t)got;
                (void)wfg_fd_write(cfd, answer, sizeof(answer));
                (void)wfg_fd_write(cfd, err_buf, (size_t)got);
            }
        }
        (void)close(cfd);
        // The answer is out. What the build held is let go now, and the kept unit's geometry is brought up to date.
        if (wfg_release_due)
        {
            wfg_unit_release(&wfg_ucache, &wfg_uplan);
            wfg_release_due = false;
        }
        wfg_kept_geometry();
        if (getenv("BUSTER_GRAFT_SERVER_TRACE") != NULL)
        {
            // Where a request's time went, as the server saw it: reading it, running it, answering it.
            FILE* const tf = fopen(getenv("BUSTER_GRAFT_SERVER_TRACE"), "a");
            if (tf != NULL)
            {
                const uint64_t now = wfg_now();
                fprintf(tf, "request %u: read %.1f us, run %.1f us, answer %.1f us, since the last one ended %.1f us%s%s\n", served,
                        (double)((trace_run0 != 0u ? trace_run0 : now) - trace_accept) / 1e3, (double)(trace_run1 - trace_run0) / 1e3,
                        (double)(now - (trace_run1 != 0u ? trace_run1 : trace_accept)) / 1e3, (double)(trace_accept - last) / 1e3,
                        ran && wfg_patch_how != NULL ? ", patched by " : "", ran && wfg_patch_how != NULL ? wfg_patch_how : "");
                (void)fclose(tf);
            }
        }
        if (warm)
        {
            // The engine is set up now, with this command's flags (it copies what it keeps of them), so that the
            // first patch does not wait for it.
            (void)wfg_engine_prepare(BUSTER_WF_INIT_ALREADY_ZERO | BUSTER_WF_INIT_LARGE_SINGLE);
        }
        // The request is done with, unless its unit is still to be recorded (below). Its bytes are overwritten before
        // they are freed: anything that still points at them reads rubbish at once, not when the memory is reused.
        if (request_argv != record_argv) free(request_argv);
        if (body != record_body && body != NULL)
        {
            memset(body, 0xa5, head[1]);
            free(body);
        }
        if (record_argv != NULL)
        {
            // The recording compile, in this server's time: a build that arrives meanwhile waits for it. It writes
            // an index only if the object it makes is the one at the output path, and never an object.
            wfg_kept_drop();
            (void)wfg_serve_oneshot(record_argv, record_argc, "--graft-index", false);
            free(record_argv);
            memset(record_body, 0xa5, record_len);
            free(record_body);
            record_argv = NULL;
            record_body = NULL;
        }
        last = wfg_now();
        served += 1u;
        if (wfg_serve_tainted || served >= 50000u)
        {
            // Start over as a fresh process on the same socket.
            static char fd_text[16];
            snprintf(fd_text, sizeof(fd_text), "%d", lfd);
            char* again[5] = { (char*)"buster-wf-graft", (char*)"--graft-serve", (char*)(uintptr_t)dir, fd_text, NULL };
            (void)close(errfd);
            (void)execv("/proc/self/exe", again);
            result = 2;
            running = false;
        }
    }
    return result;
}

int main(int argc, char** argv)
{
    wfg_times.t0 = wfg_now();
    if (argc >= 2 && strcmp(argv[1], "--graft-serve") == 0) return wfg_serve(argc, argv);
    return wfg_run(argc, argv);
}
