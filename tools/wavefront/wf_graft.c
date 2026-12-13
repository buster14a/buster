// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft driver (docs/commands/graft.md): -c compiles that keep what the previous compile of the unit already made.
#define BUSTER_WF_ENABLE_TRACE 0
#define BUSTER_WF_GRAFT 1
#include "buster/compiler/c_wavefront.c"
#include "buster/compiler/c_wavefront_graft_cache.c"
#include "buster/compiler/c_wavefront_graft_build.c"
#include "buster/compiler/c_wavefront_graft_link.c"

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
static WfgTimes wfg_times;

static void wfg_apply_args(WfEngine* e, const WfgArgs* a)
{
    e->pp_nostdinc = a->pp_nostdinc;
    e->pp_strict_ansi = a->pp_strict_ansi;
    e->tile_target = a->tile_target;
    e->batch_mode = false;
    for (uint32_t i = 0u; i < a->inc_dir_count; i += 1u) e->inc_dirs[i] = a->inc_dirs[i];
    e->inc_dir_count = a->inc_dir_count;
    for (uint32_t i = 0u; i < a->cli_define_count; i += 1u) e->cli_defines[i] = a->cli_defines[i];
    e->cli_define_count = a->cli_define_count;
    for (uint32_t i = 0u; i < a->cli_undef_count; i += 1u) e->cli_undefs[i] = a->cli_undefs[i];
    e->cli_undef_count = a->cli_undef_count;
    for (uint32_t i = 0u; i < a->cli_include_count; i += 1u) e->cli_includes[i] = a->cli_includes[i];
    e->cli_include_count = a->cli_include_count;
}

static bool wfg_write_file_inplace(const char* path, const uint8_t* buf, uint64_t size, struct stat* out_st)
{
    bool ok = false;
    const int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0)
    {
        ok = wfg_write_all(fd, buf, size, 0u) && ftruncate(fd, (off_t)size) == 0;
        if (ok && out_st != NULL) ok = fstat(fd, out_st) == 0;
        if (close(fd) != 0) ok = false;
    }
    return ok;
}

static void wfg_record_output(WfgHeader* h, const struct stat* st)
{
    h->out_dev = (uint64_t)st->st_dev;
    h->out_ino = (uint64_t)st->st_ino;
    h->out_size = (uint64_t)st->st_size;
    h->out_mtime_ns = (int64_t)st->st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st->st_mtim.tv_nsec;
}

static bool wfg_output_is_current(const WfgHeader* h, const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && (uint64_t)st.st_dev == h->out_dev && (uint64_t)st.st_ino == h->out_ino &&
           (uint64_t)st.st_size == h->out_size &&
           (int64_t)st.st_mtim.tv_sec * INT64_C(1000000000) + (int64_t)st.st_mtim.tv_nsec == h->out_mtime_ns;
}

static void wfg_print_stats(const char* mode, const WfgPlan* plan, const char* why)
{
    if (wfg_cfg.stats)
    {
        const uint64_t end = wfg_now();
        fprintf(stderr, "graft: %s total=%.1fus open=%.1f verify=%.1f plan=%.1f mini=%.1f relink=%.1f write=%.1f update=%.1f targets=%u env_items=%u mini_bytes=%llu%s%s\n",
                mode, (double)(end - wfg_times.t0) / 1e3, (double)wfg_times.open / 1e3, (double)wfg_times.verify / 1e3,
                (double)wfg_times.plan / 1e3, (double)wfg_times.mini / 1e3, (double)wfg_times.relink / 1e3, (double)wfg_times.write / 1e3,
                (double)wfg_times.update / 1e3, plan != NULL ? plan->ntargets : 0u, plan != NULL ? plan->env_items : 0u,
                plan != NULL ? (unsigned long long)plan->mini_len : 0ull, why != NULL ? " why=" : "", why != NULL ? why : "");
    }
}

