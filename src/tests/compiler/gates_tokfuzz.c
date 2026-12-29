// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_tokfuzz (#6325), which tests/compiler/gates.c includes: builds wf_tokfuzz, runs its planted-fault
// self-test, and runs a short deterministic fixed-seed token-mutation campaign comparing buster-cc and buster-opt -O2
// across the value fixtures, c-testsuite, Lua and musl.

#define BUSTER_WF_TOKFUZZ_SEED "6325"
#define BUSTER_WF_TOKFUZZ_SELECT "1/6"
#define BUSTER_WF_TOKFUZZ_PER_UNIT "1"

static const char* const wf_tf_groups[WF_OC_GROUPS] = {
    [WF_CORPUS_LUA33] = "lua",
    [WF_CORPUS_MUSL1336] = "musl",
    [WF_CORPUS_CTEST220] = "ctest",
    [WF_OC_VALUES] = "values",
    [WF_OC_STRICT] = "values_c17",
    [WF_OC_LUAC] = "lua",
};

typedef struct WfTfRow WfTfRow;
struct WfTfRow
{
    uint32_t unit_index;
    const char* group;
    const char* name;
};

static int wf_tf_cmp_row(const void* a, const void* b)
{
    const WfTfRow* const ra = (const WfTfRow*)a;
    const WfTfRow* const rb = (const WfTfRow*)b;
    int cmp = strcmp(ra->group, rb->group);
    if (cmp == 0)
    {
        cmp = strcmp(ra->name, rb->name);
    }
    if (cmp == 0)
    {
        cmp = strcmp(wf_oc_units[ra->unit_index].source, wf_oc_units[rb->unit_index].source);
    }
    return cmp;
}

// Writes a sorted TSV of valid units and their flags for wf_tokfuzz --list, so readdir order never moves a seed's mutants.
static bool wf_tf_write_list(const char* path)
{
    static const char* const left_out[3] = { "-w", "-c", "-O0" };
    WfTfRow rows[BUSTER_WF_OC_UNITS];
    uint32_t row_count = 0u;
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        const WfOcUnit* const u = &wf_oc_units[i];
        const char* const group = wf_tf_groups[u->group];
        if (group != NULL)
        {
            const char* const slash = strrchr(u->source, '/');
            rows[row_count++] = (WfTfRow){ .unit_index = i, .group = group, .name = slash != NULL ? slash + 1 : u->source };
        }
    }
    if (row_count > 1u)
    {
        qsort(rows, row_count, sizeof(WfTfRow), wf_tf_cmp_row);
    }
    FILE* const fp = fopen(path, "w");
    for (uint32_t r = 0u; fp != NULL && r < row_count; r += 1u)
    {
        const WfOcUnit* const u = &wf_oc_units[rows[r].unit_index];
        char* av[128];
        const uint32_t n = wf_oc_flags(u->group, av, 0u);
        const size_t name_len = strlen(rows[r].name);
        fprintf(fp, "%s/%.*s\t%s", rows[r].group, (int)(name_len > 2u ? name_len - 2u : name_len), rows[r].name, u->source);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            bool kept = true;
            for (uint32_t l = 0u; l < 3u; l += 1u)
            {
                kept = kept && strcmp(av[k], left_out[l]) != 0;
            }
            if (kept)
            {
                fprintf(fp, "\t%s", av[k]);
            }
        }
        fprintf(fp, "\n");
    }
    const bool ok = fp != NULL && ferror(fp) == 0 && row_count > 0u;
    return (fp == NULL || fclose(fp) == 0) && ok;
}

static bool wf_gate_tokfuzz(const WfGateCfg* cfg)
{
    char src[PATH_MAX];
    char bin[PATH_MAX];
    char list[PATH_MAX];
    char known[PATH_MAX];
    char log[PATH_MAX];
    WfCorporaRoots roots;
    snprintf(src, sizeof(src), "%s/src/tests/compiler/tokfuzz.c", cfg->repo);
    snprintf(bin, sizeof(bin), "%s/wf_tokfuzz", cfg->tmp_dir);
    snprintf(list, sizeof(list), "%s/tokfuzz.tsv", cfg->tmp_dir);
    snprintf(known, sizeof(known), "%s/src/samples/compiler/tokfuzz/known.tsv", cfg->repo);
    snprintf(log, sizeof(log), "%s/tokfuzz.log", cfg->tmp_dir);
    char* build[] = { (char*)cfg->clang_bin, "-O2", "-Wall", "-Wextra", "-Werror", src, "-o", bin, NULL };
    char* self_test[] = { bin, "self-test", "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, NULL };
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_run_proc(build, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[tokfuzz] FAIL: building wf_tokfuzz:\n");
        wf_print_file_tail(log, 4096u);
    }
    if (ok)
    {
        ok = wf_run_proc(self_test, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
        if (ok)
        {
            wf_print_file_lines(log, "tokfuzz", "");
        }
        else
        {
            fprintf(stderr, "[tokfuzz] FAIL: wf_tokfuzz self-test:\n");
            wf_print_file_tail(log, 8192u);
        }
    }
    bool collected = false;
    if (ok)
    {
        collected = wf_oc_load(cfg, &roots) && wf_oc_collect(cfg);
        ok = collected && wf_tf_write_list(list);
        if (!ok)
        {
            fprintf(stderr, "[tokfuzz] FAIL: collecting valid corpus inputs\n");
        }
    }
    if (ok)
    {
        char* run[] = {
            bin, "run", "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--list", list,
            "--known", known, "--seed", BUSTER_WF_TOKFUZZ_SEED, "--select", BUSTER_WF_TOKFUZZ_SELECT,
            "--per-unit", BUSTER_WF_TOKFUZZ_PER_UNIT, "--jobs", "2", NULL,
        };
        ok = wf_run_proc(run, cfg->tmp_dir, NULL, log, log, NULL, 0u, 300u) == 0;
        if (ok)
        {
            wf_print_file_lines(log, "tokfuzz", "");
        }
        else
        {
            fprintf(stderr, "[tokfuzz] FAIL: fixed-seed token fuzzer found differences (or a resolved row in src/samples/compiler/tokfuzz/known.tsv):\n");
            wf_print_file_tail(log, 16384u);
        }
    }
    if (collected)
    {
        for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
        {
            free(wf_oc_units[i].source);
        }
    }
    return ok;
}
