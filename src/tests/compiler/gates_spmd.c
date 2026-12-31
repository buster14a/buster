// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// S2 (#6126). The baseline compiler sees only the header's serial definitions.
// Check the diagnostics independently of both vector selection and code generation.
#pragma once
#define BUSTER_SPMD_DIR "src/samples/compiler/opt/spmd/"

static bool wf_spmd_run(const WfGateCfg* cfg, char* const* args, const char* log, bool reject, const char* expect)
{
    const int rc = wf_run_proc(args, cfg->repo, NULL, log, log, NULL, 0u, 60u);
    const bool ok = rc == (reject ? 1 : 0) && (expect == NULL || wf_file_has(log, expect));
    if (!ok)
    {
        fprintf(stderr, "[spmd] FAIL (rc=%d, expected %s%s) running", rc, reject ? "failure " : "success ", expect != NULL ? expect : "");
        for (uint32_t i = 0u; args[i] != NULL; i += 1u)
        {
            fprintf(stderr, " %s", args[i]);
        }
        fputc('\n', stderr);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

static bool wf_spmd_native(const WfGateCfg* cfg, char* object, char* check, char* oracle, const char* log)
{
    char exe[PATH_MAX];
    snprintf(exe, sizeof(exe), "%s/spmd-test", cfg->tmp_dir);
    char* link[] = { (char*)cfg->clang_bin, "-no-pie", "-O1", "-fno-vectorize", "-fno-slp-vectorize", "-ffp-contract=off",
                     "-fsanitize=undefined", "-fno-sanitize-recover=all", "-DBUSTER_ORACLE=1", "-o", exe, object, "-lm", check, oracle, NULL };
    char* run[] = { exe, NULL };
    return wf_spmd_run(cfg, link, log, false, NULL) && (!__builtin_cpu_supports("x86-64-v4") || wf_spmd_run(cfg, run, log, false, NULL));
}

static bool wf_gate_spmd(const WfGateCfg* cfg)
{
    char obj[PATH_MAX], log[PATH_MAX], other[PATH_MAX];
    snprintf(obj, sizeof(obj), "%s/spmd.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/spmd.log", cfg->tmp_dir);
    snprintf(other, sizeof(other), "%s/spmd-other.log", cfg->tmp_dir);
    char* const opt = (char*)cfg->wf_opt_cc_bin;
    char* const cc = (char*)cfg->wf_cc_bin;
    char* const clang = (char*)cfg->clang_bin;
    char* const target = "-march=x86-64-v4";
    char* const bad = BUSTER_SPMD_DIR "bad.c";
    char* const reduce = BUSTER_SPMD_DIR "reduce.c";
    char* const lanes = BUSTER_SPMD_DIR "lanes.c";
    char* const ops = BUSTER_SPMD_DIR "ops.c";
    char* const header = BUSTER_SPMD_DIR "header.c";
    char* const levels[] = { "-O0", "-O1", "-O2", "-O3", "-Os", "-Oz", "-Og" };
    bool ok = true;
    for (uint32_t i = 0u; ok && i <= 69u; i += 1u)
    {
        char define[32];
        snprintf(define, sizeof(define), "-DBUSTER_CASE=%u", i);
        char* cmd[] = { opt, "-O0", target, "--opt-verify", define, "-c", bad, "-o", obj, NULL };
        const char* const message = i == 36u ? "_Strict forbids a gather" : i == 37u ? "_Strict forbids a scatter" :
                                    i != 0u ? "_Foreach," : NULL;
        ok = wf_spmd_run(cfg, cmd, log, i != 0u, message);
        cmd[1] = "-O2";
        ok = ok && wf_spmd_run(cfg, cmd, other, i != 0u, NULL) && wf_files_equal(log, other);
        if (!ok)
        {
            fprintf(stderr, "[spmd] diagnostic pair %u failed\n", i);
        }
    }
    const char* const effects[] = {
        NULL, "volatile", "volatile or atomic access", "unknown: call without a definition", "recursive call", "recursive call",
        "indirect call", "static in the body", "variable length array", "FENV_ACCESS ON", "atomic", "recursive call",
        "unknown: call without a definition", "location: every iteration", "a: every iteration", "overlapping accesses", "a: every iteration",
        "a: every iteration", "a: every iteration", "a: overlapping accesses", "a: overlapping accesses", "a: overlapping accesses",
        "cells: overlapping accesses", "a: overlapping accesses", "a: overlapping accesses",
        "n: the body assigns", "a: every iteration", "a: every iteration", "a: every iteration",
        "a: every iteration", "a: overlapping accesses", "a: the body assigns",
        "r: every iteration", "r: overlapping accesses", "r: every iteration", "r: overlapping accesses",
        "r: the body assigns", "r: overlapping accesses", "r: overlapping accesses", "r: overlapping accesses",
        "r: overlapping accesses", "r: overlapping accesses", "r: every iteration",
        "r: overlapping accesses", "r: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_ptr: every iteration", "shared_box: every iteration",
        "shared_ptr: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "shared_counter: every iteration", "shared_counter: every iteration",
        "unknown: call without a definition", "recursive call", "recursive call",
        "volatile", "volatile",
        "floor: call without a definition", "plain: call without a definition",
        "floor: call without a definition", "floor: call without a definition",
        "floor: call without a definition",
    };
    for (uint32_t i = 0u; ok && i < BUSTER_WF_FX_COUNT(effects); i += 1u)
    {
        char define[32];
        snprintf(define, sizeof(define), "-DBUSTER_CASE=%u", i);
        for (uint32_t mode = 0u; ok && mode < 2u; mode += 1u)
        {
            char* cmd[] = { opt, "-O0", target, "--opt-verify", define, "-c", BUSTER_SPMD_DIR "helper.c", "-o", obj,
                            mode == 0u ? NULL : "-fno-inline", i >= 74u ? "-ffreestanding" : NULL, NULL };
            if (cmd[9] == NULL && cmd[10] != NULL)
            {
                cmd[9] = cmd[10];
                cmd[10] = NULL;
            }
            ok = wf_spmd_run(cfg, cmd, log, i != 0u, effects[i]);
            cmd[1] = "-O2";
            ok = ok && wf_spmd_run(cfg, cmd, other, i != 0u, effects[i]) && wf_files_equal(log, other);
            if (ok && i == 0u)
            {
                ok = wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "helper_check.c", NULL, log);
            }
        }
    }
    for (uint32_t decl = 0u; ok && decl < 2u; decl += 1u)
    {
        for (uint32_t mode = 0u; ok && mode < 2u; mode += 1u)
        {
            char* cmd[] = { opt, "-O0", target, "--opt-verify", decl == 0u ? "-DBUSTER_DECL=0" : "-DBUSTER_DECL=1",
                            "-c", BUSTER_SPMD_DIR "builtin_math.c", "-o", obj, mode == 0u ? NULL : "-fno-inline", NULL };
            ok = wf_spmd_run(cfg, cmd, log, false, NULL) && wf_spmd_native(cfg, obj, NULL, NULL, log);
            cmd[1] = "-O2";
            ok = ok && wf_spmd_run(cfg, cmd, other, false, NULL) && wf_spmd_native(cfg, obj, NULL, NULL, log);
        }
    }
    for (uint32_t i = 0u; ok && i < BUSTER_WF_FX_COUNT(levels); i += 1u)
    {
        char* cmd[] = { opt, levels[i], target, "--opt-verify", "--opt-report", "-ffp-contract=off", "--spmd-lanes=8",
                        "-c", reduce, "-o", obj, NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, "16 lanes") &&
             wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "reduce_check.c", NULL, log);
        cmd[6] = "--bisect-fn=9..10";
        ok = ok && wf_spmd_run(cfg, cmd, log, true, "excluded by --bisect-fn");
        for (uint32_t fuse = 0u; ok && fuse < 2u; fuse += 1u)
        {
            cmd[5] = fuse ? "-ffp-contract=on" : "-ffp-contract=off";
            cmd[6] = fuse ? "-DBUSTER_FUSE=1" : "-DBUSTER_FUSE=0";
            cmd[8] = BUSTER_SPMD_DIR "contract.c";
            ok = wf_spmd_run(cfg, cmd, log, false, "16 lanes") && wf_spmd_native(cfg, obj, NULL, NULL, log);
        }
    }
    for (uint32_t n = 4u; ok && n <= 64u; n *= 2u)
    {
        char width[32], expect[32];
        snprintf(width, sizeof(width), "--spmd-lanes=%u", n);
        snprintf(expect, sizeof(expect), " %u lanes", n);
        char* cmd[] = { opt, "-O2", target, "--opt-verify", "--spmd-report", "--opt-strict", width, "-c", lanes, "-o", obj, NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, expect) &&
             wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "lanes_check.c", lanes, log);
    }
    for (uint32_t i = 0u; ok && i < 2u; i += 1u)
    {
        char* const flags[] = { "-g", "-fPIC", "-fPIE", "-ffast-math" };
        char* cmd[] = { opt, i == 0u ? "-O0" : "-O2", target, "-ffp-contract=fast", "--spmd-report", "-c", reduce, "-o", obj, NULL, NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, "16 lanes") &&
             wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "reduce_check.c", NULL, log);
        for (uint32_t j = 0u; ok && j < BUSTER_WF_FX_COUNT(flags); j += 1u)
        {
            cmd[9] = flags[j];
            ok = wf_spmd_run(cfg, cmd, log, true, flags[j]);
        }
        cmd[9] = NULL;
        cmd[2] = "-march=x86-64";
        cmd[6] = lanes;
        ok = ok && wf_spmd_run(cfg, cmd, log, true, "-ffp-contract=fast");
        cmd[2] = target;
        cmd[6] = BUSTER_SPMD_DIR "reuse.c";
        cmd[9] = "--opt-verify";
        ok = ok && wf_spmd_run(cfg, cmd, log, false, "16 lanes") && wf_spmd_native(cfg, obj, cmd[6], NULL, log);
    }
    if (ok)
    {
        char* cmd[] = { opt, "-O2", target, "--opt-verify", "--opt-strict", "-c", ops, "-o", obj, NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, NULL) && wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "ops_check.c", ops, log);
        char* fall[] = { opt, "-O0", target, "--opt-report", "-c", lanes, "-o", obj, NULL, NULL };
        ok = ok && wf_spmd_run(cfg, fall, log, false, "1 lane (serial)") &&
             wf_spmd_native(cfg, obj, BUSTER_SPMD_DIR "lanes_check.c", lanes, log);
        fall[1] = "-O2";
        fall[2] = "-march=x86-64";
        ok = ok && wf_spmd_run(cfg, fall, log, false, "target lacks AVX-512");
        fall[8] = "--opt-strict";
        ok = ok && wf_spmd_run(cfg, fall, log, true, "target lacks AVX-512");
        fall[8] = NULL;
        fall[5] = reduce;
        ok = ok && wf_spmd_run(cfg, fall, log, true, "target lacks AVX-512");
        fall[2] = "--spmd-lanes=12";
        ok = ok && wf_spmd_run(cfg, fall, log, true, "--spmd-lanes");
    }
    for (uint32_t mode = 0u; ok && mode < 4u; mode += 1u)
    {
        char* cmd[] = { opt, mode == 1u ? "-O0" : "-O2", mode == 2u ? "-march=x86-64" : target, "--opt-verify", "--spmd-report",
                        "--spmd-lanes=8", mode == 0u ? "-DBUSTER_EXPECT=0" : "-DBUSTER_EXPECT=1", "-c", BUSTER_SPMD_DIR "fallback.c",
                        "-o", obj, mode == 3u ? "--bisect-fn=9..10" : NULL, NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, mode == 0u ? "8 lanes" : "1 lane (serial)") &&
             wf_file_has(log, "possible overlap between iterations") && wf_spmd_native(cfg, obj, NULL, NULL, log);
    }
    for (uint32_t mode = 0u; ok && mode < 2u; mode += 1u)
    {
        char* cmd[] = { opt, mode == 0u ? "-O0" : "-O2", target, "--opt-verify", "-c", BUSTER_SPMD_DIR "report.c",
                        "-o", obj, "--spmd-report", NULL };
        ok = wf_spmd_run(cfg, cmd, log, false, "moved: possible overlap") && wf_file_has(log, "shifted: possible overlap") &&
             wf_file_has(log, "cells: possible overlap") && !wf_file_has(log, "read_only: possible overlap");
        cmd[8] = NULL;
        ok = ok && wf_spmd_run(cfg, cmd, other, false, NULL) && !wf_file_has(other, "possible overlap");
    }
    char* const drivers[] = { cc, clang, opt };
    for (uint32_t i = 0u; ok && i < BUSTER_WF_FX_COUNT(drivers); i += 1u)
    {
        char* const options[] = { "-DBUSTER_HEADER", "-DSPMD_NO_SHORT_NAMES", "-DSPMD_ONE_LANE", "-DBUSTER_REQUIRE_GANG" };
        for (uint32_t j = 0; ok && j < BUSTER_WF_FX_COUNT(options); j += 1u)
        {
            const bool reject = j == 3u && i != 2u;
            char* cmd[] = { drivers[i], "-Iinclude", "-c", header, "-o", obj, options[j], i == 2u ? target : NULL, NULL };
            ok = wf_spmd_run(cfg, cmd, log, reject, NULL) && (reject || wf_spmd_native(cfg, obj, NULL, NULL, log));
        }
    }
    fprintf(stderr, "[self] SPMD diagnostics, reductions, masks, tails, environment and fallback %s%s\n", ok ? "PASS" : "FAIL",
            __builtin_cpu_supports("x86-64-v4") ? "" : " (execution SKIPPED on a CPU without AVX-512)");
    return ok;
}