// Compiles the reduced unit and patches the cached object. False means: compile the unit from scratch.
static bool wfg_rebuild(WfgCache* c, WfgPlan* plan, const char* obj_path)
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
    const uint32_t init_flags = BUSTER_WF_INIT_ALREADY_ZERO | (plan->mini_len < 65536u ? BUSTER_WF_INIT_MEDIUM_UNIT : BUSTER_WF_INIT_LARGE_SINGLE);
    if (!wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, init_flags))
    {
        plan->why = "engine init failed";
        return false;
    }
    wfg_apply_args(&eng, &wfg_args);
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

    t0 = wfg_now();
    bool ok = false;
    const int ofd = open(obj_path, O_RDONLY);
    if (ofd >= 0)
    {
        struct stat st;
        if (fstat(ofd, &st) == 0 && (uint64_t)st.st_size == c->h->obj_size)
        {
            void* const m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, ofd, 0);
            if (m != MAP_FAILED)
            {
                const uint8_t* const old = (const uint8_t*)m;
                const bool intact = wfg_cfg.trust_stat || wfg_hash_equal(wfg_hash_bytes(old, (uint64_t)st.st_size, NULL), c->h->obj_hash);
                static WfgRelink rl;
                if (!intact)
                {
                    plan->why = "the cached object changed on disk";
                }
                else if (wfg_relink(c, plan, old, (uint64_t)st.st_size, &rl))
                {
                    wfg_times.relink = wfg_now() - t0;
                    t0 = wfg_now();
                    struct stat ost;
                    if (wfg_write_file_inplace(wfg_cfg.out_path, rl.out, rl.out_size, &ost) &&
                        wfg_write_file_inplace(obj_path, rl.out, rl.out_size, NULL))
                    {
                        wfg_times.write = wfg_now() - t0;
                        t0 = wfg_now();
                        if (wfg_cache_update(c, plan, &rl))
                        {
                            c->h->obj_hash = wfg_hash_bytes(rl.out, rl.out_size, NULL);
                            wfg_record_output(c->h, &ost);
                            ok = true;
                        }
                        else
                        {
                            // The object is written and right; the index could not follow it: drop the index.
                            c->h->magic = 0u;
                            ok = true;
                        }
                        wfg_times.update = wfg_now() - t0;
                    }
                    else
                    {
                        plan->why = "cannot write the object";
                    }
                }
            }
        }
        else
        {
            plan->why = "the cached object is missing or has another size";
        }
        (void)close(ofd);
    }
    else
    {
        plan->why = "the cached object is missing";
    }
    return ok;
}

