// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// In-process libFuzzer target for the Wavefront C17 compiler. One direct -O0 engine (and, when built with
// BUSTER_WF_FUZZ_OPT=1, one optimizing -O2 --opt-verify engine) is initialized once and every input is compiled
// into in-memory slabs with no files read or written. BUSTER_WF_CHECK_LABELS=1 makes an unplaced branch label
// fail the compile instead of reading stale label state.

#define _GNU_SOURCE
#define BUSTER_WF_ENABLE_TRACE 0
#ifndef BUSTER_WF_FUZZ_OPT
#define BUSTER_WF_FUZZ_OPT 0
#endif
#if BUSTER_WF_FUZZ_OPT
#define BUSTER_WF_OPT 1
#define BUSTER_WF_IR_SINK 1
#define BUSTER_WF_OPT_CODEGEN 1
#endif
#include <buster/compiler/unit.c>
#if BUSTER_WF_FUZZ_OPT
#include <buster/compiler/opt/codegen.c>
#endif

#define BUSTER_WF_FUZZ_MAX_BYTES (64u << 10)

static WfEngine wf_fuzz_engine;
#if BUSTER_WF_FUZZ_OPT
static WfEngine wf_fuzz_opt_engine;
static WfOptCtx wf_fuzz_opt_ctx;
#endif
static bool wf_fuzz_initialized;
static bool wf_fuzz_first = true;
static bool wf_fuzz_probe_enabled;
static bool wf_fuzz_probe_checked;

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

// The planted crash-replay proof (BUSTER_WF_FUZZ_PROBE): a CI proof invocation compiles and replays one exact-input
// abort through libFuzzer's saved artifact and exit contract, as src/tests/fuzz_entry_probe.c does for the compiler
// entry.
static bool wf_fuzz_probe_hit(const uint8_t* data, size_t size)
{
    static const char trigger[] = "BUSTER_FUZZ_ENTRY_PROBE";
    bool hit = false;
    if (wf_fuzz_probe_enabled && size == sizeof(trigger) - 1)
    {
        hit = memcmp(data, trigger, sizeof(trigger) - 1) == 0;
    }
    return hit;
}

static void wf_fuzz_cleanup(void)
{
    if (wf_fuzz_initialized)
    {
#if BUSTER_WF_FUZZ_OPT
        wf_engine_destroy(&wf_fuzz_opt_engine);
#endif
        wf_engine_destroy(&wf_fuzz_engine);
        wf_fuzz_initialized = false;
        wf_fuzz_first = true;
    }
}

static void wf_fuzz_raise_stack(void)
{
#if defined(RLIMIT_STACK)
    struct rlimit stack;
    if (getrlimit(RLIMIT_STACK, &stack) == 0 && stack.rlim_cur != RLIM_INFINITY &&
        stack.rlim_cur < (rlim_t)32 * 1024 * 1024)
    {
        stack.rlim_cur = stack.rlim_max == RLIM_INFINITY || stack.rlim_max >= (rlim_t)32 * 1024 * 1024
                             ? (rlim_t)32 * 1024 * 1024
                             : stack.rlim_max;
        (void)setrlimit(RLIMIT_STACK, &stack);
    }
#endif
}

static void wf_fuzz_configure_engine(WfEngine* eng)
{
    eng->pp_nostdinc = true;
    eng->inc_dir_count = 0;
    eng->inc_quote_count = 0;
    eng->inc_isystem_count = 0;
    eng->inc_after_count = 0;
    eng->pp_sys_dirs_inited = false;
    eng->batch_mode = false;
    eng->demand_off = true;
}

