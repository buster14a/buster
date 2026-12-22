// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_objcheck (#5837), which wf_gates.c includes: both paths' objects for SQLite, Lua, musl, c-testsuite, RAD's
// raddbg_main.c and the value fixtures, and clang -O0's for Lua and c-testsuite, are well formed but for what
// tests/wavefront/objcheck/expected.tsv lists, and the checker rejects every fault seeded in shapes.c's objects.

// ---------------------------------------------------------------------------
// Gate 10: the objects (#5837)
// ---------------------------------------------------------------------------

#define BUSTER_WF_OC_UNITS 4096u
#define BUSTER_WF_OC_CHUNK 32u
#define BUSTER_WF_OC_MODES 3u

enum WfOcGroup
{
    WF_OC_SHAPES,
    WF_OC_VALUES,
    WF_OC_STRICT, // asm_ident.c, whose identifier is GNU C's keyword
    WF_OC_CTEST,
    WF_OC_LUA,
    WF_OC_SQLITE,
    WF_OC_MUSL,
    WF_OC_RAD,
    WF_OC_GROUPS,
};
static const char* const wf_oc_groups[WF_OC_GROUPS] = { "shapes", "values", "values_c17", "ctest", "lua", "sqlite", "musl", "rad" };
static const char* const wf_oc_modes[BUSTER_WF_OC_MODES] = { "O0", "O2", "clang-O0" };

typedef struct WfOcUnit WfOcUnit;
struct WfOcUnit
{
    char* source;
    enum WfOcGroup group;
    uint32_t modes; // a mask
};

// One compiler run: up to BUSTER_WF_OC_CHUNK units of one group in one mode, into the group's directory.
typedef struct WfOcRun WfOcRun;
struct WfOcRun
{
    uint32_t mode;
    uint32_t first;
    uint32_t count;
};

// Filled before the pool's workers start.
static WfOcUnit wf_oc_units[BUSTER_WF_OC_UNITS];
static uint32_t wf_oc_count;
static WfOcRun wf_oc_runs[BUSTER_WF_OC_UNITS];

static void wf_oc_add(const char* source, enum WfOcGroup group, uint32_t modes)
{
    if (wf_oc_count < BUSTER_WF_OC_UNITS)
    {
        wf_oc_units[wf_oc_count] = (WfOcUnit){ .source = strdup(source), .group = group, .modes = modes };
        wf_oc_count += 1u;
    }
}

static void wf_oc_dir(const WfOptPool* pool, uint32_t mode, enum WfOcGroup group, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s/%s", pool->dir, wf_oc_modes[mode], wf_oc_groups[group]);
}

// The name that a compiler gives the object of SOURCE.
static void wf_oc_object(const char* source, char out[256])
{
    const char* const slash = strrchr(source, '/');
    const char* const base = slash != NULL ? slash + 1 : source;
    snprintf(out, 256u, "%.*s.o", (int)(strlen(base) - 2u), base);
}

// Splits the units into runs. Those of a group are next to each other.
static uint32_t wf_oc_split(void)
{
    uint32_t runs = 0u;
    for (uint32_t i = 0u; i < wf_oc_count;)
    {
        const WfOcUnit* const u = &wf_oc_units[i];
        // A value fixture is alone: attr_init.c's object has bytes of the unit before it (#6009).
        const uint32_t most = u->group == WF_OC_VALUES ? 1u : BUSTER_WF_OC_CHUNK;
        uint32_t n = 1u;
        while (i + n < wf_oc_count && n < most && wf_oc_units[i + n].group == u->group)
        {
            n += 1u;
        }
        for (uint32_t m = 0u; m < BUSTER_WF_OC_MODES; m += 1u)
        {
            if (((u->modes >> m) & 1u) != 0u && runs < BUSTER_WF_OC_UNITS)
            {
                wf_oc_runs[runs] = (WfOcRun){ .mode = m, .first = i, .count = n };
                runs += 1u;
            }
        }
        i += n;
    }
    return runs;
}

// Adds DIR's C files but asm_ident.c, those with a NAME_main.c beside them if HARNESS. Returns how many.
static uint32_t wf_oc_add_dir(const char* dir, enum WfOcGroup group, uint32_t modes, bool harness)
{
    DIR* const d = opendir(dir);
    const struct dirent* de = NULL;
    uint32_t count = 0u;
    while (d != NULL && (de = readdir(d)) != NULL)
    {
        const size_t n = strlen(de->d_name);
        char path[PATH_MAX + 256], other[PATH_MAX + 256];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        snprintf(other, sizeof(other), "%s/%.*s_main.c", dir, (int)(n > 2u ? n - 2u : 0u), de->d_name);
        if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && strcmp(de->d_name, "asm_ident.c") != 0 && (!harness || wf_path_exists(other)))
        {
            wf_oc_add(path, group, modes);
            count += 1u;
        }
    }
    if (d != NULL)
    {
        closedir(d);
    }
    return count;
}