static int wfg_full_compile(const char* idx_path, const char* obj_path, WfgHash key)
{
    const bool record = idx_path != NULL;
    if (!wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO | BUSTER_WF_INIT_LARGE_SINGLE))
    {
        fprintf(stderr, "fatal error: wavefront engine init failed\n");
        return 1;
    }
    wfg_apply_args(&eng, &wfg_args);
    // A check, not a feature: what the engine emits must not depend on the numbers it gives structs, array types and
    // identifiers, since a reduced unit numbers them differently. WFG_STRUCT_BASE=N, WFG_ARRAY_BASE=N and
    // WFG_IDENT_BASE=N start a numbering N higher; the object must not change.
    if (getenv("WFG_STRUCT_BASE") != NULL) eng.struct_count += (uint32_t)strtoul(getenv("WFG_STRUCT_BASE"), NULL, 10);
    if (getenv("WFG_ARRAY_BASE") != NULL) eng.arr_count += (uint32_t)strtoul(getenv("WFG_ARRAY_BASE"), NULL, 10);
    if (getenv("WFG_IDENT_BASE") != NULL) eng.ident_count += (uint32_t)strtoul(getenv("WFG_IDENT_BASE"), NULL, 10);
    if (record) (void)wfg_recorder_create(&eng);
    if (!wf_read_source_into_slab(&eng, wfg_cfg.in_path))
    {
        fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot read source file\n", wfg_cfg.in_path);
        return 1;
    }
    if (record) wfg_recorder_begin(&eng);
    if (!wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, wfg_cfg.out_path))
    {
        fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", wfg_cfg.in_path, eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
        if (record) (void)unlink(idx_path);
        return 1;
    }
    if (record)
    {
        static WfgOut out;
        struct stat ost;
        const bool ok = wfg_out_create(&out) && wfg_finalize(&eng, &out) && stat(wfg_cfg.out_path, &ost) == 0 &&
                        wfg_write_file_inplace(obj_path, eng.elf_out, eng.elf_out_size, NULL);
        if (ok)
        {
            out.h.key = key;
            out.h.obj_size = eng.elf_out_size;
            out.h.obj_hash = wfg_hash_bytes(eng.elf_out, eng.elf_out_size, NULL);
            out.h.time_pin = wfg_time_now();
            wfg_record_output(&out.h, &ost);
            if (!wfg_cache_write(idx_path, &out)) (void)unlink(idx_path);
        }
        else
        {
            (void)unlink(idx_path);
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    wfg_times.t0 = wfg_now();
    WfgArgs* const a = &wfg_args;
    const char* in_files[4];
    uint32_t in_count = 0u;
    bool graft_off = getenv("BUSTER_GRAFT_OFF") != NULL;
    bool force_full = getenv("WFG_FORCE_FULL") != NULL;
    bool graft_info = false;
    bool graft_census = false;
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
        else if (strcmp(arg, "--graft-no-splice") == 0) wfg_cfg.no_splice = true;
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
        else if (in_count < 4u) in_files[in_count++] = arg;
    }
    if (in_count != 1u)
    {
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
        const int rc = wfg_full_compile(NULL, NULL, (WfgHash){ 0u, 0u });
        wfg_print_stats("off", NULL, NULL);
        return rc;
    }

    // The cache key: this build of the compiler, the directory, and every argument but the output and graft's own.
    static uint8_t keybuf[1 << 16];
    uint64_t kn = 0u;
    kn += (uint64_t)snprintf((char*)keybuf + kn, sizeof(keybuf) - kn, "%s%c", WFG_BUILD_STAMP, 0);
    if (getcwd((char*)keybuf + kn, sizeof(keybuf) - kn - 1u) != NULL) kn += strlen((char*)keybuf + kn) + 1u;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const arg = argv[i];
        if ((strcmp(arg, "-o") == 0 || strcmp(arg, "--graft-dir") == 0) && i + 1 < argc) { i += 1; continue; }
        if (strncmp(arg, "--graft-", 8u) == 0) continue;
        const size_t n = strlen(arg);
        if (kn + n + 2u < sizeof(keybuf))
        {
            memcpy(keybuf + kn, arg, n + 1u);
            kn += n + 1u;
        }
    }
    const WfgHash key = wfg_hash_bytes(keybuf, kn, NULL);
    static char idx_path[1024];
    static char obj_path[1024];
    snprintf(idx_path, sizeof(idx_path), "%s/%016llx%016llx.idx", wfg_cfg.cache_dir, (unsigned long long)key.hi, (unsigned long long)key.lo);
    snprintf(obj_path, sizeof(obj_path), "%s/%016llx%016llx.o", wfg_cfg.cache_dir, (unsigned long long)key.hi, (unsigned long long)key.lo);

    static WfgCache cache;
    static WfgPlan plan;
    const char* why = NULL;
    if (graft_info)
    {
        // What the index holds for this command, for records and for the curious.
        if (!wfg_cache_open(&cache, idx_path, key))
        {
            fprintf(stderr, "graft: no usable index at %s\n", idx_path);
            return 1;
        }
        uint32_t nfunc = 0u, ninline = 0u, nseg = 0u, ntarget = 0u, nline = 0u, nflag[16] = { 0 };
        for (uint32_t i = 0u; i < cache.nitems; i += 1u)
        {
            const WfgItem* const it = &cache.items[i];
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
        for (uint32_t q = 0u; q < cache.nsegs; q += 1u)
        {
            if (cache.segs[q].item == WFG_NO_ITEM && (cache.segs[q].flags & WFG_SEG_DYN_LINE) != 0u) line_segs += 1u;
            bytes += cache.segs[q].len;
        }
        printf("index %s\n", idx_path);
        printf("  unit flags 0x%x%s; generation %u; index %llu bytes; object %llu bytes\n", cache.h->unit_flags,
               (cache.h->unit_flags & WFG_UNIT_NO_SPLICE) != 0u ? " (not patched by function)" : "", cache.h->generation,
               (unsigned long long)cache.size, (unsigned long long)cache.h->obj_size);
        printf("  files %u (%llu bytes); segments %u; items %u; names %u; macro events %u; symbols %u; leaks %u\n", cache.nfiles,
               (unsigned long long)bytes, cache.nsegs, cache.nitems, cache.nnames, cache.nmacros, cache.nsyms, cache.nleaks);
        printf("  functions %u + %u deferred inline; with a body segment %u; can be compiled alone %u\n", nfunc, ninline, nseg, ntarget);
        printf("  bodies that use __LINE__ %u; text outside bodies that uses __LINE__ %u segments\n", nline, line_segs);
        printf("  blocked by: counter %u time %u leaky %u irregular %u knr %u raw %u directive %u extern %u noenv %u unknown-dyn %u shadow %u undeclared %u\n",
               nflag[1], nflag[2], nflag[4], nflag[5], nflag[6], nflag[7], nflag[8], nflag[10], nflag[11], nflag[12], nflag[13], nflag[14]);
        return 0;
    }
    if (graft_census)
    {
        // For every function body: would an edit inside it be patched, and if not, why not? Nothing is compiled.
        if (!wfg_cache_open(&cache, idx_path, key) || wfg_verify(&cache, &wfg_cfg, &plan) != WFG_VERIFY_SAME)
        {
            fprintf(stderr, "graft: the census needs an index that matches the sources (%s)\n", plan.why != NULL ? plan.why : "none");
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
        for (uint32_t i = 0u; i < cache.nitems; i += 1u)
        {
            const WfgItem* const it = &cache.items[i];
            if ((it->kind != WFG_ITEM_FUNC && it->kind != WFG_ITEM_INLINE) || it->seg == WFG_NO_ITEM) continue;
            const WfgSeg* const seg = &cache.segs[it->seg];
            nbody += 1u;
            body_bytes += seg->len;
            const char* r = NULL;
            plan.why_name = 0u;
            if ((it->flags & WFG_F_BLOCKS_TARGET) != 0u || (cache.files[it->file].flags & WFG_FILE_MULTI) != 0u)
            {
                r = "the function cannot be compiled alone";
            }
            else
            {
                plan.ntargets = 0u;
                plan.why = NULL;
                plan.why_name = 0u;
                plan.env_items = 0u;
                if (plan.item_in_env != NULL) memset(plan.item_in_env, 0, cache.nitems);
                WfgTarget* const t = wfg_plan_add_target(&plan);
                t->item = i;
                t->file = it->file;
                t->seg = it->seg;
                t->body = plan.files[it->file].data + plan.seg_pos[it->seg];
                t->body_len = seg->len;
                t->edited = true;
                t->is_inline = it->kind == WFG_ITEM_INLINE;
                t->emits = it->order != UINT32_MAX;
                t->has_define = (it->flags & WFG_F_DIR_DEFINE) != 0u;
                if (!wfg_plan_environment(&cache, &plan)) r = plan.why != NULL ? plan.why : "refused";
                else
                {
                    env_items += plan.env_items;
                    nok += 1u;
                    if (plan.nsupport != 0u)
                    {
                        with_support += 1u;
                        support_total += plan.nsupport;
                        support_bytes_total += plan.support_bytes;
                        if (plan.nsupport > support_max) support_max = plan.nsupport;
                        if (plan.support_bytes > support_bytes_max) support_bytes_max = plan.support_bytes;
                        if (getenv("WFG_DEBUG") != NULL)
                        {
                            fprintf(stderr, "census: %.*s bytes=%u support=%u support_bytes=%llu\n", (int)cache.names[it->name].str_len,
                                    (const char*)(cache.text + cache.names[it->name].str_off), seg->len, plan.nsupport,
                                    (unsigned long long)plan.support_bytes);
                        }
                    }
                }
            }
            if (r != NULL && getenv("WFG_DEBUG") != NULL)
            {
                fprintf(stderr, "census: %.*s flags=%x bytes=%u: %s%s%.*s\n", (int)cache.names[it->name].str_len,
                        (const char*)(cache.text + cache.names[it->name].str_off), it->flags, seg->len, r, plan.why_name != 0u ? " " : "",
                        plan.why_name != 0u ? (int)cache.names[plan.why_name].str_len : 0,
                        plan.why_name != 0u ? (const char*)(cache.text + cache.names[plan.why_name].str_off) : "");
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
    if (!force_full)
    {
        uint64_t t0 = wfg_now();
        const bool opened = wfg_cache_open(&cache, idx_path, key);
        wfg_times.open = wfg_now() - t0;
        if (opened)
        {
            t0 = wfg_now();
            const int v = wfg_verify(&cache, &wfg_cfg, &plan);
            wfg_times.verify = wfg_now() - t0;
            if (v == WFG_VERIFY_SAME)
            {
                t0 = wfg_now();
                bool ok = wfg_output_is_current(cache.h, wfg_cfg.out_path);
                if (!ok)
                {
                    const int ofd = open(obj_path, O_RDONLY);
                    if (ofd >= 0)
                    {
                        struct stat st;
                        if (fstat(ofd, &st) == 0 && (uint64_t)st.st_size == cache.h->obj_size)
                        {
                            void* const m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, ofd, 0);
                            struct stat ost;
                            if (m != MAP_FAILED && (wfg_cfg.trust_stat || wfg_hash_equal(wfg_hash_bytes((const uint8_t*)m, (uint64_t)st.st_size, NULL), cache.h->obj_hash)) &&
                                wfg_write_file_inplace(wfg_cfg.out_path, (const uint8_t*)m, (uint64_t)st.st_size, &ost))
                            {
                                wfg_record_output(cache.h, &ost);
                                ok = true;
                            }
                        }
                        (void)close(ofd);
                    }
                }
                wfg_times.write = wfg_now() - t0;
                if (ok)
                {
                    wfg_print_stats("same", &plan, NULL);
                    _exit(0);
                }
                why = "the cached object is unusable";
            }
            else if (v == WFG_VERIFY_EDITS)
            {
                // Names an earlier try of this compile found missing from its environment.
                const char* const extra_names = getenv("WFG_EXTRA_NAMES");
                if (extra_names != NULL && extra_names[0] != '\0')
                {
                    plan.extra = (uint32_t*)wfg_alloc(((uint64_t)cache.h->sec[WFG_S_NAMES].cap + 64u) * sizeof(uint32_t));
                    const char* q = extra_names;
                    while (plan.extra != NULL && *q != '\0')
                    {
                        const char* const comma = strchr(q, ',');
                        const size_t n = comma != NULL ? (size_t)(comma - q) : strlen(q);
                        const uint32_t name = n != 0u ? wfg_cache_find_name(&cache, (const uint8_t*)q, (uint32_t)n) : 0u;
                        if (name != 0u) plan.extra[plan.extra_n++] = name;
                        q += n + (comma != NULL ? 1u : 0u);
                    }
                }
                if (wfg_rebuild(&cache, &plan, obj_path))
                {
                    wfg_print_stats("splice", &plan, NULL);
                    _exit(0);
                }
                why = plan.why != NULL ? plan.why : "the patch was refused";
                // The engine has been used: start over in a fresh process, for another try with the names the
                // environment lacked (twice at most), or else for the full compile.
                const char* const tries = getenv("WFG_RETRY");
                const int ntries = tries != NULL ? atoi(tries) : 0;
                if (plan.retry && plan.extra_n != 0u && ntries < 2)
                {
                    static char names[1 << 16];
                    size_t used = 0u;
                    for (uint32_t x = 0u; x < plan.extra_n; x += 1u)
                    {
                        const WfgName* const nm = &cache.names[plan.extra[x]];
                        if (used + nm->str_len + 2u >= sizeof(names)) break;
                        memcpy(names + used, cache.text + nm->str_off, nm->str_len);
                        used += nm->str_len;
                        names[used++] = ',';
                    }
                    names[used] = '\0';
                    wfg_print_stats("retry", &plan, why);
                    (void)setenv("WFG_EXTRA_NAMES", names, 1);
                    (void)setenv("WFG_RETRY", ntries == 0 ? "1" : "2", 1);
                    (void)execv("/proc/self/exe", argv);
                    return 1;
                }
                wfg_print_stats("refused", &plan, why);
                (void)setenv("WFG_FORCE_FULL", "1", 1);
                (void)execv("/proc/self/exe", argv);
                return 1;
            }
            else
            {
                why = plan.why;
            }
        }
        else
        {
            why = "no usable cache";
        }
    }
    const int rc = wfg_full_compile(idx_path, obj_path, key);
    wfg_print_stats("full", NULL, why);
    return rc;
}
