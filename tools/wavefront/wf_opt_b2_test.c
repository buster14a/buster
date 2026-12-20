// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 bake-off & verification harness (#5520, #5523 Opt-2.3):
//   - Consumes frozen WFIRBIN1 dumps directly (zero changes to -O0 buster-wf-cc).
//   - Compares Arm A (Ordered AoS #4336) vs Arm B (AVX-512 Data-Parallel SoA) across
//     K-LiveDCE, K-Match, and K-RA.
//   - Independent semantic validation: exact live-set bit-identity, K-Match value-flow &
//     fold-legality check, formal K-RA register/spill/parallel-phi-edge certificate check,
//     loop-depth-weighted (10^depth) static spill & instruction counts, and WFMOP1 export for #5525.
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef BUSTER_WF_B2_ARM
#define BUSTER_WF_B2_ARM 0
#endif

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_b2_verify.c>

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 1
#include <buster/compiler/c_wavefront_opt_b2_aos.c>
#endif

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
#include <buster/compiler/c_wavefront_opt_b2_soa.c>
#endif

static uint64_t b2_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint8_t* b2_read_file(const char* path, size_t* out_len)
{
    uint8_t* buf = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz > 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                uint8_t* const p = (uint8_t*)malloc((size_t)sz);
                if (p != NULL)
                {
                    if (fread(p, 1u, (size_t)sz, fp) == (size_t)sz)
                    {
                        buf = p;
                        *out_len = (size_t)sz;
                    }
                    else
                    {
                        free(p);
                    }
                }
            }
        }
        fclose(fp);
    }
    return buf;
}

static void b2_print_stats(const char* label, const WfOptB2Stats* st, double elapsed_ms)
{
    const double ns_row = st->ir_insts > 0u ? (elapsed_ms * 1e6 / (double)st->ir_insts) : 0.0;
    printf("[%s] fns=%lu ir=%lu live=%lu folded=%lu vmops=%lu pmops=%lu edge=%lu crit_stubs=%lu "
           "spills(st=%lu ld=%lu fold=%lu) slots(sum=%lu max=%u) "
           "w_mops=%lu w_spills=%lu w_sfold=%lu w_edge=%lu time=%.3fms (%.2f ns/row)\n",
           label, (unsigned long)st->funcs, (unsigned long)st->ir_insts, (unsigned long)st->ir_live_insts,
           (unsigned long)st->ir_folded_insts, (unsigned long)st->vmops, (unsigned long)st->pmops,
           (unsigned long)st->edge_mops, (unsigned long)st->crit_edge_stubs, (unsigned long)st->spill_stores,
           (unsigned long)st->reload_loads, (unsigned long)st->folded_spill_mem, (unsigned long)st->total_spill_slots,
           st->max_spill_slots, (unsigned long)st->weighted_mops, (unsigned long)st->weighted_spills,
           (unsigned long)st->weighted_spill_mem, (unsigned long)st->weighted_edge_moves, elapsed_ms, ns_row);
}

static bool b2_func_name_eq(const WfOptModule* mod, const WfOptFunc* fn, const char* want)
{
    bool eq = false;
    if (want == NULL)
    {
        eq = true;
    }
    else
    {
        const WfOptSymbol* const sym = &mod->syms[fn->sym_id];
        const size_t wlen = strlen(want);
        eq = (sym->name_len == wlen && memcmp(mod->str_pool + sym->name_off, want, wlen) == 0);
    }
    return eq;
}

static uint64_t b2_hash_pmops(const WfOptB2FuncOut* out)
{
    uint64_t h = UINT64_C(0xCBF29CE484222325);
    h = (uint64_t)wf_opt_crc32c((const uint8_t*)out->pmops, (size_t)out->pmop_count * sizeof(WfOptPhysMop)) ^
        ((uint64_t)wf_opt_crc32c((const uint8_t*)out->edge_mops, (size_t)out->edge_mop_count * sizeof(WfOptPhysMop))
         << 32);
    return h;
}

