// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean static optimizing C17 compiler driver for Wavefront Engine (Option A: buster-opt, #5522 Opt-1).
#define BUSTER_WF_ENABLE_TRACE 0
#define BUSTER_WF_OPT 1
#define BUSTER_WF_IR_SINK 1
#define BUSTER_WF_OPT_CODEGEN 1
#include <buster/compiler/unit.c>
// The IR's library has functions for its tests alone (text and binary forms, analyses by themselves).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include <buster/compiler/opt/codegen.c>
#pragma clang diagnostic pop
#define BUSTER_WF_CC_TOOL "buster-opt"
#if __has_feature(address_sanitizer)
static int wf_cc_main(int argc, char** argv);
#else
#include "cc_start.c"
#endif
#include <buster/compiler/cli.c>
#include <buster/compiler/opt/cli.c>
#include <buster/compiler/opt/cli_record.c>

static WfEngine eng;
static WfOptCtx wf_opt_ctx;
static WfCli wf_opt_cli;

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

static uint8_t wf_opt_prebuf[65536u + BUSTER_WF_SRC_PAD] __attribute__((aligned(4096)));

static uint32_t wf_opt_scan_unit_hint(const uint8_t* text, uint64_t size)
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

static int wf_cc_main(int argc, char** argv)
{
    int result = 0;
    bool done = false;
    WfCli* const cli = &wf_opt_cli;
    WfOptCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opt_active = true;
    cfg.opt_level = WF_OPT_O0;
    cfg.arch = WF_OPT_ARCH_X86_64;
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    // At -O0 the reader still needs the definition-time types and bindings of SPMD functions.
    cfg.force_capture = true;

    bool preamble_pool = true;
    bool preamble_stats = false;
    uint32_t tile_target = 0u;
    bool hdr_compose = true;

    cli->tool = "buster-opt";
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(a, "--no-hdr-compose") == 0)
        {
            hdr_compose = false;
        }
        else if (strcmp(a, "--no-preamble-pool") == 0)
        {
            preamble_pool = false;
        }
        else if (strcmp(a, "--preamble-stats") == 0)
        {
            preamble_stats = true;
        }
        else if ((strcmp(a, "--lanes") == 0 || strcmp(a, "--lane-cpus") == 0) && i + 1 < argc)
        {
            i += 1;
        }
        else if (!wf_opt_cli_take(cli, &cfg, argc, argv, &i))
        {
            wf_cli_take(cli, argc, argv, &i);
        }
    }

    const uint32_t in_count = cli->in_count;
    char* const* const in_files = cli->in_files;
    const char* const out_path = cli->out_path;
    if (!wf_cli_check(cli))
    {
        fprintf(stderr, "usage: buster-opt [-O0|-O1|-O2|-O3|-Os|-Oz|-Og] [-march=...] [--opt-strict] -c input.c [-o output.o]\n");
        result = 1;
    }
    else if (cli->manifest_path != NULL)
    {
        fprintf(stderr, "buster-opt: error: batch manifest mode is not supported yet\n");
        result = 1;
    }
    else if (cfg.opt_level == WF_OPT_O0 && !cfg.force_capture && (cfg.pic || cfg.fast_math))
    {
        fprintf(stderr, "buster-opt: error: %s is unsupported at -O0\n", cfg.pic ? "-fPIC" : "-ffast-math");
        result = 1;
    }
    else if (cfg.record_path != NULL && cfg.opt_level == WF_OPT_O0)
    {
        fprintf(stderr, "buster-opt: error: --opt-verify=%s needs -O1 or higher: at -O0 there is nothing to check\n", cfg.record_path);
        result = 1;
    }
    else if (cfg.record_path != NULL && !wf_opt_record_open(cli, &cfg))
    {
        result = 1;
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
                long pr = 0;
                do
                {
                    pr = wf_sys_read_raw(single_fd, wf_opt_prebuf, 8192u);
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
                    memset(wf_opt_prebuf + single_sz, 0, BUSTER_WF_SRC_PAD);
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
                                (void)madvise(wf_opt_prebuf + 8192u,
                                              (size_t)(((single_sz - 8192u) + BUSTER_WF_SRC_PAD + 4095u) & ~UINT64_C(4095)),
                                              BUSTER_WF_MADV_POPULATE_WRITE);
                            }
                            while (got < single_sz)
                            {
                                const long r = wf_sys_read_raw(single_fd, wf_opt_prebuf + got, (size_t)(single_sz - got));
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
                                memset(wf_opt_prebuf + single_sz, 0, BUSTER_WF_SRC_PAD);
                                have_prebuf = true;
                            }
                        }
                        else
                        {
                            single_pre_got = 8192u;
                            memset(wf_opt_prebuf + 8192u, 0, BUSTER_WF_SRC_PAD);
                            if (single_sz < 1048576u && wf_opt_scan_unit_hint(wf_opt_prebuf, 8192u) == 2u)
                            {
                                init_flags |= BUSTER_WF_INIT_UNITY;
                            }
                            if ((init_flags & BUSTER_WF_INIT_UNITY) == 0u)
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
                    const uint32_t hint = wf_opt_scan_unit_hint(wf_opt_prebuf, single_sz);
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
            bool ready = wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, init_flags);
            eng.batch_mode = in_count > 1u; // on which the optimizer's memory depends
            ready = ready && wf_opt_init_cold(&eng, &wf_opt_ctx, &cfg);
            if (!ready)
            {
                if (single_fd >= 0)
                {
                    (void)close(single_fd);
                }
                wf_cli_remove_failed_input(cli, in_count == 1u ? in_files[0] : NULL, out_path);
                fprintf(stderr, "fatal error: wavefront opt engine init failed\n");
                result = 1;
            }
            else
            {
                eng.elf_direct_data = true;
                wf_opt_ctx.fell_back = cfg.record_path != NULL ? wf_opt_record_fell_back : NULL;
                wf_cli_apply(cli, &eng);
                eng.tile_target = tile_target;
                eng.hdr_compose = hdr_compose;
                // Disable -O0 preamble pool while opt capture is active so every batch unit builds complete side tables.
                eng.pre_pool_off = !preamble_pool || (cfg.opt_level != WF_OPT_O0) || cfg.force_capture;

                char obuf[1024];
                for (uint32_t fi = 0u; fi < in_count; fi += 1u)
                {
                    if (fi != 0u)
                    {
                        wf_engine_reset_warm(&eng);
                    }
                    const char* const dst_o = out_path != NULL ? out_path : wf_opt_default_object(in_files[fi], obuf);
                    if (fi == 0u && try_direct_elf)
                    {
                        const bool is_unity = (init_flags & BUSTER_WF_INIT_UNITY) != 0u;
                        const uint32_t init_res = is_unity ? (16u << 20) : (4u << 20);
                        const uint64_t fallback_huge = is_unity ? (UINT64_C(24) << 20) : BUSTER_WF_HUGE_PAGE;
                        (void)wf_elf_map_begin_cold(&eng, dst_o, init_res, is_unity, true, fallback_huge);
                    }
                    bool built = false;
                    if (fi == 0u && have_prebuf)
                    {
                        built = wf_load_source_buf_into_slab(&eng, in_files[fi], wf_opt_prebuf, single_sz) && wf_compile_memory(&eng, false);
                    }
                    else if (fi == 0u && single_fd >= 0)
                    {
                        built = wf_read_source_fd_into_slab_ex(&eng, in_files[fi], single_fd, single_sz, wf_opt_prebuf, single_pre_got) &&
                                wf_compile_memory(&eng, false);
                        single_fd = -1;
                    }
                    else
                    {
                        built = wf_compile_unit_pooled(&eng, in_files[fi], false);
                    }
                    if (!built || (cli->dep_write && !wf_cli_write_depfile(cli, &eng, in_files[fi], dst_o)) ||
                        !wf_write_elf_file(&eng, dst_o) ||
                        (cfg.record_path != NULL && !wf_opt_record_unit(&eng, dst_o)))
                    {
                        if (eng.elf_map != NULL)
                        {
                            wf_elf_map_abort_cold(&eng, true);
                        }
                        wf_cli_remove_failed_unit(cli, dst_o);
                        fprintf(stderr, "fatal error: wavefront opt compile failed (%s): %s\n", in_files[fi],
                                eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
                        result = 1;
                        done = true;
                        break;
                    }
                    if (eng.opt->stats.no_memory_fns != 0u)
                    {
                        // The one warning that the driver has (#6396). -w and the -W options, which it takes and ignores, don't change it.
                        fprintf(stderr, "warning: the optimizer had no memory for %u functions, which have -O0's code (%s)\n", eng.opt->stats.no_memory_fns, in_files[fi]);
                    }
                    if (cfg.capture_stats)
                    {
                        wf_opt_report_stats_cold(&eng, stderr);
                    }
                    if (cfg.opt_list && eng.opt->capture_active)
                    {
                        wf_opt_list_functions_cold(&eng, stderr);
                    }
                }
                if (!done)
                {
                    if (preamble_stats)
                    {
                        wf_pre_pool_report(&eng, stderr);
                    }
#if __has_feature(address_sanitizer)
                    result = 0;
#else
                    _exit(0);
#endif
                }
#if __has_feature(address_sanitizer)
                wf_engine_destroy(&eng);
#endif
            }
        }
    }
    return result;
}

#if __has_feature(address_sanitizer)
// app/cc_start.c's string functions read whole blocks of 64 bytes, so a build with ASan starts as any program does.
int main(int argc, char** argv)
{
    return wf_cc_main(argc, argv);
}
#endif
