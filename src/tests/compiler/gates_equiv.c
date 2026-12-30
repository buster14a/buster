// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gates of wf_equiv (#6249), which tests/compiler/gates.c includes. `equiv`: the code of buster-cc and of buster-opt -O2 does for every
// input what clang -O0's does, but for what src/samples/compiler/equiv/known.tsv lists. The units are the objcheck gate's but for two of the
// RAD Debugger's programs. That file also says how many functions of each group must be proved, so that the checker can't become weaker
// unnoticed. With --other-arch the drivers of the engine's other host version have to write each object that is judged, byte for byte, so that
// the verdicts are about both versions (#6507). `kernels`: the checker's own test, the two versions of each vector kernel in kernels.c, whose
// list is kernels.tsv, with every verdict, and each operation of the vector layer in isa.h (#6270), of which layer.tsv has what must be proved.
// These don't depend on this build's host version. `versions`: a sample of what else the two versions' drivers do.

// ---------------------------------------------------------------------------
// Gate 14: the machine code (#6249)
// ---------------------------------------------------------------------------

// For one function. With the tool's own 6,000,000 the gate takes three times as long and proves 0.5% more functions.
#define BUSTER_WF_EQUIV_STEPS "300000"

// What known.tsv calls each group, or null for one that isn't proved.
static const char* const wf_eq_groups[WF_OC_GROUPS] = {
    [WF_CORPUS_SQLITE3] = "sqlite",
    [WF_CORPUS_SHELL] = "sqlite",
    [WF_CORPUS_LUA33] = "lua",
    [WF_CORPUS_MUSL1336] = "musl",
    [WF_CORPUS_CTEST220] = "ctest",
    [WF_CORPUS_RADDBG] = "rad",
    [WF_OC_SHAPES] = "shapes",
    [WF_OC_VALUES] = "values",
    [WF_OC_STRICT] = "values_c17",
    [WF_OC_LUAC] = "lua",
};

// Writes the list of units for wf_equiv: GROUP/NAME, the C file and its flags. The tool gives -w, -c and the level itself. Its
// SQLite has the functions that load extensions, which the corpus leaves out: known.tsv counts them too.
static bool wf_eq_list(const char* path, bool sqlite)
{
    static const char* const left_out[4] = { "-w", "-c", "-O0", "-DSQLITE_OMIT_LOAD_EXTENSION" };
    FILE* const fp = fopen(path, "w");
    for (uint32_t i = 0u; fp != NULL && i < wf_oc_count; i += 1u)
    {
        const WfOcUnit* const u = &wf_oc_units[i];
        const char* const group = wf_eq_groups[u->group];
        const char* const name = strrchr(u->source, '/') + 1;
        char* av[128];
        const uint32_t n = wf_oc_flags(u->group == (enum WfOcGroup)WF_CORPUS_SHELL ? (enum WfOcGroup)WF_CORPUS_SQLITE3 : u->group, av, 0u);
        if (group != NULL && (!sqlite || strcmp(group, "sqlite") == 0))
        {
            fprintf(fp, "%s/%.*s\t%s\t", group, (int)(strlen(name) - 2u), name, u->source);
            const char* between = "";
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                bool kept = true;
                for (uint32_t l = 0u; l < 4u; l += 1u)
                {
                    kept = kept && strcmp(av[k], left_out[l]) != 0;
                }
                fprintf(fp, "%s%s", kept ? between : "", kept ? av[k] : "");
                between = kept ? "\t" : between; // the date has spaces
            }
            fprintf(fp, "\n");
        }
    }
    const bool ok = fp != NULL && ferror(fp) == 0;
    return (fp == NULL || fclose(fp) == 0) && ok;
}

// Loads the corpora and collects the units, for one of the gates below. The caller frees them (wf_eq_free).
static bool wf_eq_open(const WfGateCfg* cfg)
{
    WfCorporaRoots roots;
    return wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 21u) && wf_oc_load(cfg, &roots) && wf_oc_collect(cfg);
}

static void wf_eq_free(void)
{
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
}

