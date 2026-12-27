// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// In-process libFuzzer target for the Wavefront C17 compiler. One engine is initialized once and every input is
// compiled into the in-memory slab with no files read or written. BUSTER_WF_CHECK_LABELS=1 makes an unplaced branch
// label fail the compile instead of reading stale label state.

#define _GNU_SOURCE
#define BUSTER_WF_ENABLE_TRACE 0
#include <buster/compiler/unit.c>

#define BUSTER_WF_FUZZ_MAX_BYTES (64u << 10)

static WfEngine wf_fuzz_engine;
static bool wf_fuzz_initialized;
static bool wf_fuzz_first = true;
static bool wf_fuzz_probe_enabled;
static bool wf_fuzz_probe_checked;

// The planted crash-replay proof (BUSTER_WF_FUZZ_PROBE): a CI proof invocation compiles and replays one exact-input
// abort through libFuzzer's saved artifact and exit contract, as src/tests/fuzz_entry_probe.c does for the compiler
// entry.
static bool wf_fuzz_probe_hit(const uint8_t* data, size_t size)
{
    static const char trigger[] = "BUSTER_FUZZ_ENTRY_PROBE";
    bool hit = false;
    if (wf_fuzz_probe_enabled && size == sizeof(trigger) - 1u)
    {
        hit = memcmp(data, trigger, sizeof(trigger) - 1u) == 0;
    }
    return hit;
}

static void wf_fuzz_cleanup(void)
{
    if (wf_fuzz_initialized)
    {
        wf_engine_destroy(&wf_fuzz_engine);
        wf_fuzz_initialized = false;
    }
}

static void wf_fuzz_raise_stack(void)
{
#if defined(RLIMIT_STACK)
    struct rlimit stack;
    if (getrlimit(RLIMIT_STACK, &stack) == 0 && stack.rlim_cur != RLIM_INFINITY &&
        stack.rlim_cur < (rlim_t)32u * 1024u * 1024u)
    {
        stack.rlim_cur = stack.rlim_max == RLIM_INFINITY || stack.rlim_max >= (rlim_t)32u * 1024u * 1024u
                             ? (rlim_t)32u * 1024u * 1024u
                             : stack.rlim_max;
        (void)setrlimit(RLIMIT_STACK, &stack);
    }
#endif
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
            // The engine's file-producing entry points stay linked out of this target: reference them here rather than
            // suppressing the unused-function warning, so the same engine source compiles unchanged.
            BUSTER_UNUSED(&wf_write_elf_file);
            BUSTER_UNUSED(&wf_elf_map_begin_cold);
            BUSTER_UNUSED(&wf_compile_unit_pooled);
            BUSTER_UNUSED(&wf_pre_pool_report);
            wf_fuzz_engine.pp_nostdinc = true;
            wf_fuzz_engine.inc_dir_count = 0u;
            wf_fuzz_engine.inc_quote_count = 0u;
            wf_fuzz_engine.inc_isystem_count = 0u;
            wf_fuzz_engine.inc_after_count = 0u;
            wf_fuzz_engine.pp_sys_dirs_inited = false;
            wf_fuzz_engine.batch_mode = false;
            wf_fuzz_engine.pre_pool_off = true;
            wf_fuzz_initialized = true;
            (void)atexit(wf_fuzz_cleanup);
        }
    }
    return result;
}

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
        if (!wf_fuzz_first)
        {
            wf_engine_reset_warm(&wf_fuzz_engine);
        }
        wf_fuzz_first = false;
        if (wf_load_source_buf_into_slab(&wf_fuzz_engine, path, data, size))
        {
            (void)wf_compile_memory(&wf_fuzz_engine, false);
        }
    }
    return result;
}
