// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean production single-threaded C17 compiler driver for Wavefront Engine (zero test/bench harness, zero libm).
// src/buster/tools/dev/memtrace_cc.c includes this file with the trace hooks on, for its stage marks.
#ifndef BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_ENABLE_TRACE 0
#endif
#include <buster/compiler/unit.c>
#define BUSTER_WF_CC_TOOL "buster-cc"
#define BUSTER_WF_USE_STATIC_FRONT 1
static WfStaticFront wf_cc_front __attribute__((aligned(BUSTER_WF_HUGE_PAGE)));
#include "cc_start.c"
#include <buster/compiler/cli.c>

static WfCli wf_cc_cli;

// crtbegin's frame_dummy registers the static binary's .eh_frame at start-up, and libgcc then classifies every FDE:
// about 180 K instructions and 6 to 9 us a process (#4961). The compiler never unwinds, and an unwinder still finds
// the FDEs through .eh_frame_hdr (_Unwind_Backtrace walks a wrapped static test program as far as an unwrapped one). Linked with -Wl,--wrap=__register_frame_info
// -Wl,--wrap=__deregister_frame_info, these take the calls; without the flags they are unused.
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    BUSTER_UNUSED(begin);
    BUSTER_UNUSED(object);
}

void* __wrap___deregister_frame_info(const void* begin)
{
    BUSTER_UNUSED(begin);
    return NULL;
}
// Page-aligned: a unit under a page touches one page of it, and a larger one is mapped in one call before its read.
static uint8_t wf_cc_prebuf[65536u + BUSTER_WF_SRC_PAD] __attribute__((aligned(4096)));

// Scan leading source buffer in 64B AVX-512 steps:
//   0 = no #include (SMALL_UNIT), 1 = header #include (MEDIUM_UNIT), 2 = unity build (wf_unit_is_unity).
static uint32_t wf_cc_scan_unit_hint(const uint8_t* text, uint64_t size)
{
    uint32_t result;
    if (wf_unit_is_unity(text, size))
    {
        result = 2u;
    }
    else
    {
        const __m512i vi = _mm512_set1_epi8('i');
        const __m512i vn = _mm512_set1_epi8('n');
        const __m512i vc = _mm512_set1_epi8('c');
        const __m512i vl = _mm512_set1_epi8('l');
        bool has_inc = false;
        for (uint64_t at = 0u; !has_inc && at < size; at += 64u)
        {
            const __m512i b0 = _mm512_loadu_si512((const void*)(text + at));
            const __m512i b1 = _mm512_loadu_si512((const void*)(text + at + 1u));
            const __m512i b2 = _mm512_loadu_si512((const void*)(text + at + 2u));
            const __m512i b3 = _mm512_loadu_si512((const void*)(text + at + 3u));
            const uint64_t m_inc = (uint64_t)(_mm512_cmpeq_epi8_mask(b0, vi) & _mm512_cmpeq_epi8_mask(b1, vn) &
                                              _mm512_cmpeq_epi8_mask(b2, vc) & _mm512_cmpeq_epi8_mask(b3, vl));
            has_inc = m_inc != 0u;
        }
        result = has_inc ? 1u : 0u;
    }
    return result;
}

// Returns true iff an option consumes argv[i + 1] as a separate operand, matching wf_cc_main and wf_cli_take.
BUSTER_WF_COLD
static bool wf_cc_opt_takes_operand_cold(const char* a)
{
    static const char* const exact[] = {
        "--tile-target",
        "--lanes",
        "--lane-cpus",
        "--manifest",
        "--manifest-report",
        "-o",
        "-I",
        "-D",
        "-U",
        "-MF",
        "-MT",
        "-MQ",
        "-iquote",
        "-isystem",
        "-idirafter",
        "-include",
        "-x",
    };
    bool takes = wf_cli_in_list(a, exact, (uint32_t)(sizeof(exact) / sizeof(exact[0])), false);
    for (uint32_t i = 0u; !takes && i < (uint32_t)(sizeof(wf_cli_operand_rejected) / sizeof(wf_cli_operand_rejected[0])); i += 1u)
    {
        const char* const name = wf_cli_operand_rejected[i];
        const size_t len = strlen(name);
        if (name[len - 1u] == '=')
        {
            takes = strncmp(a, name, len - 1u) == 0 && a[len - 1u] == '\0';
        }
        else
        {
            takes = strcmp(a, name) == 0;
        }
    }
    return takes;
}

