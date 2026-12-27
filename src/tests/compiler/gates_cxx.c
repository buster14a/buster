// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of the C++ driver (#6135), which tests/compiler/gates.c includes: wf_cxx_check holds buster-cxx's tokens against
// clang's in every dialect, and its declarations against the ones that clang's syntax tree gave for
// src/samples/compiler/cxx. The driver
// runs with its own flags and with ASan+UBSan.

// ---------------------------------------------------------------------------
// Gate 13: C++ (#6135)
// ---------------------------------------------------------------------------

typedef struct WfCxxRun WfCxxRun;
struct WfCxxRun
{
    const char* mode;
    const char* rest[2]; // the mode's arguments behind the two compilers
    bool compilers;      // the mode runs them
    bool sanitized;
};

static bool wf_gate_cxx(const WfGateCfg* cfg)
{
    static const WfCxxRun runs[] = {
        { .mode = "--self-test" },
        { .mode = "--facts", .compilers = true },
        { .mode = "--fixtures", .rest = { "src/samples/compiler/cxx" }, .compilers = true },
        { .mode = "--places", .compilers = true },
        { .mode = "--generate", .rest = { "1", "1000" }, .compilers = true },
        { .mode = "--fixtures", .rest = { "src/samples/compiler/cxx" }, .compilers = true, .sanitized = true },
        { .mode = "--generate", .rest = { "2", "200" }, .compilers = true, .sanitized = true },
    };
    const char* const environment[] = {
        "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1",
        "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1",
    };
    char log[PATH_MAX + 32];
    snprintf(log, sizeof(log), "%s/cxx.log", cfg->tmp_dir);
    bool ok = wf_build_wait(cfg, 19u) && wf_build_wait(cfg, 20u);
    for (uint32_t i = 0u; i < sizeof(runs) / sizeof(runs[0]) && ok; i += 1u)
    {
        const WfCxxRun* const run = &runs[i];
        char* argv[8] = { (char*)cfg->wf_cxx_check_bin, (char*)run->mode };
        uint32_t n = 2u;
        if (run->compilers)
        {
            argv[n++] = run->sanitized ? (char*)cfg->wf_cxx_san_bin : (char*)cfg->wf_cxx_bin;
            argv[n++] = (char*)cfg->clang_bin;
        }
        for (uint32_t r = 0u; r < 2u && run->rest[r] != NULL; r += 1u)
        {
            argv[n++] = (char*)run->rest[r];
        }
        ok = wf_run_proc(argv, cfg->repo, NULL, log, log, environment, run->sanitized ? 2u : 0u, 300u) == 0;
        printf("  [cxx] %s%s: %s\n", run->mode, run->sanitized ? " under ASan+UBSan" : "", ok ? "PASS" : "FAIL");
        if (!ok)
        {
            fprintf(stderr, "[cxx] FAIL: wf_cxx_check %s:\n", run->mode);
        }
        wf_print_file_tail(log, ok ? 512u : 8192u);
    }
    return ok;
}