static bool wf_oc_compile(const WfOptPool* pool, uint32_t item)
{
    static const char* const lua[3] = { "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX" };
    static const char* const musl_flags[4] = { "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700" };
    static const char* const musl_dirs[7] = {
        "libc/musl/arch/x86_64", "libc/musl/arch/generic", "musl-generated/obj/src/internal", "libc/musl/src/include",
        "libc/musl/src/internal", "musl-generated/obj/include", "libc/musl/include",
    };
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcRun* const r = &wf_oc_runs[item];
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char inc[7][PATH_MAX];
    char dir[PATH_MAX], log[PATH_MAX], object[PATH_MAX + 256], name[256];
    char* av[96];
    uint32_t k = 0u;
    wf_oc_dir(pool, r->mode, u->group, dir);
    snprintf(log, sizeof(log), "%s/objcheck.log", cfg->tmp_dir); // in the worker's own directory
    av[k++] = (char*)(r->mode == 0u ? cfg->wf_cc_bin : r->mode == 1u ? cfg->wf_opt_cc_bin : cfg->clang_bin);
    av[k++] = "-w";
    av[k++] = "-c";
    av[k++] = r->mode == 1u ? "-O2" : "-O0";
    if (r->mode == 2u)
    {
        av[k++] = "-fno-pic";
    }
    if (u->group == WF_OC_RAD)
    {
        wf_oc_object(u->source, name);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        av[k++] = "-mcx16";
        (void)wf_rad_args(cfg, av, k, u->source, object);
    }
    else
    {
        for (uint32_t i = 0u; i < 3u && u->group == WF_OC_LUA; i += 1u)
        {
            av[k++] = (char*)lua[i];
        }
        for (uint32_t i = 0u; i < 4u && u->group == WF_OC_MUSL; i += 1u)
        {
            av[k++] = (char*)musl_flags[i];
        }
        for (uint32_t i = 0u; i < 7u && u->group == WF_OC_MUSL; i += 1u)
        {
            snprintf(inc[i], sizeof(inc[i]), "-I%s/%s", cfg->corpus, musl_dirs[i]);
            av[k++] = inc[i];
        }
        if (u->group == WF_OC_STRICT)
        {
            av[k++] = "-std=c17";
        }
        if (u->group == WF_OC_SQLITE)
        {
            snprintf(inc[0], sizeof(inc[0]), "-I%s/sqlite", cfg->corpus);
            av[k++] = inc[0];
            av[k++] = "-DSQLITE_THREADSAFE=0";
        }
        for (uint32_t i = 0u; i < r->count; i += 1u)
        {
            av[k++] = wf_oc_units[r->first + i].source;
        }
        av[k] = NULL;
    }
    const bool ok = wf_run_proc(av, u->group == WF_OC_RAD ? cfg->rad_build : dir, NULL, log, log, NULL, 0u, 240u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: %s can't compile %s or one of the %u after it:\n", wf_oc_modes[r->mode], u->source, r->count - 1u);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// Starts the check of the mode MODE's objects, which PRODUCER made, against the list of what doesn't pass. It leaves their
// records in MODE.jsonl.
static pid_t wf_oc_start(const WfOptPool* pool, uint32_t mode, const char* producer, const char* log)
{
    const WfGateCfg* const cfg = pool->cfg;
    char list[PATH_MAX], at[PATH_MAX + 1], record[PATH_MAX], expect[PATH_MAX + 64], jobs[16];
    snprintf(list, sizeof(list), "%.3000s/%s.list", pool->dir, wf_oc_modes[mode]);
    snprintf(at, sizeof(at), "@%s", list);
    snprintf(record, sizeof(record), "%.3000s/%s.jsonl", pool->dir, wf_oc_modes[mode]);
    snprintf(expect, sizeof(expect), "%s/tests/wavefront/objcheck/expected.tsv", cfg->repo);
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    snprintf(jobs, sizeof(jobs), "%ld", cpus < 1 ? 1 : cpus > 16 ? 16 : cpus);
    FILE* const fp = fopen(list, "w");
    for (uint32_t i = 0u; fp != NULL && i < wf_oc_count; i += 1u)
    {
        if (((wf_oc_units[i].modes >> mode) & 1u) != 0u)
        {
            char dir[PATH_MAX], name[256];
            wf_oc_dir(pool, mode, wf_oc_units[i].group, dir);
            wf_oc_object(wf_oc_units[i].source, name);
            fprintf(fp, "%s/%s\n", dir, name);
        }
    }
    bool ok = fp != NULL && ferror(fp) == 0;
    ok = (fp == NULL || fclose(fp) == 0) && ok;
    char* av[] = {
        (char*)cfg->wf_objcheck_bin, "--jobs", jobs, "--mode", (char*)wf_oc_modes[mode], "--producer", (char*)producer, "--expect", expect, "--record", record, at, NULL,
    };
    return ok ? wf_spawn_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) : -1;
}

// Waits for the check PID; its log says what it found.
static bool wf_oc_wait(pid_t pid, const char* what, const char* log)
{
    const bool ok = wf_wait_proc(pid) == 0;
    if (ok)
    {
        wf_print_file_lines(log, what, "wf_objcheck");
    }
    else
    {
        fprintf(stderr, "[objcheck] FAIL: %s:\n", what);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// Adds every group's units, the largest first, so that no worker ends with one of them.
static bool wf_oc_collect(const WfGateCfg* cfg)
{
    char path[PATH_MAX + 64];
    char* musl[2048];
    wf_oc_count = 0u;
    wf_oc_add("../src/raddbg/raddbg_main.c", WF_OC_RAD, 3u);
    snprintf(path, sizeof(path), "%s/sqlite/sqlite3.c", cfg->corpus);
    wf_oc_add(path, WF_OC_SQLITE, 3u);
    snprintf(path, sizeof(path), "%s/tests/wavefront/objcheck", cfg->repo);
    bool ok = wf_oc_add_dir(path, WF_OC_SHAPES, 7u, false) == 1u;
    snprintf(path, sizeof(path), "%s/tests/wavefront/values", cfg->repo);
    ok = wf_oc_add_dir(path, WF_OC_VALUES, 3u, true) >= 100u && ok;
    snprintf(path, sizeof(path), "%s/tests/wavefront/values/asm_ident.c", cfg->repo);
    wf_oc_add(path, WF_OC_STRICT, 3u);
    ok = wf_oc_add_dir(cfg->ctest, WF_OC_CTEST, 7u, false) >= 220u && ok;
    ok = wf_oc_add_dir(cfg->lua_src, WF_OC_LUA, 7u, false) >= 33u && ok;
    const uint32_t count = wf_collect_musl_files(cfg->corpus, musl, 2048u);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        wf_oc_add(musl[i], WF_OC_MUSL, 3u);
        free(musl[i]);
    }
    ok = count >= 1300u && ok && wf_oc_count < BUSTER_WF_OC_UNITS;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: some units are missing, or there are too many: %u\n", wf_oc_count);
    }
    return ok;
}

static bool wf_gate_objcheck(const WfGateCfg* cfg)
{
    WfOptPool pool;
    char clang[PATH_MAX], dir[PATH_MAX], log[BUSTER_WF_OC_MODES + 1u][PATH_MAX], shapes[2][PATH_MAX + 16];
    bool ok = wf_opt_pool_open(&pool, cfg, "objcheck") && wf_build_wait(cfg, 19u) && wf_oc_collect(cfg);
    for (uint32_t m = 0u; m < BUSTER_WF_OC_MODES; m += 1u)
    {
        for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
        {
            wf_oc_dir(&pool, m, (enum WfOcGroup)g, dir);
            ok = ok && wf_mkdir_p(dir);
        }
    }
    snprintf(clang, sizeof(clang), "%s", cfg->clang_bin);
    if (strchr(clang, '/') == NULL)
    {
        // It is on PATH, and the record has the file's hash.
        char* av[] = { "/bin/sh", "-c", "command -v \"$1\" | tr -d '\\n'", "sh", (char*)cfg->clang_bin, NULL };
        ok = ok && wf_capture(cfg, av, NULL, 0u, clang, sizeof(clang));
    }
    pool.count = ok ? wf_oc_split() : 0u;
    ok = ok && wf_opt_pool_run(&pool, wf_oc_compile);
    if (ok)
    {
        const char* const producers[BUSTER_WF_OC_MODES] = { cfg->wf_cc_bin, cfg->wf_opt_cc_bin, clang };
        pid_t pid[BUSTER_WF_OC_MODES + 1u];
        for (uint32_t m = 0u; m < BUSTER_WF_OC_MODES; m += 1u)
        {
            snprintf(log[m], sizeof(log[m]), "%.3000s/%s.log", pool.dir, wf_oc_modes[m]);
            pid[m] = wf_oc_start(&pool, m, producers[m], log[m]);
        }
        for (uint32_t m = 0u; m < 2u; m += 1u)
        {
            wf_oc_dir(&pool, m, WF_OC_SHAPES, dir);
            snprintf(shapes[m], sizeof(shapes[m]), "%s/shapes.o", dir);
        }
        snprintf(log[BUSTER_WF_OC_MODES], sizeof(log[0]), "%.3000s/faults.log", pool.dir);
        char* av[] = { (char*)cfg->wf_objcheck_bin, "--faults", shapes[0], shapes[1], NULL };
        pid[BUSTER_WF_OC_MODES] = wf_spawn_proc(av, cfg->tmp_dir, NULL, log[BUSTER_WF_OC_MODES], log[BUSTER_WF_OC_MODES], NULL, 0u, 60u);
        for (uint32_t m = 0u; m <= BUSTER_WF_OC_MODES; m += 1u)
        {
            char what[64];
            snprintf(what, sizeof(what), "objcheck %s", m < BUSTER_WF_OC_MODES ? wf_oc_modes[m] : "faults");
            ok = wf_oc_wait(pid[m], what, log[m]) && ok;
        }
    }
    wf_opt_pool_close(&pool);
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
    return ok;
}