// Walks argv matching wf_cc_main + wf_cli_take operand consumption so an operand spelled "--wf-opt" (e.g.
// "-o --wf-opt", "-MT --wf-opt", or "--manifest --wf-opt") stays on the ordinary -O0 driver instead of dispatching.
BUSTER_WF_COLD
static bool wf_cc_has_parsed_opt_flag_cold(int argc, char** argv)
{
    bool found = false;
    for (int i = 1; !found && i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--wf-opt") == 0)
        {
            found = true;
        }
        else if (wf_cc_opt_takes_operand_cold(a) && i + 1 < argc)
        {
            i += 1;
        }
    }
    return found;
}

// Option A optimizing-path dispatch (#5522 Opt-1.1): off the -O0 path (cold), resolves sibling buster-opt
// via raw readlinkat/execve syscalls (zero glibc start-up, +0 B in .text.wf_* hot/warm sections).
BUSTER_WF_COLD
static void wf_cc_exec_opt_cold(int argc, char** argv)
{
    char exe_buf[4096];
    const long n = wf_sys_readlinkat(AT_FDCWD, "/proc/self/exe", exe_buf, sizeof(exe_buf) - 32u);
    if (n > 0)
    {
        exe_buf[n] = '\0';
        char* const slash = strrchr(exe_buf, '/');
        if (slash != NULL)
        {
            const char* const name = "buster-opt";
            memcpy(slash + 1, name, strlen(name) + 1u);
            char* empty_env[1] = { NULL };
            char** const envp = wf_cc_entry_sp != NULL ? (char**)(wf_cc_entry_sp + 1 + argc + 1) : empty_env;
            (void)wf_sys_execve(exe_buf, argv, envp);
        }
    }
    fprintf(stderr, "buster-cc: error: failed to exec sibling buster-opt for '--wf-opt'\n");
    wf_sys_exit(1);
}

// Compiles an unordered large CLI batch in first-seen preamble-bucket order with zero duplicate I/O (#6333).
// Returns false without compiling anything when pre-read grouping does not apply, so the caller runs its
// standard CLI-order loop unchanged.
BUSTER_WF_COLD_END
static bool wf_cc_try_batch_grouped_cold(WfEngine* e, WfCli* cli, uint32_t in_count, char* const* in_files, const char* out_path, int* out_result)
{
    bool handled = false;
    WfBatchPlan plan;
    if (!e->pre_pool_off && cli->include_count == 0u && out_path == NULL && wf_batch_preread_cold(e, in_count, in_files, &plan))
    {
        handled = true;
        int rc = 0;
        char obuf[1024];
        for (uint32_t idx = 0u; idx < in_count; idx += 1u)
        {
            const uint32_t fi = plan.order[idx];
            const char* const src_path = in_files[fi];
            if (idx != 0u)
            {
                if (wf_pre_pool_active(e))
                {
                    e->deferred_warm_reset = true;
                }
                else
                {
                    wf_engine_reset_warm(e);
                }
            }
            e->batch_rem_plus1 = in_count - idx;
            uint32_t slen = 0u;
            const char* const stem = wf_batch_out_stem(src_path, &slen);
            (void)wf_str_put(obuf, (uint32_t)sizeof(obuf), wf_str_put(obuf, (uint32_t)sizeof(obuf), 0u, stem, slen), ".o", 2u);
            const bool built = wf_batch_compile_unit_cold(e, &plan, fi, src_path);
            if (!built || (cli->dep_write && !wf_cli_write_depfile(cli, e, src_path, obuf)) || !wf_write_elf_file(e, obuf))
            {
                if (e->elf_map != NULL)
                {
                    wf_elf_map_abort_cold(e, true);
                }
                wf_cli_remove_failed_unit(cli, obuf);
                wf_cli_report_failure(e, src_path, e->fail_reason, NULL);
                rc = 1;
                break;
            }
        }
        *out_result = rc;
    }
    return handled;
}