int main(int argc, char** argv)
{
    int rc = 1;
    const char* dump_path = NULL;
    const char* dump_mop_path = NULL;
    const char* only_fn = NULL;
    const char* arm_str = BUSTER_WF_B2_ARM == 1 ? "a" : (BUSTER_WF_B2_ARM == 2 ? "b" : "both");
    uint32_t kernel_mask = WF_B2_K_ALL;
    uint32_t iters = 1u;
    bool do_verify = false;
    bool load_only = false;
    bool quiet = false;
    bool arg_ok = true;

    for (int i = 1; i < argc && arg_ok; i += 1)
    {
        if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
        {
            dump_path = argv[++i];
        }
        else if (strcmp(argv[i], "--arm") == 0 && i + 1 < argc)
        {
            arm_str = argv[++i];
        }
        else if (strcmp(argv[i], "--kernel") == 0 && i + 1 < argc)
        {
            const char* const ks = argv[++i];
            if (strcmp(ks, "live") == 0)
            {
                kernel_mask = WF_B2_K_LIVE;
            }
            else if (strcmp(ks, "match") == 0)
            {
                kernel_mask = WF_B2_K_LIVE | WF_B2_K_MATCH;
            }
            else if (strcmp(ks, "all") == 0 || strcmp(ks, "ra") == 0)
            {
                kernel_mask = WF_B2_K_ALL;
            }
            else
            {
                fprintf(stderr, "wf_opt_b2_test: unknown --kernel '%s'\n", ks);
                arg_ok = false;
            }
        }
        else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc)
        {
            iters = (uint32_t)strtoul(argv[++i], NULL, 10);
            if (iters == 0u)
            {
                iters = 1u;
            }
        }
        else if (strcmp(argv[i], "--only-fn") == 0 && i + 1 < argc)
        {
            only_fn = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-mop") == 0 && i + 1 < argc)
        {
            dump_mop_path = argv[++i];
        }
        else if (strcmp(argv[i], "--verify") == 0)
        {
            do_verify = true;
        }
        else if (strcmp(argv[i], "--load-only") == 0)
        {
            load_only = true;
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: unknown option '%s'\n", argv[i]);
            arg_ok = false;
        }
    }

    if (arg_ok && dump_path == NULL)
    {
        fprintf(stderr, "usage: wf_opt_b2_test --dump <file.wfir> [--arm a|b|both] [--kernel live|match|all] "
                        "[--verify] [--load-only] [--iters N] [--only-fn NAME] [--dump-mop OUT.wfmop]\n");
        arg_ok = false;
    }

    const bool run_a = (strcmp(arm_str, "a") == 0 || strcmp(arm_str, "both") == 0);
    const bool run_b = (strcmp(arm_str, "b") == 0 || strcmp(arm_str, "both") == 0);
    if (arg_ok && !run_a && !run_b)
    {
        fprintf(stderr, "wf_opt_b2_test: unknown --arm '%s' (expected a, b, or both)\n", arm_str);
        arg_ok = false;
    }
#if BUSTER_WF_B2_ARM == 1
    if (arg_ok && run_b)
    {
        fprintf(stderr, "wf_opt_b2_test: binary compiled with BUSTER_WF_B2_ARM=1 (Arm A only)\n");
        arg_ok = false;
    }
#elif BUSTER_WF_B2_ARM == 2
    if (arg_ok && run_a)
    {
        fprintf(stderr, "wf_opt_b2_test: binary compiled with BUSTER_WF_B2_ARM=2 (Arm B only)\n");
        arg_ok = false;
    }
#endif

    size_t bin_len = 0u;
    uint8_t* bin_buf = arg_ok ? b2_read_file(dump_path, &bin_len) : NULL;
    WfOptModule mod;
    memset(&mod, 0, sizeof(mod));
    bool mod_inited = false;
#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
    WfOptSoAModule smod;
    memset(&smod, 0, sizeof(smod));
    bool smod_inited = false;
#endif

    if (bin_buf != NULL)
    {
        if (wf_opt_mod_init_ex(&mod, 512u * 1024u * 1024u, 65536u, 16384u, 131072u, 4u * 1024u * 1024u,
                               32u * 1024u * 1024u, 131072u) &&
            wf_opt_load_bin(bin_buf, bin_len, &mod))
        {
            mod_inited = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: failed to load WFIRBIN1 '%s'\n", dump_path);
        }
    }
    else if (arg_ok)
    {
        fprintf(stderr, "wf_opt_b2_test: cannot read '%s'\n", dump_path);
    }

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
    if (mod_inited && run_b)
    {
        if (wf_b2_soa_build_from_mod(&mod, &smod, 512u * 1024u * 1024u))
        {
            smod_inited = true;
        }
        else
        {
            fprintf(stderr, "wf_opt_b2_test: failed to build native SoA module\n");
        }
    }
    const bool ready = mod_inited && (!run_b || smod_inited);
#else
    const bool ready = mod_inited;
#endif

    if (ready)
    {
        if (load_only)
        {
            rc = 0;
        }
        else
        {
            WfOptB2Work work_a;
            WfOptB2Work work_b;
            WfOptIrArena v_arena;
            memset(&work_a, 0, sizeof(work_a));
            memset(&work_b, 0, sizeof(work_b));
            memset(&v_arena, 0, sizeof(v_arena));

            const bool wa_ok = !run_a || wf_b2_work_init(&work_a, 512u * 1024u * 1024u);
            const bool wb_ok = !run_b || wf_b2_work_init(&work_b, 512u * 1024u * 1024u);
            const bool va_ok = wf_opt_ir_arena_init(&v_arena, 512u * 1024u * 1024u);
            bool all_ok = wa_ok && wb_ok && va_ok;

            if (all_ok && do_verify)
            {
                WfOptB2Stats st_a;
                WfOptB2Stats st_b;
                memset(&st_a, 0, sizeof(st_a));
                memset(&st_b, 0, sizeof(st_b));
                WfOptB2VerifyErr err;
                memset(&err, 0, sizeof(err));
                err.ok = true;

                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL && (kernel_mask & WF_B2_K_RA) != 0u)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }

                for (uint32_t fi = 0u; fi < mod.func_count && all_ok && err.ok; fi += 1u)
                {
                    const WfOptFunc* const fn = &mod.funcs[fi];
                    if (!b2_func_name_eq(&mod, fn, only_fn))
                    {
                        continue;
                    }
                    WfOptB2FuncOut out_a;
                    WfOptB2FuncOut out_b;
                    memset(&out_a, 0, sizeof(out_a));
                    memset(&out_b, 0, sizeof(out_b));

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 1
                    if (run_a)
                    {
                        uint64_t hash_a_nocert = 0u;
                        // First verify bit-identical PhysMop stream with record_certs=false vs true!
                        if ((kernel_mask & WF_B2_K_RA) != 0u)
                        {
                            all_ok = wf_b2_aos_run_func(&work_a, fn, fi, kernel_mask, false, &out_a);
                            hash_a_nocert = all_ok ? b2_hash_pmops(&out_a) : 0u;
                        }
                        if (all_ok)
                        {
                            all_ok = wf_b2_aos_run_func(&work_a, fn, fi, kernel_mask, true, &out_a);
                        }
                        if (!all_ok)
                        {
                            wf_b2v_fail(&err, fi, 0u, 0u, "ArmA-Run", "wf_b2_aos_run_func returned false (arena/cap OOM)");
                        }
                        if (all_ok && (kernel_mask & WF_B2_K_RA) != 0u && b2_hash_pmops(&out_a) != hash_a_nocert)
                        {
                            wf_b2v_fail(&err, fi, 0u, 0u, "ArmA-CertDet",
                                        "PhysMop stream differs between record_certs=false and true");
                        }
                        if (all_ok && err.ok)
                        {
                            wf_b2_verify_live_dce(&v_arena, fn, fi, &out_a, &err);
                        }
                        if (all_ok && err.ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
                        {
                            wf_b2_verify_match(&v_arena, fn, fi, &out_a, &err);
                        }
                        if (all_ok && err.ok && (kernel_mask & WF_B2_K_RA) != 0u)
                        {
                            wf_b2_verify_ra(&v_arena, fn, fi, &out_a, &err);
                        }
                        if (all_ok && err.ok)
                        {
                            wf_b2_accum_stats(&v_arena, fn, &out_a, &st_a);
                            if (writing_mop && !run_b)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out_a);
                            }
                        }
                    }
#endif
#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
                    if (run_b && all_ok && err.ok)
                    {
                        uint64_t hash_b_nocert = 0u;
                        if ((kernel_mask & WF_B2_K_RA) != 0u)
                        {
                            all_ok = wf_b2_soa_run_func(&work_b, &smod.funcs[fi], fi, kernel_mask, false, &out_b);
                            hash_b_nocert = all_ok ? b2_hash_pmops(&out_b) : 0u;
                        }
                        if (all_ok)
                        {
                            all_ok = wf_b2_soa_run_func(&work_b, &smod.funcs[fi], fi, kernel_mask, true, &out_b);
                        }
                        if (!all_ok)
                        {
                            wf_b2v_fail(&err, fi, 0u, 0u, "ArmB-Run", "wf_b2_soa_run_func returned false (arena/cap OOM)");
                        }
                        if (all_ok && (kernel_mask & WF_B2_K_RA) != 0u && b2_hash_pmops(&out_b) != hash_b_nocert)
                        {
                            wf_b2v_fail(&err, fi, 0u, 0u, "ArmB-CertDet",
                                        "PhysMop stream differs between record_certs=false and true");
                        }
                        if (all_ok && err.ok)
                        {
                            wf_b2_verify_live_dce(&v_arena, fn, fi, &out_b, &err);
                        }
                        if (all_ok && err.ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
                        {
                            wf_b2_verify_match(&v_arena, fn, fi, &out_b, &err);
                        }
                        if (all_ok && err.ok && (kernel_mask & WF_B2_K_RA) != 0u)
                        {
                            wf_b2_verify_ra(&v_arena, fn, fi, &out_b, &err);
                        }
                        if (all_ok && err.ok)
                        {
                            wf_b2_accum_stats(&v_arena, fn, &out_b, &st_b);
                            if (writing_mop)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out_b);
                            }
                        }
                    }
#endif
#if BUSTER_WF_B2_ARM == 0
                    if (run_a && run_b && all_ok && err.ok)
                    {
                        wf_b2_compare_live_dce(fi, &out_a, &out_b, &err);
                    }
#endif
                }

                if (!err.ok)
                {
                    const WfOptSymbol* const sym = &mod.syms[mod.funcs[err.func_idx].sym_id];
                    fprintf(stderr, "VERIFY FAIL [%s] fn#%u (%.*s) bb=%u item=%u: %s\n", err.stage, err.func_idx,
                            (int)sym->name_len, mod.str_pool + sym->name_off, err.bb_idx, err.item_idx, err.msg);
                    all_ok = false;
                }
                else if (all_ok)
                {
                    if (!quiet)
                    {
                        if (run_a)
                        {
                            b2_print_stats("VERIFY ArmA-AoS", &st_a, 0.0);
                        }
                        if (run_b)
                        {
                            b2_print_stats("VERIFY ArmB-SoA", &st_b, 0.0);
                        }
                        if (run_a && run_b && st_a.weighted_mops > 0u)
                        {
                            printf("[RATIO B/A] w_mops=%.4fx w_spills=%.4fx w_edge=%.4fx pmops=%.4fx slots=%.4fx\n",
                                   (double)st_b.weighted_mops / (double)st_a.weighted_mops,
                                   st_a.weighted_spills > 0u
                                       ? (double)st_b.weighted_spills / (double)st_a.weighted_spills
                                       : 1.0,
                                   st_a.weighted_edge_moves > 0u
                                       ? (double)st_b.weighted_edge_moves / (double)st_a.weighted_edge_moves
                                       : 1.0,
                                   (double)st_b.pmops / (double)st_a.pmops,
                                   st_a.total_spill_slots > 0u
                                       ? (double)st_b.total_spill_slots / (double)st_a.total_spill_slots
                                       : 1.0);
                        }
                    }
                    if (writing_mop)
                    {
                        size_t wbytes = 0u;
                        all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                        if (all_ok && !quiet)
                        {
                            printf("dumped WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
                        }
                    }
                }
                else if (writing_mop)
                {
                    free(mop_wr.buf);
                }
            }
            else if (all_ok)
            {
                // Timed execution (no certificate allocation overhead, identical PhysMop output!).
                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL && (kernel_mask & WF_B2_K_RA) != 0u && iters == 1u)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 1
                if (run_a && all_ok)
                {
                    uint64_t sink = 0u;
                    const uint64_t t0 = b2_now_ns();
                    for (uint32_t it = 0u; it < iters && all_ok; it += 1u)
                    {
                        for (uint32_t fi = 0u; fi < mod.func_count && all_ok; fi += 1u)
                        {
                            const WfOptFunc* const fn = &mod.funcs[fi];
                            if (only_fn != NULL && !b2_func_name_eq(&mod, fn, only_fn))
                            {
                                continue;
                            }
                            WfOptB2FuncOut out_a;
                            all_ok = wf_b2_aos_run_func(&work_a, fn, fi, kernel_mask, false, &out_a);
                            sink += out_a.pmop_count + out_a.edge_mop_count + out_a.live_inst_count;
                            if (all_ok && writing_mop && !run_b && it == 0u)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out_a);
                            }
                        }
                    }
                    const double ms = (double)(b2_now_ns() - t0) / 1e6 / (double)iters;
                    if (!quiet && all_ok)
                    {
                        printf("[BENCH ArmA-AoS] k=%u iters=%u avg=%.3fms sink=%lu\n", kernel_mask, iters, ms,
                               (unsigned long)sink);
                    }
                }
