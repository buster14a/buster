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
#include <buster/compiler/cli.c>

// Before the front, so that the driver's own variables share the last page of the initialized ones: clang writes out a variable that is
// `used` and has an initializer where it finds it, and any other when it is first named.
static WfCli wf_cc_cli __attribute__((used)) = { 0 };

// These two are alone in their section, so that the front stands right behind what has to lie below it (wf_static_front_open_cold
// looks).
#define BUSTER_WF_CC_FRONT __attribute__((section(".bss.wf_cc_front"), aligned(BUSTER_WF_HUGE_PAGE)))
static WfFrontBelow wf_cc_below BUSTER_WF_CC_FRONT __attribute__((used)) = { 0 };
static WfStaticFront wf_cc_front BUSTER_WF_CC_FRONT;
#include "cc_start.c"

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
// The first read of a file.
static uint8_t* const wf_cc_prebuf = wf_cc_below.first;
#define BUSTER_WF_CC_FIRST_READ 4096u
#define BUSTER_WF_CC_SMALL_FILE 65536u // smaller files are read before the engine is set up
_Static_assert(sizeof(wf_cc_below.first) >= BUSTER_WF_CC_SMALL_FILE + BUSTER_WF_SRC_PAD &&
                   BUSTER_WF_FRONT_TEXT_BYTES >= BUSTER_WF_FRONT_TEXT_ROOM(BUSTER_WF_CC_SMALL_FILE - 1u), "each has room for one");

// Whether TEXT may have an #include, looked for 64 bytes at a time.
static bool wf_cc_may_include(const uint8_t* text, uint64_t size)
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
    return has_inc;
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

// What the driver knows once it has read its arguments and, of a single file, the first bytes.
typedef struct WfCcRun WfCcRun;
struct WfCcRun
{
    WfCli* cli;
    uint64_t size;       // the single file's, or UINT64_MAX for one that isn't regular
    uint64_t pre_got;    // how much of a larger one is in wf_cc_prebuf
    const uint8_t* text; // all of a smaller one, or NULL
    int fd;              // it is still open, or -1
    uint32_t init_flags;
    uint32_t tile_target;
    bool has_front; // the front may have it to itself
    bool try_direct_elf;
    bool pipe_mode;
    bool demand;
    bool demand_stats;
};

// Compiles the files of WfCcRun ARGUMENT and leaves the process, or returns the exit status of a failure.
static __attribute__((noinline)) int wf_cc_compile(const void* argument)
{
    const WfCcRun* const run = (const WfCcRun*)argument;
    WfCli* const cli = run->cli;
    const uint32_t in_count = cli->in_count;
    char* const* const in_files = cli->in_files;
    const char* const out_path = cli->out_path;
    WfEngine* const eng = &wf_cc_front.eng;
    int result = 0;
    if (!wf_engine_init_ex(eng, BUSTER_WF_SLAB_BYTES, run->init_flags))
    {
        if (run->fd >= 0)
        {
            (void)close(run->fd);
        }
        wf_cli_remove_failed_input(cli, in_count == 1u ? in_files[0] : NULL, out_path);
        fprintf(stderr, "fatal error: wavefront engine init failed\n");
        result = 1;
    }
    else
    {
        eng->elf_direct_data = true;
        wf_cli_apply(cli, eng);
        eng->tile_target = run->tile_target;
        eng->pipe_mode = run->pipe_mode;
        eng->batch_mode = in_count > 1u;
        eng->batch_large = in_count >= BUSTER_WF_BATCH_LARGE;
        eng->demand_off = !run->demand;

        char obuf[1024];
        for (uint32_t fi = 0u; result == 0 && fi < in_count; fi += 1u)
        {
            if (fi != 0u)
            {
                wf_engine_reset_warm(eng);
            }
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
            if (fi == 0u && run->try_direct_elf)
            {
                const bool is_unity = (run->init_flags & BUSTER_WF_INIT_UNITY) != 0u;
                const uint32_t init_res = is_unity ? (16u << 20) : (4u << 20);
                const uint64_t fallback_huge = is_unity ? (UINT64_C(24) << 20) : BUSTER_WF_HUGE_PAGE;
                (void)wf_elf_map_begin_cold(eng, dst_o, init_res, is_unity, true, fallback_huge);
            }
            bool built = false;
            if (fi == 0u && run->text != NULL)
            {
                built = wf_load_source_buf_into_slab(eng, in_files[fi], run->text, run->size) && wf_compile_memory(eng, false);
            }
            else if (fi == 0u && run->fd >= 0)
            {
                built = wf_read_source_fd_into_slab_ex(eng, in_files[fi], run->fd, run->size, wf_cc_prebuf, run->pre_got) && wf_compile_memory(eng, false);
            }
            else
            {
                built = wf_compile_unit(eng, in_files[fi], false);
            }
            if (BUSTER_UNLIKELY(!built) && wf_hx_waited(eng))
            {
                // With every declaration of its headers, for its diagnostic.
                if (run->demand_stats) { fprintf(stderr, "HX again: %s; %u items, %u functions, %u stay, %u taken, %u learned, %u runs\n", eng->fail_reason, eng->hx->count, eng->hx->functions, eng->hx->stat_stays, eng->hx->stat_taken, eng->hx->stat_learned, eng->hx->run_count); }
                eng->hx_off = true;
                eng->hx_on = false;
                wf_engine_reset_warm(eng);
                built = wf_read_source_into_slab(eng, in_files[fi]) && wf_compile_memory(eng, false);
            }
            if (!built || (cli->dep_write && !wf_cli_write_depfile(cli, eng, in_files[fi], dst_o)) || !wf_write_elf_file(eng, dst_o))
            {
                if (eng->elf_map != NULL)
                {
                    wf_elf_map_abort_cold(eng, true);
                }
                wf_cli_remove_failed_unit(cli, dst_o);
                wf_cli_report_failure(eng, in_files[fi], eng->fail_reason, NULL);
                result = 1;
            }
        }
        if (result == 0)
        {
            if (run->demand_stats)
            {
                wf_dm_report_cold(eng->dm);
            }
#ifdef WF_HX_DEBUG
            for (uint32_t i = 1u; run->demand_stats && eng->hx != NULL && i <= eng->hx->count; i += 1u) { if (((eng->hx->taken[i >> 6] >> (i & 63u)) & 1u) != 0u) { fprintf(stderr, "\x01T%u\x03", i); } }
#endif
            if (run->demand_stats && eng->hx != NULL) { fprintf(stderr, "HX %u items, %u functions, %u stay, %u taken, %u learned, %u runs, %u past, %u forms\n", eng->hx->count, eng->hx->functions, eng->hx->stat_stays, eng->hx->stat_taken, eng->hx->stat_learned, eng->hx->run_count, eng->hx->past_count, eng->hx->form_count); }
            _exit(0);
        }
    }
    return result;
}

