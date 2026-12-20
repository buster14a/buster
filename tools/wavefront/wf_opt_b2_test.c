// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 Sweep 2 & 3 kernel runner & verifier (#5520, #5523 Opt-2.3):
//   - Consumes frozen WFIRBIN1 dumps directly (zero changes to -O0 buster-wf-cc).
//   - Runs the B2 winning AVX-512 Data-Parallel SoA engine (c_wavefront_opt_b2_soa.c,
//     buster-performance@19d1fc8f04) across K-LiveDCE, K-Match, and K-RA.
//   - Independent semantic validation: exact live-set & CFG fixpoint soundness, K-Match
//     value-flow & fold-legality check, formal K-RA register/spill/parallel-phi-edge
//     certificate check + record_certs=false vs true bit-identity, loop-depth-weighted
//     (10^min(depth, 4)) static spill & instruction counts, and deterministic WFMOP1
//     export for #5525 (Opt-10 / B4).
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_b2_soa.c>
#include <buster/compiler/c_wavefront_opt_b2_verify.c>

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
            const char* const is = argv[++i];
            char* end = NULL;
            const unsigned long v = strtoul(is, &end, 10);
            if (is[0] == '\0' || end == NULL || *end != '\0' || v == 0ul || v > 1000000ul)
            {
                fprintf(stderr, "wf_opt_b2_test: invalid --iters '%s' (expected 1..1000000)\n", is);
                arg_ok = false;
            }
            else
            {
                iters = (uint32_t)v;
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
        fprintf(stderr, "usage: wf_opt_b2_test --dump <file.wfir> [--kernel live|match|all|ra] "
                        "[--verify] [--load-only] [--iters N] [--only-fn NAME] [--dump-mop OUT.wfmop] [--quiet]\n");
        arg_ok = false;
    }
    if (arg_ok && only_fn != NULL && only_fn[0] == '\0')
    {
        fprintf(stderr, "wf_opt_b2_test: --only-fn requires a non-empty function name\n");
        arg_ok = false;
    }
    if (arg_ok && dump_mop_path != NULL)
    {
        if (dump_mop_path[0] == '\0')
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop requires a non-empty output path\n");
            arg_ok = false;
        }
        else if (load_only)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop is incompatible with --load-only\n");
            arg_ok = false;
        }
        else if ((kernel_mask & WF_B2_K_RA) == 0u)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop requires --kernel all or ra\n");
            arg_ok = false;
        }
        else if (iters != 1u)
        {
            fprintf(stderr, "wf_opt_b2_test: --dump-mop is incompatible with --iters %u (requires --iters 1)\n", iters);
            arg_ok = false;
        }
    }

    size_t bin_len = 0u;
    uint8_t* bin_buf = arg_ok ? b2_read_file(dump_path, &bin_len) : NULL;
    WfOptModule mod;
    memset(&mod, 0, sizeof(mod));
    WfOptSoAModule smod;
    memset(&smod, 0, sizeof(smod));
    bool mod_inited = false;
    bool smod_inited = false;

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

    if (mod_inited)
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

    if (mod_inited && smod_inited)
    {
        if (load_only)
        {
            rc = 0;
        }
        else
        {
            WfOptB2Work work;
            WfOptIrArena v_arena;
            memset(&work, 0, sizeof(work));
            memset(&v_arena, 0, sizeof(v_arena));

            const bool w_ok = wf_b2_work_init(&work, 512u * 1024u * 1024u);
            const bool va_ok = wf_opt_ir_arena_init(&v_arena, 512u * 1024u * 1024u);
            bool all_ok = w_ok && va_ok;

            if (all_ok && do_verify)
            {
                WfOptB2Stats stats;
                memset(&stats, 0, sizeof(stats));
                WfOptB2VerifyErr err;
                memset(&err, 0, sizeof(err));
                err.ok = true;

                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }

                uint32_t matched_fns = 0u;
                for (uint32_t fi = 0u; fi < mod.func_count && all_ok && err.ok; fi += 1u)
                {
                    const WfOptFunc* const fn = &mod.funcs[fi];
                    if (!b2_func_name_eq(&mod, fn, only_fn))
                    {
                        continue;
                    }
                    matched_fns += 1u;
                    WfOptB2FuncOut out;
                    memset(&out, 0, sizeof(out));

                    uint64_t hash_nocert = 0u;
                    if ((kernel_mask & WF_B2_K_RA) != 0u)
                    {
                        all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, false, &out);
                        hash_nocert = all_ok ? b2_hash_pmops(&out) : 0u;
                    }
                    if (all_ok)
                    {
                        all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, true, &out);
                    }
                    if (!all_ok)
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SoA-Run", "wf_b2_soa_run_func returned false (arena/cap OOM)");
                    }
                    if (all_ok && (kernel_mask & WF_B2_K_RA) != 0u && b2_hash_pmops(&out) != hash_nocert)
                    {
                        wf_b2v_fail(&err, fi, 0u, 0u, "SoA-CertDet",
                                    "PhysMop stream differs between record_certs=false and true");
                    }
                    if (all_ok && err.ok)
                    {
                        wf_b2_verify_live_dce(&v_arena, fn, fi, &out, &err);
                    }
                    if (all_ok && err.ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
                    {
                        wf_b2_verify_match(&v_arena, fn, fi, &out, &err);
                    }
                    if (all_ok && err.ok && (kernel_mask & WF_B2_K_RA) != 0u)
                    {
                        wf_b2_verify_ra(&v_arena, fn, fi, &out, &err);
                    }
                    if (all_ok && err.ok)
                    {
                        wf_b2_accum_stats(&v_arena, fn, &out, &stats);
                        if (writing_mop)
                        {
                            wf_b2_mop_writer_add_func(&mop_wr, fn, &out);
                        }
                    }
                }

                if (!err.ok)
                {
                    const WfOptSymbol* const sym = &mod.syms[mod.funcs[err.func_idx].sym_id];
                    fprintf(stderr, "VERIFY FAIL [%s] fn#%u (%.*s) bb=%u item=%u: %s\n", err.stage, err.func_idx,
                            (int)sym->name_len, mod.str_pool + sym->name_off, err.bb_idx, err.item_idx, err.msg);
                    all_ok = false;
                }
                else if (all_ok && only_fn != NULL && matched_fns == 0u)
                {
                    fprintf(stderr, "wf_opt_b2_test: --only-fn '%s' matched no function in '%s'\n", only_fn, dump_path);
                    all_ok = false;
                }

                if (all_ok)
                {
                    if (!quiet)
                    {
                        b2_print_stats("VERIFY B2-SoA", &stats, 0.0);
                    }
                    if (writing_mop)
                    {
                        size_t wbytes = 0u;
                        all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                        if (!all_ok)
                        {
                            fprintf(stderr, "wf_opt_b2_test: failed to write WFMOP1 '%s'\n", dump_mop_path);
                        }
                        else if (!quiet)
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
                WfOptMopDumpWriter mop_wr;
                bool writing_mop = false;
                if (dump_mop_path != NULL)
                {
                    writing_mop = wf_b2_mop_writer_begin(&mop_wr, &mod);
                    all_ok = writing_mop;
                }

                if (all_ok)
                {
                    uint64_t sink = 0u;
                    uint32_t matched_fns = 0u;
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
                            if (it == 0u)
                            {
                                matched_fns += 1u;
                            }
                            WfOptB2FuncOut out;
                            all_ok = wf_b2_soa_run_func(&work, &smod.funcs[fi], fi, kernel_mask, false, &out);
                            sink += out.pmop_count + out.edge_mop_count + out.live_inst_count;
                            if (all_ok && writing_mop && it == 0u)
                            {
                                wf_b2_mop_writer_add_func(&mop_wr, fn, &out);
                            }
                        }
                    }
                    if (all_ok && only_fn != NULL && matched_fns == 0u)
                    {
                        fprintf(stderr, "wf_opt_b2_test: --only-fn '%s' matched no function in '%s'\n", only_fn,
                                dump_path);
                        all_ok = false;
                    }
                    const double ms = (double)(b2_now_ns() - t0) / 1e6 / (double)iters;
                    if (!quiet && all_ok)
                    {
                        printf("[BENCH B2-SoA] k=%u iters=%u avg=%.3fms sink=%lu\n", kernel_mask, iters, ms,
                               (unsigned long)sink);
                    }
                }

                if (writing_mop && all_ok)
                {
                    size_t wbytes = 0u;
                    all_ok = wf_b2_mop_writer_finish(&mop_wr, dump_mop_path, &wbytes);
                    if (!all_ok)
                    {
                        fprintf(stderr, "wf_opt_b2_test: failed to write WFMOP1 '%s'\n", dump_mop_path);
                    }
                    else if (!quiet)
                    {
                        printf("dumped WFMOP1 -> %s (%zu B)\n", dump_mop_path, wbytes);
                    }
                }
                else if (writing_mop)
                {
                    free(mop_wr.buf);
                }
            }

            if (w_ok)
            {
                wf_b2_work_destroy(&work);
            }
            if (va_ok)
            {
                wf_opt_ir_arena_destroy(&v_arena);
            }
            rc = all_ok ? 0 : 1;
        }
    }

    if (smod_inited)
    {
        wf_b2_soa_destroy(&smod);
    }
    if (mod_inited)
    {
        wf_opt_mod_destroy(&mod);
    }
    free(bin_buf);
    return rc;
}