static bool wf_fuzz_ensure_engine(void)
{
    bool result = wf_fuzz_initialized;
    if (!result)
    {
        wf_fuzz_raise_stack();
        result = wf_engine_init(&wf_fuzz_engine, BUSTER_WF_SLAB_BYTES);
        if (result)
        {
            // The engine's file-producing and test-only entry points stay linked out of this target: reference them
            // here rather than suppressing the unused-function warning, so the same engine source compiles unchanged.
            BUSTER_UNUSED(&wf_write_elf_file);
            BUSTER_UNUSED(&wf_elf_map_begin_cold);
            BUSTER_UNUSED(&wf_compile_unit);
            BUSTER_UNUSED(&wf_dm_report_cold);
            wf_fuzz_configure_engine(&wf_fuzz_engine);
#if BUSTER_WF_FUZZ_OPT
            BUSTER_UNUSED(&wf_opt_list_functions_cold);
            BUSTER_UNUSED(&wf_opt_report_stats_cold);
            BUSTER_UNUSED(&wf_opt_mod_init);
            BUSTER_UNUSED(&wf_opt_mod_sym_name);
            BUSTER_UNUSED(&wf_opt_mod_add_global);
            BUSTER_UNUSED(&wf_opt_ssa_init);
            BUSTER_UNUSED(&wf_opt_dump_bin);
            BUSTER_UNUSED(&wf_opt_load_bin);
            BUSTER_UNUSED(&wf_b1_sink_build_unit_ex);
            BUSTER_UNUSED(&wf_opt_verify_module);
            WfOptCfg cfg;
            memset(&cfg, 0, sizeof(cfg));
            cfg.opt_active = true;
            cfg.opt_level = WF_OPT_O2;
            cfg.arch = WF_OPT_ARCH_X86_64;
            cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
            cfg.opt_verify = true;
            result = wf_engine_init(&wf_fuzz_opt_engine, BUSTER_WF_SLAB_BYTES);
            if (result)
            {
                wf_fuzz_configure_engine(&wf_fuzz_opt_engine);
                result = wf_opt_init_cold(&wf_fuzz_opt_engine, &wf_fuzz_opt_ctx, &cfg);
                if (!result)
                {
                    wf_engine_destroy(&wf_fuzz_opt_engine);
                }
            }
            if (!result)
            {
                wf_engine_destroy(&wf_fuzz_engine);
            }
#endif
        }
        if (result)
        {
            wf_fuzz_initialized = true;
            (void)atexit(wf_fuzz_cleanup);
        }
    }
    return result;
}

#if BUSTER_WF_FUZZ_OPT
typedef struct WfFuzzOptCounts WfFuzzOptCounts;
struct WfFuzzOptCounts
{
    uint32_t captured;
    uint32_t emitted;
    uint32_t verified;
    uint32_t unverified_opt;
    uint32_t fallback;
};

static WfFuzzOptCounts wf_fuzz_opt_counts(const WfOptCtx* opt)
{
    WfFuzzOptCounts counts = {
        .captured = 0,
        .emitted = 0,
        .verified = 0,
        .unverified_opt = 0,
        .fallback = 0,
    };
    if (opt != NULL)
    {
        const WfOptUnitStore* const store = &opt->store;
        counts.captured = store->fn_count;
        for (uint32_t i = 0; i < store->fn_count; i += 1)
        {
            const uint16_t flags = store->fns[i].flags;
            if ((flags & BUSTER_WF_OPT_FN_EMITTED) != 0)
            {
                counts.emitted += 1;
                if ((flags & BUSTER_WF_OPT_FN_FELL_BACK_O0) != 0)
                {
                    counts.fallback += 1;
                }
                else if ((flags & BUSTER_WF_OPT_FN_VERIFIED) != 0)
                {
                    counts.verified += 1;
                }
                else
                {
                    counts.unverified_opt += 1;
                }
            }
        }
    }
    return counts;
}

static bool wf_fuzz_is_opt_verify_bug(const char* reason)
{
    bool is_bug = false;
    if (reason != NULL && strncmp(reason, "--opt-verify: ", 14) == 0)
    {
        is_bug = strstr(reason, "OOM") == NULL &&
                 strstr(reason, "exhausted") == NULL &&
                 strstr(reason, "failed to allocate") == NULL &&
                 strstr(reason, "failed to compute dominator tree") == NULL &&
                 strstr(reason, "failed independent Tarjan SCC analysis") == NULL;
    }
    return is_bug;
}

// Keep this abort out of LLVMFuzzerTestOneInput so -O1 cannot tail-merge it with the planted probe's abort and drop
// the probe's line number from the symbolized crash stack.
BUSTER_WF_COLD
static void wf_fuzz_abort_verify_bug(const char* reason)
{
    fprintf(stderr, "wf_fuzz: optimizer verifier rejected generated IR/B2: %s\n", reason);
    abort();
}