#endif
#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
                if (run_b && all_ok)
                {
                    uint64_t sink = 0u;
                    const uint64_t t0 = b2_now_ns();
                    for (uint32_t it = 0u; it < iters && all_ok; it += 1u)
                    {
                        for (uint32_t fi = 0u; fi < smod.func_count && all_ok; fi += 1u)
                        {
                            const WfOptFunc* const fn = &mod.funcs[fi];
                            if (only_fn != NULL && !b2_func_name_eq(&mod, fn, only_fn))
                            {
                                continue;
                            }
                            WfOptB2FuncOut out_b;
                            all_ok = wf_b2_soa_run_func(&work_b, &smod.funcs[fi], fi, kernel_mask, false, &out_b);
                            sink += out_b.pmop_count + out_b.edge_mop_count + out_b.live_inst_count;
                            if (all_ok && writing_mop && it == 0u)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out_b);
                            }
                        }
                    }
                    const double ms = (double)(b2_now_ns() - t0) / 1e6 / (double)iters;
                    if (!quiet && all_ok)
                    {
                        printf("[BENCH ArmB-SoA] k=%u iters=%u avg=%.3fms sink=%lu\n", kernel_mask, iters, ms,
                               (unsigned long)sink);
                    }
                }
#endif
                if (writing_mop && all_ok)
                {
                    size_t wbytes = 0u;
                    all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                    if (all_ok && !quiet)
                    {
                        printf("dumped WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
                    }
                }
                else if (writing_mop)
                {
                    free(mop_wr.buf);
                }
            }

            if (wa_ok)
            {
                wf_b2_work_destroy(&work_a);
            }
            if (wb_ok)
            {
                wf_b2_work_destroy(&work_b);
            }
            if (va_ok)
            {
                wf_opt_ir_arena_destroy(&v_arena);
            }
            rc = all_ok ? 0 : 1;
        }
    }

#if BUSTER_WF_B2_ARM == 0 || BUSTER_WF_B2_ARM == 2
    if (smod_inited)
    {
        wf_b2_soa_destroy(&smod);
    }
#endif
    if (mod_inited)
    {
        wf_opt_mod_destroy(&mod);
    }
    free(bin_buf);
    return rc;
}
