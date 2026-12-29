// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gates of wf_equiv (#6249), which tests/compiler/gates.c includes. `equiv`: the code of buster-cc and of buster-opt -O2 does for every
// input what clang -O0's does, but for what src/samples/compiler/equiv/known.tsv lists. The units are the objcheck gate's but for two of the
// RAD Debugger's programs. That file also says how many functions of each group must be proved, so that the checker can't become weaker
// unnoticed. `kernels`: the checker's own test, the two versions of each vector kernel in kernels.c, whose list is kernels.tsv, with every
// verdict, and each operation of the vector layer in isa.h (#6270), of which layer.tsv has what must be proved. None of these three needs what
// the drivers make of the units, so a run can have them elsewhere. `versions`: the drivers of the engine's other host version write the
// objects that `equiv` judges byte for byte, so that its proofs are about both (#6507).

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

// Copies the lines of the list FROM that begin with START to TO. Returns how many there are.
static uint32_t wf_eq_lines(const char* from, const char* start, const char* to)
{
    FILE* const in = fopen(from, "r");
    FILE* const out = in != NULL ? fopen(to, "w") : NULL;
    char* line = NULL;
    size_t room = 0u;
    uint32_t count = 0u;
    while (out != NULL && getline(&line, &room, in) > 0)
    {
        const bool taken = strncmp(line, start, strlen(start)) == 0;
        count += taken && fputs(line, out) >= 0 ? 1u : 0u;
    }
    free(line);
    const bool written = out != NULL && fclose(out) == 0;
    if (in != NULL)
    {
        fclose(in);
    }
    return written ? count : 0u;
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

static bool wf_gate_equiv(const WfGateCfg* cfg)
{
    char list[PATH_MAX], log[PATH_MAX], known[PATH_MAX + 64];
    snprintf(known, sizeof(known), "%s/src/samples/compiler/equiv/known.tsv", cfg->repo);
    snprintf(list, sizeof(list), "%.3000s/equiv.tsv", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.3000s/equiv.log", cfg->tmp_dir);
    bool ok = wf_eq_open(cfg) && wf_eq_list(list, false);
    if (ok)
    {
        char* av[] = { (char*)cfg->wf_equiv_bin, "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--steps", BUSTER_WF_EQUIV_STEPS, "--known", known, "--list", list, NULL };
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

// Compares both builds' objects of LIST's units, where OTHER is the other build's buster-cc. Returns the tool's exit status.
static int wf_versions_run(const WfGateCfg* cfg, const char* list, const char* other, const char* log)
{
    char known[PATH_MAX + 64];
    snprintf(known, sizeof(known), "%s/src/samples/compiler/equiv/known.tsv", cfg->repo);
    char* av[] = { (char*)cfg->wf_equiv_bin, "same", "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--other-cc", (char*)other, "--other-opt", (char*)cfg->parent_opt_bin, "--known", known, "--list", (char*)list, NULL };
    return wf_run_proc(av, cfg->rad_build, NULL, log, log, NULL, 0u, 600u);
}

// Whether the comparison of LIST's one unit fails, and says SAYS, with another buster-cc that is a script: BODY, behind which "$@" are the
// driver's arguments, the object the last of them, and $CC is the real one.
static bool wf_versions_control(const WfGateCfg* cfg, const char* list, const char* body, const char* says)
{
    char script[PATH_MAX], log[PATH_MAX];
    snprintf(script, sizeof(script), "%.3000s/versions.fault", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.3000s/versions.fault.log", cfg->tmp_dir);
    FILE* const file = fopen(script, "w");
    const bool written = file != NULL && fprintf(file, "#!/bin/sh\nCC='%s'\n%s", cfg->parent_cc_bin, body) > 0;
    bool ok = (file == NULL || fclose(file) == 0) && written && chmod(script, 0700) == 0;
    ok = ok && wf_versions_run(cfg, list, script, log) == 1 && wf_oc_holds(log, says);
    if (!ok)
    {
        fprintf(stderr, "[versions] FAIL: a planted fault isn't reported as \"%s\":\n", says);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// --parent-cc and --parent-opt are the other version's drivers. wf_host_diff, behind this gate, checks that they are of the other version,
// and compares messages and buster-cxx's output, which is why this gate builds buster-cxx.
static bool wf_gate_versions(const WfGateCfg* cfg)
{
    static const char* const faults[3][2] = {
        { "\"$CC\" \"$@\" || exit 1\nfor o; do :; done\nprintf x | dd of=\"$o\" bs=1 seek=8 conv=notrunc 2>/dev/null\n", "give different objects, from byte 8 on" },
        { "\"$CC\" \"$@\" || exit 1\nfor o; do :; done\nprintf x >> \"$o\"\n", "give different objects, from byte" },
        { "echo 'error: a planted fault' >&2\nexit 1\n", "only the second build's cc refuses it: a planted fault" },
    };
    char list[2][PATH_MAX], log[PATH_MAX];
    snprintf(list[0], sizeof(list[0]), "%.3000s/versions.tsv", cfg->tmp_dir);
    snprintf(list[1], sizeof(list[1]), "%.3000s/versions.shapes.tsv", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.3000s/versions.log", cfg->tmp_dir);
    const bool other = !wf_files_equal(cfg->wf_cc_bin, cfg->parent_cc_bin) && !wf_files_equal(cfg->wf_opt_cc_bin, cfg->parent_opt_bin);
    bool ok = wf_eq_open(cfg) && wf_build_wait(cfg, 18u) && wf_eq_list(list[0], false) && wf_eq_lines(list[0], "shapes/", list[1]) == 1u;
    if (!other)
    {
        fprintf(stderr, "[versions] FAIL: --parent-cc or --parent-opt is this build's own driver\n");
    }
    ok = ok && other;
    if (ok)
    {
        ok = wf_versions_run(cfg, list[0], cfg->parent_cc_bin, log) == 0;
        if (ok)
        {
            wf_print_file_lines(log, "versions", "");
        }
        else
        {
            fprintf(stderr, "[versions] FAIL: the two host versions' drivers don't write the same objects:\n");
            wf_print_file_tail(log, 16384u);
        }
    }
    for (uint32_t i = 0u; ok && i < 3u; i += 1u)
    {
        ok = wf_versions_control(cfg, list[1], faults[i][0], faults[i][1]);
    }
    if (ok)
    {
        printf("  [versions] a changed byte, one too many and a refusal of one build are rejected PASS\n");
    }
    wf_eq_free();
    return ok;
}
