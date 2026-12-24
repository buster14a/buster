// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_equiv (#6249), which wf_gates.c includes: the code of buster-wf-cc and of buster-wf-opt -O2 does for every
// input what clang -O0's does, but for what tests/wavefront/equiv/known.tsv lists. The units are the objcheck gate's but for
// two of the RAD Debugger's programs. That file also says how many functions of each group must be proved, so that the
// checker can't become weaker unnoticed. The same goes for the two versions of each vector kernel in kernels.c, whose list is kernels.tsv, with every
// verdict. And layer.tsv has each operation of the vector layer in host_isa.h (#6270), with what must be proved of it, or says that the layer is
// pending.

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

static bool wf_gate_equiv(const WfGateCfg* cfg)
{
    static const char* const parts[4] = {
        "the self-test:",
        "what tests/wavefront/equiv/known.tsv doesn't expect. A line of the form UNIT, compiler, FUNCTION, class and reason belongs there if our code is right (docs/commands/wavefront-equiv.md):",
        "the vector kernels, which differ from tests/wavefront/equiv/kernels.tsv:",
        "the vector layer of src/buster/compiler/host_isa.h, which isn't as tests/wavefront/equiv/layer.tsv has it (docs/commands/wavefront-kernels.md):",
    };
    char list[2][PATH_MAX], log[4][PATH_MAX], known[PATH_MAX + 64], kernels[2][PATH_MAX + 64], layer[2][PATH_MAX + 64];
    pid_t pid[4] = { -1, -1, -1, -1 };
    WfCorporaRoots roots;
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 23u) && wf_oc_load(cfg, &roots) && wf_oc_collect(cfg);
    snprintf(known, sizeof(known), "%s/tests/wavefront/equiv/known.tsv", cfg->repo);
    snprintf(kernels[0], sizeof(kernels[0]), "%s/tests/wavefront/equiv/kernels.c", cfg->repo);
    snprintf(kernels[1], sizeof(kernels[1]), "%s/tests/wavefront/equiv/kernels.tsv", cfg->repo);
    snprintf(layer[0], sizeof(layer[0]), "%s/src/buster/compiler/host_isa.h", cfg->repo);
    snprintf(layer[1], sizeof(layer[1]), "%s/tests/wavefront/equiv/layer.tsv", cfg->repo);
    const uint32_t part_count = 4u;
    // The self-test compares what the tool says of SQLite's instructions with this processor, beside the comparison itself.
    for (uint32_t i = 0u; i < part_count && ok; i += 1u)
    {
        snprintf(log[i], sizeof(log[i]), "%.3000s/equiv.%u.log", cfg->tmp_dir, i);
        if (i < 2u)
        {
            snprintf(list[i], sizeof(list[i]), "%.3000s/equiv.%u.tsv", cfg->tmp_dir, i);
            ok = wf_eq_list(list[i], i == 0u);
        }
    }
    if (ok)
    {
        char* av[4][20] = {
            { (char*)cfg->wf_equiv_bin, "--self-test", "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--list", list[0], NULL },
            { (char*)cfg->wf_equiv_bin, "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--steps", BUSTER_WF_EQUIV_STEPS, "--known", known, "--list", list[1], NULL },
            { (char*)cfg->wf_equiv_bin, "pair", "--clang", (char*)cfg->clang_bin, "--known", kernels[1], kernels[0], NULL },
            { (char*)cfg->wf_equiv_bin, "layer", "--clang", (char*)cfg->clang_bin, "--known", layer[1], layer[0], NULL },
        };
        for (uint32_t i = 0u; i < part_count; i += 1u)
        {
            // Where RAD's paths start.
            pid[i] = wf_spawn_proc(av[i], cfg->rad_build, NULL, log[i], log[i], NULL, 0u, 900u);
        }
        for (uint32_t i = 0u; i < part_count; i += 1u)
        {
            const bool passed = pid[i] >= 0 && wf_wait_proc(pid[i]) == 0;
            if (passed)
            {
                wf_print_file_lines(log[i], "equiv", "");
            }
            else
            {
                fprintf(stderr, "[equiv] FAIL: %s\n", parts[i]);
                wf_print_file_tail(log[i], 16384u);
            }
            ok = ok && passed;
        }
    }
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
    return ok;
}