// The driver: entered by wf_cc_start before glibc has initialised, or by main after it has (app/cc_start.c).
static int wf_cc_main(int argc, char** argv)
{
    for (int i = 1; i < argc; i += 1)
    {
        if (BUSTER_UNLIKELY(argv[i][0] == '-' && argv[i][1] == '-' && strcmp(argv[i], "--wf-opt") == 0))
        {
            if (wf_cc_has_parsed_opt_flag_cold(argc, argv))
            {
                wf_cc_exec_opt_cold(argc, argv);
            }
            break;
        }
    }
    int result;
    bool done = false;
    WfCli* const cli = &wf_cc_cli;
    bool preamble_pool = true;
    bool preamble_stats = false;
    bool pre_trace = false;
    uint32_t tile_target = 0u;
    bool pipe_mode = false;
    bool hdr_compose = true;
    bool demand = true;

    cli->tool = "buster-cc";
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(a, "--wf-pipe") == 0)
        {
            pipe_mode = true;
        }
        else if (strcmp(a, "--no-hdr-compose") == 0)
        {
            hdr_compose = false;
        }
        else if (strcmp(a, "--no-preamble-pool") == 0)
        {
            preamble_pool = false;
        }
        else if (strcmp(a, "--no-demand") == 0)
        {
            demand = false;
        }
        else if (strcmp(a, "--preamble-stats") == 0)
        {
            preamble_stats = true;
        }
        else if (strcmp(a, "--preamble-trace") == 0)
        {
            pre_trace = true;
        }
        else if ((strcmp(a, "--lanes") == 0 || strcmp(a, "--lane-cpus") == 0) && i + 1 < argc)
        {
            i += 1;
        }
        else
        {
            wf_cli_take(cli, argc, argv, &i);
        }
    }
    const uint32_t in_count = cli->in_count;
    char* const* const in_files = cli->in_files;
    const char* const out_path = cli->out_path;
    if (!wf_cli_check(cli))
    {
        fprintf(stderr, "usage: buster-cc [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] -c input.c [-o output.o] [@manifest]\n");
        result = 1;
    }
    else if (cli->manifest_path != NULL)
    {
        WfManifest manifest;
        if (!wf_manifest_load(cli, &manifest))
        {
            result = 1;
        }
        else
        {
            const uint32_t manifest_init_flags = BUSTER_WF_INIT_ALREADY_ZERO | (manifest.job_count > 1u ? BUSTER_WF_INIT_BATCH : 0u);
            WfEngine* const eng = &wf_cc_front.eng;
            if (!wf_engine_init_ex(eng, BUSTER_WF_SLAB_BYTES, manifest_init_flags))
            {
                fprintf(stderr, "fatal error: wavefront engine init failed\n");
                result = 1;
            }
            else
            {
                eng->pre_trace = pre_trace;
                eng->elf_direct_data = true;
                wf_cli_apply(cli, eng);
                if (manifest.any_dep)
                {
                    eng->dep_track = true;
                }
                eng->tile_target = tile_target;
                eng->pipe_mode = pipe_mode;
                eng->hdr_compose = hdr_compose;
                eng->batch_mode = manifest.job_count > 1u;
                eng->batch_large = manifest.job_count >= 256u;
                eng->pre_pool_off = !preamble_pool;
                if (!wf_manifest_run(eng, cli, &manifest))
                {
                    result = 1;
                }
                else
                {
                    if (preamble_stats)
                    {
                        wf_pre_pool_report(eng, stderr);
                        if (eng->dm != NULL)
                        {
                            const WfDemand* const dm = eng->dm;
                            fprintf(stderr, "demand: %u segments with %u items; waited %u, taken in full %u; items taken %u; walks %u, handed over %u; includes kept %u, taken %u\n", dm->seg_count,
                                    dm->item_count, dm->stat_lazy, dm->stat_eager, dm->stat_taken, dm->stat_walks, dm->stat_handed, dm->stat_edges, dm->stat_edge_hits);
                        }
                    }
                    _exit(0);
                }
            }
            wf_manifest_destroy(&manifest);
        }
    }
    else
    {
        int single_fd = -1;
        uint64_t single_sz = 0u;
        uint64_t single_pre_got = 0u;
        bool have_prebuf = false;
        uint32_t init_flags = BUSTER_WF_INIT_ALREADY_ZERO | (in_count > 1u ? BUSTER_WF_INIT_BATCH : 0u);
        if (in_count == 1u && !wf_path_is_special_input(in_files[0]))
        {
            single_fd = open(in_files[0], O_RDONLY);
            if (single_fd < 0)
            {
                wf_cli_remove_failed_input(cli, in_files[0], out_path);
                fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot open source file\n", in_files[0]);
                result = 1;
                done = true;
            }
            else
            {
                // #5247 Part 1: read up to 8 KiB without fstat; small single-TU compiles finish in 1 read().
                long pr = 0;
                do
                {
                    pr = wf_sys_read_raw(single_fd, wf_cc_prebuf, 8192u);
                }
                while (pr == -EINTR);
                if (pr < 0)
                {
                    (void)close(single_fd);
                    single_fd = -1;
                    wf_cli_remove_failed_input(cli, in_files[0], out_path);
                    fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot read source file\n", in_files[0]);
                    result = 1;
                    done = true;
                }
                else if (pr < 8192)
                {
                    (void)close(single_fd);
                    single_fd = -1;
                    single_sz = (uint64_t)pr;
                    memset(wf_cc_prebuf + single_sz, 0, BUSTER_WF_SRC_PAD);
                    have_prebuf = true;
                }
                else
                {
                    struct stat st;
                    if (fstat(single_fd, &st) != 0 || st.st_size < 0)
                    {
                        (void)close(single_fd);
                        single_fd = -1;
                        wf_cli_remove_failed_input(cli, in_files[0], out_path);
                        fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot stat source file\n", in_files[0]);
                        result = 1;
                        done = true;
                    }
                    else if (!S_ISREG(st.st_mode))
                    {
                        // Non-regular input (e.g. FIFO): keep single_fd and pass the already-read 8 KiB into slab drain.
                        single_sz = UINT64_MAX;
                        single_pre_got = 8192u;
                    }
                    else
                    {
                        single_sz = (uint64_t)st.st_size;
                        if (single_sz < 65536u)
                        {
                            uint64_t got = 8192u;
                            if (single_sz > 8192u)
                            {
                                (void)madvise(wf_cc_prebuf + 8192u,
                                              (size_t)(((single_sz - 8192u) + BUSTER_WF_SRC_PAD + 4095u) & ~UINT64_C(4095)),
                                              BUSTER_WF_MADV_POPULATE_WRITE);
                            }
                            while (got < single_sz)
                            {
                                const long r = wf_sys_read_raw(single_fd, wf_cc_prebuf + got, (size_t)(single_sz - got));
                                if (r == -EINTR)
                                {
                                    continue;
                                }
                                if (r <= 0)
                                {
                                    break;
                                }
                                got += (uint64_t)r;
                            }
                            (void)close(single_fd);
                            single_fd = -1;
                            if (got < single_sz)
                            {
                                wf_cli_remove_failed_input(cli, in_files[0], out_path);
                                fprintf(stderr, "fatal error: wavefront compile failed (%s): short read\n", in_files[0]);
                                result = 1;
                                done = true;
                            }
                            else
                            {
                                if (got > single_sz)
                                {
                                    single_sz = got;
                                }
                                memset(wf_cc_prebuf + single_sz, 0, BUSTER_WF_SRC_PAD);
                                have_prebuf = true;
                            }
                        }
                        else
                        {
                            // First 8 KiB is already in wf_cc_prebuf: skip pread() and classify density/unity.
                            single_pre_got = 8192u;
                            memset(wf_cc_prebuf + 8192u, 0, BUSTER_WF_SRC_PAD);
                            if (single_sz < 1048576u && wf_cc_scan_unit_hint(wf_cc_prebuf, 8192u) == 2u)
                            {
                                init_flags |= BUSTER_WF_INIT_UNITY;
                            }
                            uint32_t commas = 0u;
                            for (uint32_t at = 0u; at < 8192u; at += 64u)
                            {
                                const __m512i v = _mm512_loadu_si512(wf_cc_prebuf + at);
                                commas += (uint32_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(',')));
                            }
                            const bool dense = commas * 8u >= 8192u;
                            if (!dense && (init_flags & BUSTER_WF_INIT_UNITY) == 0u)
                            {
                                init_flags |= BUSTER_WF_INIT_LARGE_SINGLE;
                                if (single_sz >= (UINT64_C(4) << 20))
                                {
                                    init_flags |= BUSTER_WF_INIT_LARGE_4M;
                                }
                            }
                        }
                    }
                }
                if (!done && have_prebuf)
                {
                    const uint32_t hint = wf_cc_scan_unit_hint(wf_cc_prebuf, single_sz);
                    if (hint == 2u)
                    {
                        init_flags |= BUSTER_WF_INIT_UNITY;
                    }
                    else if (cli->include_count == 0u && hint == 0u)
                    {
                        init_flags |= BUSTER_WF_INIT_SMALL_UNIT;
                    }
                    else
                    {
                        init_flags |= BUSTER_WF_INIT_MEDIUM_UNIT;
                        // Larger units with headers touch enough of the tile to amortize a huge page.
                        if (single_sz >= 16384u)
                        {
                            init_flags |= BUSTER_WF_INIT_DENSE_TILE;
                        }
                    }
                }
            }
        }
        if (!done)
        {
            const bool try_direct_elf = (in_count == 1u) &&
                                        ((init_flags & (BUSTER_WF_INIT_LARGE_SINGLE | BUSTER_WF_INIT_UNITY)) != 0u);
            if (try_direct_elf)
            {
                init_flags |= BUSTER_WF_INIT_DIRECT_ELF;
            }

            if (!pipe_mode && cli->define_count < 256u &&
                (init_flags & (BUSTER_WF_INIT_MEDIUM_UNIT | BUSTER_WF_INIT_SMALL_UNIT)) != 0u)
            {
                init_flags |= BUSTER_WF_INIT_STATIC_FRONT;
            }
            WfEngine* const eng = &wf_cc_front.eng;
            if (!wf_engine_init_ex(eng, BUSTER_WF_SLAB_BYTES, init_flags))
            {
                if (single_fd >= 0)
                {
                    (void)close(single_fd);
                }
                wf_cli_remove_failed_input(cli, in_count == 1u ? in_files[0] : NULL, out_path);
                fprintf(stderr, "fatal error: wavefront engine init failed\n");
                result = 1;
            }
            else
            {
                eng->pre_trace = pre_trace;
                eng->elf_direct_data = true;
                wf_cli_apply(cli, eng);
                eng->tile_target = tile_target;
                eng->pipe_mode = pipe_mode;
                eng->hdr_compose = hdr_compose;
                eng->batch_mode = in_count > 1u;
                eng->batch_large = in_count >= BUSTER_WF_BATCH_MIN_UNITS;
                // Depfiles list every header a unit enters, which the walk on demand does not.
                demand = demand && !cli->dep_write && eng->batch_mode;
                eng->pre_pool_off = !preamble_pool || demand;
                eng->dm_on = demand;

                if (BUSTER_UNLIKELY(eng->batch_large) && wf_cc_try_batch_grouped_cold(eng, cli, in_count, in_files, out_path, &result))
                {
                    done = (result != 0);
                }
                else
                {
                    char obuf[1024];
                    for (uint32_t fi = 0u; fi < in_count; fi += 1u)
                    {
                        if (fi != 0u)
                        {
                            if (wf_pre_pool_active(eng))
                            {
                                eng->deferred_warm_reset = true;
                            }
                            else
                            {
                                wf_engine_reset_warm(eng);
                            }
                        }
                        eng->batch_rem_plus1 = in_count - fi;
                        const char* dst_o = out_path;
                        if (dst_o == NULL)
                        {
                            const char* slash = strrchr(in_files[fi], '/');
                            const char* base = slash != NULL ? slash + 1 : in_files[fi];
                            size_t blen = strlen(base);
                            if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
                            {
                                blen -= 2u;
                            }
                            (void)wf_str_put(obuf, (uint32_t)sizeof(obuf), wf_str_put(obuf, (uint32_t)sizeof(obuf), 0u, base, (uint32_t)blen), ".o", 2u);
                            dst_o = obuf;
                        }
                        if (fi == 0u && try_direct_elf)
                        {
                            const bool is_unity = (init_flags & BUSTER_WF_INIT_UNITY) != 0u;
                            const uint32_t init_res = is_unity ? (16u << 20) : (4u << 20);
                            const uint64_t fallback_huge = is_unity ? (UINT64_C(24) << 20) : BUSTER_WF_HUGE_PAGE;
                            (void)wf_elf_map_begin_cold(eng, dst_o, init_res, is_unity, true, fallback_huge);
                        }
                        bool built = false;
                        if (fi == 0u && have_prebuf)
                        {
                            built = wf_load_source_buf_into_slab(eng, in_files[fi], wf_cc_prebuf, single_sz) && wf_compile_memory(eng, false);
                        }
                        else if (fi == 0u && single_fd >= 0)
                        {
                            built = wf_read_source_fd_into_slab_ex(eng, in_files[fi], single_fd, single_sz, wf_cc_prebuf, single_pre_got) && wf_compile_memory(eng, false);
                            single_fd = -1;
                        }
                        else
                        {
                            built = wf_compile_unit_batch(eng, in_files[fi], false);
                        }
                        if (!built || (cli->dep_write && !wf_cli_write_depfile(cli, eng, in_files[fi], dst_o)) || !wf_write_elf_file(eng, dst_o))
                        {
                            if (eng->elf_map != NULL)
                            {
                                wf_elf_map_abort_cold(eng, true);
                            }
                            wf_cli_remove_failed_unit(cli, dst_o);
                            eng->dm_on = false;
                            wf_cli_report_failure(eng, in_files[fi], eng->fail_reason, NULL);
                            result = 1;
                            done = true;
                            break;
                        }
                    }
                }
                if (!done)
                {
                    if (preamble_stats)
                    {
                        wf_pre_pool_report(eng, stderr);
                        if (eng->dm != NULL)
                        {
                            const WfDemand* const dm = eng->dm;
                            fprintf(stderr, "demand: %u segments with %u items; waited %u, taken in full %u; items taken %u; walks %u, handed over %u; includes kept %u, taken %u\n", dm->seg_count,
                                    dm->item_count, dm->stat_lazy, dm->stat_eager, dm->stat_taken, dm->stat_walks, dm->stat_handed, dm->stat_edges, dm->stat_edge_hits);
                        }
                    }
                    _exit(0);
                }
            }
        }
    }
    return result;
}
