// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of the engine's floating constants (#6274), which wf_gates.c includes: wf_number_test finds the integer code equal
// to x87, SSE, libgcc and glibc, and both drivers write the same objects when they compute every constant with it. The units
// are the objcheck gate's, SQLite's shell and the RAD Debugger's other four programs.

// ---------------------------------------------------------------------------
// Gate 15: numbers (#6274)
// ---------------------------------------------------------------------------

static const char* const wf_num_names[2] = { "buster-wf-cc", "buster-wf-opt" };

// Whether the forced driver's object asks for none of libgcc's routines for binary128 and x87's format, and PLAIN's, which has
// the types, for some. So a forced build that still used one of them, or wasn't forced, doesn't pass.
static bool wf_num_is_forced(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    // __addtf3, __floattixf and their like: `tf` is binary128 there and `xf` x87's format.
    static const char script[] = "f=$(nm -u \"$1\" | grep -cE ' __[a-z]*[tx]f[a-z]*[0-9]*$'); p=$(nm -u \"$2\" | grep -cE ' __[a-z]*[tx]f[a-z]*[0-9]*$'); "
                                 "echo \"forced $f, plain $p\"; test \"$f\" = 0 && test \"$p\" != 0";
    char plain[PATH_MAX + 32];
    snprintf(plain, sizeof(plain), "%s/%s", cfg->tmp_dir, which == 0u ? "wf_cc.o" : "wf_opt_cc.o");
    char* av[] = { "/bin/sh", "-c", (char*)script, "sh", (char*)cfg->wf_forced_obj[which], plain, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: libgcc's routines for binary128 and x87's format in %s's objects (a forced one has none):\n", wf_num_names[which]);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

static bool wf_num_link(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    char* av[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, (char*)cfg->wf_forced_obj[which], "-o", (char*)cfg->wf_forced_bin[which] };
    av[wf_flag_args(which == 0u ? &cfg->cc_flags.link : &cfg->opt_flags.link, av, 4u)] = NULL;
    const bool ok = wf_run_proc(av, cfg->repo, NULL, log, log, NULL, 0u, 180u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: the forced %s doesn't link:\n", wf_num_names[which]);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// The directory of GROUP's objects from a mode's plain or FORCED driver.
static void wf_num_dir(const WfOptPool* pool, uint32_t mode, bool forced, enum WfOcGroup group, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s%s/%s", pool->dir, wf_oc_modes[mode], forced ? "-forced" : "", wf_oc_groups[group]);
}

static bool wf_num_compile(const WfOptPool* pool, const WfOcRun* r, bool forced)
{
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char inc[7][PATH_MAX];
    char dir[PATH_MAX], log[PATH_MAX], object[PATH_MAX + 256], name[256];
    char* av[96];
    uint32_t k = 0u;
    wf_num_dir(pool, r->mode, forced, u->group, dir);
    snprintf(log, sizeof(log), "%s/number.log", cfg->tmp_dir); // the worker's own
    av[k++] = (char*)(forced ? cfg->wf_forced_bin[r->mode] : (r->mode == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin));
    av[k++] = "-w";
    av[k++] = "-c";
    av[k++] = r->mode == 0u ? "-O0" : "-O2";
    k = wf_oc_flags(cfg, u->group, av, k, inc);
    for (uint32_t i = 0u; i < r->count; i += 1u)
    {
        av[k++] = wf_oc_units[r->first + i].source;
    }
    if (u->group == WF_OC_RAD)
    {
        wf_oc_object(u->source, name);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        av[k++] = "-o";
        av[k++] = object;
    }
    av[k] = NULL;
    const bool ok = wf_run_proc(av, u->group == WF_OC_RAD ? cfg->rad_build : dir, NULL, log, log, NULL, 0u, 240u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: %s%s can't compile %s or one of the %u after it:\n", forced ? "the forced " : "", wf_num_names[r->mode], u->source,
                r->count - 1u);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// The first unit of R whose two objects differ, or its count.
static uint32_t wf_num_compare(const WfOptPool* pool, const WfOcRun* r)
{
    char name[256];
    char dir[2][PATH_MAX];
    char object[2][PATH_MAX + 256];
    uint32_t i = 0u;
    bool same = true;
    while (i < r->count && same)
    {
        const WfOcUnit* const u = &wf_oc_units[r->first + i];
        wf_oc_object(u->source, name);
        for (uint32_t f = 0u; f < 2u; f += 1u)
        {
            wf_num_dir(pool, r->mode, f != 0u, u->group, dir[f]);
            snprintf(object[f], sizeof(object[f]), "%s/%s", dir[f], name);
        }
        same = wf_files_equal(object[0], object[1]);
        i += same ? 1u : 0u;
    }
    return i;
}

static bool wf_num_run(const WfOptPool* pool, uint32_t item)
{
    const WfOcRun* const r = &wf_oc_runs[item];
    uint32_t at = 0u;
    bool ok = true;
    // Again once if __TIME__ ticked between the two, which the RAD Debugger's units use.
    for (uint32_t attempt = 0u; attempt < 2u && ok && at < r->count; attempt += 1u)
    {
        ok = wf_num_compile(pool, r, false) && wf_num_compile(pool, r, true);
        at = ok ? wf_num_compare(pool, r) : 0u;
    }
    if (ok && at < r->count)
    {
        fprintf(stderr, "[number] FAIL: %s writes another object for %s when it computes its constants in integer code\n", wf_num_names[r->mode],
                wf_oc_units[r->first + at].source);
        ok = false;
    }
    __atomic_fetch_add(pool->checked, ok ? r->count : 0u, __ATOMIC_RELAXED);
    return ok;
}

// Splits the units into runs of one group, and a run for each of the RAD Debugger's, which are named by -o.
static uint32_t wf_num_split(void)
{
    uint32_t runs = 0u;
    for (uint32_t i = 0u; i < wf_oc_count;)
    {
        const enum WfOcGroup group = wf_oc_units[i].group;
        uint32_t n = 1u;
        while (group != WF_OC_RAD && i + n < wf_oc_count && n < BUSTER_WF_OC_CHUNK && wf_oc_units[i + n].group == group)
        {
            n += 1u;
        }
        for (uint32_t m = 0u; m < 2u && runs < BUSTER_WF_OC_UNITS; m += 1u)
        {
            wf_oc_runs[runs] = (WfOcRun){ .mode = m, .first = i, .count = n };
            runs += 1u;
        }
        i += n;
    }
    return runs;
}

static bool wf_num_objects(const WfGateCfg* cfg)
{
    static const char* const rad[4] = { "metagen/metagen_main", "raddbg_server/raddbg_server_main", "radbin/radbin_main", "linker/lnk" };
    WfOptPool pool;
    char path[PATH_MAX + 64], log[PATH_MAX];
    bool ok = wf_opt_pool_open(&pool, cfg, "number") && wf_oc_collect(cfg);
    snprintf(log, sizeof(log), "%s/number_link.log", cfg->tmp_dir);
    for (uint32_t w = 0u; w < 2u; w += 1u)
    {
        ok = ok && wf_num_is_forced(cfg, w, log) && wf_num_link(cfg, w, log);
    }
    for (uint32_t i = 0u; i < 4u && ok; i += 1u)
    {
        snprintf(path, sizeof(path), "../src/%s.c", rad[i]);
        wf_oc_add(path, WF_OC_RAD, 3u);
    }
    snprintf(path, sizeof(path), "%s/sqlite/shell.c", cfg->corpus);
    wf_oc_add(path, WF_OC_SQLITE, 3u);
    for (uint32_t i = 0u; i < 4u * WF_OC_GROUPS; i += 1u)
    {
        char dir[PATH_MAX];
        wf_num_dir(&pool, i & 1u, (i & 2u) != 0u, (enum WfOcGroup)(i >> 2), dir);
        ok = ok && wf_mkdir_p(dir);
    }
    pool.count = ok ? wf_num_split() : 0u;
    ok = ok && wf_opt_pool_run(&pool, wf_num_run);
    if (ok && *pool.checked != 2u * (uint64_t)wf_oc_count)
    {
        fprintf(stderr, "[number] FAIL: %llu objects compared, not %u\n", (unsigned long long)*pool.checked, 2u * wf_oc_count);
        ok = false;
    }
    if (ok)
    {
        printf("  [number] the corpora's %u units: with every constant computed in integer code, and a long double of 64 bits, buster-wf-cc -O0 and buster-wf-opt "
               "-O2 write the same %llu objects PASS\n",
               wf_oc_count, (unsigned long long)*pool.checked);
    }
    wf_opt_pool_close(&pool);
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
    return ok;
}

static bool wf_gate_number(const WfGateCfg* cfg)
{
    // The named operations as the host's own and as integer code; the second runs under UBSan.
    static const char* const what[2] = { "wf_number_test", "wf_number_test, forced, under UBSan" };
    char log[2][PATH_MAX];
    pid_t pid[2] = { -1, -1 };
    bool ok = true;
    for (uint32_t i = 25u; i < 29u; i += 1u)
    {
        ok = wf_build_wait(cfg, i) && ok;
    }
    for (uint32_t i = 0u; i < 2u && ok; i += 1u)
    {
        snprintf(log[i], sizeof(log[i]), "%.3000s/number.%u.log", cfg->tmp_dir, i);
        char* av[] = { (char*)cfg->wf_number_test_bin[i], NULL };
        pid[i] = wf_spawn_proc(av, cfg->tmp_dir, NULL, log[i], log[i], NULL, 0u, 300u);
    }
    ok = ok && wf_num_objects(cfg);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const bool passed = pid[i] >= 0 && wf_wait_proc(pid[i]) == 0;
        if (passed)
        {
            wf_print_file_lines(log[i], "number", "[number]");
        }
        else if (pid[i] >= 0)
        {
            fprintf(stderr, "[number] FAIL: %s:\n", what[i]);
            wf_print_file_tail(log[i], 4096u);
        }
        ok = ok && passed;
    }
    return ok;
}
