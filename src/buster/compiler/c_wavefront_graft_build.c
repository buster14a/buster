// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft: using the cache (docs/commands/graft.md). A compile with a cache
//   1. reads every file the recorded compile read and hashes it segment by segment;
//   2. if nothing differs, makes sure the output file is the cached object and stops;
//   3. if only function bodies differ, compiles those bodies alone, each after the declarations it names and with the
//      macros that were defined where it stands, and patches the cached object;
//   4. otherwise compiles the unit from scratch and records it again.
// Step 3 gives up for step 4 whenever a check fails; every such check is a place where the saved object could
// differ from what a compile from scratch would write.
#ifndef BUSTER_C_WAVEFRONT_GRAFT_BUILD_C
#define BUSTER_C_WAVEFRONT_GRAFT_BUILD_C

#define WFG_VERIFY_SAME 0
#define WFG_VERIFY_EDITS 1
#define WFG_VERIFY_CHANGED 2

// A body that expands __DATE__ or __TIME__ is no obstacle: such a unit is only patched while SOURCE_DATE_EPOCH
// pins the time it was recorded with. A body that leaves something behind is none either: see the leak rules.
#define WFG_F_BLOCKS_TARGET (WFG_F_COUNTER | WFG_F_IRREGULAR | WFG_F_KNR | WFG_F_RAW | WFG_F_DIRECTIVE | WFG_F_EXTERN | WFG_F_NOENV | \
                             WFG_F_UNKNOWN_DYN | WFG_F_SHADOW | WFG_F_UNDECLARED)

typedef struct WfgGeo WfgGeo;
typedef struct WfgCache WfgCache;
struct WfgCache
{
    WfgHeader* h;
    uint8_t* base;
    uint64_t size;
    int fd;
    // A server keeps these between builds, for the index as it is now: where each position's bytes start in the
    // object, and the item at each position. NULL: to be worked out by whoever needs them.
    const WfgGeo* geo;
    const uint32_t* item_at;
    WfgFile* files;
    uint32_t nfiles;
    WfgSeg* segs;
    uint32_t nsegs;
    WfgItem* items;
    uint32_t nitems;
    uint32_t* ids;
    WfgName* names;
    uint32_t nnames;
    uint32_t* name_ht;
    uint32_t ht_cap;
    uint32_t* def_items;
    WfgMacro* macros;
    uint32_t nmacros;
    uint32_t* macro_order;
    WfgSym* syms;
    uint32_t nsyms;
    WfgLeak* leaks;
    uint32_t nleaks;
    uint8_t* text;
};

typedef struct WfgLoaded WfgLoaded;
struct WfgLoaded
{
    const uint8_t* data;
    uint64_t size;
    int64_t mtime_ns;
    uint64_t ino;
    uint64_t dev;
    bool loaded;
    bool statted;
    bool mapped; // data is a mapping of the file, to be unmapped
};

typedef struct WfgFragSym WfgFragSym;
struct WfgFragSym
{
    uint32_t name;      // cache name id, 0 when the symbol belongs to the function (a static local)
    uint32_t value_rel; // owned: offset from the function's start in its section
    uint32_t size;
    uint16_t shndx;
    uint8_t bind;
    uint8_t type;
    const uint8_t* str; // spelling, for the string table
    uint32_t str_len;
    uint32_t old_sym;   // filled while relinking: the old creation index this entry keeps, 0 for a new symbol
};

typedef struct WfgFrag WfgFrag;
struct WfgFrag
{
    const uint8_t* text;
    uint32_t text_len;
    const WfObjReloc* rel;
    uint32_t nrel;
    const uint8_t* rod;
    uint32_t rod_len;
    const uint8_t* dat;
    uint32_t dat_len;
    uint32_t bss_len;
    const WfObjReloc* drel;
    uint32_t ndrel;
    WfgFragSym* syms;
    uint32_t nsyms;
    uint32_t* reloc_ref;  // per text reloc: the translated symbol reference
    uint32_t* dreloc_ref; // per data reloc
    uint32_t* frag_elf;   // per symbol, while the object is patched: its number in the new object (0: not this function's to place)
    uint32_t mini_text0;
    uint32_t mini_rod0;
    uint32_t mini_dat0;
    uint32_t mini_bss0;
    uint32_t fn_bind;
    uint32_t fn_type;
    uint32_t flags;
};

typedef struct WfgTarget WfgTarget;
struct WfgTarget
{
    uint32_t item;
    uint32_t file;
    uint32_t seg;
    const uint8_t* body;
    uint32_t body_len;
    uint32_t nl;
    uint32_t line;
    WfgHash hash;
    bool edited;
    bool support;   // compiled only for what it leaves behind for a later target: its bytes are not taken
    bool is_inline; // a deferred static inline function: lowered at the unit's end, if anything refers to it
    bool emits;     // it has bytes in the object
    bool has_define;
    uint32_t mini_item; // the target's item in the recompile's recording
    uint32_t mini_body_off;
    uint32_t mac0; // range in the plan's macro list
    uint32_t mac_n;
    // An edited body, after its recompile: the names its tokens hold and what it leaves behind, for the index.
    uint32_t* new_buse;
    uint32_t new_buse_n;
    WfgLeak* new_leaks;
    uint32_t new_leaks_n;
    WfgFrag frag;
};

typedef struct WfgPlan WfgPlan;
struct WfgPlan
{
    WfgLoaded* files;
    uint32_t* seg_pos;
    WfgTarget* targets;
    uint32_t ntargets;
    uint32_t target_cap;
    const char* why;
    uint32_t why_name; // the name the refusal is about, when there is one
    uint32_t nsupport;
    uint64_t support_bytes;
    bool retry;     // the recompile named something the environment lacked: `extra` lists it
    int64_t now_ns; // wall clock when the inputs were read: a file changed this close to it has no trusted stat
    // environment
    uint8_t* item_in_env;
    uint8_t* name_seen;
    uint32_t* work;
    uint32_t work_n;
    uint32_t* macs; // per target: macro indices, or 0x80000000|name for a name whose latest event is an #undef
    uint32_t mac_total;
    uint32_t mac_cap;
    uint32_t* extra; // names the recompile showed were missing from the first closure
    uint32_t extra_n;
    uint8_t* item_is_target;
    uint32_t* mac_state; // per name, while the reduced unit is written
    WfgTarget** link;    // the targets that have bytes in the object, in lowering order
    uint32_t nlink;
    uint8_t* mini;
    uint64_t mini_len;
    uint64_t mini_cap;
    uint32_t env_items;
    uint32_t rounds;
};