// Opens the front for the single file, whose first HAVE bytes are in wf_cc_prebuf, if it isn't open. If the file has headers, it is a huge
// page, and the text moves there.
static void wf_cc_open_front(WfCcRun* run, uint32_t plan, uint64_t have)
{
    if (run->has_front && (run->init_flags & BUSTER_WF_INIT_STATIC_FRONT) == 0u)
    {
        run->has_front = wf_static_front_open_cold(&wf_cc_front, &wf_cc_below, plan);
        if (run->has_front)
        {
            run->init_flags |= BUSTER_WF_INIT_STATIC_FRONT;
            if (plan == BUSTER_WF_INIT_MEDIUM_UNIT)
            {
                memcpy(wf_cc_front.low, wf_cc_prebuf, have);
                memset(wf_cc_prebuf, 0, have); // .rodata gets its place
                run->text = wf_cc_front.low;
            }
        }
    }
}

// Reads the rest of the single file, a smaller one whose first HAVE bytes are in wf_cc_prebuf, and chooses how the engine is set up for
// it. False if there is less of it than there was.
static bool wf_cc_read_small(WfCcRun* run, uint64_t have)
{
    const WfCli* const cli = run->cli;
    run->text = wf_cc_prebuf;
    if (cli->include_count != 0u || wf_cc_may_include(wf_cc_prebuf, have))
    {
        wf_cc_open_front(run, BUSTER_WF_INIT_MEDIUM_UNIT, have);
    }
    uint8_t* const text = run->text == wf_cc_prebuf ? wf_cc_prebuf : wf_cc_front.low;
    const bool ok = have == run->size || wf_read_input_at(run->fd, text + have, run->size - have, have) == (long)(run->size - have);
    (void)close(run->fd);
    run->fd = -1;
    if (ok)
    {
        memset(text + run->size, 0, BUSTER_WF_SRC_PAD);
        if (wf_unit_is_unity(text, run->size))
        {
            run->init_flags = (run->init_flags & ~BUSTER_WF_INIT_STATIC_FRONT) | BUSTER_WF_INIT_UNITY;
        }
        else
        {
            const bool headers = cli->include_count != 0u || wf_cc_may_include(text, run->size);
            const uint32_t plan = headers ? BUSTER_WF_INIT_MEDIUM_UNIT : BUSTER_WF_INIT_SMALL_UNIT;
            wf_cc_open_front(run, plan, run->size);
            run->init_flags |= plan;
            wf_cc_front.eng.src_len = run->size; // from which the engine sees where its tables can start
        }
    }
    return ok;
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
    WfCcRun run = {
        .cli = cli,
        .fd = -1,
        .demand = true,
    };

    cli->tool = "buster-cc";
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            run.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(a, "--wf-pipe") == 0)
        {
            run.pipe_mode = true;
        }
        else if (strcmp(a, "--no-demand") == 0)
        {
            run.demand = false;
        }
        else if (strcmp(a, "--demand-stats") == 0)
        {
            run.demand_stats = true;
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
                eng->elf_direct_data = true;
                wf_cli_apply(cli, eng);
                if (manifest.any_dep)
                {
                    eng->dep_track = true;
                }
                eng->tile_target = run.tile_target;
                eng->pipe_mode = run.pipe_mode;
                eng->batch_mode = manifest.job_count > 1u;
                eng->batch_large = manifest.job_count >= BUSTER_WF_BATCH_LARGE;
                eng->demand_off = !run.demand;
                if (!wf_manifest_run(eng, cli, &manifest))
                {
                    result = 1;
                }
                else
                {
                    if (run.demand_stats)
                    {
                        wf_dm_report_cold(eng->dm);
                    }
                    _exit(0);
                }
            }
            wf_manifest_destroy(&manifest);
        }
    }
    else
    {
        run.init_flags = BUSTER_WF_INIT_ALREADY_ZERO | (in_count > 1u ? BUSTER_WF_INIT_BATCH : 0u);
        if (in_count == 1u && !wf_path_is_special_input(in_files[0]))
        {
            run.fd = open(in_files[0], O_RDONLY);
            if (run.fd < 0)
            {
                wf_cli_remove_failed_input(cli, in_files[0], out_path);
                fprintf(stderr, "fatal error: wavefront compile failed (%s): cannot open source file\n", in_files[0]);
                result = 1;
                done = true;
            }
            else
            {
                // One read is all that a file of less than a page takes (#5247).
                run.has_front = !run.pipe_mode && cli->define_count < 256u;
                const long pr = wf_read_input_at(run.fd, wf_cc_prebuf, BUSTER_WF_CC_FIRST_READ, 0u);
                const char* failure = NULL;
                struct stat st;
                if (pr == -ESPIPE)
                {
                    // A pipe or the like, which a short read doesn't end (#6517): the engine reads it to its end.
                    run.size = UINT64_MAX;
                }
                else if (pr < 0)
                {
                    failure = "cannot read source file";
                }
                else if (pr < (long)BUSTER_WF_CC_FIRST_READ)
                {
                    run.size = (uint64_t)pr;
                    (void)wf_cc_read_small(&run, run.size);
                }
                else if (fstat(run.fd, &st) != 0 || st.st_size < 0)
                {
                    failure = "cannot stat source file";
                }
                else if (!S_ISREG(st.st_mode))
                {
                    // Not regular, but with offsets (a block device): read from its start.
                    run.size = UINT64_MAX;
                }
                else
                {
                    // It can have been cut short since the read.
                    run.size = (uint64_t)st.st_size > BUSTER_WF_CC_FIRST_READ ? (uint64_t)st.st_size : BUSTER_WF_CC_FIRST_READ;
                    if (run.size < BUSTER_WF_CC_SMALL_FILE)
                    {
                        failure = wf_cc_read_small(&run, BUSTER_WF_CC_FIRST_READ) ? NULL : "short read";
                    }
                    else
                    {
                        // Its first 8 KiB say whether it is a table, a unity unit or neither.
                        run.pre_got = 8192u;
                        const uint64_t more = run.pre_got - BUSTER_WF_CC_FIRST_READ;
                        failure = wf_read_input_at(run.fd, wf_cc_prebuf + BUSTER_WF_CC_FIRST_READ, more, BUSTER_WF_CC_FIRST_READ) == (long)more ? NULL : "short read";
                        memset(wf_cc_prebuf + run.pre_got, 0, BUSTER_WF_SRC_PAD);
                        if (run.size < 1048576u && wf_unit_is_unity(wf_cc_prebuf, run.pre_got))
                        {
                            run.init_flags |= BUSTER_WF_INIT_UNITY;
                        }
                        uint32_t commas = 0u;
                        for (uint32_t at = 0u; at < run.pre_got; at += 64u)
                        {
                            const __m512i v = _mm512_loadu_si512(wf_cc_prebuf + at);
                            commas += (uint32_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(',')));
                        }
                        const bool dense = commas * 8u >= run.pre_got;
                        if (!dense && (run.init_flags & BUSTER_WF_INIT_UNITY) == 0u)
                        {
                            run.init_flags |= BUSTER_WF_INIT_LARGE_SINGLE;
                            if (run.size >= (UINT64_C(4) << 20))
                            {
                                run.init_flags |= BUSTER_WF_INIT_LARGE_4M;
                            }
                        }
                    }
                }
                if (failure != NULL)
                {
                    if (run.fd >= 0)
                    {
                        (void)close(run.fd);
                    }
                    wf_cli_remove_failed_input(cli, in_files[0], out_path);
                    fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", in_files[0], failure);
                    result = 1;
                    done = true;
                }
            }
        }
        if (!done)
        {
            run.try_direct_elf = in_count == 1u && (run.init_flags & (BUSTER_WF_INIT_LARGE_SINGLE | BUSTER_WF_INIT_UNITY)) != 0u;
            if (run.try_direct_elf)
            {
                run.init_flags |= BUSTER_WF_INIT_DIRECT_ELF;
            }

            if ((run.init_flags & BUSTER_WF_INIT_STATIC_FRONT) != 0u)
            {
#if BUSTER_WF_HAS_ASAN
                result = wf_cc_compile(&run);
#else
                int (*volatile compile)(const void*) = wf_cc_compile;
                result = wf_cc_call_on(&run, compile, wf_cc_front.stack + sizeof(wf_cc_front.stack));
#endif
            }
            else
            {
                result = wf_cc_compile(&run);
            }
        }
    }
    return result;
}
