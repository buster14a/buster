// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_equiv (#6249), which wf_gates.c includes: the code of buster-wf-cc and of buster-wf-opt -O2 does for every
// input what clang -O0's does, but for what tests/wavefront/equiv/known.tsv lists. The units are the objcheck gate's and
// SQLite's shell. That file also says how many functions of each group must be proved, so that the checker can't become weaker
// unnoticed.

// ---------------------------------------------------------------------------
// Gate 14: the machine code (#6249)
// ---------------------------------------------------------------------------

// For one function. With the tool's own 6,000,000 the gate takes three times as long and proves 0.5% more functions.
#define BUSTER_WF_EQUIV_STEPS "300000"

// Writes the list of units for wf_equiv: GROUP/NAME, the C file and its flags.
static bool wf_eq_list(const WfGateCfg* cfg, const char* path, bool sqlite)
{
    FILE* const fp = fopen(path, "w");
    for (uint32_t i = 0u; fp != NULL && i < wf_oc_count; i += 1u)
    {
        const WfOcUnit* const u = &wf_oc_units[i];
        const char* const name = strrchr(u->source, '/') + 1;
        char dirs[7][PATH_MAX];
        char* av[64];
        const uint32_t n = wf_oc_flags(cfg, u->group, av, 0u, dirs);
        // The shell beside sqlite3.c, which has the same flags.
        for (uint32_t s = 0u; s < (u->group == WF_OC_SQLITE ? 2u : 1u) && (!sqlite || u->group == WF_OC_SQLITE); s += 1u)
        {
            const char* const file = s == 0u ? name : "shell.c";
            fprintf(fp, "%s/%.*s\t%.*s%s\t", wf_oc_groups[u->group], (int)(strlen(file) - 2u), file, (int)(name - u->source), u->source, file);
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                fprintf(fp, "%s%s", k != 0u ? " " : "", av[k]);
            }
            fprintf(fp, "\n");
        }
    }
    const bool ok = fp != NULL && ferror(fp) == 0;
    return (fp == NULL || fclose(fp) == 0) && ok;
}

static bool wf_gate_equiv(const WfGateCfg* cfg)
{
    char list[2][PATH_MAX], log[2][PATH_MAX], known[PATH_MAX + 64];
    pid_t pid[2] = { -1, -1 };
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 23u) && wf_oc_collect(cfg);
    snprintf(known, sizeof(known), "%s/tests/wavefront/equiv/known.tsv", cfg->repo);
    // The self-test compares what the tool says of SQLite's instructions with this processor, beside the comparison itself.
    for (uint32_t i = 0u; i < 2u && ok; i += 1u)
    {
        snprintf(list[i], sizeof(list[i]), "%.3000s/equiv.%u.tsv", cfg->tmp_dir, i);
        snprintf(log[i], sizeof(log[i]), "%.3000s/equiv.%u.log", cfg->tmp_dir, i);
        ok = wf_eq_list(cfg, list[i], i == 0u);
    }
    if (ok)
    {
        char* av[2][20] = {
            { (char*)cfg->wf_equiv_bin, "--self-test", "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--list", list[0], NULL },
            { (char*)cfg->wf_equiv_bin, "--clang", (char*)cfg->clang_bin, "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--steps", BUSTER_WF_EQUIV_STEPS, "--known", known, "--list", list[1], NULL },
        };
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            // Where RAD's paths start.
            pid[i] = wf_spawn_proc(av[i], cfg->rad_build, NULL, log[i], log[i], NULL, 0u, 900u);
        }
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            const bool passed = pid[i] >= 0 && wf_wait_proc(pid[i]) == 0;
            if (passed)
            {
                wf_print_file_lines(log[i], "equiv", "");
            }
            else
            {
                fprintf(stderr, "[equiv] FAIL: %s\n", i == 0u ? "the self-test:" : "what tests/wavefront/equiv/known.tsv doesn't expect. A line of the form UNIT, compiler, FUNCTION, class and reason belongs there if our code is right (docs/commands/wavefront-checks.md#wf_equiv):");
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
