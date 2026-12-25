// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of the engine's floating constants (#6274), which wf_gates.c includes: wf_number_test finds the integer code equal
// to x87, SSE, libgcc and glibc, and both drivers write the same objects when the host's long double has 64 bits. The units
// are the objcheck gate's, SQLite's shell and the RAD Debugger's other four programs.

// ---------------------------------------------------------------------------
// Gate 15: numbers (#6274)
// ---------------------------------------------------------------------------

static const char* const wf_num_names[2] = { "buster-wf-cc", "buster-wf-opt" };

// Whether neither of a driver's objects, PLAIN's and the one of the other long double, asks for a libgcc routine for binary128
// or x87's format: WfReal computes both, so that a host without the types writes the same bytes.
static bool wf_num_is_integer(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    // __addtf3, __floattixf and their like: `tf` is binary128 there and `xf` x87's format. The third object asks for one.
    static const char script[] =
        "count() { nm -u \"$1\" > \"$1.nm\" && grep -cE ' __[a-z]*[tx]f[a-z]*[0-9]*$' \"$1.nm\"; rm -f \"$1.nm\"; }; "
        "echo '__float128 f(__float128 a) { return a + a; }' > \"$3.c\" && \"$4\" -c \"$3.c\" -o \"$3.o\" || exit 1; "
        "f=$(count \"$1\"); p=$(count \"$2\"); c=$(count \"$3.o\"); echo \"other $f, plain $p, control $c\"; test \"$f\" = 0 && test \"$p\" = 0 && test \"$c\" = 1";
    char plain[PATH_MAX + 32];
    char control[PATH_MAX + 32];
    snprintf(plain, sizeof(plain), "%s/%s", cfg->tmp_dir, which == 0u ? "wf_cc.o" : "wf_opt_cc.o");
    snprintf(control, sizeof(control), "%s/number_routine_%u", cfg->tmp_dir, which);
    char* av[] = { "/bin/sh", "-c", (char*)script, "sh", (char*)cfg->wf_other_obj[which], plain, control, (char*)cfg->clang_bin, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: libgcc's routines for binary128 and x87's format in %s's objects (0, 0, and the control's 1):\n", wf_num_names[which]);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// Whether neither of a driver's objects, PLAIN's and the other, has an instruction that loads MXCSR or x87's control
// word. Linux starts each program with both at their defaults, and wf_cc_glibc.allow has neither setlocale nor fesetround,
// so a compile runs in the default environment, whatever its caller's is.
static bool wf_num_keeps_environment(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    // The third object, of one fldcw and one ldmxcsr, shows that such an instruction is found.
    static const char script[] =
        "count() { objdump -d --no-show-raw-insn \"$1\" > \"$1.dis\" && grep -cE '[[:space:]](v?ldmxcsr|fldcw|fldenv|frstor|f?xrstors?(64)?|fn?init)([[:space:]]|$)' \"$1.dis\"; rm -f \"$1.dis\"; }; "
        "echo 'void f(unsigned short* c, unsigned* m) { __asm__ volatile(\"fldcw %0; ldmxcsr %1\" : : \"m\"(*c), \"m\"(*m)); }' > \"$3.c\" && \"$4\" -c \"$3.c\" -o \"$3.o\" || exit 1; "
        "f=$(count \"$1\"); p=$(count \"$2\"); c=$(count \"$3.o\"); echo \"other $f, plain $p, control $c\"; test \"$f\" = 0 && test \"$p\" = 0 && test \"$c\" = 2";
    char plain[PATH_MAX + 32];
    char control[PATH_MAX + 32];
    snprintf(plain, sizeof(plain), "%s/%s", cfg->tmp_dir, which == 0u ? "wf_cc.o" : "wf_opt_cc.o");
    snprintf(control, sizeof(control), "%s/number_control_%u", cfg->tmp_dir, which);
    char* av[] = { "/bin/sh", "-c", (char*)script, "sh", (char*)cfg->wf_other_obj[which], plain, control, (char*)cfg->clang_bin, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: instructions that change the floating-point environment in %s's objects (0, 0, and the control's 2):\n", wf_num_names[which]);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

static bool wf_num_link(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    char* av[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, (char*)cfg->wf_other_obj[which], "-o", (char*)cfg->wf_other_bin[which] };
    av[wf_flag_args(which == 0u ? &cfg->cc_flags.link : &cfg->opt_flags.link, av, 4u)] = NULL;
    const bool ok = wf_run_proc(av, cfg->repo, NULL, log, log, NULL, 0u, 180u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[number] FAIL: %s with a long double of 64 bits doesn't link:\n", wf_num_names[which]);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// The directory of GROUP's objects from a mode's plain or OTHER driver.
static void wf_num_dir(const WfOptPool* pool, uint32_t mode, bool other, enum WfOcGroup group, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s%s/%s", pool->dir, wf_oc_modes[mode], other ? "-other" : "", wf_oc_groups[group]);
}

static bool wf_num_compile(const WfOptPool* pool, const WfOcRun* r, bool other)
{
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char inc[7][PATH_MAX];
    char dir[PATH_MAX], log[PATH_MAX], object[PATH_MAX + 256], name[256];
    char* av[96];
    uint32_t k = 0u;
    wf_num_dir(pool, r->mode, other, u->group, dir);
    snprintf(log, sizeof(log), "%s/number.log", cfg->tmp_dir); // the worker's own
    av[k++] = (char*)(other ? cfg->wf_other_bin[r->mode] : (r->mode == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin));
    av[k++] = "-w";
    av[k++] = "-c";
    av[k++] = r->mode == 0u ? "-O0" : "-O2";
    // The RAD Debugger's units have the time in them: the same one for both drivers.
    av[k++] = "-D__DATE__=\"Dec 24 2026\"";
    av[k++] = "-D__TIME__=\"12:34:56\"";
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
        fprintf(stderr, "[number] FAIL: %s%s can't compile %s or one of the %u after it:\n", other ? "with a long double of 64 bits, " : "", wf_num_names[r->mode], u->source,
                r->count - 1u);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// The first unit of R whose two objects differ or aren't both there, or its count.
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
    bool ok = wf_num_compile(pool, r, false) && wf_num_compile(pool, r, true);
    const uint32_t at = ok ? wf_num_compare(pool, r) : 0u;
    if (ok && at < r->count)
    {
        fprintf(stderr, "[number] FAIL: %s writes another object for %s when its host has a long double of 64 bits\n", wf_num_names[r->mode],
                wf_oc_units[r->first + at].source);
        ok = false;
    }
    __atomic_fetch_add(pool->checked, at, __ATOMIC_RELAXED);
    return ok;
}

// Whether the comparison finds the object it should: in the first run of each driver, the other driver's object of the unit
// in the middle gets another last byte, and then goes. The pool has compared all of them by now.
static bool wf_num_control(const WfOptPool* pool)
{
    bool ok = true;
    for (uint32_t m = 0u; m < 2u && ok; m += 1u)
    {
        const WfOcRun* const r = &wf_oc_runs[m];
        const uint32_t middle = r->count / 2u;
        char name[256], dir[PATH_MAX], object[PATH_MAX + 256];
        uint8_t last = 0u;
        wf_oc_object(wf_oc_units[r->first + middle].source, name);
        wf_num_dir(pool, r->mode, true, wf_oc_units[r->first].group, dir);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        const int file = open(object, O_RDWR);
        const off_t size = file >= 0 ? lseek(file, 0, SEEK_END) : 0;
        ok = r->mode == m && wf_num_compare(pool, r) == r->count && size > 0 && pread(file, &last, 1u, size - 1) == 1;
        last ^= 1u;
        ok = ok && pwrite(file, &last, 1u, size - 1) == 1 && wf_num_compare(pool, r) == middle;
        ok = ok && unlink(object) == 0 && wf_num_compare(pool, r) == middle;
        if (file >= 0)
        {
            close(file);
        }
        if (!ok)
        {
            fprintf(stderr, "[number] FAIL: the comparison misses a changed or missing object, %s\n", object);
        }
    }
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
        ok = ok && wf_num_is_integer(cfg, w, log) && wf_num_keeps_environment(cfg, w, log) && wf_num_link(cfg, w, log);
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
    ok = ok && wf_num_control(&pool);
    if (ok)
    {
        printf("  [number] the corpora's %u units: built with a long double of 64 bits, buster-wf-cc -O0 and buster-wf-opt "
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
    // WfReal's operations beside the host's own; the second runs under UBSan.
    static const char* const what[2] = { "wf_number_test", "wf_number_test under UBSan" };
    char log[2][PATH_MAX];
    pid_t pid[2] = { -1, -1 };
    bool ok = true;
    for (uint32_t i = BUSTER_WF_BUILD_NUMBER; i < BUSTER_WF_BUILD_NUMBER + 4u; i += 1u)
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