static bool wf_fuzz_copy_elf(const WfEngine* eng, uint8_t** out_buf, uint64_t* out_size)
{
    bool ok = !eng->failed && eng->elf_out != NULL && eng->elf_out_size > 0 && eng->text_used > 0;
    if (ok)
    {
        uint8_t* const copy = (uint8_t*)malloc((size_t)eng->elf_out_size);
        ok = copy != NULL;
        if (ok)
        {
            memcpy(copy, eng->elf_out, (size_t)eng->elf_out_size);
            *out_buf = copy;
            *out_size = eng->elf_out_size;
        }
    }
    return ok;
}

static bool wf_fuzz_elf_matches(const WfEngine* eng, const uint8_t* expected, uint64_t expected_size)
{
    return !eng->failed && eng->elf_out != NULL && eng->elf_out_size == expected_size &&
           memcmp(eng->elf_out, expected, (size_t)expected_size) == 0;
}

// Deterministic in-process probe (BUSTER_WF_FUZZ_OPT_PROBE=1): verifies that valid C17 inputs reach verified
// optimized code (catching any build or change that drops back to plain -O0 lowering), that both direct and
// optimizing paths survive malformed and fallback inputs without crashing, and that warm resets leave subsequent
// valid compiles byte-identical.
static int wf_fuzz_run_opt_probe(void)
{
    static const char valid_a[] =
        "static int helper(int a, int b)\n"
        "{\n"
        "    return (a * 3) + (b ^ 5);\n"
        "}\n"
        "int wf_fuzz_probe_sum(int n)\n"
        "{\n"
        "    int acc = 0;\n"
        "    for (int i = 0; i < n; i += 1)\n"
        "    {\n"
        "        acc += helper(i, acc);\n"
        "    }\n"
        "    return acc;\n"
        "}\n"
        "int wf_fuzz_probe_mix(int x, int y)\n"
        "{\n"
        "    int r = x + y;\n"
        "    if (r > 10)\n"
        "    {\n"
        "        r = helper(r, x);\n"
        "    }\n"
        "    return r;\n"
        "}\n";
    static const char valid_b[] =
        "struct WfProbePair\n"
        "{\n"
        "    int a;\n"
        "    int b;\n"
        "};\n"
        "int wf_fuzz_probe_pair(struct WfProbePair* p, int k)\n"
        "{\n"
        "    int v = p->a;\n"
        "    switch (k)\n"
        "    {\n"
        "        case 0: v += p->b; break;\n"
        "        case 1: v -= p->b; break;\n"
        "        default: v ^= p->b; break;\n"
        "    }\n"
        "    return v;\n"
        "}\n";
    static const char malformed_pp[] =
        "#bogus_directive\n"
        "#if 1\n"
        "int broken = (\n";
    static const char malformed_body[] =
        "static int bad_inl_helper(int x)\n"
        "{\n"
        "    return x * 2 + 1;\n"
        "}\n"
        "int good_before_bad(int x)\n"
        "{\n"
        "    return bad_inl_helper(x) + 3;\n"
        "}\n"
        "int bad_body(int x)\n"
        "{\n"
        "    return missing_ident + x;\n"
        "}\n";
    static const char malformed_state[] =
        "#pragma pack(push, 1)\n"
        "#pragma STDC FENV_ACCESS ON\n"
        "#pragma STDC FP_CONTRACT OFF\n"
        "#define wf_fuzz_probe_sum 999\n"
        "typedef struct BadS { char a; int b; } BadS;\n"
        "int bad_member(BadS s)\n"
        "{\n"
        "    return s.nope;\n"
        "}\n";
    static const char fallback_unit[] =
        "double cx_real(_Complex double a, _Complex double b)\n"
        "{\n"
        "    _Complex double c = a + b;\n"
        "    return __real__ c;\n"
        "}\n";
    static const uint8_t garbage_bytes[] = {
        0xff,
        0x00,
        0x7f,
        'E',
        'L',
        'F',
        '#',
        '?',
        '(',
        '{',
        0x01,
        0xfe,
    };

    uint8_t* direct_a = NULL;
    uint64_t direct_a_size = 0;
    uint8_t* opt_a = NULL;
    uint64_t opt_a_size = 0;
    int status = 1;
    const char* fail_msg = NULL;

    (void)LLVMFuzzerTestOneInput((const uint8_t*)valid_a, sizeof(valid_a) - 1);
    const WfFuzzOptCounts c_a1 = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
    if (!wf_fuzz_copy_elf(&wf_fuzz_engine, &direct_a, &direct_a_size))
    {
        fail_msg = "valid input A failed on direct -O0 engine";
    }
    else if (!wf_fuzz_copy_elf(&wf_fuzz_opt_engine, &opt_a, &opt_a_size))
    {
        fail_msg = "valid input A failed on optimizing engine";
    }
    else if (wf_fuzz_opt_engine.opt != &wf_fuzz_opt_ctx ||
             wf_fuzz_opt_ctx.cfg.opt_level == WF_OPT_O0 || !wf_fuzz_opt_ctx.cfg.opt_verify ||
             !wf_fuzz_opt_ctx.capture_active || !wf_fuzz_opt_ctx.unit_finished ||
             c_a1.captured < 3 || c_a1.verified < 2 || c_a1.fallback != 0 || c_a1.unverified_opt != 0 ||
             wf_fuzz_opt_ctx.stats.fallback_fns != 0 || wf_fuzz_opt_ctx.stats.no_memory_fns != 0)
    {
        fail_msg = "valid input A did not reach verified optimized code";
    }
    else if (direct_a_size == opt_a_size && memcmp(direct_a, opt_a, (size_t)opt_a_size) == 0)
    {
        fail_msg = "optimizing engine produced byte-identical plain -O0 output on valid input A";
    }

    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)malformed_pp, sizeof(malformed_pp) - 1);
        if (!wf_fuzz_engine.failed || !wf_fuzz_opt_engine.failed)
        {
            fail_msg = "malformed preprocessor input unexpectedly succeeded";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)malformed_body, sizeof(malformed_body) - 1);
        const WfFuzzOptCounts c_mb = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
        if (!wf_fuzz_engine.failed || !wf_fuzz_opt_engine.failed || c_mb.verified < 1)
        {
            fail_msg = "malformed body input did not fail after mid-unit verified optimization";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)malformed_state, sizeof(malformed_state) - 1);
        if (!wf_fuzz_engine.failed || !wf_fuzz_opt_engine.failed)
        {
            fail_msg = "malformed pragma/macro input unexpectedly succeeded";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)fallback_unit, sizeof(fallback_unit) - 1);
        const WfFuzzOptCounts c_fb = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
        if (wf_fuzz_engine.failed || wf_fuzz_opt_engine.failed || c_fb.fallback < 1)
        {
            fail_msg = "fallback unit did not exercise clean -O0 fallback in optimizing engine";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)"", 0);
        const WfFuzzOptCounts c_empty = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
        if (wf_fuzz_engine.failed || wf_fuzz_opt_engine.failed ||
            c_empty.captured != 0 || wf_fuzz_opt_ctx.stats.fallback_fns != 0)
        {
            fail_msg = "empty input failed or retained stale capture state after warm reset";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput(garbage_bytes, sizeof(garbage_bytes));
        if (!wf_fuzz_engine.failed || !wf_fuzz_opt_engine.failed)
        {
            fail_msg = "binary garbage input unexpectedly succeeded";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)valid_a, sizeof(valid_a) - 1);
        const WfFuzzOptCounts c_a2 = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
        if (!wf_fuzz_elf_matches(&wf_fuzz_engine, direct_a, direct_a_size))
        {
            fail_msg = "direct -O0 output changed after malformed inputs and warm reset";
        }
        else if (!wf_fuzz_elf_matches(&wf_fuzz_opt_engine, opt_a, opt_a_size))
        {
            fail_msg = "optimizing output changed after malformed inputs and warm reset";
        }
        else if (c_a2.verified != c_a1.verified || c_a2.fallback != 0 || c_a2.unverified_opt != 0 ||
                 wf_fuzz_opt_ctx.stats.fallback_fns != 0)
        {
            fail_msg = "valid input A lost verified optimized status after warm reset";
        }
    }
    if (fail_msg == NULL)
    {
        (void)LLVMFuzzerTestOneInput((const uint8_t*)valid_b, sizeof(valid_b) - 1);
        const WfFuzzOptCounts c_b = wf_fuzz_opt_counts(wf_fuzz_opt_engine.opt);
        if (wf_fuzz_engine.failed || wf_fuzz_opt_engine.failed ||
            c_b.verified < 1 || c_b.fallback != 0 || c_b.unverified_opt != 0)
        {
            fail_msg = "valid input B failed to reach verified optimized code after warm reset";
        }
        else if (wf_fuzz_elf_matches(&wf_fuzz_opt_engine, opt_a, opt_a_size))
        {
            fail_msg = "valid input B returned stale ELF output from valid input A";
        }
        else
        {
            fprintf(stderr,
                    "wf_fuzz opt probe: PASS (direct=%lluB opt=%lluB verified_a=%u verified_b=%u warm_reset=byte-identical)\n",
                    (unsigned long long)direct_a_size, (unsigned long long)opt_a_size,
                    c_a1.verified, c_b.verified);
            status = 0;
        }
    }

    if (fail_msg != NULL)
    {
        fprintf(stderr, "wf_fuzz opt probe: FAIL: %s (direct_err=%s opt_err=%s)\n",
                fail_msg,
                wf_fuzz_engine.fail_reason != NULL ? wf_fuzz_engine.fail_reason : "none",
                wf_fuzz_opt_engine.fail_reason != NULL ? wf_fuzz_opt_engine.fail_reason : "none");
    }
    free(direct_a);
    free(opt_a);
    return status;
}
#else
static int wf_fuzz_run_opt_probe(void)
{
    fprintf(stderr, "wf_fuzz opt probe: FAIL: built without BUSTER_WF_FUZZ_OPT=1 (plain -O0 lowering only)\n");
    return 1;
}
#endif