typedef struct WfgConfig WfgConfig;
struct WfgConfig
{
    const char* cache_dir;
    const char* out_path;
    const char* in_path;
    bool trust_stat;
    bool stats;
    bool no_splice;
    bool verbose;
    bool record_all; // a batch gives every unit an index at its first build
    int argc;
    char** argv;
};

typedef struct WfgTimes WfgTimes;
struct WfgTimes
{
    uint64_t t0;
    uint64_t open;
    uint64_t verify;
    uint64_t load; // of verify: opening and mapping or reading the inputs
    uint64_t plan;
    uint64_t mini;
    uint64_t relink;
    uint64_t write;
    uint64_t update;
};

static WfgTimes wfg_times;

static inline uint64_t wfg_now(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

// --- Scratch --------------------------------------------------------------------------------------------------------

static uint8_t* wfg_scratch_base;
static uint64_t wfg_scratch_used;
static uint64_t wfg_scratch_cap;
static uint64_t wfg_scratch_dirty; // bytes from the base that an earlier unit of this process wrote

BUSTER_WF_COLD
static void* wfg_alloc_any(uint64_t bytes, bool zeroed)
{
    void* r = NULL;
    if (wfg_scratch_base == NULL)
    {
        wfg_scratch_cap = UINT64_C(8) << 30;
        wfg_scratch_base = (uint8_t*)wfg_reserve(wfg_scratch_cap);
    }
    const uint64_t need = (bytes + 63u) & ~UINT64_C(63);
    if (wfg_scratch_base != NULL && wfg_scratch_used + need <= wfg_scratch_cap)
    {
        r = wfg_scratch_base + wfg_scratch_used;
        // Memory is handed out zeroed: fresh pages are, pages an earlier unit used are cleared here.
        if (zeroed && wfg_scratch_used < wfg_scratch_dirty)
        {
            const uint64_t stale = wfg_scratch_dirty - wfg_scratch_used;
            memset(r, 0, (size_t)(stale < need ? stale : need));
        }
        wfg_scratch_used += need;
    }
    return r;
}

static void* wfg_alloc(uint64_t bytes)
{
    return wfg_alloc_any(bytes, true);
}

// For an array its user writes in full before reading any of it: in a process that builds many times (a server),
// clearing megabytes of it first costs more than everything else the build does with it.
static void* wfg_alloc_raw(uint64_t bytes)
{
    return wfg_alloc_any(bytes, false);
}

// --- The index file --------------------------------------------------------------------------------------------------

BUSTER_WF_COLD
static bool wfg_write_all(int fd, const void* buf, uint64_t n, uint64_t off)
{
    const uint8_t* p = (const uint8_t*)buf;
    bool ok = true;
    while (n != 0u && ok)
    {
        const ssize_t w = pwrite(fd, p, (size_t)n, (off_t)off);
        if (w <= 0)
        {
            ok = false;
        }
        else
        {
            p += w;
            n -= (uint64_t)w;
            off += (uint64_t)w;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wfg_cache_write(const char* idx_path, WfgOut* o)
{
    static const uint32_t slack[WFG_S_COUNT] = {
        [WFG_S_NAMES] = 4096u,
        [WFG_S_SYMS] = 4096u,
        [WFG_S_LEAKS] = 4096u,
        [WFG_S_IDS] = 1u << 18,
        [WFG_S_TEXT] = 1u << 20,
    };
    uint64_t off = (sizeof(WfgHeader) + 63u) & ~UINT64_C(63);
    for (uint32_t s = 0u; s < WFG_S_COUNT; s += 1u)
    {
        const uint64_t count = o->sec[s].used / o->elem[s];
        o->h.sec[s] = (WfgSection){ .off = off, .count = count, .cap = count + slack[s] };
        off += ((count + slack[s]) * o->elem[s] + 63u) & ~UINT64_C(63);
    }
    o->h.total_size = off;
    char tmp[1100];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", idx_path, (int)getpid());
    bool ok = false;
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        ok = ftruncate(fd, (off_t)off) == 0 && wfg_write_all(fd, &o->h, sizeof(o->h), 0u);
        for (uint32_t s = 0u; s < WFG_S_COUNT && ok; s += 1u)
        {
            ok = wfg_write_all(fd, o->sec[s].p, o->sec[s].used, o->h.sec[s].off);
        }
        if (close(fd) != 0) ok = false;
        if (ok) ok = rename(tmp, idx_path) == 0;
        if (!ok) (void)unlink(tmp);
    }
    return ok;
}

BUSTER_WF_COLD
static bool wfg_cache_open(WfgCache* c, const char* idx_path, WfgHash key)
{
    memset(c, 0, sizeof(*c));
    c->fd = open(idx_path, O_RDWR);
    bool ok = false;
    if (c->fd >= 0)
    {
        struct stat st;
        if (fstat(c->fd, &st) == 0 && (uint64_t)st.st_size >= sizeof(WfgHeader))
        {
            c->size = (uint64_t)st.st_size;
            void* const m = mmap(NULL, (size_t)c->size, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, 0);
            if (m != MAP_FAILED)
            {
                c->base = (uint8_t*)m;
                c->h = (WfgHeader*)m;
                const WfgHeader* const h = c->h;
                ok = h->magic == WFG_CACHE_MAGIC && h->version == WFG_CACHE_VERSION && h->dirty == 0u && h->total_size == c->size &&
                     wfg_hash_equal(h->key, key);
                for (uint32_t s = 0u; s < WFG_S_COUNT && ok; s += 1u)
                {
                    if (h->sec[s].off > c->size || h->sec[s].count > h->sec[s].cap) ok = false;
                }
                if (ok)
                {
                    c->files = (WfgFile*)(c->base + h->sec[WFG_S_FILES].off);
                    c->nfiles = (uint32_t)h->sec[WFG_S_FILES].count;
                    c->segs = (WfgSeg*)(c->base + h->sec[WFG_S_SEGS].off);
                    c->nsegs = (uint32_t)h->sec[WFG_S_SEGS].count;
                    c->items = (WfgItem*)(c->base + h->sec[WFG_S_ITEMS].off);
                    c->nitems = (uint32_t)h->sec[WFG_S_ITEMS].count;
                    c->ids = (uint32_t*)(c->base + h->sec[WFG_S_IDS].off);
                    c->names = (WfgName*)(c->base + h->sec[WFG_S_NAMES].off);
                    c->nnames = (uint32_t)h->sec[WFG_S_NAMES].count;
                    c->name_ht = (uint32_t*)(c->base + h->sec[WFG_S_NAME_HT].off);
                    c->ht_cap = (uint32_t)h->sec[WFG_S_NAME_HT].count;
                    c->def_items = (uint32_t*)(c->base + h->sec[WFG_S_DEF_ITEMS].off);
                    c->macros = (WfgMacro*)(c->base + h->sec[WFG_S_MACROS].off);
                    c->nmacros = (uint32_t)h->sec[WFG_S_MACROS].count;
                    c->macro_order = (uint32_t*)(c->base + h->sec[WFG_S_MACRO_ORDER].off);
                    c->syms = (WfgSym*)(c->base + h->sec[WFG_S_SYMS].off);
                    c->nsyms = (uint32_t)h->sec[WFG_S_SYMS].count;
                    c->leaks = (WfgLeak*)(c->base + h->sec[WFG_S_LEAKS].off);
                    c->nleaks = (uint32_t)h->sec[WFG_S_LEAKS].count;
                    c->text = c->base + h->sec[WFG_S_TEXT].off;
                }
            }
        }
        if (!ok)
        {
            if (c->base != NULL) (void)munmap(c->base, (size_t)c->size);
            (void)close(c->fd);
            c->base = NULL;
            c->fd = -1;
        }
    }
    return ok;
}

static inline uint32_t wfg_cache_find_name(const WfgCache* c, const uint8_t* s, uint32_t n)
{
    uint32_t slot = wfg_name_hash(s, n) & (c->ht_cap - 1u);
    uint32_t id = 0u;
    while (c->name_ht[slot] != 0u)
    {
        const uint32_t cand = c->name_ht[slot];
        if (c->names[cand].str_len == n && memcmp(c->text + c->names[cand].str_off, s, n) == 0)
        {
            id = cand;
            break;
        }
        slot = (slot + 1u) & (c->ht_cap - 1u);
    }
    return id;
}

// The index mapping a server keeps from one build to the next: releasing a unit leaves it mapped.
static uint8_t* wfg_cache_kept_base;

// Lets go of what one unit's compile held: the index mapping, mapped inputs, and the scratch memory.
BUSTER_WF_COLD
static void wfg_unit_release(WfgCache* c, WfgPlan* plan)
{
    if (plan != NULL && plan->files != NULL && c != NULL)
    {
        for (uint32_t f = 0u; f < c->nfiles; f += 1u)
        {
            if (plan->files[f].mapped) (void)munmap((void*)(uintptr_t)plan->files[f].data, (size_t)plan->files[f].size);
        }
    }
    if (c != NULL)
    {
        if (c->base != NULL && c->base != wfg_cache_kept_base)
        {
            (void)munmap(c->base, (size_t)c->size);
            if (c->fd >= 0) (void)close(c->fd);
        }
        memset(c, 0, sizeof(*c));
        c->fd = -1;
    }
    if (plan != NULL) memset(plan, 0, sizeof(*plan));
    if (wfg_scratch_used > wfg_scratch_dirty) wfg_scratch_dirty = wfg_scratch_used;
    wfg_scratch_used = 0u;
}

// A name the cache has not seen: it takes the next id while the index has room.
BUSTER_WF_COLD
static uint32_t wfg_cache_add_name(WfgCache* c, const uint8_t* s, uint32_t n)
{
    WfgHeader* const h = c->h;
    uint32_t id = 0u;
    if (h->sec[WFG_S_NAMES].count < h->sec[WFG_S_NAMES].cap && h->sec[WFG_S_TEXT].count + n + 1u <= h->sec[WFG_S_TEXT].cap &&
        (uint64_t)(c->nnames + 1u) * 2u <= c->ht_cap)
    {
        id = c->nnames;
        const uint32_t off = (uint32_t)h->sec[WFG_S_TEXT].count;
        memcpy(c->text + off, s, n);
        c->text[off + n] = 0;
        h->sec[WFG_S_TEXT].count += n + 1u;
        memset(&c->names[id], 0, sizeof(WfgName));
        c->names[id].str_off = off;
        c->names[id].str_len = n;
        uint32_t slot = wfg_name_hash(s, n) & (c->ht_cap - 1u);
        while (c->name_ht[slot] != 0u) slot = (slot + 1u) & (c->ht_cap - 1u);
        c->name_ht[slot] = id;
        c->nnames += 1u;
        h->sec[WFG_S_NAMES].count = c->nnames;
    }
    return id;
}

// --- Reading and checking the inputs -------------------------------------------------------------------------------

BUSTER_WF_COLD
static bool wfg_load_file(const char* path, WfgLoaded* f, bool want_content)
{
    bool ok = false;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
        {
            f->size = (uint64_t)st.st_size;
            f->mtime_ns = (int64_t)st.st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st.st_mtim.tv_nsec;
            f->ino = (uint64_t)st.st_ino;
            f->dev = (uint64_t)st.st_dev;
            f->statted = true;
            ok = true;
            if (want_content && f->size != 0u)
            {
                if (f->size >= (UINT64_C(1) << 18))
                {
                    void* const m = mmap(NULL, (size_t)f->size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
                    if (m != MAP_FAILED)
                    {
                        f->data = (const uint8_t*)m;
                        f->mapped = true;
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    uint8_t* const buf = (uint8_t*)wfg_alloc(f->size + 64u);
                    uint64_t got = 0u;
                    while (buf != NULL && got < f->size)
                    {
                        const ssize_t r = read(fd, buf + got, (size_t)(f->size - got));
                        if (r <= 0) break;
                        got += (uint64_t)r;
                    }
                    if (buf != NULL && got == f->size) f->data = buf;
                    else ok = false;
                }
            }
            f->loaded = ok && want_content;
        }
        (void)close(fd);
    }
    return ok;
}

// The length of a body from its `{` to the `}` that closes it, by the raw text. The engine has the last word: the
// recompile checks that this slice is one function body and nothing more.
BUSTER_WF_COLD
static uint32_t wfg_scan_body(const uint8_t* p, uint64_t n)
{
    uint64_t i = 0u;
    uint32_t depth = 0u;
    uint32_t len = 0u;
    while (i < n)
    {
        const uint8_t c = p[i];
        if (c == '{')
        {
            depth += 1u;
        }
        else if (c == '}')
        {
            if (depth == 0u) break;
            depth -= 1u;
            if (depth == 0u)
            {
                len = (uint32_t)(i + 1u);
                break;
            }
        }
        else if (c == '"' || c == '\'')
        {
            i += 1u;
            while (i < n && p[i] != c && p[i] != '\n')
            {
                if (p[i] == '\\' && i + 1u < n) i += 1u;
                i += 1u;
            }
        }
        else if (c == '/' && i + 1u < n && p[i + 1u] == '*')
        {
            i += 2u;
            while (i + 1u < n && !(p[i] == '*' && p[i + 1u] == '/')) i += 1u;
            i += 1u;
        }
        else if (c == '/' && i + 1u < n && p[i + 1u] == '/')
        {
            while (i < n && p[i] != '\n')
            {
                if (p[i] == '\\' && i + 1u < n && p[i + 1u] == '\n') i += 1u;
                i += 1u;
            }
        }
        i += 1u;
    }
    return len;
}

BUSTER_WF_COLD
static WfgTarget* wfg_plan_add_target(WfgPlan* plan)
{
    WfgTarget* t = NULL;
    if (plan->ntargets < plan->target_cap)
    {
        t = &plan->targets[plan->ntargets++];
        memset(t, 0, sizeof(*t));
    }
    return t;
}

// Reads every input and compares it with the index, segment by segment.
BUSTER_WF_COLD
static int wfg_verify(WfgCache* c, const WfgConfig* cfg, WfgPlan* plan)
{
    int result = WFG_VERIFY_SAME;
    memset(plan, 0, sizeof(*plan));
    plan->files = (WfgLoaded*)wfg_alloc((uint64_t)c->nfiles * sizeof(WfgLoaded));
    plan->seg_pos = (uint32_t*)wfg_alloc((uint64_t)(c->nsegs + 1u) * sizeof(uint32_t));
    plan->target_cap = c->nitems + 1u;
    plan->targets = (WfgTarget*)wfg_alloc_raw((uint64_t)plan->target_cap * sizeof(WfgTarget)); // each is cleared when it is taken
    if (plan->files == NULL || plan->seg_pos == NULL || plan->targets == NULL)
    {
        plan->why = "out of memory";
        return WFG_VERIFY_CHANGED;
    }
    const bool splice_ok = (c->h->unit_flags & WFG_UNIT_NO_SPLICE) == 0u && !cfg->no_splice;
    {
        struct timespec now;
        (void)clock_gettime(CLOCK_REALTIME, &now);
        plan->now_ns = (int64_t)now.tv_sec * INT64_C(1000000000) + (int64_t)now.tv_nsec;
    }
    for (uint32_t fi = 0u; fi < c->nfiles && result != WFG_VERIFY_CHANGED; fi += 1u)
    {
        WfgFile* const f = &c->files[fi];
        WfgLoaded* const lf = &plan->files[fi];
        const uint32_t targets_before = plan->ntargets;
        const char* const path = (const char*)(c->text + f->path_off);
        if (cfg->trust_stat)
        {
            struct stat st;
            if (stat(path, &st) == 0 && (uint64_t)st.st_size == f->size && (uint64_t)st.st_ino == f->ino && (uint64_t)st.st_dev == f->dev &&
                (int64_t)st.st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st.st_mtim.tv_nsec == f->mtime_ns)
            {
                lf->size = f->size;
                lf->mtime_ns = f->mtime_ns;
                lf->ino = f->ino;
                lf->dev = f->dev;
                lf->statted = true;
                continue;
            }
        }
        const uint64_t load0 = wfg_now();
        const bool loaded = wfg_load_file(path, lf, true);
        wfg_times.load += wfg_now() - load0;
        if (!loaded)
        {
            plan->why = "an input file is gone";
            result = WFG_VERIFY_CHANGED;
            break;
        }
        const uint8_t* const data = lf->data;
        const uint64_t size = lf->size;
        uint64_t pos = 0u;
        for (uint32_t s = f->seg0; s < f->seg0 + f->seg_n; s += 1u)
        {
            const WfgSeg* const seg = &c->segs[s];
            plan->seg_pos[s] = (uint32_t)pos;
            bool same = false;
            if (pos + seg->len <= size)
            {
                same = wfg_hash_equal(wfg_hash_bytes(data + pos, seg->len, NULL), seg->hash);
            }
            if (same)
            {
                pos += seg->len;
            }
            else if (seg->item == WFG_NO_ITEM)
            {
                if (getenv("WFG_DEBUG") != NULL)
                {
                    fprintf(stderr, "wfg: %s: the %u bytes from offset %llu (segment %u of the file's %u) changed and are no function's body\n", path,
                            seg->len, (unsigned long long)pos, s - f->seg0, f->seg_n);
                }
                plan->why = "text outside function bodies changed";
                result = WFG_VERIFY_CHANGED;
                break;
            }
            else
            {
                const WfgItem* const it = &c->items[seg->item];
                const uint32_t new_len = (pos < size && data[pos] == '{') ? wfg_scan_body(data + pos, size - pos) : 0u;
                if (!splice_ok || new_len == 0u)
                {
                    plan->why = splice_ok ? "a changed body has no matching brace" : "this unit is not patched by function";
                    result = WFG_VERIFY_CHANGED;
                    break;
                }
                if ((it->kind != WFG_ITEM_FUNC && it->kind != WFG_ITEM_INLINE) || (it->flags & WFG_F_BLOCKS_TARGET) != 0u ||
                    (f->flags & WFG_FILE_MULTI) != 0u)
                {
                    if (getenv("WFG_DEBUG") != NULL)
                    {
                        fprintf(stderr, "wfg: blocked target %.*s flags=%x file flags=%x\n", (int)c->names[it->name].str_len,
                                (const char*)(c->text + c->names[it->name].str_off), it->flags, f->flags);
                    }
                    plan->why = "the changed function cannot be compiled alone";
                    result = WFG_VERIFY_CHANGED;
                    break;
                }
                uint64_t dir_hash = 0u;
                bool has_define = false;
                if (!wfg_body_scan(data + pos, new_len, &dir_hash, &has_define) || dir_hash != it->dir_hash)
                {
                    plan->why = "the changed body holds a directive that is new, changed or not a conditional";
                    result = WFG_VERIFY_CHANGED;
                    break;
                }
                WfgTarget* const t = wfg_plan_add_target(plan);
                if (t == NULL)
                {
                    plan->why = "too many targets";
                    result = WFG_VERIFY_CHANGED;
                    break;
                }
                t->item = seg->item;
                t->file = fi;
                t->seg = s;
                t->body = data + pos;
                t->body_len = new_len;
                t->edited = true;
                t->is_inline = it->kind == WFG_ITEM_INLINE;
                t->emits = it->order != UINT32_MAX;
                t->has_define = has_define;
                t->hash = wfg_hash_bytes(data + pos, new_len, &t->nl);
                result = WFG_VERIFY_EDITS;
                pos += new_len;
            }
        }
        if (result != WFG_VERIFY_CHANGED && pos != size)
        {
            plan->why = "a file's length changed outside function bodies";
            result = WFG_VERIFY_CHANGED;
        }
        // Read and found unchanged: its identity is remembered for builds that trust stat, unless it was written so
        // recently that the same identity could name later bytes.
        if (result != WFG_VERIFY_CHANGED && plan->ntargets == targets_before && lf->mtime_ns + INT64_C(10000000) < plan->now_ns &&
            (f->mtime_ns != lf->mtime_ns || f->ino != lf->ino || f->dev != lf->dev))
        {
            f->mtime_ns = lf->mtime_ns;
            f->ino = lf->ino;
            f->dev = lf->dev;
        }
    }
    if (result != WFG_VERIFY_CHANGED && (c->h->unit_flags & WFG_UNIT_HAS_TIME) != 0u)
    {
        const char* const e = getenv("SOURCE_DATE_EPOCH");
        if (e == NULL || e[0] == '\0' || wfg_time_now() != c->h->time_pin)
        {
            plan->why = "the unit expands __DATE__ or __TIME__ and the time is not pinned";
            result = WFG_VERIFY_CHANGED;
        }
    }
    return result;
}

// After the edits are known: line numbers, and the bodies after an edit that must be compiled again because
// their lines moved.
BUSTER_WF_COLD
static bool wfg_plan_lines(WfgCache* c, WfgPlan* plan)
{
    bool ok = true;
    const uint32_t nedits = plan->ntargets;
    for (uint32_t fi = 0u; fi < c->nfiles && ok; fi += 1u)
    {
        const WfgFile* const f = &c->files[fi];
        bool has_edit = false;
        for (uint32_t t = 0u; t < nedits; t += 1u)
        {
            if (plan->targets[t].file == fi) has_edit = true;
        }
        if (!has_edit) continue;
        uint32_t line = 1u;
        int64_t shift = 0;
        for (uint32_t s = f->seg0; s < f->seg0 + f->seg_n && ok; s += 1u)
        {
            const WfgSeg* const seg = &c->segs[s];
            WfgTarget* edit = NULL;
            for (uint32_t t = 0u; t < nedits; t += 1u)
            {
                if (plan->targets[t].seg == s) edit = &plan->targets[t];
            }
            if (edit != NULL)
            {
                edit->line = line;
                if ((f->flags & WFG_FILE_HAS_LINE) != 0u && ((c->items[seg->item].flags & WFG_F_LINE) != 0u || edit->nl != seg->nl))
                {
                    plan->why = "a #line directive stands in the edited file";
                    ok = false;
                }
                shift += (int64_t)edit->nl - (int64_t)seg->nl;
                line += edit->nl;
            }
            else
            {
                if (shift != 0)
                {
                    if (seg->item == WFG_NO_ITEM)
                    {
                        if ((seg->flags & WFG_SEG_DYN_LINE) != 0u)
                        {
                            if (getenv("WFG_DEBUG") != NULL) fprintf(stderr, "wfg: line use outside a body: file %u seg %u at line %u len %u\n", fi, s - f->seg0, line, seg->len);
                            plan->why = "__LINE__ is used outside a body after the edit";
                            ok = false;
                        }
                    }
                    else if ((c->items[seg->item].flags & WFG_F_LINE) != 0u)
                    {
                        const WfgItem* const it = &c->items[seg->item];
                        WfgTarget* const t = wfg_plan_add_target(plan);
                        if (t == NULL || (it->kind != WFG_ITEM_FUNC && it->kind != WFG_ITEM_INLINE) || (it->flags & WFG_F_BLOCKS_TARGET) != 0u)
                        {
                            if (getenv("WFG_DEBUG") != NULL)
                            {
                                fprintf(stderr, "wfg: line-moved function blocked: %.*s flags=%x at line %u\n", (int)c->names[it->name].str_len,
                                        (const char*)(c->text + c->names[it->name].str_off), it->flags, line);
                            }
                            plan->why = "a function whose lines moved cannot be compiled alone";
                            ok = false;
                        }
                        else
                        {
                            // An unchanged body was not walked when it was recorded unless it holds a `#`.
                            uint64_t dir_hash = 0u;
                            bool has_define = false;
                            if (!wfg_body_scan(plan->files[fi].data + plan->seg_pos[s], seg->len, &dir_hash, &has_define) || dir_hash != it->dir_hash)
                            {
                                plan->why = "a function whose lines moved cannot be compiled alone";
                                ok = false;
                            }
                            t->item = seg->item;
                            t->file = fi;
                            t->seg = s;
                            t->body = plan->files[fi].data + plan->seg_pos[s];
                            t->body_len = seg->len;
                            t->nl = seg->nl;
                            t->hash = seg->hash;
                            t->line = line;
                            t->edited = false;
                            t->is_inline = it->kind == WFG_ITEM_INLINE;
                            t->emits = it->order != UINT32_MAX;
                            t->has_define = (it->flags & WFG_F_DIR_DEFINE) != 0u;
                        }
                    }
                }
                line += seg->nl;
            }
        }
    }
    // Targets in lowering order (by item: deferred inline bodies are never targets).
    for (uint32_t a = 1u; a < plan->ntargets && ok; a += 1u)
    {
        const WfgTarget key = plan->targets[a];
        uint32_t b = a;
        while (b > 0u && plan->targets[b - 1u].item > key.item)
        {
            plan->targets[b] = plan->targets[b - 1u];
            b -= 1u;
        }
        plan->targets[b] = key;
    }
    return ok;
}

// A file's bytes and where its segments start. With --graft-trust-stat a file whose stat matched was not read.
BUSTER_WF_COLD
static const uint8_t* wfg_plan_file_data(WfgCache* c, WfgPlan* plan, uint32_t fi)
{
    WfgLoaded* const lf = &plan->files[fi];
    if (!lf->loaded)
    {
        const WfgFile* const f = &c->files[fi];
        WfgLoaded fresh;
        memset(&fresh, 0, sizeof(fresh));
        if (wfg_load_file((const char*)(c->text + f->path_off), &fresh, true) && fresh.size == f->size)
        {
            lf->data = fresh.data;
            lf->mapped = fresh.mapped;
            lf->loaded = true;
            uint64_t pos = 0u;
            for (uint32_t s = f->seg0; s < f->seg0 + f->seg_n; s += 1u)
            {
                plan->seg_pos[s] = (uint32_t)pos;
                pos += c->segs[s].len;
            }
            if (pos != f->size) lf->loaded = false;
        }
    }
    return lf->loaded ? lf->data : NULL;
}

// The line a segment starts on, in the file as it is now.
BUSTER_WF_COLD
static uint32_t wfg_plan_seg_line(const WfgCache* c, const WfgPlan* plan, uint32_t fi, uint32_t seg)
{
    const WfgFile* const f = &c->files[fi];
    uint32_t line = 1u;
    for (uint32_t s = f->seg0; s < seg; s += 1u)
    {
        uint32_t nl = c->segs[s].nl;
        for (uint32_t t = 0u; t < plan->ntargets; t += 1u)
        {
            if (plan->targets[t].seg == s && plan->targets[t].edited) nl = plan->targets[t].nl;
        }
        line += nl;
    }
    return line;
}

// An earlier body left something behind for a name a target uses: that body joins the reduced unit, as it stands in
// its file, so that the target is compiled after it as it was in the full compile.
BUSTER_WF_COLD
static bool wfg_plan_add_support(WfgCache* c, WfgPlan* plan, uint32_t item)
{
    const WfgItem* const it = &c->items[item];
    bool ok = it->kind == WFG_ITEM_FUNC && it->seg != WFG_NO_ITEM && (it->flags & WFG_F_BLOCKS_TARGET) == 0u &&
              (c->files[it->file].flags & WFG_FILE_MULTI) == 0u;
    const uint8_t* const data = ok ? wfg_plan_file_data(c, plan, it->file) : NULL;
    if (data != NULL)
    {
        // An unchanged body was not walked when it was recorded unless it holds a `#`.
        uint64_t dir_hash = 0u;
        bool has_define = false;
        ok = wfg_body_scan(data + plan->seg_pos[it->seg], c->segs[it->seg].len, &dir_hash, &has_define) && dir_hash == it->dir_hash;
    }
    WfgTarget* const t = ok && data != NULL ? wfg_plan_add_target(plan) : NULL;
    ok = t != NULL;
    if (ok)
    {
        const WfgSeg* const seg = &c->segs[it->seg];
        t->item = item;
        t->file = it->file;
        t->seg = it->seg;
        t->body = data + plan->seg_pos[it->seg];
        t->body_len = seg->len;
        t->nl = seg->nl;
        t->hash = seg->hash;
        t->line = wfg_plan_seg_line(c, plan, it->file, it->seg);
        t->support = true;
        t->emits = it->order != UINT32_MAX;
        t->has_define = (it->flags & WFG_F_DIR_DEFINE) != 0u;
        plan->item_is_target[item] = 1u;
        plan->nsupport += 1u;
        plan->support_bytes += seg->len;
    }
    return ok;
}

// --- The environment of the targets ----------------------------------------------------------------------------------

static inline void wfg_plan_seed(WfgCache* c, WfgPlan* plan, uint32_t name)
{
    if (name != 0u && name < c->nnames && plan->name_seen[name] == 0u)
    {
        plan->name_seen[name] = 1u;
        plan->work[plan->work_n++] = name;
    }
}

BUSTER_WF_COLD
static void wfg_plan_seed_words(WfgCache* c, WfgPlan* plan, const uint8_t* p, uint32_t n)
{
    uint32_t i = 0u;
    while (i < n)
    {
        const uint8_t ch = p[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_')
        {
            uint32_t j = i + 1u;
            while (j < n && wfg_is_ident_byte(p[j])) j += 1u;
            wfg_plan_seed(c, plan, wfg_cache_find_name(c, p + i, j - i));
            i = j;
        }
        else if (ch >= '0' && ch <= '9')
        {
            i += 1u;
            while (i < n && (wfg_is_ident_byte(p[i]) || p[i] == '.')) i += 1u;
        }
        else
        {
            i += 1u;
        }
    }
}

// The macro event that holds for `name` where the target stands: the last one before its `{`.
static inline uint32_t wfg_macro_as_of(const WfgCache* c, uint32_t name, uint64_t clock)
{
    const WfgName* const nm = &c->names[name];
    uint32_t lo = 0u;
    uint32_t hi = nm->mac_n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) >> 1;
        if (c->macros[c->macro_order[nm->mac0 + mid]].clock < clock) lo = mid + 1u;
        else hi = mid;
    }
    return lo != 0u ? c->macro_order[nm->mac0 + lo - 1u] : UINT32_MAX;
}

// Grows the environment until it is closed: every name a target or an environment item mentions brings the items
// before the target that declare it, and the macro that was defined for it there.
BUSTER_WF_COLD
static bool wfg_plan_close(WfgCache* c, WfgPlan* plan, WfgTarget* t, uint32_t* macs, uint32_t* mac_n, uint32_t mac_cap)
{
    bool ok = true;
    const WfgItem* const target = &c->items[t->item];
    while (plan->work_n != 0u && ok)
    {
        const uint32_t name = plan->work[--plan->work_n];
        const WfgName* const nm = &c->names[name];
        if (*mac_n >= mac_cap)
        {
            plan->why = "too many macros for the reduced unit";
            ok = false;
            break;
        }
        if (nm->mac_n != 0u)
        {
            const uint32_t m = wfg_macro_as_of(c, name, target->clock);
            if (m != UINT32_MAX)
            {
                if (c->macros[m].kind == 1u)
                {
                    macs[(*mac_n)++] = m;
                    wfg_plan_seed_words(c, plan, c->text + c->macros[m].text_off, c->macros[m].text_len);
                }
                else
                {
                    macs[(*mac_n)++] = UINT32_C(0x80000000) | name;
                }
            }
        }
        for (uint32_t d = 0u; d < nm->def_n && ok; d += 1u)
        {
            const uint32_t di = c->def_items[nm->def0 + d];
            if (plan->item_is_target[di] != 0u) continue;
            if (!t->is_inline && di >= t->item) continue;
            const WfgItem* const dit = &c->items[di];
            if ((dit->flags & WFG_F_NOENV) != 0u)
            {
                plan->why_name = name;
                plan->why = "a needed declaration cannot be written back";
                ok = false;
            }
            else if (plan->item_in_env[di] == 0u)
            {
                plan->item_in_env[di] = 1u;
                plan->env_items += 1u;
            }
            if (ok && plan->item_in_env[di] != 2u)
            {
                plan->item_in_env[di] = 2u;
                for (uint32_t u = 0u; u < dit->use_n; u += 1u) wfg_plan_seed(c, plan, c->ids[dit->use_off + u]);
            }
        }
    }
    return ok;
}

static inline void wfg_mini_put(WfgPlan* plan, const void* s, uint64_t n)
{
    if (plan->mini_len + n <= plan->mini_cap)
    {
        memcpy(plan->mini + plan->mini_len, s, (size_t)n);
        plan->mini_len += n;
    }
    else
    {
        plan->why = "the reduced unit is too large";
    }
}

static inline void wfg_mini_str(WfgPlan* plan, const char* s)
{
    wfg_mini_put(plan, s, strlen(s));
}

BUSTER_WF_COLD
static bool wfg_plan_environment(WfgCache* c, WfgPlan* plan)
{
    bool ok = true;
    if (plan->item_in_env == NULL)
    {
        plan->item_in_env = (uint8_t*)wfg_alloc(c->nitems + 64u);
        plan->item_is_target = (uint8_t*)wfg_alloc(c->nitems + 64u);
        plan->mac_state = (uint32_t*)wfg_alloc(((uint64_t)c->h->sec[WFG_S_NAMES].cap + 64u) * sizeof(uint32_t));
        plan->name_seen = (uint8_t*)wfg_alloc((uint64_t)c->h->sec[WFG_S_NAMES].cap + 64u);
        plan->work = (uint32_t*)wfg_alloc(((uint64_t)c->h->sec[WFG_S_NAMES].cap + 64u) * sizeof(uint32_t));
        plan->mac_cap = (c->nmacros + (uint32_t)c->h->sec[WFG_S_NAMES].cap + 64u) * 8u;
        plan->macs = (uint32_t*)wfg_alloc((uint64_t)plan->mac_cap * sizeof(uint32_t));
        static uint8_t* mini_buf; // one for the process: a batch patches many units
        plan->mini_cap = UINT64_C(1) << 30;
        if (mini_buf == NULL) mini_buf = (uint8_t*)wfg_reserve(plan->mini_cap);
        plan->mini = mini_buf;
        if (plan->item_in_env == NULL || plan->name_seen == NULL || plan->work == NULL || plan->macs == NULL || plan->mini == NULL ||
            plan->item_is_target == NULL || plan->mac_state == NULL)
        {
            plan->why = "out of memory";
            ok = false;
        }
    }
    if (ok)
    {
        memset(plan->item_is_target, 0, c->nitems);
        for (uint32_t ti = 0u; ti < plan->ntargets; ti += 1u) plan->item_is_target[plan->targets[ti].item] = 1u;
    }
    plan->mac_total = 0u;
    plan->nsupport = 0u;
    plan->support_bytes = 0u;
    // The list grows while it is walked: a target can bring earlier bodies in, and those are walked like it.
    for (uint32_t ti = 0u; ti < plan->ntargets && ok; ti += 1u)
    {
        WfgTarget* const t = &plan->targets[ti];
        const WfgItem* const it = &c->items[t->item];
        // Names are seeded per target: what holds for a name depends on where the target stands.
        memset(plan->name_seen, 0, c->nnames);
        plan->work_n = 0u;
        for (uint32_t u = 0u; u < it->use_n; u += 1u) wfg_plan_seed(c, plan, c->ids[it->use_off + u]);
        wfg_plan_seed_words(c, plan, t->body, t->body_len);
        // The names the body's tokens held after expansion when it was last compiled: all of them for an unchanged
        // body, most of them for an edited one (the recompile tells which the new text adds).
        for (uint32_t u = 0u; u < it->buse_n; u += 1u) wfg_plan_seed(c, plan, c->ids[it->buse_off + u]);
        // Items already in the environment were expanded for an earlier target: their names are seeded again so that
        // this target's own view of them is complete.
        for (uint32_t i = 0u; i < c->nitems; i += 1u)
        {
            if (plan->item_in_env[i] != 0u) plan->item_in_env[i] = 1u;
        }
        t->mac0 = plan->mac_total;
        uint32_t n = 0u;
        for (uint32_t x = 0u; x < plan->extra_n; x += 1u) wfg_plan_seed(c, plan, plan->extra[x]);
        ok = wfg_plan_close(c, plan, t, plan->macs + t->mac0, &n, plan->mac_cap - t->mac0);
        t->mac_n = n;
        plan->mac_total += n;
        // What other bodies left behind for the names seen here. A body that is not deferred is lowered where it
        // stands: what it leaves reaches every later body and every deferred one. A deferred body is lowered at the
        // unit's end: what it leaves reaches only deferred bodies, in an order this path does not rebuild.
        for (uint32_t k = 0u; k < c->nleaks && ok; k += 1u)
        {
            const WfgLeak* const lk = &c->leaks[k];
            if (lk->name >= c->nnames || plan->name_seen[lk->name] == 0u || lk->item == t->item) continue;
            if (lk->item == UINT32_MAX)
            {
                plan->why_name = lk->name;
                plan->why = "the target names a macro that #pragma push_macro or pop_macro touched";
                ok = false;
                break;
            }
            const WfgItem* const lit = &c->items[lk->item];
            if (lit->kind == WFG_ITEM_INLINE)
            {
                if (!t->is_inline) continue;
                plan->why_name = lk->name;
                plan->why = "a deferred inline target names something another deferred body left changed";
                ok = false;
            }
            else if ((t->is_inline || lk->item < t->item) && plan->item_is_target[lk->item] == 0u)
            {
                if (!wfg_plan_add_support(c, plan, lk->item))
                {
                    plan->why_name = lk->name;
                    plan->why = "the target names something left changed by an earlier body that cannot be compiled alone";
                    ok = false;
                }
            }
        }
    }
    // In item order again.
    for (uint32_t a = 1u; a < plan->ntargets && ok; a += 1u)
    {
        const WfgTarget key = plan->targets[a];
        uint32_t b = a;
        while (b > 0u && plan->targets[b - 1u].item > key.item)
        {
            plan->targets[b] = plan->targets[b - 1u];
            b -= 1u;
        }
        plan->targets[b] = key;
    }
    return ok;
}

#define WFG_MAC_UNTOUCHED 0u
#define WFG_MAC_UNDEFINED 1u
#define WFG_MAC_UNKNOWN 2u
#define WFG_MAC_EVENT 3u

static inline void wfg_mini_undef(WfgCache* c, WfgPlan* plan, uint32_t name)
{
    wfg_mini_str(plan, "#undef ");
    wfg_mini_put(plan, c->text + c->names[name].str_off, c->names[name].str_len);
    wfg_mini_str(plan, "\n");
    plan->mac_state[name] = WFG_MAC_UNDEFINED;
}

// Tokens that were already expanded must not be expanded again: before they are written, every macro this unit
// has defined for one of their names is undefined.
static inline void wfg_mini_protect(WfgCache* c, WfgPlan* plan, const WfgItem* it)
{
    for (uint32_t u = 0u; u < it->use_n; u += 1u)
    {
        const uint32_t name = c->ids[it->use_off + u];
        const uint32_t st = plan->mac_state[name];
        if (st >= WFG_MAC_EVENT || (st == WFG_MAC_UNKNOWN && c->names[name].mac_n != 0u)) wfg_mini_undef(c, plan, name);
    }
}

// Writes the reduced unit: the environment's items in their order, and each target where it stood, as its
// signature, the macros that held there, a #line, and the body's bytes as they are in the file. A deferred inline
// target is forced out by a function at the end that takes its address.
BUSTER_WF_COLD
static bool wfg_plan_write_mini(WfgCache* c, WfgPlan* plan)
{
    plan->mini_len = 0u;
    memset(plan->mac_state, 0, (size_t)c->nnames * sizeof(uint32_t));
    uint32_t pack = 0u;
    uint32_t ti = 0u;
    char line[1400];
    for (uint32_t i = 0u; i < c->nitems && plan->why == NULL; i += 1u)
    {
        const bool is_target = ti < plan->ntargets && plan->targets[ti].item == i;
        if (!is_target && plan->item_in_env[i] == 0u) continue;
        const WfgItem* const it = &c->items[i];
        wfg_mini_protect(c, plan, it);
        if (it->pack != pack)
        {
            pack = it->pack;
            if (pack != 0u) snprintf(line, sizeof(line), "#pragma pack(%u)\n", pack);
            else snprintf(line, sizeof(line), "#pragma pack()\n");
            wfg_mini_str(plan, line);
        }
        if (!is_target)
        {
            wfg_mini_put(plan, c->text + it->env_off, it->env_len);
            continue;
        }
        WfgTarget* const t = &plan->targets[ti];
        ti += 1u;
        // The signature stands before the macros: its tokens are already expanded.
        if (it->env_len >= 2u) wfg_mini_put(plan, c->text + it->env_off, it->env_len - 2u);
        wfg_mini_str(plan, "\n");
        const uint32_t* const macs = plan->macs + t->mac0;
        for (uint32_t m = 0u; m < t->mac_n; m += 1u)
        {
            const bool is_undef = (macs[m] & UINT32_C(0x80000000)) != 0u;
            const uint32_t name = is_undef ? (macs[m] & UINT32_C(0x7fffffff)) : c->macros[macs[m]].name;
            const uint32_t want = is_undef ? WFG_MAC_UNDEFINED : WFG_MAC_EVENT + macs[m];
            if (plan->mac_state[name] == want) continue;
            wfg_mini_undef(c, plan, name);
            if (!is_undef)
            {
                wfg_mini_put(plan, c->text + c->macros[macs[m]].text_off, c->macros[macs[m]].text_len);
                plan->mac_state[name] = want;
            }
        }
        const WfgFile* const f = &c->files[t->file];
        int w = snprintf(line, sizeof(line), "#line %u \"", t->line);
        for (uint32_t k = 0u; k < f->path_len && w < 1300; k += 1u)
        {
            const char ch = (char)c->text[f->path_off + k];
            if (ch == '"' || ch == '\\') line[w++] = '\\';
            line[w++] = ch;
        }
        line[w++] = '"';
        line[w++] = '\n';
        wfg_mini_put(plan, line, (uint64_t)w);
        t->mini_body_off = (uint32_t)plan->mini_len;
        wfg_mini_put(plan, t->body, t->body_len);
        wfg_mini_str(plan, "\n");
        if (t->has_define)
        {
            // The body's own #define and #undef lines ran or did not: either way this unit no longer knows.
            for (uint32_t k = 0u; k < t->body_len; k += 1u)
            {
                if (t->body[k] != '#') continue;
                uint32_t end = k;
                while (end < t->body_len && t->body[end] != '\n') end += 1u;
                uint32_t name_off = 0u;
                uint32_t name_len = 0u;
                const uint32_t kind = wfg_directive_kind(t->body, k, end, &name_off, &name_len);
                if (kind == WFG_DIR_DEFINE || kind == WFG_DIR_UNDEF)
                {
                    const uint32_t name = wfg_cache_find_name(c, t->body + name_off, name_len);
                    if (name != 0u) plan->mac_state[name] = WFG_MAC_UNKNOWN;
                    else plan->why = "a body defines a macro the index does not know";
                }
            }
        }
    }
    for (uint32_t k = 0u; k < plan->ntargets && plan->why == NULL; k += 1u)
    {
        const WfgTarget* const t = &plan->targets[k];
        if (!t->is_inline || !t->emits) continue;
        const uint32_t name = c->items[t->item].name;
        if (plan->mac_state[name] >= WFG_MAC_UNKNOWN) wfg_mini_undef(c, plan, name);
        const int w = snprintf(line, sizeof(line), "void *__wfg_force_%u(void) { return (void *)%.*s; }\n", k, (int)c->names[name].str_len,
                               (const char*)(c->text + c->names[name].str_off));
        wfg_mini_put(plan, line, (uint64_t)w);
    }
    if (plan->why == NULL && plan->mini_len + BUSTER_WF_SRC_PAD <= plan->mini_cap)
    {
        memset(plan->mini + plan->mini_len, 0, BUSTER_WF_SRC_PAD);
    }
    return plan->why == NULL;
}

#endif