// Links the other host version's driver WHICH from the object that the build gate left. Its checks (wf_static_driver) are for the runs whose
// own drivers are of that version.
static bool wf_eq_link(const WfGateCfg* cfg, uint32_t which, const char* log)
{
    char* av[8u + BUSTER_WF_DRIVER_FLAGS_MAX] = { (char*)cfg->clang_bin, (char*)cfg->wf_version_obj[which], "-o", (char*)cfg->wf_version_bin[which] };
    av[wf_flag_args(which == 0u ? &cfg->cc_flags.link : &cfg->opt_flags.link, av, 4u)] = NULL;
    const bool ok = wf_build_wait(cfg, BUSTER_WF_BUILD_VERSION + which) && wf_run_proc(av, cfg->repo, NULL, log, log, NULL, 0u, 180u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[equiv] FAIL: %s of the other host version (--other-arch):\n", which == 0u ? "buster-cc" : "buster-opt");
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

static bool wf_gate_equiv(const WfGateCfg* cfg)
{
    char list[PATH_MAX], log[PATH_MAX], known[PATH_MAX + 64];
    snprintf(known, sizeof(known), "%s/src/samples/compiler/equiv/known.tsv", cfg->repo);
    snprintf(list, sizeof(list), "%.3000s/equiv.tsv", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.3000s/equiv.log", cfg->tmp_dir);
    const bool versions = cfg->other_flag_count != 0u;
    bool ok = wf_eq_open(cfg) && wf_eq_list(list, false) && (!versions || (wf_eq_link(cfg, 0u, log) && wf_eq_link(cfg, 1u, log)));
    if (ok)
    {
        char* av[18] = { (char*)cfg->wf_equiv_bin, "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--steps", BUSTER_WF_EQUIV_STEPS, "--known", known, "--list", list };
        if (versions)
        {
            av[13] = "--other-cc";
            av[14] = (char*)cfg->wf_version_bin[0];
            av[15] = "--other-opt";
            av[16] = (char*)cfg->wf_version_bin[1];
        }
        ok = wf_run_proc(av, cfg->rad_build, NULL, log, log, NULL, 0u, 900u) == 0; // where RAD's paths start
        if (ok)
        {
            wf_print_file_lines(log, "equiv", "");
        }
        else
        {
            fprintf(stderr, "[equiv] FAIL: what src/samples/compiler/equiv/known.tsv doesn't expect. A line of the form UNIT, compiler, FUNCTION, class and reason belongs there if our code is right (docs/commands/wavefront-equiv.md):\n");
            wf_print_file_tail(log, 16384u);
        }
    }
    wf_eq_free();
    return ok;
}

static bool wf_gate_kernels(const WfGateCfg* cfg)
{
    static const char* const parts[3] = {
        "the self-test:",
        "the vector kernels, which differ from src/samples/compiler/equiv/kernels.tsv:",
        "the vector layer of src/buster/isa.h, which isn't as src/samples/compiler/equiv/layer.tsv has it (docs/commands/wavefront-kernels.md):",
    };
    char list[PATH_MAX], log[3][PATH_MAX], kernels[2][PATH_MAX + 64], layer[2][PATH_MAX + 64];
    pid_t pid[3] = { -1, -1, -1 };
    snprintf(kernels[0], sizeof(kernels[0]), "%s/src/samples/compiler/equiv/kernels.c", cfg->repo);
    snprintf(kernels[1], sizeof(kernels[1]), "%s/src/samples/compiler/equiv/kernels.tsv", cfg->repo);
    snprintf(layer[0], sizeof(layer[0]), "%s/src/buster/isa.h", cfg->repo);
    snprintf(layer[1], sizeof(layer[1]), "%s/src/samples/compiler/equiv/layer.tsv", cfg->repo);
    // The self-test compares what the tool says of SQLite's instructions with this processor.
    snprintf(list, sizeof(list), "%.3000s/kernels.tsv", cfg->tmp_dir);
    bool ok = wf_eq_open(cfg) && wf_eq_list(list, true);
    if (ok)
    {
        char* av[3][12] = {
            { (char*)cfg->wf_equiv_bin, "--self-test", "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--list", list, NULL },
            { (char*)cfg->wf_equiv_bin, "pair", "--clang", (char*)cfg->clang_bin, "--known", kernels[1], kernels[0], NULL },
            { (char*)cfg->wf_equiv_bin, "layer", "--clang", (char*)cfg->clang_bin, "--known", layer[1], layer[0], NULL },
        };
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            snprintf(log[i], sizeof(log[i]), "%.3000s/kernels.%u.log", cfg->tmp_dir, i);
            pid[i] = wf_spawn_proc(av[i], cfg->rad_build, NULL, log[i], log[i], NULL, 0u, 900u);
        }
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            const bool passed = pid[i] >= 0 && wf_wait_proc(pid[i]) == 0;
            if (passed)
            {
                wf_print_file_lines(log[i], "kernels", "");
            }
            else
            {
                fprintf(stderr, "[kernels] FAIL: %s\n", parts[i]);
                wf_print_file_tail(log[i], 16384u);
            }
            ok = ok && passed;
        }
    }
    wf_eq_free();
    return ok;
}

// wf_host_diff (tests/compiler/host_diff.c) on this build's drivers and those of the other host version, which are in the directory of
// --parent-cc: messages, buster-cxx's output, --host-tier and the levels of -march, for a sample of the units (#5672, #6270).
static bool wf_gate_versions(const WfGateCfg* cfg)
{
    char source[PATH_MAX + 64], bin[PATH_MAX], log[PATH_MAX], other[PATH_MAX];
    snprintf(source, sizeof(source), "%s/src/tests/compiler/host_diff.c", cfg->repo);
    snprintf(bin, sizeof(bin), "%.3000s/wf_host_diff", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.3000s/versions.log", cfg->tmp_dir);
    snprintf(other, sizeof(other), "%s", cfg->parent_cc_bin);
    char* const slash = strrchr(other, '/');
    bool ok = slash != NULL && wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 18u);
    if (ok)
    {
        *slash = '\0';
        char* build[] = { (char*)cfg->clang_bin, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", source, "-o", bin, NULL };
        char* av[] = { bin, "--zen5-dir", (char*)(cfg->host_v3 ? other : cfg->tmp_dir), "--v3-dir", (char*)(cfg->host_v3 ? cfg->tmp_dir : other), "--inputs", (char*)cfg->libraries, "--repo", (char*)cfg->repo, NULL };
        ok = wf_run_proc(build, cfg->repo, NULL, log, log, NULL, 0u, 60u) == 0 && wf_run_proc(av, cfg->repo, NULL, log, log, NULL, 0u, 300u) == 0;
        if (ok)
        {
            wf_print_file_lines(log, "versions", "");
        }
        else
        {
            fprintf(stderr, "[versions] FAIL: the two host versions' drivers differ:\n");
            wf_print_file_tail(log, 16384u);
        }
    }
    return ok;
}