// Weak: present wherever LeakSanitizer is linked.
extern int __lsan_do_recoverable_leak_check(void) __attribute__((weak));

// libFuzzer calls this before it starts its timer. One scan for leaks here makes LeakSanitizer's only check of ptrace, which an alarm
// during it turns into a false report that fails CI (#2060). src/buster/app/main.c does the same and has the details.
int LLVMFuzzerInitialize(int* argc, char*** argv)
{
    BUSTER_UNUSED(argc);
    BUSTER_UNUSED(argv);
    if (__lsan_do_recoverable_leak_check)
    {
        __lsan_do_recoverable_leak_check();
    }
    if (getenv("BUSTER_WF_FUZZ_OPT_PROBE") != NULL)
    {
        const int probe_status = wf_fuzz_run_opt_probe();
        exit(probe_status);
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    static const char path[] = "/nonexistent-buster-wf-fuzz/unit.c";
    int result = 0;
    if (!wf_fuzz_probe_checked)
    {
        wf_fuzz_probe_enabled = getenv("BUSTER_WF_FUZZ_PROBE") != NULL;
        wf_fuzz_probe_checked = true;
    }
    if (wf_fuzz_probe_hit(data, size))
    {
        abort();
    }
    if (size <= BUSTER_WF_FUZZ_MAX_BYTES && wf_fuzz_ensure_engine())
    {
        const bool reset = !wf_fuzz_first;
        wf_fuzz_first = false;
        if (reset)
        {
            wf_engine_reset_warm(&wf_fuzz_engine);
        }
#if BUSTER_WF_CHECK_LABELS
        wf_eh_optimized_count = 0;
#endif
        if (wf_load_source_buf_into_slab(&wf_fuzz_engine, path, data, size))
        {
            (void)wf_compile_memory(&wf_fuzz_engine, false);
        }
#if BUSTER_WF_FUZZ_OPT
        if (reset)
        {
            wf_engine_reset_warm(&wf_fuzz_opt_engine);
        }
#if BUSTER_WF_CHECK_LABELS
        wf_eh_optimized_count = 0;
#endif
        if (wf_load_source_buf_into_slab(&wf_fuzz_opt_engine, path, data, size))
        {
            (void)wf_compile_memory(&wf_fuzz_opt_engine, false);
            if (wf_fuzz_opt_engine.failed && wf_fuzz_is_opt_verify_bug(wf_fuzz_opt_engine.fail_reason))
            {
                wf_fuzz_abort_verify_bug(wf_fuzz_opt_engine.fail_reason);
            }
        }
#if BUSTER_WF_CHECK_LABELS
        wf_eh_optimized_count = 0;
#endif
#endif
    }
    return result;
}
