// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 bake-off verification & corpus harness (#5520, #5523 Opt-2.2):
//   - Part 1: 220/220 c-testsuite single-exec programs (zero fallback, wf_opt_verify + wf_opt_interp == .expected)
//             + standalone op-family tests (atomics, jump tables, by-value aggregates, volatile, computed goto, string escapes).
//   - Part 2: Corpus IR construction, verification & coverage census on sqlite3.c (>=90% + sqlite3VdbeExec + yy_reduce),
//             Lua 5.4.8 (lua33 + luaV_execute), RAD Debugger (raddbg_main.c), and musl 1.2.5.
//   - Also dumps canonical textual IR (--dump-fn) and neutral dumps of the binary IR (--dump-bin) for B1 equivalence & B2.
//   - Loop transform T1's report-only recognizer (#4967 T1.1, compiler/opt/recognize_t1.c): --t1-self-test runs its
//     shape
//     fixtures; --t1-report (with --t1-list for one line a sum) counts strict floating sums in nests over --file/--batch.
//   - --run-b2: --ctest's and --op-families' programs also run as B2's machine operations, which must do what the IR does
//     (#5833, tests/compiler/opt/b2_exec.c).
#define _GNU_SOURCE
#define BUSTER_WF_ENABLE_TRACE 0
#define BUSTER_WF_OPT 1
#define BUSTER_WF_IR_SINK 1
// For b1_run_statement_ends. The engine's code is otherwise the same.
#define BUSTER_WF_OPT_TEST_METRICS 1

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <time.h>
#include <buster/compiler/unit.c>
#include <buster/compiler/opt/ir_text.c>
#include <buster/compiler/opt/interp.c>
#include <buster/compiler/opt/b1_sink.c>
#include <buster/compiler/opt/recognize_t3.c>
#include <buster/compiler/opt/recognize_t1.c>
#include <buster/compiler/cli.c>
#include <buster/compiler/opt/cli.c>
#include "b2_exec.c"

static WfEngine b1_eng;
static WfOptCtx b1_opt;

static int b1_cmp_strptr(const void* a, const void* b)
{
    const char* const sa = *(const char* const*)a;
    const char* const sb = *(const char* const*)b;
    return strcmp(sa, sb);
}

static uint64_t b1_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static const char* b1_refuse_name(uint8_t r)
{
    static const char* const names[WF_B1_REFUSE_COUNT] = {
        "ok",
        "oom",
        "complex_type",
        "vector_op",
        "unsupported_builtin",
        "unsupported_expr",
        "unsupported_stmt",
        "addr_taken_ssa",
        "ssa_finalize",
        "cap_exceeded",
    };
    return r < WF_B1_REFUSE_COUNT ? names[r] : "unknown";
}

static uint8_t b1_level = WF_OPT_O1;

// The target (-march=), by the names that the IR's text form has too: the driver's own option isn't read here.
static uint8_t b1_arch = WF_OPT_ARCH_X86_64;

static WfOptCfg b1_default_opt_cfg(void)
{
    WfOptCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opt_active = true;
    cfg.opt_level = b1_level;
    cfg.arch = b1_arch;
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    cfg.capture_only = true;
    return cfg;
}

static bool b1_log_refusals = false;

static bool b1_skip_finalize = false;

// T3.1 (#4969): report-only census of early-exit scans, one TSV row per natural loop (--t3-report PATH).
static FILE* b1_t3_tsv = NULL;
static WfT3Work b1_t3_work;
static WfT3Census b1_t3_census;
static bool b1_t3_on = false;
static bool b1_t3_failed = false;
static bool b1_t3_expect = false;

static void b1_t3_unit(const WfOptModule* mod, const char* unit)
{
    if (b1_t3_on)
    {
        wf_t3_census_module(mod, &b1_t3_work, &b1_t3_census, b1_t3_tsv, unit);
    }
}


// For b1_run_inlined_constants and b1_run_inlined_scatter: what changes a callee's finished rows before its caller takes them.
typedef struct B1Widen B1Widen;
struct B1Widen
{
    WfB1ModuleCtx* mc;
    bool (*change)(WfOptModule* mod, WfOptFunc* g); // whether it could, or NULL to leave them as they are, for a control
    uint32_t turns; // how many callees came so far
    bool changed;
};
static B1Widen* b1_widen; // NULL but for those tests' units

// Lowers a callee. When the second one's turn comes, the first has its rows, which change.
static void b1_widen_callee(void* data, const uint32_t* fns, uint32_t at_fn)
{
    B1Widen* const w = (B1Widen*)data;
    WfInline* const inl = &w->mc->inl;
    WfInlFn* f = NULL;
    w->turns += 1u;
    for (uint32_t k = 0u; k < w->mc->eng->opt->store.fn_count && w->change != NULL && w->turns == 2u; k += 1u)
    {
        f = inl->fns[k].state == WF_INL_TAKEN ? &inl->fns[k] : f;
    }
    if (f != NULL)
    {
        WfOptFunc* const g = &w->mc->mod->funcs[f->func];
        w->changed = w->change(w->mc->mod, g);
        f->list_count = 0u; // from which its vectors would be made again
        wf_inl_note_rows(w->mc, f, g); // the inliner's notes are about the rows that G had
    }
    wf_inl_lower(w->mc, fns[at_fn]);
}

// Six constants of 16 bytes, K's words 10 * K + 1 and + 2, become the first pieces of constants of 64, 64, 32, 32, 64 and 16 bytes, and the
// words go on in the others.
static bool b1_widen_constants(WfOptModule* mod, WfOptFunc* g)
{
    static const uint8_t types[6] = { WF_IR_TY_V512, WF_IR_TY_V512, WF_IR_TY_V256, WF_IR_TY_V256, WF_IR_TY_V512, WF_IR_TY_V128 };
    static const uint8_t pieces[6] = { 4u, 2u, 2u, 1u, 1u, 1u };
    enum
    {
        ALL = 11,
    };
    WfOptConst128* const pool = (WfOptConst128*)wf_opt_ir_arena_alloc(&mod->arena, ALL * sizeof(WfOptConst128), 64u);
    bool changed = false;
    if (pool != NULL)
    {
        const WfOptConst128* const was = g->const_pool;
        uint32_t at = 0u;
        for (uint32_t i = 0u; i < g->inst_count; i += 1u)
        {
            const uint32_t k = g->insts[i].op == WF_IR_OP_FCONST ? (uint32_t)(was[wf_ir_aux_lo(g->aux[i].imm_u64)].lo / 10u) : 6u;
            if (k < 6u && at + pieces[k] <= ALL)
            {
                g->insts[i].ty = types[k];
                g->aux[i].imm_u64 = wf_ir_aux_pack(at, types[k] == WF_IR_TY_V128 ? 0u : pieces[k]);
                for (uint32_t p = 0u; p < pieces[k]; p += 1u)
                {
                    pool[at + p] = (WfOptConst128){ .lo = 10u * k + 2u * p + 1u, .hi = 10u * k + 2u * p + 2u };
                }
                at += pieces[k];
            }
        }
        g->const_pool = pool;
        g->const_pool_count = at;
        changed = at == ALL;
    }
    return changed;
}

// The constant 101, 102 becomes eight indexes; the integer that comes of a byte that's extended, a mask; the load by the first parameter, a
// gather; and the stores of that integer and by the second parameter, the two rows of a scatter of what the gather loads.
static bool b1_widen_accesses(WfOptModule* mod, WfOptFunc* g)
{
    static const uint64_t indexes[8] = { 3u, 1u, 4u, 7u, 0u, 6u, 2u, 5u };
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    WfOptConst128* const pool = (WfOptConst128*)wf_opt_ir_arena_alloc(&mod->arena, 4u * sizeof(WfOptConst128), 64u);
    uint32_t index = none;
    uint32_t mask = none;
    uint32_t loaded = none;
    uint32_t stores = 0u;
    for (uint32_t i = 0u; i < g->inst_count && pool != NULL; i += 1u)
    {
        WfOptInst* const in = &g->insts[i];
        WfOptInstAux* const ax = &g->aux[i];
        const uint8_t op = in->op;
        if (op == WF_IR_OP_FCONST && g->const_pool[wf_ir_aux_lo(ax->imm_u64)].lo == 101u)
        {
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                pool[k] = (WfOptConst128){ .lo = indexes[2u * k], .hi = indexes[2u * k + 1u] };
            }
            g->const_pool = pool;
            g->const_pool_count = 4u;
            in->ty = WF_IR_TY_V512;
            ax->imm_u64 = wf_ir_aux_pack(0u, 4u);
            index = i;
        }
        else if (op == WF_IR_OP_SEXT)
        {
            *in = (WfOptInst){ .op = WF_IR_OP_VEC_UN, .ty = WF_IR_TY_K8, .op0 = in->op0, .op1 = none, .op2 = none };
            *ax = (WfOptInstAux){ .imm_u64 = wf_ir_vec_pack(WF_VEC_KFROM, 0u) };
            mask = i;
        }
        else if (op == WF_IR_OP_LOAD && in->ty == WF_IR_TY_V128)
        {
            *in = (WfOptInst){ .op = WF_IR_OP_VEC_GATHER, .ty = WF_IR_TY_V512, .op0 = in->op0, .op1 = index, .op2 = mask };
            *ax = (WfOptInstAux){ .imm_u64 = wf_ir_vec_pack(WF_VEC_GATHERQQ, 3u) };
            loaded = i;
        }
        else if (op == WF_IR_OP_STORE && mask != none && in->op1 == mask)
        {
            *in = (WfOptInst){ .op = WF_IR_OP_VEC_MASK, .ty = WF_IR_TY_VOID, .op0 = mask, .op1 = none, .op2 = none };
            *ax = (WfOptInstAux){ .imm_u64 = 0u };
            stores += 1u;
        }
        else if (op == WF_IR_OP_STORE && loaded != none && in->op1 == loaded)
        {
            *in = (WfOptInst){ .op = WF_IR_OP_VEC_SCATTER, .ty = WF_IR_TY_VOID, .op0 = in->op0, .op1 = index, .op2 = loaded };
            *ax = (WfOptInstAux){ .imm_u64 = wf_ir_vec_pack(WF_VEC_SCATTERQQ, 3u) };
            stores += 1u;
        }
    }
    return index != none && mask != none && loaded != none && stores == 2u;
}

// wf_b1_sink_build_unit_ex with b1_widen_callee for a check.
static bool b1_build_widened(WfEngine* eng, WfOptModule* mod, WfOptSsaBuilder* ssa, WfB1Stats* out_stats)
{
    WfB1ModuleCtx mc;
    bool ok = false;
    if (eng->opt != NULL && wf_b1_mod_ctx_init(&mc, eng, mod, ssa))
    {
        mc.log_refusals = b1_log_refusals;
        b1_widen->mc = &mc;
        if (wf_b1_import_unit_globals(&mc) && wf_inl_begin(&mc) && mc.inl.fns != NULL)
        {
            for (uint32_t fi = 0u; fi < eng->opt->store.fn_count; fi += 1u)
            {
                if ((eng->opt->store.fns[fi].flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) == 0u)
                {
                    wf_b1_enqueue_fn_desc(&mc, fi);
                }
            }
            while (mc.fn_work_head < mc.fn_work_tail)
            {
                const uint32_t fi = mc.fn_worklist[mc.fn_work_head++];
                wf_inl_prepare(&mc, fi, b1_widen_callee, b1_widen);
            }
            ok = true;
        }
        *out_stats = mc.stats;
        wf_b1_mod_ctx_destroy(&mc);
    }
    return ok;
}

static bool b1_build_unit(WfEngine* eng, WfOptModule* mod, WfOptSsaBuilder* ssa, WfB1Stats* out_stats)
{
    return b1_widen != NULL ? b1_build_widened(eng, mod, ssa, out_stats) : wf_b1_sink_build_unit_ex(eng, mod, ssa, out_stats, b1_log_refusals, b1_skip_finalize);
}

static bool b1_read_whole_file(const char* path, char** out_buf, size_t* out_len)
{
    bool ok = false;
    *out_buf = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                char* const buf = (char*)malloc((size_t)sz + 1u);
                if (buf != NULL)
                {
                    const size_t rd = sz > 0 ? fread(buf, 1u, (size_t)sz, fp) : 0u;
                    if (rd == (size_t)sz)
                    {
                        buf[sz] = '\0';
                        *out_buf = buf;
                        *out_len = (size_t)sz;
                        ok = true;
                    }
                    else
                    {
                        free(buf);
                    }
                }
            }
        }
        fclose(fp);
    }
    return ok;
}

// --t3-expect: every `// t3: FN ORDINAL VERDICT FORM` line of the source must match the census row of that loop, and
// every census row must have such a line (src/samples/compiler/opt/t3/scans.c).
static bool b1_t3_check_expectations(const char* src_path, FILE* tsv)
{
    char* src = NULL;
    size_t src_len = 0u;
    uint32_t expected = 0u;
    uint32_t matched = 0u;
    uint32_t rows = 0u;
    bool ok = b1_read_whole_file(src_path, &src, &src_len);
    char line[1024];
    rewind(tsv);
    while (ok && fgets(line, (int)sizeof(line), tsv) != NULL)
    {
        char unit[512];
        char fn[128];
        unsigned ordinal = 0u;
        unsigned header = 0u;
        unsigned blocks = 0u;
        char verdict[32];
        char form[32];
        if (sscanf(line, "%511[^\t]\t%127[^\t]\t%u\t%u\t%u\t%31[^\t]\t%31[^\t]", unit, fn, &ordinal, &header, &blocks,
                   verdict, form) != 7)
        {
            continue;
        }
        rows += 1u;
        char want[256];
        snprintf(want, sizeof(want), "// t3: %s %u %s %s\n", fn, ordinal, verdict, form);
        if (strstr(src, want) != NULL)
        {
            matched += 1u;
        }
        else
        {
            fprintf(stderr, "  [t3 expect] FAIL: %s loop %u is `%s %s`, which no `// t3:` line names\n", fn, ordinal, verdict, form);
        }
    }
    for (const char* at = src != NULL ? strstr(src, "// t3: ") : NULL; at != NULL; at = strstr(at + 1, "// t3: "))
    {
        expected += 1u;
    }
    ok = ok && rows == expected && matched == rows;
    printf("  [t3 expect] %s: %u/%u loops match, %u expectations\n", ok ? "PASS" : "FAIL", matched, rows, expected);
    free(src);
    return ok;
}

static bool b1_write_whole_file(const char* path, const void* data, size_t len)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        const size_t wr = len > 0u ? fwrite(data, 1u, len, fp) : 0u;
        ok = (wr == len);
        fclose(fp);
    }
    return ok;
}

static bool b1_find_func_by_name(const WfOptModule* mod, const char* name, uint32_t* out_fi)
{
    bool found = false;
    const size_t nlen = strlen(name);
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        const WfOptSymbol* const sym = &mod->syms[mod->funcs[fi].sym_id];
        if (sym->name_len == nlen && memcmp(mod->str_pool + sym->name_off, name, nlen) == 0)
        {
            if (out_fi != NULL)
            {
                *out_fi = fi;
            }
            found = true;
            break;
        }
    }
    return found;
}

// Every program must do in B2's machine operations what it does in the IR (#5833).
typedef struct B1B2Tally B1B2Tally;
struct B1B2Tally
{
    uint32_t matched;
    uint32_t stopped; // refused by the IR interpreter first
    uint64_t steps;
    uint64_t ir_ns;
    uint64_t machine_ns;
};

static bool b1_run_b2 = false;
static B1B2Tally b1_b2_tally;

// Runs main as IR and as B2's machine operations, and leaves the IR's result in OUT_RES. False, after saying why, when
// the operations do something else.
static bool b1_run_both(const WfOptModule* mod, const char* name, const WfInterpVal* args, uint32_t argc, WfOptInterpResult* out_res)
{
    B2xPair* const pair = (B2xPair*)malloc(sizeof(B2xPair));
    B2xCode code;
    const bool compiled = b2x_compile(&code, mod);
    bool ok = pair != NULL && code.outs != NULL;
    if (ok)
    {
        b2x_open(pair, mod, &code, BUSTER_WF_INTERP_VA_OBJ_BASE, UINT64_C(1000000000));
        const enum B2xVerdict v = b2x_run_program(pair, wf_opt_mod_find_sym(mod, "main", 4u), args, argc);
        ok = v == B2X_IR_STOPPED || (compiled && v == B2X_MATCH);
        if (!ok)
        {
            fprintf(stderr, "  FAIL [%s]: as B2's machine operations it %s%s: %s\n", name, compiled ? "" : "has a function that is not compiled, and ", b2x_verdict_names[v], pair->why);
        }
        b1_b2_tally.matched += v == B2X_MATCH ? 1u : 0u;
        b1_b2_tally.stopped += v == B2X_IR_STOPPED ? 1u : 0u;
        b1_b2_tally.steps += pair->machine_res.steps;
        b1_b2_tally.ir_ns += pair->ir_ns;
        b1_b2_tally.machine_ns += pair->machine_ns;
        *out_res = pair->ir_res;
        memset(&pair->ir_res, 0, sizeof(pair->ir_res));
        b2x_close(pair);
    }
    else
    {
        fprintf(stderr, "  FAIL [%s]: out of memory for its machine operations\n", name);
    }
    b2x_free(&code);
    free(pair);
    return ok;
}

static void b1_print_b2(const char* what)
{
    if (b1_run_b2)
    {
        printf("%s as B2's machine operations: %u match the IR, %u stopped in the IR (%llu operations, %.0f ms beside the IR's %.0f ms)\n", what,
               b1_b2_tally.matched, b1_b2_tally.stopped, (unsigned long long)b1_b2_tally.steps, (double)b1_b2_tally.machine_ns / 1e6, (double)b1_b2_tally.ir_ns / 1e6);
        memset(&b1_b2_tally, 0, sizeof(b1_b2_tally));
    }
}

// NAME is the program's, for --run-b2's messages.
static bool b1_run_interp_main(const WfOptModule* mod, const char* name, WfOptInterpResult* out_res)
{
    bool ok = false;
    memset(out_res, 0, sizeof(*out_res));
    uint32_t main_fi = UINT32_MAX;
    if (b1_find_func_by_name(mod, "main", &main_fi))
    {
        WfInterpVal args[2];
        memset(args, 0, sizeof(args));
        uint32_t argc = 0u;
        const uint32_t np = mod->funcs[main_fi].param_count;
        if (np >= 1u)
        {
            args[0].ty = WF_IR_TY_I32;
            args[0].v.u64 = 1u;
            argc = 1u;
        }
        if (np >= 2u)
        {
            args[1].ty = WF_IR_TY_PTR;
            args[1].v.u64 = 0u;
            argc = 2u;
        }
        if (b1_run_b2)
        {
            const bool same = b1_run_both(mod, name, args, argc, out_res);
            ok = same && out_res->ok;
            if (!same && out_res->ok)
            {
                snprintf(out_res->msg, sizeof(out_res->msg), "its machine operations do something else");
            }
        }
        else
        {
            ok = wf_opt_interp_run(mod, "main", args, argc, UINT64_C(1000000000), out_res);
        }
    }
    else
    {
        snprintf(out_res->msg, sizeof(out_res->msg), "main function not found in WfOptModule");
    }
    return ok;
}

static bool b1_no_verify = false;
static bool b1_fe_only = false;
static bool b1_eng_inited = false;
static bool b1_close_hdr_fds = false;

static bool b1_compile_and_build_mem(const char* name, const char* src, WfOptModule* mod, WfOptSsaBuilder* ssa,
                                     WfB1Stats* out_stats)
{
    bool ok = false;
    if (b1_eng_inited)
    {
        wf_engine_destroy(&b1_eng);
        memset(&b1_eng, 0, sizeof(b1_eng));
        b1_eng_inited = false;
    }
    const WfOptCfg cfg = b1_default_opt_cfg();
    if (wf_engine_init_ex(&b1_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) &&
        wf_opt_init_cold(&b1_eng, &b1_opt, &cfg))
    {
        b1_eng_inited = true;
        b1_eng.hdr_fd_checked = true;
        b1_eng.hdr_fd_keep = 0u;
        const size_t slen = strlen(src);
        if (wf_load_source_buf_into_slab(&b1_eng, name, (const uint8_t*)src, (uint64_t)slen) &&
            wf_compile_memory(&b1_eng, false))
        {
            const uint32_t saved_reloc_count = b1_eng.data_reloc_count;
            const uint32_t saved_reloc_max_off = b1_eng.data_reloc_max_off;
            WfObjReloc* const saved_relocs = saved_reloc_count != 0u
                                                 ? (WfObjReloc*)malloc((size_t)saved_reloc_count * sizeof(WfObjReloc))
                                                 : NULL;
            if (saved_reloc_count == 0u || saved_relocs != NULL)
            {
                if (saved_reloc_count != 0u)
                {
                    memcpy(saved_relocs, b1_eng.data_relocs, (size_t)saved_reloc_count * sizeof(WfObjReloc));
                }
                ok = b1_build_unit(&b1_eng, mod, ssa, out_stats);
                if (ok && (b1_eng.data_reloc_count != saved_reloc_count ||
                           b1_eng.data_reloc_max_off != saved_reloc_max_off ||
                           (saved_reloc_count != 0u &&
                            memcmp(saved_relocs, b1_eng.data_relocs,
                                   (size_t)saved_reloc_count * sizeof(WfObjReloc)) != 0)))
                {
                    fprintf(stderr, "FAIL [%s]: B1 changed existing .data relocations\n", name);
                    ok = false;
                }
            }
            else
            {
                fprintf(stderr, "FAIL [%s]: cannot snapshot existing .data relocations\n", name);
            }
            free(saved_relocs);
        }
    }
    return ok;
}

static bool b1_compile_and_build_file(const char* path, char* const* extra_args, uint32_t extra_argc,
                                      bool unity_lazy_static, WfOptModule* mod, WfOptSsaBuilder* ssa,
                                      WfB1Stats* out_stats, uint64_t* out_fe_ns, uint64_t* out_b1_ns)
{
    bool ok = false;
    if (b1_eng_inited)
    {
        wf_engine_destroy(&b1_eng);
        memset(&b1_eng, 0, sizeof(b1_eng));
        b1_eng_inited = false;
    }
    const WfOptCfg cfg = b1_default_opt_cfg();

    WfCli cli;
    memset(&cli, 0, sizeof(cli));
    cli.tool = "wf_opt_b1_test";
    char* argv_copy[128];
    uint32_t ac = 0u;
    argv_copy[ac++] = (char*)"wf_opt_b1_test";
    for (uint32_t i = 0u; i < extra_argc && ac + 2u < 128u; i += 1u)
    {
        argv_copy[ac++] = extra_args[i];
    }
    argv_copy[ac++] = (char*)path;
    argv_copy[ac] = NULL;
    cli.in_files = argv_copy + 1;
    for (int ai = 1; ai < (int)ac; ai += 1)
    {
        wf_cli_take(&cli, (int)ac, argv_copy, &ai);
    }

    if (cli.error_count == 0u &&
        wf_engine_init_ex(&b1_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) &&
        wf_opt_init_cold(&b1_eng, &b1_opt, &cfg))
    {
        b1_eng_inited = true;
        wf_cli_apply(&cli, &b1_eng);
        b1_eng.lazy_static_fns = unity_lazy_static;
        if (b1_close_hdr_fds)
        {
            b1_eng.hdr_fd_checked = true;
            b1_eng.hdr_fd_keep = 0u;
        }
        const uint64_t t0 = b1_now_ns();
        const bool fe_ok = wf_read_source_into_slab(&b1_eng, path) && wf_compile_memory(&b1_eng, false);
        const uint64_t t1 = b1_now_ns();
        if (fe_ok)
        {
            ok = b1_fe_only ? true : b1_build_unit(&b1_eng, mod, ssa, out_stats);
        }
        const uint64_t t2 = b1_now_ns();
        if (out_fe_ns != NULL)
        {
            *out_fe_ns = t1 - t0;
        }
        if (out_b1_ns != NULL)
        {
            *out_b1_ns = t2 - t1;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Suite 1: Standalone Operation-Family Tests (Mandatory Families for Hard Fns)
// ---------------------------------------------------------------------------

typedef struct B1OpFamCase B1OpFamCase;
struct B1OpFamCase
{
    const char* name;
    const char* src;
    int32_t expect_exit;
    const char* expect_out;
};

static bool b1_wide_func_name_rodata_ok(const WfOptModule* mod)
{
    static const uint8_t wide[] = {'w', 0, 0, 0, 'i', 0, 0, 0, 'd', 0, 0, 0, 'e', 0, 0, 0, 0, 0, 0, 0};
    uint32_t wide_sym = BUSTER_WF_IR_SYM_NONE;
    bool ok = false;
    for (uint32_t si = 0u; si < mod->sym_count && wide_sym == BUSTER_WF_IR_SYM_NONE; si += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[si];
        if (s->kind == WF_IR_SYM_GLOBAL_RODATA && s->data_size == (uint32_t)sizeof(wide) &&
            s->data_off != UINT32_MAX && s->data_off + s->data_size <= mod->data_used &&
            memcmp(mod->data_pool + s->data_off, wide, sizeof(wide)) == 0)
        {
            wide_sym = si;
            ok = s->align >= 4u;
        }
    }
    for (uint32_t si = 0u; si < mod->sym_count && ok; si += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[si];
        for (uint32_t ri = 0u; ri < s->reloc_count; ri += 1u)
        {
            const WfOptGlobalReloc* const r = &mod->relocs[s->reloc_off + ri];
            if (r->target_sym == wide_sym && (r->addend % 4) != 0)
            {
                ok = false;
            }
        }
    }
    return ok;
}

static bool b1_predicate_values(const WfOptModule* mod)
{
    bool ok = true;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        const char* const fnm = mod->str_pool + mod->syms[fn->sym_id].name_off;
        uint32_t compares = 0u;
        uint32_t flips = 0u;
        uint32_t repeats = 0u;
        bool after_call = false;
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            const uint8_t op = fn->insts[i].op;
            compares += (uint32_t)(op == WF_IR_OP_ICMP);
            flips += (uint32_t)(op == WF_IR_OP_XOR);
            after_call = after_call || op == WF_IR_OP_CALL;
            repeats += (uint32_t)(after_call && op == WF_IR_OP_ICMP && wf_ir_aux_lo(fn->aux[i].imm_u64) > WF_IR_ICMP_NE);
        }
        if ((strcmp(fnm, "branch") == 0 && compares != 1u) || (strcmp(fnm, "negative") == 0 && flips != 0u) ||
            (strcmp(fnm, "shared") == 0 && repeats != 0u))
        {
            fprintf(stderr, "FAIL [op_families/predicate_values]: %s has %u compares (%u repeated after a call), %u flips\n",
                    fnm, compares, repeats, flips);
            ok = false;
        }
    }
    return ok;
}

// The homes that something may read before any block writes them, a bit for each of up to 64, by the definition.
static uint64_t b1_homes_at_entry(const WfOptFunc* fn)
{
    static uint64_t in[256];
    const uint32_t n = fn->inst_count;
    bool changed = fn->block_count <= 256u && fn->home_count <= 64u;
    memset(in, changed ? 0 : 0xff, sizeof(in));
    while (changed)
    {
        changed = false;
        for (uint32_t bb = fn->block_count; bb > 0u; bb -= 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[bb - 1u];
            uint64_t live = 0u;
            for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
            {
                live |= in[fn->succs[blk->succ_off + s]];
            }
            for (uint32_t w = 0u; w < blk->hw_count; w += 1u)
            {
                live &= ~(UINT64_C(1) << fn->home_writes[blk->hw_off + w].home);
            }
            // A block reads the values that it starts with, for its writes too.
            for (uint32_t w = 0u; w < blk->hw_count; w += 1u)
            {
                const uint32_t val = fn->home_writes[blk->hw_off + w].val;
                live |= val - n < fn->home_count ? UINT64_C(1) << (val - n) : 0u;
            }
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
            {
                const uint32_t ops[3] = { fn->insts[i].op0, fn->insts[i].op1, fn->insts[i].op2 };
                for (uint32_t k = 0u; k < 3u; k += 1u)
                {
                    live |= ops[k] - n < fn->home_count ? UINT64_C(1) << (ops[k] - n) : 0u;
                }
                const bool call = fn->insts[i].op == WF_IR_OP_CALL || fn->insts[i].op == WF_IR_OP_CALL_IND;
                for (uint32_t k = 0u; k < (call ? wf_ir_aux_hi(fn->aux[i].imm_u64) : 0u); k += 1u)
                {
                    const uint32_t arg = fn->call_args[wf_ir_aux_lo(fn->aux[i].imm_u64) + k];
                    live |= arg - n < fn->home_count ? UINT64_C(1) << (arg - n) : 0u;
                }
            }
            changed = changed || live != in[bb - 1u];
            in[bb - 1u] = live;
        }
    }
    return in[0];
}

// A condition branches where its operands are: once for each that isn't constant, and it joins nothing. So no variable that a condition sets
// on each way to its use looks as if it had a value before.
static bool b1_tested_joins(const WfOptModule* mod)
{
    static const struct
    {
        const char* name;
        uint32_t joins;
        uint32_t branches;
    } want[] = {
        { "arms", 0u, 1u },
        { "other_arms", 0u, 1u },
        { "second", 1u, 2u }, // the join is the function's value
        { "first", 0u, 2u },
        { "both", 0u, 3u },
        { "wide", 0u, 2u },
        { "down", 0u, 3u },
        { "tree", 0u, 3u },
        { "nots", 0u, 3u },
        { "mixed", 1u, 5u },
        { "elvis", 0u, 3u },
        { "loops", 0u, 6u },
        { "number", 0u, 5u },
        { "never", 0u, 0u },
        { "value", 2u, 3u },  // one is also assigned,
        { "stores", 2u, 5u }, // and so are these
        { "locals", 2u, 6u },
        { "turned", 0u, 2u },
        { "chain_arm", 1u, 6u },
        { "always", 0u, 3u },
        { "long_lists", 0u, 10u },
        { "cast", 1u, 3u }, // a cast ends it
        { "deep", 0u, 8u }, // eight joins, as many as B1 remembers
        { "deep_ends", 0u, 12u },
        { "deeper", 9u, 11u }, // ten: the innermost is forgotten, so only the outermost goes
        { "after", 3u, 7u }, // two of numbers that aren't constant, and the value
    };
    bool ok = true;
    uint32_t seen = 0u;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        const char* const name = mod->str_pool + mod->syms[fn->sym_id].name_off;
        uint32_t joins = 0u;
        uint32_t branches = 0u;
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            joins += (uint32_t)(fn->insts[i].op == WF_IR_OP_PHI2 || fn->insts[i].op == WF_IR_OP_PHI);
            branches += (uint32_t)(fn->insts[i].op == WF_IR_OP_COND_BR);
        }
        uint32_t lost = 0u; // blocks that nothing leads to, but that lead somewhere
        for (uint32_t bb = 1u; bb < fn->block_count; bb += 1u)
        {
            lost += (uint32_t)(fn->blocks[bb].pred_count == 0u && fn->blocks[bb].succ_count != 0u);
        }
        const uint64_t early = b1_homes_at_entry(fn);
        for (uint32_t w = 0u; w < sizeof(want) / sizeof(want[0]); w += 1u)
        {
            const bool it = strcmp(name, want[w].name) == 0;
            seen += it ? 1u : 0u;
            if (it && (joins != want[w].joins || branches != want[w].branches || early != 0u || lost != 0u))
            {
                fprintf(stderr, "FAIL [op_families/tested_joins]: %s has %u joins (want %u), %u branches (want %u), variables %#llx before any write, %u blocks that nothing leads to\n",
                        name, joins, want[w].joins, branches, want[w].branches, (unsigned long long)early, lost);
                ok = false;
            }
        }
    }
    return ok && seen == sizeof(want) / sizeof(want[0]);
}

// No remainder by one is left in main, not after its calls are inlined either. The two by other numbers aren't 0: B1 writes each as the value less its quotient times
// the number (#7019), so each number is the factor of a product, and no row is a remainder.
static bool b1_remainder_one(const WfOptModule* mod)
{
    uint32_t main_fi = 0u;
    uint32_t others = 0u;
    bool ok = b1_find_func_by_name(mod, "main", &main_fi) && (mod->funcs[main_fi].flags & BUSTER_WF_IR_FN_LEAF) != 0u;
    if (!ok)
    {
        fprintf(stderr, "FAIL [op_families/remainder_one]: expected main with its calls to trim inlined\n");
    }
    else
    {
        const WfOptFunc* const fn = &mod->funcs[main_fi];
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            const WfOptInst* const in = &fn->insts[i];
            const bool rem = in->op == WF_IR_OP_SREM || in->op == WF_IR_OP_UREM;
            const uint64_t by = (rem || in->op == WF_IR_OP_MUL) && in->op1 < fn->inst_count && fn->insts[in->op1].op == WF_IR_OP_ICONST ? fn->aux[in->op1].imm_u64 : 0u;
            others += !rem && (by == 257 || by == UINT64_C(4294967297)) ? 1 : 0;
            if (rem && by != 0)
            {
                fprintf(stderr, "FAIL [op_families/remainder_one]: row %u is a remainder by %llu (%s)\n", i, (unsigned long long)by, in->op == WF_IR_OP_SREM ? "signed" : "unsigned");
                ok = false;
            }
        }
        if (others != 2u)
        {
            fprintf(stderr, "FAIL [op_families/remainder_one]: %u products with 257 and 2^32 + 1, expected 2\n", others);
            ok = false;
        }
    }
    return ok;
}

// Each of the three functions of byte_swaps that swap has one bswap, and no other has one.
static bool b1_byte_swaps(const WfOptModule* mod)
{
    static const char* const names[] = { "swap", "masked", "wide" };
    bool ok = true;
    for (uint32_t f = 0; f < mod->func_count; f += 1)
    {
        const WfOptFunc* const fn = &mod->funcs[f];
        const char* const name = mod->str_pool + mod->syms[fn->sym_id].name_off;
        uint32_t want = 0;
        uint32_t found = 0;
        for (uint32_t k = 0; k < sizeof(names) / sizeof(names[0]); k += 1)
        {
            want += strcmp(name, names[k]) == 0 ? 1 : 0;
        }
        for (uint32_t i = 0; i < fn->inst_count; i += 1)
        {
            found += fn->insts[i].op == WF_IR_OP_X86_UN && wf_ir_aux_lo(fn->aux[i].imm_u64) == WF_X86_BSWAP ? 1 : 0;
        }
        if (found != want)
        {
            fprintf(stderr, "FAIL [op_families/byte_swaps]: %s has %u bswap, expected %u\n", name, found, want);
            ok = false;
        }
    }
    return ok;
}

// Chained constant offsets in C fold into a single constant PTRADD in B1 (#6958).
static bool b1_chained_addr_and_rot2(const WfOptModule* mod)
{
    static const struct
    {
        const char* name;
        uint64_t want_disp;
    } checks[] = {
        { "member", 280u },
        { "sum", 280u },
        { "nested", 288u },
        { "global_read", 280u },
        { "add_member", 280u },
    };
    bool ok = true;
    for (uint32_t c = 0u; c < sizeof(checks) / sizeof(checks[0]) && ok; c += 1u)
    {
        uint32_t fi = 0u;
        if (!b1_find_func_by_name(mod, checks[c].name, &fi))
        {
            fprintf(stderr, "FAIL [op_families/chained_addr_and_rot2]: missing %s\n", checks[c].name);
            ok = false;
        }
        else
        {
            const WfOptFunc* const fn = &mod->funcs[fi];
            uint32_t ptradds = 0u;
            bool saw_disp = false;
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                const WfOptInst* const in = &fn->insts[i];
                if (in->op == WF_IR_OP_PTRADD)
                {
                    ptradds += 1u;
                    if (in->op1 < fn->inst_count && fn->insts[in->op1].op == WF_IR_OP_ICONST &&
                        fn->aux[in->op1].imm_u64 == checks[c].want_disp)
                    {
                        saw_disp = true;
                    }
                }
            }
            if (ptradds != 1u || !saw_disp)
            {
                fprintf(stderr,
                        "FAIL [op_families/chained_addr_and_rot2]: %s had %u ptradds (saw disp %llu = %u)\n",
                        checks[c].name, ptradds, (unsigned long long)checks[c].want_disp, (unsigned)saw_disp);
                ok = false;
            }
        }
    }
    return ok;
}

// A structure with more members than eng->members has places to start with. 4,096 of them have a designator, the first half in order and the rest
// backwards (#6592). The others are 0.
#define BUSTER_B1_RECORD_FIELDS 40000u
#define BUSTER_B1_RECORD_NAMED 4096u
#define BUSTER_B1_RECORD_STEP 9u
static const char* b1_record_source(void)
{
    static char text[1u << 20];
    const size_t cap = sizeof(text);
    size_t n = (size_t)snprintf(text, cap, "struct R {\n");
    for (uint32_t i = 0u; i < BUSTER_B1_RECORD_FIELDS && n < cap; i += 1u)
    {
        n += (size_t)snprintf(text + n, cap - n, "int f%u;\n", i);
    }
    n += n < cap ? (size_t)snprintf(text + n, cap - n, "};\nint main(void)\n{\n    struct R r = {\n") : 0u;
    for (uint32_t i = 0u; i < BUSTER_B1_RECORD_NAMED && n < cap; i += 1u)
    {
        const uint32_t half = BUSTER_B1_RECORD_NAMED / 2u;
        const uint32_t named = i < half ? i : BUSTER_B1_RECORD_NAMED + half - 1u - i;
        n += (size_t)snprintf(text + n, cap - n, ".f%u = %u,\n", named * BUSTER_B1_RECORD_STEP, named * 3u + 1u);
    }
    n += n < cap ? (size_t)snprintf(text + n, cap - n, "    };\n    for (int i = 0; i < %u; ++i)\n    {\n        int a;\n"
                                                      "        __builtin_memcpy(&a, (char*)&r + i * 4, sizeof a);\n"
                                                      "        if (a != (i %% %u == 0 && i < %u ? i / %u * 3 + 1 : 0)) return 1;\n    }\n    return sizeof r != %u;\n}\n",
                                BUSTER_B1_RECORD_FIELDS, BUSTER_B1_RECORD_STEP, BUSTER_B1_RECORD_NAMED * BUSTER_B1_RECORD_STEP, BUSTER_B1_RECORD_STEP, BUSTER_B1_RECORD_FIELDS * 4u)
                 : 0u;
    return n < cap ? text : "";
}

static bool b1_run_op_families(bool dump_ir)
{
    static const B1OpFamCase cases[] = {
        {
            // #6958. Chained constant member/element offsets fold in B1 (respecting variable rebinds across and
            // within blocks), and repeated loads in C rotation idioms preserve exact evaluation and barrier rules.
            "chained_addr_and_rot2",
            "struct S { unsigned t1, t2, W[64], A[8]; };\n"
            "struct N { unsigned pad[2]; struct S s; };\n"
            "struct S g;\n"
            "__attribute__((noinline)) unsigned member(struct S *s) { return s->A[4]; }\n"
            "__attribute__((noinline)) unsigned sum(struct S *s) { return *(s->A + 4); }\n"
            "__attribute__((noinline)) unsigned nested(struct N *n) { return n->s.A[4]; }\n"
            "__attribute__((noinline)) unsigned global_read(void) { return g.A[4]; }\n"
            "__attribute__((noinline)) void add_member(struct S *s, unsigned v) { s->A[4] += v; }\n"
            "__attribute__((noinline)) void init_s(struct S *s, unsigned seed)\n"
            "{\n"
            "    s->t1 = seed + 1u;\n"
            "    s->t2 = seed + 2u;\n"
            "    for (unsigned i = 0u; i < 64u; i += 1u) { s->W[i] = seed * 33u + i * 17u + 3u; }\n"
            "    for (unsigned i = 0u; i < 8u; i += 1u) { s->A[i] = seed * 100u + i * 13u + 7u; }\n"
            "}\n"
            "__attribute__((noinline)) unsigned local_read(unsigned seed)\n"
            "{\n"
            "    struct S l;\n"
            "    init_s(&l, seed);\n"
            "    return l.A[4];\n"
            "}\n"
            "__attribute__((noinline)) unsigned cancel_off(struct S *s)\n"
            "{\n"
            "    unsigned *p = s->A + 4;\n"
            "    return p[-4] + ((s->A + 4) - 4)[0];\n"
            "}\n"
            "__attribute__((noinline)) unsigned rebind_same_bb(struct S *s, struct S *other)\n"
            "{\n"
            "    unsigned *p = s->A;\n"
            "    s = other;\n"
            "    return s->t1 + p[4];\n"
            "}\n"
            "__attribute__((noinline)) unsigned rebind_xbb(struct S *s, struct S *other, int c)\n"
            "{\n"
            "    unsigned *p = s->A;\n"
            "    if (c) { s = other; }\n"
            "    return s->t1 + p[4];\n"
            "}\n"
            "__attribute__((noinline)) unsigned rot2_mem(struct S *s)\n"
            "{\n"
            "    return (s->A[4] >> 6) | (s->A[4] << 26);\n"
            "}\n"
            "__attribute__((noinline)) unsigned rot2_idx(struct S *s, int i)\n"
            "{\n"
            "    return (s->W[(i - 15) & 15] >> 7) | (s->W[(i - 15) & 15] << 25);\n"
            "}\n"
            "__attribute__((noinline)) unsigned short rot2_u16(unsigned short *p)\n"
            "{\n"
            "    return (unsigned short)((p[2] << 5) | (p[2] >> 11));\n"
            "}\n"
            "__attribute__((noinline)) unsigned rot2_vol(volatile unsigned *p)\n"
            "{\n"
            "    return (p[0] >> 6) | (p[0] << 26);\n"
            "}\n"
            "__attribute__((noinline)) unsigned rot2_store_mid(unsigned *a, unsigned y)\n"
            "{\n"
            "    unsigned hi = a[4] >> 6;\n"
            "    a[4] = y;\n"
            "    return hi | (a[4] << 26);\n"
            "}\n"
            "int main(void)\n"
            "{\n"
            "    struct N n;\n"
            "    struct S b;\n"
            "    init_s(&n.s, 10u);\n"
            "    init_s(&b, 20u);\n"
            "    init_s(&g, 30u);\n"
            "    unsigned want_a = 10u * 100u + 4u * 13u + 7u;\n"
            "    unsigned want_g = 30u * 100u + 4u * 13u + 7u;\n"
            "    unsigned want_l = 40u * 100u + 4u * 13u + 7u;\n"
            "    int failed = 0;\n"
            "    failed |= (member(&n.s) != want_a) << 0;\n"
            "    failed |= (sum(&n.s) != want_a) << 1;\n"
            "    failed |= (nested(&n) != want_a) << 2;\n"
            "    failed |= (global_read() != want_g) << 3;\n"
            "    failed |= (local_read(40u) != want_l) << 4;\n"
            "    failed |= (cancel_off(&n.s) != 2u * (10u * 100u + 7u)) << 5;\n"
            "    failed |= (rebind_same_bb(&n.s, &b) != 21u + want_a) << 6;\n"
            "    failed |= (rebind_xbb(&n.s, &b, 1) != 21u + want_a) << 7;\n"
            "    failed |= (rebind_xbb(&n.s, &b, 0) != 11u + want_a) << 8;\n"
            "    add_member(&n.s, 0x12345600u);\n"
            "    unsigned cur = want_a + 0x12345600u;\n"
            "    failed |= (member(&n.s) != cur) << 9;\n"
            "    failed |= (rot2_mem(&n.s) != ((cur >> 6) | (cur << 26))) << 10;\n"
            "    unsigned wv = n.s.W[(19 - 15) & 15];\n"
            "    failed |= (rot2_idx(&n.s, 19) != ((wv >> 7) | (wv << 25))) << 11;\n"
            "    unsigned short sbuf[4] = { 1u, 2u, 0xA53Cu, 4u };\n"
            "    unsigned short srot = (unsigned short)((0xA53Cu << 5) | (0xA53Cu >> 11));\n"
            "    failed |= (rot2_u16(sbuf) != srot) << 12;\n"
            "    volatile unsigned vx = 0xCAFEBABEu;\n"
            "    failed |= (rot2_vol(&vx) != ((0xCAFEBABEu >> 6) | (0xCAFEBABEu << 26))) << 13;\n"
            "    unsigned abuf[8] = { 0u, 0u, 0u, 0u, 0x80000041u, 0u, 0u, 0u };\n"
            "    unsigned want_mid = (0x80000041u >> 6) | (0x00000015u << 26);\n"
            "    failed |= (rot2_store_mid(abuf, 0x00000015u) != want_mid) << 14;\n"
            "    return failed;\n"
            "}\n",
            0,
            "",
        },
        {
            // #5520. A remainder by one is 0 and its first operand still runs: b1_remainder_one looks for what is left. The low bytes
            // of 257 and 2^32 + 1 are one too.
            "remainder_one",
            "typedef unsigned long long U;\n"
            "static inline U trim(U n, U size) { return n - n % size; }\n"
            "int main(void)\n"
            "{\n"
            "    volatile long long low = -9223372036854775807ll - 1;\n"
            "    volatile U high = 18446744073709551615ull;\n"
            "    int failed = (low++ % 1) != 0;\n"
            "    failed |= (low != -9223372036854775807ll) << 1;\n"
            "    failed |= (low % 257 != -128) << 2;\n"
            "    failed |= (trim(high, 1) != 18446744073709551615ull) << 3;\n"
            "    failed |= (trim(high - 1, 4294967297ull) != 18446744069414584318ull) << 4;\n"
            "    return failed;\n"
            "}\n",
            0,
            "",
        },
        {
            // #7032. Three byte swaps that are written out, which b1_byte_swaps looks for, and what isn't one: two bytes in one place, whose numbers together are the
            // right one's, and a part that shifts have emptied long ago, in both directions. The sanitizers watch the match there.
            "byte_swaps",
            "typedef unsigned U;\n"
            "typedef unsigned long L;\n"
            "__attribute__((noinline)) U swap(U x) { return (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24); }\n"
            "__attribute__((noinline)) U masked(U x) { return ((x & 0xff) << 24) | ((x & 0xff00) << 8) | ((x >> 8) & 0xff00) | (x >> 24); }\n"
            "__attribute__((noinline)) L wide(L x)\n"
            "{\n"
            "    return (x >> 56) | ((x >> 40) & 0xff00) | ((x >> 24) & 0xff0000) | ((x >> 8) & 0xff000000) | ((x << 8) & 0xff00000000) |\n"
            "           ((x << 24) & 0xff0000000000) | ((x << 40) & 0xff000000000000) | (x << 56);\n"
            "}\n"
            "__attribute__((noinline)) U apart(U x) { return (x >> 24) | ((x << 8) & 0xffff00) | (x << 24) | (x & 0xff00); }\n"
            "__attribute__((noinline)) L apart_wide(L x)\n"
            "{\n"
            "    return ((x >> 56) | ((x >> 40) & 0xff00) | ((x >> 24) & 0xff0000) | ((x >> 8) & 0xff000000) | ((x << 40) & 0xff0000000000)) |\n"
            "           (((x << 8) & 0xff00000000) | ((x << 32) & 0xff0000000000) | ((x << 40) & 0xff000000000000) | (x << 56));\n"
            "}\n"
            "__attribute__((noinline)) L down(L x, L y) { return (x | y) | (x >> 56 >> 56 >> 56 >> 56 >> 56 >> 56); }\n"
            "__attribute__((noinline)) L up(L x, L y) { return (x | y) | (x << 56 << 56 << 56 << 56 << 56 << 56); }\n"
            "__attribute__((noinline)) U down_half(U x, U y) { return (x | y) | (x >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24 >> 24); }\n"
            "__attribute__((noinline)) U up_half(U x, U y) { return (x << 24 << 24 << 24 << 24 << 24 << 24 << 24 << 24 << 24 << 24 << 24 << 24) | (x | y); }\n"
            "int main(void)\n"
            "{\n"
            "    int failed = swap(0x12345678) != 0x78563412;\n"
            "    failed |= (masked(0x12345678) != 0x78563412) << 1;\n"
            "    failed |= (wide(0x0123456789abcdef) != 0xefcdab8967452301) << 2;\n"
            "    failed |= (apart(1) != 0x01000100) << 3;\n"
            "    failed |= (apart_wide(1) != 0x0100010000000000) << 4;\n"
            "    failed |= (down(0x8000000000000001, 2) != 0x8000000000000003) << 5;\n"
            "    failed |= (up(0x8000000000000001, 2) != 0x8000000000000003) << 6;\n"
            "    failed |= (down_half(0x80000001, 2) != 0x80000003 || up_half(0x80000001, 2) != 0x80000003) << 7;\n"
            "    return failed;\n"
            "}\n",
            0,
            "",
        },
        {
            // #6075. The digit sequence records which operands ran and in which order. The last column needs
            // a value, the other chains only branch. Include a late else and both kinds of loop test.
            "short_edges",
            "#include <stdio.h>\n"
            "int p;\n"
            "int bit(int x, int b) { p = 10 * p + b; return x & b; }\n"
            "int test(int x)\n"
            "{\n"
            "    if (bit(x, 1) && bit(x, 2) && bit(x, 4)) return 9;\n"
            "    else if (bit(x, 8) || bit(x, 4) || bit(x, 2)) return 5;\n"
            "    return 3;\n"
            "}\n"
            "int loops(int x)\n"
            "{\n"
            "    int a = 0, b = 0, c = 0;\n"
            "    while (x > a && a < 4 && ++a < 3) {}\n"
            "    for (; x > b && b < 4 && ++b < 3;) {}\n"
            "    do { ++c; } while (x > c || c < 2 || c == 2);\n"
            "    return 100 * a + 10 * b + c;\n"
            "}\n"
            "int value(int x) { return (x & 1) || (x & 2) || (x & 4) || (x & 8); }\n"
            "int main(void)\n"
            "{\n"
            "    for (int i = 0; i != 16; ++i)\n"
            "    {\n"
            "        p = 0;\n"
            "        int n = test(i);\n"
            "        printf(\"%d/%d/%d/%d \", n, p, loops(i), value(i));\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            0,
            "3/1842/3/0 3/12842/113/1 5/1842/223/1 5/124842/333/1 "
            "5/184/334/1 5/1284/335/1 5/184/336/1 9/124/337/1 "
            "5/18/338/1 5/128/339/1 5/18/340/1 5/1248/341/1 "
            "5/18/342/1 5/128/343/1 5/18/344/1 9/124/345/1 ",
        },
        {
            // #6075. Conditions that are joins of `&&`, `||` and `?:`: b1_tested_joins checks that they only branch. Each answer has the order
            // in which its operands ran, from clang and gcc.
            "tested_joins",
            "#include <stdio.h>\n"
            "int p;\n"
            "int bit(int x, int b) { p = 10 * p + b; return x & b; }\n"
            "#define NUM(x, v, n) ((x) & 1 ? ((n) = (v), 1) : ((x) & 2 ? ((n) = 3 * (v), 1) : 0))\n"
            "int arms(int x) { if (bit(x, 1) ? 1 : 0) return 3; return 4; }\n"
            "int other_arms(int x) { if (bit(x, 1) ? 0 : 1) return 3; else return 4; }\n"
            "int second(int x) { return (bit(x, 1) ? 1 : bit(x, 2) > 0) ? 3 : 4; }\n"
            "int first(int x) { if (bit(x, 1) ? bit(x, 2) : 0) return 3; return 4; }\n"
            "int both(int x) { if (bit(x, 1) ? bit(x, 2) > 0 : bit(x, 4) == 0) return 3; return 4; }\n"
            "int wide(int x) { if (bit(x, 1) ? 5L : bit(x, 2)) return 3; return 4; }\n"
            "int down(int x) { if (bit(x, 1) ? 1 : bit(x, 2) ? 0 : bit(x, 4) ? 1 : 0) return 3; return 4; }\n"
            "int tree(int x) { if (bit(x, 1) ? (bit(x, 2) ? 1 : 0) : (bit(x, 4) ? 0 : 1)) return 3; return 4; }\n"
            "int nots(int x) { if (!(bit(x, 1) && bit(x, 2)) && !!(bit(x, 4) ? 0 : 1)) return 3; return 4; }\n"
            "int mixed(int x) { return ((bit(x, 1) && bit(x, 2)) || (bit(x, 4) && !(bit(x, 8) || bit(x, 1)))) ? 3 : 4; }\n"
            "int elvis(int x) { if ((bit(x, 1) ?: bit(x, 2)) && bit(x, 4)) return 3; return 4; }\n"
            "int loops(int x)\n"
            "{\n"
            "    int a = 0, b = 0, c = 0;\n"
            "    while ((x > a ? ++a < 3 : 0)) {}\n"
            "    for (; (x > b && b < 4) ? 1 : 0; b++) {}\n"
            "    do { ++c; } while (!(x < c || c == 5));\n"
            "    return 100 * a + 10 * b + c;\n"
            "}\n"
            "int number(int x, int y)\n"
            "{\n"
            "    int s = 0;\n"
            "    for (int i = 0; i < 3; i++)\n"
            "    {\n"
            "        int a;\n"
            "        int b;\n"
            "        if (NUM(x + i, i, a) && NUM(y - i, x, b)) s += 5 * a + b;\n"
            "        else s += 100;\n"
            "    }\n"
            "    return s;\n"
            "}\n"
            "int never(int x) { if (!(x >= 0 && x < 99)) __builtin_unreachable(); return x * 2; }\n"
            "int value(int x) { int v = 0; if ((v = bit(x, 1) ? 1 : 0)) v += 2; return v + (bit(x, 2) ? 5 : 6); }\n"
            "int g;\n"
            "int stores(int x)\n"
            "{\n"
            "    int n = 0;\n"
            "    if (!(g = bit(x, 1) ? 1 : 0)) n = 2;\n"
            "    n += 4 * g;\n"
            "    if (bit(x, 2) ? (g = bit(x, 4) ? 1 : 0) : 1) n += 8;\n"
            "    return n + 16 * g;\n"
            "}\n"
            "int locals(int x)\n"
            "{\n"
            "    int n = 0;\n"
            "    int m = 7;\n"
            "    if (bit(x, 1) ? (m = bit(x, 2) ? 1 : 0) : 1) n = 10;\n"
            "    if (!(m = bit(x, 4) ? 0 : m)) n += 20;\n"
            "    if (bit(x, 8) ? 0 : (m = 1)) n += m;\n"
            "    return n + 100 * m;\n"
            "}\n"
            "int turned(int x) { if (bit(x, 1) ? !(bit(x, 2) ? 1 : 0) : (bit(x, 4), 1)) return 3; return 4; }\n"
            "int chain_arm(int x) { if (bit(x, 1) ? (bit(x, 2) && bit(x, 4)) : 0) return 3; return (bit(x, 1) ? !(bit(x, 2) || bit(x, 8)) : 1) ? 4 : 5; }\n"
            "int always(int x) { if (bit(x, 1) && (bit(x, 2) ?: 1) && bit(x, 4)) return 3; return 4; }\n"
            "int long_lists(int x)\n"
            "{\n"
            "    if (bit(x, 8) && ((bit(x, 1) && bit(x, 2) && bit(x, 4))) && x > 1) return 3;\n"
            "    if (bit(x, 8) || (bit(x, 1) || bit(x, 2) || bit(x, 4)) || x < 0) return 4;\n"
            "    return 5;\n"
            "}\n"
            "int cast(int x) { if (bit(x, 1) && (int)(bit(x, 2) && bit(x, 4))) return 3; return 4; }\n"
            "int deep(int x)\n"
            "{\n"
            "    int y = x + 1;\n"
            "    if (bit(x, 1) ? bit(x, 2) ? bit(x, 4) ? bit(x, 8) ? bit(y, 1) ? bit(y, 2) ? bit(y, 4) ? bit(y, 8) ? 1 : 0 : 1 : 0 : 1 : 0 : 1 : 0 : 1) return 3;\n"
            "    return 4;\n"
            "}\n"
            "int deep_ends(int x)\n"
            "{\n"
            "    int y = 15 - x;\n"
            "    if (bit(x | y, 1) ? bit(x | y, 2) ? bit(x | y, 4) ? bit(x | y, 8) ? bit(x, 1) ? bit(x, 2) ? bit(x, 4) ? bit(x, 8) ? 1 : 0 : bit(y, 4) > 0 : bit(y, 8) > 0 : bit(x, 2) > 0 : bit(y, 1) > 0 : 0 : 1 : 0) return 3;\n"
            "    return 4;\n"
            "}\n"
            "int deeper(int x)\n"
            "{\n"
            "    int y = x | 7;\n"
            "    if (bit(y, 1) ? bit(y, 2) ? bit(y, 4) ? bit(y, 1) ? bit(y, 2) ? bit(x, 1) ? bit(x, 2) ? bit(x, 4) ? bit(x, 8) ? bit(y, 8) ? 1 : 0 : 0 : 1 : bit(x, 8) > 0 : bit(x, 4) > 0 : 1 : 0 : 1 : 0 : 1) return 3;\n"
            "    return 4;\n"
            "}\n"
            "int after(int x)\n"
            "{\n"
            "    int n = 0;\n"
            "    if ((bit(x, 1) ? 1 : 0) && (x & 2)) n = 1;\n"
            "    if ((bit(x, 4) && bit(x, 8)) ? x & 1 : x & 2) n += 2;\n"
            "    n += (x & 8 ? bit(x, 1) : bit(x, 2)) ? 4 : 8;\n"
            "    return n;\n"
            "}\n"
            "int main(void)\n"
            "{\n"
            "    int (*const all[])(int) = { arms, other_arms, second, first, both, wide, down, tree, nots, mixed, elvis, loops, never, value, stores, locals, turned, always, long_lists, cast, after, chain_arm, deep, deep_ends, deeper };\n"
            "    for (int i = 0; i != 16; ++i)\n"
            "    {\n"
            "        int n = number(i, 15 - i);\n"
            "        printf(\"%d\", n);\n"
            "        for (int k = 0; k != 25; ++k)\n"
            "        {\n"
            "            p = 0;\n"
            "            n = all[k](i);\n"
            "            printf(\" %d/%d\", n, p);\n"
            "        }\n"
            "        printf(\"\\n\");\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            0,
            "135 4/1 3/1 4/12 4/1 3/14 4/12 4/124 3/14 3/14 4/14 4/12 1/0 0/0 6/12 10/12 111/148 3/14 4/1 5/88124 4/1 8/142 4/11 3/1 4/124812 4/1241214\n"
            "119 3/1 4/1 3/1 4/12 4/12 3/1 3/1 4/12 3/124 4/124 4/14 112/0 2/0 9/12 28/12 121/1248 3/12 4/124 4/881 4/12 8/142 4/12128 4/12 3/1248128 4/12412128\n"
            "202 4/1 3/1 3/12 4/1 3/14 3/12 4/12 3/14 3/14 4/14 4/124 223/0 4/0 5/12 2/124 111/148 3/14 4/1 4/8812 4/1 6/142 4/11 3/1 3/124812 4/1241214\n"
            "219 3/1 4/1 3/1 3/12 3/12 3/1 3/1 3/12 4/12 3/12 4/14 334/0 6/0 8/12 4/124 111/1248 4/12 4/124 4/881 4/124 7/142 5/12412 3/124 3/12481244 3/12412124\n"
            "151 4/1 3/1 4/12 4/1 4/14 4/12 3/124 4/14 4/14 3/1481 4/12 345/0 8/0 6/12 10/12 131/148 3/14 4/1 4/88124 4/1 8/1482 4/11 3/1 4/124812 3/1241214\n"
            "135 3/1 4/1 3/1 4/12 4/12 3/1 3/1 4/12 4/124 4/12481 3/14 345/0 10/0 9/12 28/12 121/1248 3/12 3/124 4/881 4/12 8/1482 4/12128 4/12 3/1248128 4/12412128\n"
            "206 4/1 3/1 3/12 4/1 4/14 3/12 4/12 4/14 4/14 3/1481 3/124 345/0 12/0 5/12 26/124 131/148 3/14 4/1 4/8812 4/1 6/1482 4/11 3/1 3/124812 3/1241214\n"
            "231 3/1 4/1 3/1 3/12 3/12 3/1 3/1 3/12 4/12 3/12 3/14 345/0 14/0 8/12 28/124 131/1248 4/12 3/124 4/881 3/124 7/1482 3/124 4/1248 4/12481248 4/124121248\n"
            "167 4/1 3/1 4/12 4/1 3/14 4/12 4/124 3/14 3/14 4/14 4/12 345/0 16/0 6/12 10/12 710/148 3/14 4/1 4/818 4/1 8/141 4/11 3/1 4/124812 4/1241214\n"
            "151 3/1 4/1 3/1 4/12 4/12 3/1 3/1 4/12 3/124 4/124 4/14 345/0 18/0 9/12 28/12 20/1248 3/12 4/124 4/8128 4/12 4/141 5/12128 4/12 4/1248128 3/12412128\n"
            "210 4/1 3/1 3/12 4/1 3/14 3/12 4/12 3/14 3/14 4/14 4/124 345/0 20/0 5/12 2/124 710/148 3/14 4/1 4/818 4/1 10/141 4/11 3/1 3/124812 4/1241214\n"
            "243 3/1 4/1 3/1 3/12 3/12 3/1 3/1 3/12 4/12 3/12 4/14 345/0 22/0 8/12 4/124 110/1248 4/12 4/124 4/81248 4/124 7/141 5/12412 3/124 3/12481244 3/12412124\n"
            "183 4/1 3/1 4/12 4/1 4/14 4/12 3/124 4/14 4/14 4/148 4/12 345/0 24/0 6/12 10/12 30/148 3/14 4/1 4/818 4/1 8/1481 4/11 3/1 4/124812 3/1241214\n"
            "167 3/1 4/1 3/1 4/12 4/12 3/1 3/1 4/12 4/124 4/1248 3/14 345/0 26/0 9/12 28/12 20/1248 3/12 3/124 4/8128 4/12 6/1481 5/12128 4/12 4/1248128 3/12412128\n"
            "214 4/1 3/1 3/12 4/1 4/14 3/12 4/12 4/14 4/14 4/148 3/124 345/0 28/0 5/12 26/124 30/148 3/14 4/1 4/818 4/1 8/1481 4/11 3/1 3/124812 3/1241214\n"
            "255 3/1 4/1 3/1 3/12 3/12 3/1 3/1 3/12 4/12 3/12 3/14 345/0 30/0 8/12 28/124 30/1248 4/12 3/124 3/8124 3/124 7/1481 3/124 3/12481 3/12481248 3/1241212488\n",
        },
        {
            // #6075. Joins that stay, between ones that are taken back. B1 lists the blocks of up to 64, and those that are gone leave the
            // list. Whoever is missing there, or is there twice, has its two values exchanged. The last function's join gets the number of one that is gone.
            "many_joins",
            "#include <stdio.h>\n"
            "#define KEEP(k) l = l * 3 + (x & (k) ? y & (k) ? a + 1 : b - 2 : b * 7 - l);\n"
            "#define DROP(k) if ((x & (k) ? y & 1 : 0) || (y & (k) ? 0 : x > 3)) l += k;\n"
            "#define PAIR(k) KEEP(k) DROP(k)\n"
            "#define TEN(k) PAIR(k) PAIR(k + 1) PAIR(k + 2) PAIR(k + 3) PAIR(k + 4) PAIR(k + 5) PAIR(k + 6) PAIR(k + 7) PAIR(k + 8) PAIR(k + 9)\n"
            "#define THIRTY TEN(1) TEN(2) TEN(3)\n"
            "#define ONE(k) l ^= x & (k) ? a - l : b;\n"
            "typedef unsigned long U;\n"
            "U joins62(U l, U x, U y, U a, U b) { THIRTY PAIR(5) return l; }\n"
            "U joins63(U l, U x, U y, U a, U b) { THIRTY ONE(1) PAIR(5) return l; }\n"
            "U joins64(U l, U x, U y, U a, U b) { THIRTY PAIR(5) PAIR(6) return l; }\n"
            "U joins65(U l, U x, U y, U a, U b) { THIRTY ONE(1) PAIR(5) PAIR(6) return l; }\n"
            "U joins70(U l, U x, U y, U a, U b) { THIRTY PAIR(5) PAIR(6) PAIR(7) PAIR(9) PAIR(3) return l; }\n"
            "U reused(U l, U x, U y, U a, U b)\n"
            "{\n"
            "    do l++; while (l < 9 && ((a > 7 ? 0 : x & 2) ? 0 : (a < b ? y > 3 : 0)));\n"
            "    return l * 3 + (y > b || (x & 1 && a > 5));\n"
            "}\n"
            "int main(void)\n"
            "{\n"
            "    U (*const all[])(U, U, U, U, U) = { joins62, joins63, joins64, joins65, joins70, reused };\n"
            "    for (int k = 0; k != 6; ++k)\n"
            "    {\n"
            "        U sum = 0;\n"
            "        for (U i = 0; i != 16; ++i) sum = sum * 31 + all[k](i, i, i * 5 & 15, i + 3, i * 11);\n"
            "        printf(\"%lx\\n\", sum);\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            0,
            "2dff2235d9c758c4\n"
            "21a9f9b648a2cf2\n"
            "aadecc66d99a3d3e\n"
            "ecbd1f27fd942011\n"
            "a5840d7d65f827f9\n"
            "969585c61a87992b\n",
        },
        {
            // Old-style float parameters arrive as promoted doubles (#5882): in registers, address taken, unnamed by the
            // body, beside other types, and past the eighth floating argument.
            "kr_float_params",
            "#include <stdio.h>\n"
            "float half(x) float x; { return x / 2; }\n"
            "float addr(x, c) float x; int c; { float* p = &x; *p += c; return x; }\n"
            "int skip(x, k) float x; int k; { return k; }\n"
            "double many(a, b, c, d, e, f, g, h, i, k, j) float a, b, c, d, e, f, g, h, i, j; int k;\n"
            "{ return a + b + c + d + e + f + g + h + i * 2 + j * 3 + k; }\n"
            "int main(void) {\n"
            "    float three = 3.0, x = 1.5;\n"
            "    printf(\"%g %g %d %g\\n\", half(three), addr(x, 2), skip(x, 7),\n"
            "           many(x, x + 1, x + 2, x + 3, x + 4, x + 5, x + 6, x + 7, x + 8, 100, three));\n"
            "    return 0;\n"
            "}\n",
            0,
            "1.5 3.5 7 168\n",
        },
        {
            // #6075. Six comparisons and their complements, both orders for unordered operands, an
            // integer retest and two uses of a result before and after a call. Answers from clang and gcc.
            "predicate_values",
            "#include <stdio.h>\n"
            "int positive(double x, double y)\n"
            "{\n"
            "    return (x == y) + 2*(x != y) + 4*(x < y) + 8*(x <= y) + 16*(x > y) + 32*(x >= y);\n"
            "}\n"
            "int negative(double x, double y)\n"
            "{\n"
            "    return !(x == y) + 2*!(x != y) + 4*!(x < y) + 8*!(x <= y) + 16*!(x > y) + 32*!(x >= y);\n"
            "}\n"
            "int branch(int x) { int b = x > 5; if (b) return x; return 2; }\n"
            "int step(int x) { return 10 - x; }\n"
            "int shared(int x) { int b = x > 5; x = step(x); return (x + b) * 11 + !b; }\n"
            "int again(int x) { int b = x > 5; int a = !b; return 10*b + a; }\n"
            "int main(void)\n"
            "{\n"
            "    unsigned long long bits = 0x7ff8000000000001ULL;\n"
            "    double nan;\n"
            "    __builtin_memcpy(&nan, &bits, sizeof nan);\n"
            "    double v[4] = { 4.0, 5.0, 6.0, nan };\n"
            "    for (int i = 0; i != 4; ++i)\n"
            "    {\n"
            "        printf(\"%d/%d/%d \", positive(v[i], 5.0), negative(v[i], 5.0), negative(5.0, v[i]));\n"
            "    }\n"
            "    printf(\"%d %d %d %d %d %d\", branch(3), branch(7), shared(3), shared(7), again(3), again(7));\n"
            "    return 0;\n"
            "}\n",
            0,
            "14/49/13 41/22/22 50/13/49 2/61/61 2 7 78 44 1 10",
        },
        {
            // Old-style char, short and _Bool parameters arrive as the promoted int (#5926): arguments out of the declared
            // type's range, address taken, unnamed by the body, beside other types, and past the sixth integer argument;
            // called directly, before the definition and through pointers. A _Bool parameter is converted, not truncated:
            // 2 and 256 are 1 (C17 6.9.1p10), where clang and gcc keep the low bits.
            "kr_narrow_params",
            "#include <stdio.h>\n"
            "int sc(c) signed char c; { return c; }\n"
            "int uc(c) unsigned char c; { return c; }\n"
            "int ss(s) short s; { return s; }\n"
            "int us(s) unsigned short s; { return s; }\n"
            "int bo(b) _Bool b; { return b; }\n"
            "int addr(c, s) char c; short s; { char* p = &c; short* q = &s; *p += 1; *q -= 1; return c * 1000 + s; }\n"
            "int skip(c, k) char c; int k; { return k; }\n"
            "int mix(a, x, b, y, p, l) signed char a; float x; short b; double y; char* p; long l;\n"
            "{ a += 1; return a + (int)(x * 2) + b + (int)y + *p + (int)l; }\n"
            "int many(a, b, c, d, e, f, g, h) signed char a, b, c, d, e, f, g; short h;\n"
            "{ return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8; }\n"
            "int proto(int);\n"
            "int later();\n"
            "int main(void) {\n"
            "    signed char c = -3;\n"
            "    short s = -300;\n"
            "    float x = 1.5;\n"
            "    printf(\"%d %d %d %d %d\\n\", sc(3), sc(c), sc(0x1ff), uc(-1), uc(c));\n"
            "    printf(\"%d %d %d %d %d\\n\", ss(s), ss(0x18000), us(-1), us(s), ss(c));\n"
            "    printf(\"%d %d %d\\n\", bo(0), bo(1), proto(300));\n"
            "    int (*old)() = sc;\n"
            "    int (*typed)(int) = proto;\n"
            "    int (*flag)() = bo;\n"
            "    printf(\"%d %d %d %d\\n\", bo(2), bo(256), flag(256), flag(0));\n"
            "    printf(\"%d %d %d %d %d\\n\", old(3), old(c), typed(300), typed(c), later(s));\n"
            "    printf(\"%d %d %d %d\\n\", addr(4, 7), skip(c, 5), mix(c, x, s, 2.5, \"A\", 9L), many(1, 2, 3, c, 5, 6, 7, s));\n"
            "    return 0;\n"
            "}\n"
            "int proto(c) char c; { return c; }\n"
            "int later(s) unsigned short s; { return s; }\n",
            0,
            "3 -3 -1 255 253\n-300 -32768 65535 65236 -3\n0 1 44\n1 1 1 0\n3 -3 44 -3 65236\n5006 5 -223 -2288\n",
        },
        {
            "atomics_full",
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    int x = 10;\n"
            "    int a = __atomic_load_n(&x, __ATOMIC_ACQUIRE);\n"
            "    __atomic_store_n(&x, 20, __ATOMIC_RELEASE);\n"
            "    int b = __atomic_fetch_add(&x, 5, __ATOMIC_ACQ_REL);\n"
            "    int c = __atomic_fetch_sub(&x, 3, __ATOMIC_SEQ_CST);\n"
            "    int d = __atomic_fetch_or(&x, 0x100, __ATOMIC_RELAXED);\n"
            "    int e = __atomic_fetch_and(&x, 0xff, __ATOMIC_RELAXED);\n"
            "    int f = __atomic_fetch_xor(&x, 0x0f, __ATOMIC_RELAXED);\n"
            "    int g = __atomic_exchange_n(&x, 77, __ATOMIC_ACQ_REL);\n"
            "    int exp = 77;\n"
            "    int ok1 = __atomic_compare_exchange_n(&x, &exp, 99, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);\n"
            "    int exp2 = 50;\n"
            "    int ok2 = __atomic_compare_exchange_n(&x, &exp2, 111, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);\n"
            "    __atomic_thread_fence(__ATOMIC_SEQ_CST);\n"
            "    __sync_synchronize();\n"
            "    int fin = __atomic_load_n(&x, __ATOMIC_SEQ_CST);\n"
            "    printf(\"%d %d %d %d %d %d %d %d %d %d %d\\n\", a, b, c, d, e, f, g, ok1, ok2, exp2, fin);\n"
            "    return 0;\n"
            "}\n",
            0,
            "10 20 25 22 278 22 25 1 0 99 99\n",
        },
        {
            "switch_jump_table",
            "#include <stdio.h>\n"
            "static int dispatch(int op, int acc) {\n"
            "    switch (op) {\n"
            "        case -5: acc += 100; break;\n"
            "        case 0: acc += 1;\n"
            "        case 1: acc += 2; break;\n"
            "        case 2: acc *= 3; break;\n"
            "        case 3: acc -= 4; break;\n"
            "        case 4: acc ^= 7; break;\n"
            "        case 1000: acc += 500; break;\n"
            "        default: acc += 9; break;\n"
            "    }\n"
            "    return acc;\n"
            "}\n"
            "int main(void) {\n"
            "    int a = 0;\n"
            "    int ops[8] = { -5, 0, 1, 2, 3, 4, 1000, 42 };\n"
            "    for (int i = 0; i < 8; i++) a = dispatch(ops[i], a);\n"
            "    printf(\"%d\\n\", a);\n"
            "    return 0;\n"
            "}\n",
            0,
            "813\n",
        },
        {
            "agg_by_value_and_bitfields",
            "#include <stdio.h>\n"
            "struct Pair { int a; long b; short c; };\n"
            "struct Bits { unsigned int x : 5; int y : 4; unsigned int z : 7; };\n"
            "static struct Pair add_pair(struct Pair p, struct Pair q) {\n"
            "    struct Pair r = { p.a + q.a, p.b + q.b, (short)(p.c + q.c) };\n"
            "    return r;\n"
            "}\n"
            "int main(void) {\n"
            "    struct Pair p = { .b = 100, .a = 7, .c = 3 };\n"
            "    struct Pair q = { 5, 200, 4 };\n"
            "    struct Pair r = add_pair(p, q);\n"
            "    struct Bits bf = { 19, -3, 65 };\n"
            "    bf.x += 2;\n"
            "    printf(\"%d %ld %d %u %d %u\\n\", r.a, r.b, (int)r.c, bf.x, bf.y, bf.z);\n"
            "    return 0;\n"
            "}\n",
            0,
            "12 300 7 21 -3 65\n",
        },
        {
            "volatile_access",
            "#include <stdio.h>\n"
            "static volatile int g_v = 11;\n"
            "int main(void) {\n"
            "    volatile int loc = 5;\n"
            "    int s = g_v + loc;\n"
            "    loc = s * 2;\n"
            "    g_v = loc + 1;\n"
            "    printf(\"%d %d\\n\", (int)loc, (int)g_v);\n"
            "    return 0;\n"
            "}\n",
            0,
            "32 33\n",
        },
        {
            "static_block_addresses",
            "static void *const *published;\n"
            "static int run(int which) {\n"
            "    static void *t[4] = { [3] = &&both, [1] = &&b, [0] = &&a };\n"
            "    static void *p = &&b;\n"
            "    int x = 20;\n"
            "    if (!which) { published = t; goto both; }\n"
            "    if (which == 4) { t[0] = &&both; p = &&a; return 4; }\n"
            "    if (which == 5) goto *p;\n"
            "    x = 30;\n"
            "    if (!published[which-1]) return 3;\n"
            "    goto *published[which-1];\n"
            "b:  return 2;\n"
            "a:  return 1;\n"
            "both: return x;\n"
            "}\n"
            "int main(void) {\n"
            "    if (run(0)!=20 || run(1)!=1 || run(2)!=2 || run(3)!=3 || run(5)!=2) return 1;\n"
            "    if (run(4)!=4 || run(1)!=30 || run(5)!=1) return 2;\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            "computed_goto_lua_dispatch",
            "#include <stdio.h>\n"
            "static int vm_run(const int* code) {\n"
            "    static const void* const disptab[] = { &&L_ADD, &&L_MUL, &&L_SUB, &&L_HALT };\n"
            "    int acc = 1;\n"
            "    int pc = 0;\n"
            "    goto *disptab[code[pc++]];\n"
            "L_ADD:\n"
            "    acc += code[pc++];\n"
            "    goto *disptab[code[pc++]];\n"
            "L_MUL:\n"
            "    acc *= code[pc++];\n"
            "    goto *disptab[code[pc++]];\n"
            "L_SUB:\n"
            "    acc -= code[pc++];\n"
            "    goto *disptab[code[pc++]];\n"
            "L_HALT:\n"
            "    return acc;\n"
            "}\n"
            "int main(void) {\n"
            "    int prog[] = { 0, 10, 1, 4, 2, 7, 0, 5, 3 };\n"
            "    printf(\"%d\\n\", vm_run(prog));\n"
            "    return 0;\n"
            "}\n",
            0,
            "42\n",
        },
        {
            "string_escapes",
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    const char s[] = \"\\e[31m\\e[0m\";\n"
            "    printf(\"%d %d %zu\\n\", s[0], s[5], sizeof(s));\n"
            "    return 0;\n"
            "}\n",
            0,
            "27 27 10\n",
        },
        {
            // A `static inline` prototype before a plain definition leaves the call only the opt signature: its narrow and
            // __int128 fixed arguments still convert (memfun.h's MemFind in RAD's raddbg_main.c, #5711).
            "static_inline_proto_narrow_args",
            "#include <stdio.h>\n"
            "static inline unsigned long find(const void* p, unsigned long n, unsigned char v);\n"
            "static inline int narrow(signed char c, short s, unsigned short u, _Bool b);\n"
            "static inline int wide(__int128 s, unsigned __int128 u);\n"
            "unsigned long find(const void* p, unsigned long n, unsigned char v) {\n"
            "    const unsigned char* b = p;\n"
            "    unsigned long i = 0;\n"
            "    while (i < n && b[i] != v) i++;\n"
            "    return i;\n"
            "}\n"
            "int narrow(signed char c, short s, unsigned short u, _Bool b) {\n"
            "    return c * 1000000 + s * 10 + (int)(u == 65535u) + (b ? 100000 : 0);\n"
            "}\n"
            "int wide(__int128 s, unsigned __int128 u) {\n"
            "    return (int)(s >> 64) * 1000 + (int)(u >> 120);\n"
            "}\n"
            "int main(void) {\n"
            "    const char s[] = \"ab\\0cd\";\n"
            "    int big = 0x200;\n"
            "    int minus = -1;\n"
            "    printf(\"%lu %lu %d %d\\n\", find(s, sizeof(s), 0), find(s, sizeof(s), big + 'c'), narrow(300, 0x10007, -1, 256),\n"
            "           wide(minus, minus));\n"
            "    return 0;\n"
            "}\n",
            0,
            "2 3 44100071 -745\n",
        },
        {
            // x86-64 lowers i128 division/remainder and i128 <-> fp conversions to runtime helpers, so single-block
            // functions using them are not LEAF (lane_test_cost_lane in tests/lane.c, #5787). Every nonleaf_* function
            // must come out without BUSTER_WF_IR_FN_LEAF.
            "i128_helpers_not_leaf",
            "#include <stdio.h>\n"
            "unsigned long long nonleaf_udiv(unsigned __int128 a, unsigned long long b) { return (unsigned long long)(a / b); }\n"
            "unsigned long long nonleaf_urem(unsigned __int128 a, unsigned long long b) { return (unsigned long long)(a % b); }\n"
            "long long nonleaf_sdiv(__int128 a, long long b) { return (long long)(a / b); }\n"
            "long long nonleaf_srem(__int128 a, long long b) { return (long long)(a % b); }\n"
            "double nonleaf_sitofp(__int128 a) { return (double)a; }\n"
            "double nonleaf_uitofp(unsigned __int128 a) { return (double)a; }\n"
            "long long nonleaf_fptosi(double d) { __int128 v = (__int128)d; return (long long)(v >> 8); }\n"
            "unsigned long long nonleaf_fptoui(double d) { unsigned __int128 v = (unsigned __int128)d; return (unsigned long long)(v >> 8); }\n"
            "int main(void) {\n"
            "    unsigned __int128 big = ((unsigned __int128)3u << 64) | 7u;\n"
            "    printf(\"%llu %llu %lld %lld\\n\", nonleaf_udiv(big, 1000u), nonleaf_urem(big, 1000u),\n"
            "           nonleaf_sdiv(-(__int128)big, 1000), nonleaf_srem(-(__int128)big, 1000));\n"
            "    printf(\"%.0f %.0f %lld %llu\\n\", nonleaf_sitofp(-((__int128)1 << 70)), nonleaf_uitofp(big),\n"
            "           nonleaf_fptosi(-1e20), nonleaf_fptoui(1e20));\n"
            "    return 0;\n"
            "}\n",
            0,
            "55340232221128654 855 -55340232221128654 -855\n"
            "-1180591620717411303424 55340232221128654848 -390625000000000000 390625000000000000\n",
        },
        {
            "func_name_semantics",
            "#include <stddef.h>\n"
            "#include <stdio.h>\n"
            "#include <string.h>\n"
            "#include <wchar.h>\n"
            "#define M(e, T) _Generic((e), T: 1, default: 0)\n"
            "struct Rec { const char *p; size_t n; };\n"
            "struct WideRec { const char *name; const wchar_t *wide; };\n"
            "static int reloc_target = 17;\n"
            "static int *const existing_reloc = &reloc_target;\n"
            "const char *name(void) { return __func__; }\n"
            "int check(void) {\n"
            "    static const char *const p = __func__;\n"
            "    static const char *const t[] = { __func__, __func__ + 3 };\n"
            "    static const struct Rec r = { __func__, sizeof __func__ };\n"
            "    static const char *c = 1 ? __func__ : \"no\";\n"
            "    static const char *d = &__func__[3];\n"
            "    static const struct WideRec wr = { __func__, L\"wide\" };\n"
            "    int ok = p == __func__ && t[0] == __func__ && strcmp(t[1], \"ck\") == 0 &&\n"
            "             r.p == __func__ && r.n == 6 && c == __func__ && d == __func__ + 3;\n"
            "    ok &= existing_reloc == &reloc_target && *existing_reloc == 17;\n"
            "    ok &= wr.name == __func__ && wr.wide[0] == L'w' && wr.wide[3] == L'e';\n"
            "    ok &= sizeof __func__ == 6 && sizeof *(&__func__) == 6 && _Alignof(__func__) == 1;\n"
            "    ok &= M(__func__, const char *) && !M(__func__, char *) && M(&__func__, const char (*)[6]) &&\n"
            "          !M(&__func__, char (*)[6]);\n"
            "    { static const char *inner = __func__ + 1; ok &= inner == __func__ + 1; }\n"
            "    return ok;\n"
            "}\n"
            "int main(void) { printf(\"ok=%d\\n\", strcmp(name(), \"name\") == 0 && check() && sizeof __func__ == 5); return 0; }\n",
            0,
            "ok=1\n",
        },
        {
            "float_literals",
            "#include <stdio.h>\n"
            "static float half(void) { return 0.5f; }\n"
            "static double times(double a, float b) { return a * b; }\n"
            "int main(void) {\n"
            "    float f = 2.5f, z = 0.0f, big = 1e30f;\n"
            "    static float s = 1.25f;\n"
            "    f += 0.25f;\n"
            "    printf(\"%g %g %g %g %g %g %d\\n\", f, half(), times(2.0, 1.5f), s, z, big / 1e30f, f > 2.5f);\n"
            "    return 0;\n"
            "}\n",
            0,
            "2.75 0.5 3 1.25 0 1 1\n",
        },
        {
            "static_local_initializers",
            "#include <stdio.h>\n"
            "struct In { short x, y; };\n"
            "struct P { int a; const char *s; struct In in[2]; double d; };\n"
            "static int glob = 42;\n"
            "int gg[4] = { 1, 2, 3, 4 };\n"
            "static int inc(int x) { return x + 1; }\n"
            "static int twice(int x) { return x * 2; }\n"
            "static int row(int i) {\n"
            "    static const unsigned char tab[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };\n"
            "    static const unsigned char log_2[64] = {\n"
            "        0,1,2,2,3,3,3,3,4,4,4,4,4,4,4,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,\n"
            "        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,7\n"
            "    };\n"
            "    static struct P ps[] = { { 1, \"one\", { { 1, 2 }, { 3, 4 } }, 1.5 }, { .a = 2, .s = \"two\", .in[1].y = 9, .d = -2.5 } };\n"
            "    static int (*const fs[])(int) = { inc, twice, inc };\n"
            "    static int self = 7;\n"
            "    static int *to_self = &self;\n"
            "    static void *me = &me;\n"
            "    static int *into = &gg[2], *to_glob = &glob;\n"
            "    static const float fa[3] = { 1.5f, -0.5f, 3 };\n"
            "    static const char str[8] = \"hey\";\n"
            "    static char open_str[] = \"unsized\";\n"
            "    static const char *const names[] = { \"a\", \"bb\", \"ccc\" };\n"
            "    int loc[5];\n"
            "    static unsigned n = sizeof(loc) / sizeof(loc[0]);\n"
            "    static long range[6] = { [1 ... 3] = 5, 9 };\n"
            "    static int calls;\n"
            "    { static int inner = 3; static int *p = &inner; calls += *p; }\n"
            "    printf(\"%d %d %d %d %d %s %d %d %g %s %d %g\\n\", tab[1][i], log_2[31], log_2[32], log_2[63], ps[0].a, ps[0].s, ps[0].in[1].x,\n"
            "           ps[0].in[1].y, ps[0].d, ps[1].s, ps[1].in[1].y, ps[1].d);\n"
            "    printf(\"%d %d %d %d %d %g %g %s %s %d %s %u %ld %ld %d\\n\", fs[i](10), *to_self, me == (void *)&me, *into, *to_glob, fa[1], fa[2],\n"
            "           str, open_str, (int)sizeof open_str, names[i], n, range[3], range[4], calls);\n"
            "    return calls;\n"
            "}\n"
            "int main(void) { row(0); return row(1) - 6; }\n",
            0,
            "4 5 6 7 1 one 3 4 1.5 two 9 -2.5\n"
            "11 7 1 3 42 -0.5 3 hey unsized 8 a 5 5 9 3\n"
            "5 5 6 7 1 one 3 4 1.5 two 9 -2.5\n"
            "20 7 1 3 42 -0.5 3 hey unsized 8 bb 5 5 9 6\n",
        },
        {
            // A comma or a semicolon in a compound literal or in a type ends neither the initializer (#6168) nor the operand of _Generic.
            "static_compound_literals",
            "#include <stdio.h>\n"
            "struct S { int a[2]; int b; };\n"
            "static int statics(void) {\n"
            "    static struct S s = (struct S){ { 4, 5 }, 6 }, t = (struct S){ .b = 9, .a = { 7, 8 } };\n"
            "    static int n[3] = (int[]){ 1, 2, 3 }, after = 4;\n"
            "    static double d[2] = (double[2]){ 1.5, 2.5 };\n"
            "    static struct { struct S s; int c; } z = { (struct S){ { 1, 2 }, 3 }, 4 };\n"
            "    static int size = sizeof(struct { int a; char b; }), next = 5;\n"
            "    static _Thread_local struct S u = (struct S){ { 1, 2 }, 3 };\n"
            "    printf(\"%d %d %d %d %d %d|%d %d %d %d|%g %g|\", s.a[0], s.a[1], s.b, t.a[0], t.a[1], t.b, n[0], n[1], n[2], after, d[0], d[1]);\n"
            "    printf(\"%d %d %d %d|%d %d|%d %d\\n\", z.s.a[0], z.s.a[1], z.s.b, z.c, size, next, u.a[1], u.b);\n"
            "    return n[2];\n"
            "}\n"
            "static int chosen(int x) {\n"
            "    return _Generic((struct S){ { x, 1 }, 2 }, default: 1, struct S: 2) * 10 + _Generic((int[]){ x, 1 }[0], long: 1, int: 2, default: 3);\n"
            "}\n"
            "int main(void) { printf(\"%d\\n\", chosen(1)); return statics(); }\n",
            3,
            "22\n"
            "4 5 6 7 8 9|1 2 3 4|1.5 2.5|1 2 3 4|8 5|2 3\n",
        },
        {
            // The same for objects with thread storage duration (#5922): addresses of objects and functions, with offsets.
            "static_tls_initializers",
            "#include <stdio.h>\n"
            "int g = 5, gg[4] = { 1, 2, 3, 4 };\n"
            "static int nine(void) { return 9; }\n"
            "int main(void) {\n"
            "    static _Thread_local int *t[4] = { 0, &g, &gg[2], gg + 3 };\n"
            "    static _Thread_local struct { int (*fn)(void); const char *s; } r[2] = { { nine, \"ab\" }, { .s = \"cd\" + 1 } };\n"
            "    static _Thread_local int n = 3;\n"
            "    n += 1;\n"
            "    printf(\"%d %d %d %d %d %s %d %s %d\\n\", t[0] == 0, t[1] == &g, *t[1], *t[2], *t[3], r[0].s, r[0].fn(), r[1].s, n);\n"
            "    return r[1].fn != 0;\n"
            "}\n",
            0,
            "1 1 5 3 4 ab 9 d 4\n",
        },
        {
            // Arrays initialized from string literals, in parentheses (#5940) and bare: one function in both spellings.
            "paren_string_arrays",
            "#include <stdio.h>\n"
            "#define P(x) (x)\n"
            "#define B(x) x\n"
            "#define SUM(a) sum(sizeof(a), (const unsigned char *)(a))\n"
            "static int sum(unsigned long n, const unsigned char *p) {\n"
            "    int h = (int)n;\n"
            "    for (unsigned long i = 0; i < n; i++) h = (h * 31 + p[i]) % 1000003;\n"
            "    return h;\n"
            "}\n"
            "#define FORMS(name, S) \\\n"
            "static void name(void) { \\\n"
            "    char a[] = S(\"xyz\"), d[] = S(\"xy\" \"\\0z\"), e[] = { S(\"xyz\") }; \\\n"
            "    char b[8] = S(\"xyz\"); char c[3] = S(\"xyz\"); char f[8] = { S(\"xy\" \"z\"), }; \\\n"
            "    int g[] = S(L\"xyz\"); unsigned short h[] = { S(u\"xyz\") }; \\\n"
            "    char i[][4] = { S(\"ab\"), { S(\"cd\") }, S(\"ef\") }, j[][2][4] = { S(\"ab\"), S(\"cd\"), S(\"ef\") }; \\\n"
            "    static char k[] = S(\"xyz\"), l[3] = S(\"xyz\"); static unsigned short m[] = S(u\"xyz\"); \\\n"
            "    printf(\"%d %d %d %d %d %d %d %d %d %d %d %d %d\\n\", SUM(a), SUM(b), SUM(c), SUM(d), SUM(e), SUM(f), \\\n"
            "           SUM(g), SUM(h), SUM(i), SUM(j), SUM(k), SUM(l), SUM(m)); \\\n"
            "}\n"
            "FORMS(paren, P)\n"
            "FORMS(bare, B)\n"
            "int main(void) {\n"
            "    paren();\n"
            "    bare();\n"
            "    return 0;\n"
            "}\n",
            0,
            "389046 988198 208566 575997 389046 988198 472799 370384 80913 542696 389046 208566 370384\n"
            "389046 988198 208566 575997 389046 988198 472799 370384 80913 542696 389046 208566 370384\n",
        },
        {
            // The same for members, compound literals and values that only contain a literal, which stay expressions.
            "paren_string_members",
            "#include <stdio.h>\n"
            "struct M { char s[8]; int n; };\n"
            "struct N { struct M m; char r[2][4]; };\n"
            "#define P(x) (x)\n"
            "#define B(x) x\n"
            "#define FORMS(name, S) \\\n"
            "static void name(void) { \\\n"
            "    struct M o = { S(\"xyz\"), 5 }, p[] = { S(\"xyz\"), 5, S(\"ab\"), 6 }; \\\n"
            "    struct N q[1] = { S(\"xyz\"), 7, S(\"ab\"), S(\"cd\") }; \\\n"
            "    printf(\"%s %d %d %s %d %s %d %s %d %s %s\\n\", o.s, o.n, (int)(sizeof p / sizeof p[0]), p[0].s, p[0].n, p[1].s, p[1].n, \\\n"
            "           q[0].m.s, q[0].m.n, q[0].r[0], q[0].r[1]); \\\n"
            "    const char *t = S(\"xyz\"), *u[2] = { S(\"ab\"), S(\"cd\") + 1 }; \\\n"
            "    char v[] = { S(\"xyz\")[1], *S(\"ab\"), 0 }; \\\n"
            "    const char *w = (char[]){ S(\"xyz\") }, *x = (char[8]){ S(\"xyz\"), }; \\\n"
            "    struct M y = { S(\"xyz\")[2], S(\"ab\")[1], 'c', 0, 0, 0, 0, 0, 5 }; \\\n"
            "    printf(\"%s %s %s %d %s %s %s %s %d\\n\", t, u[0], u[1], (int)sizeof v, v, w, x, y.s, y.n); \\\n"
            "}\n"
            "FORMS(paren, P)\n"
            "FORMS(bare, B)\n"
            "int main(void) {\n"
            "    paren();\n"
            "    bare();\n"
            "    return 0;\n"
            "}\n",
            0,
            "xyz 5 2 xyz 5 ab 6 xyz 7 ab cd\n"
            "xyz ab d 3 ya xyz xyz zbc 5\n"
            "xyz 5 2 xyz 5 ab 6 xyz 7 ab cd\n"
            "xyz ab d 3 ya xyz xyz zbc 5\n",
        },
        {
            // Relocations of .tdata objects belong to them, not to the .data objects at the same offsets (#5850).
            "tls_addr",
            "#include <stdio.h>\n"
            "int first = 1234;\n"
            "int g = 5;\n"
            "int *shared = &first;\n"
            "_Thread_local int *tp = &g;\n"
            "_Thread_local struct { const char *s; int *p; } r[2] = { { \"ab\", &first }, { \"cd\", &(int){ 7 } } };\n"
            "int main(void) { printf(\"%d %d %d %d %s %d %s %d\\n\", first, g, *shared, *tp, r[0].s, *r[0].p, r[1].s,\n"
            "                        *r[1].p); return 0; }\n",
            0,
            "1234 5 1234 5 ab 1234 cd 7\n",
        },
        {
            // Tags, enumerators and typedefs that a block declares end with it.
            "block_scope_names",
            "#include <stdio.h>\n"
            "struct T { char c[4]; };\n"
            "enum E { A = 1, B = 2 };\n"
            "static int inner(int x) {\n"
            "    int r = sizeof(struct T) * 1000 + B;\n"
            "    {\n"
            "        struct T { long v[3]; } t = { { 1, 2, 3 } };\n"
            "        enum { A = 10, B = 20, C };\n"
            "        r += (int)sizeof t + (int)t.v[2] + A + B + C;\n"
            "        if (x) { union T { int i; char big[40]; }; enum { B = 7 }; r += (int)sizeof(union T) + B; }\n"
            "        r += B;\n"
            "    }\n"
            "    typedef short W;\n"
            "    { typedef long W; r += (int)sizeof(W); }\n"
            "    return r + (int)sizeof(struct T) + A + (int)sizeof(W);\n"
            "}\n"
            "int main(void) { printf(\"%d %d\\n\", inner(0), inner(1)); return 0; }\n",
            0,
            "4115 4162\n",
        },
        {
            // A call through a pointer converts its arguments to the parameters' types, as a direct one does, and `*` of a function is the function.
            "function_pointer_calls",
            "#include <stdio.h>\n"
            "typedef int Fn(int);\n"
            "typedef float (*Two)(float, char);\n"
            "struct Ops { double (*half)(float); Fn *inc; long (*wide)(long, unsigned char); };\n"
            "static double half(float x) { return x / 2; }\n"
            "static int inc(int x) { return x + 1; }\n"
            "static int dec(int x) { return x - 1; }\n"
            "static long wide(long a, unsigned char b) { return a * 10 + b; }\n"
            "static float two(float a, char b) { return a - b; }\n"
            "static Fn *pick(int i) { static Fn *const t[] = { inc, dec }; return t[i]; }\n"
            "static int apply(Fn f, int x) { return f(x); }\n"
            "static int vary(const char *f, ...) { return f[0]; }\n"
            "int main(void) {\n"
            "    struct Ops o = { half, inc, wide };\n"
            "    double (*fp)(float) = half, (*arr[2])(float) = { half, &half };\n"
            "    Fn *p = dec, **pp = &p;\n"
            "    Two q = two;\n"
            "    int (*v)(const char *, ...) = vary;\n"
            "    typedef int Local(int);\n"
            "    Local *g = inc;\n"
            "    int i = 3;\n"
            "    double d = 5;\n"
            "    printf(\"%g %g %g %g\\n\", fp(i), arr[1](d), (*o.half)(7), (&half)(9));\n"
            "    printf(\"%d %d %d %d %d\\n\", (*p)(5), (**pp)(7), (***pp)(8), (*inc)(1), (*pick(1))(30));\n"
            "    printf(\"%ld %g %d %d %d\\n\", o.wide(i, 300), (double)q(i, 256 + 2), apply(dec, 4), v(\"a\", 1.5f, i), g(40));\n"
            "    return p != dec || o.inc != inc;\n"
            "}\n",
            0,
            "1.5 2.5 3.5 4.5\n"
            "4 6 7 2 29\n"
            "74 1 3 97 41\n",
        },
        {
            // A bit-field as an operand promotes by its width: to int when that holds all its values (C17 6.3.1.1p2).
            "bit_field_promotion",
            "#include <stdio.h>\n"
            "struct S { unsigned one : 1, three : 3, all : 32; int neg : 4; unsigned long wide : 40; unsigned char c : 2; };\n"
            "static int t(struct S *s, int x, int c) { return (c ? s->three : x) < 0; }\n"
            "int main(void) {\n"
            "    struct S s = { 1, 5, 1, -3, 9, 3 };\n"
            "    long a = -s.three, b = ~s.one, d = s.three - 6;\n"
            "    printf(\"%ld %ld %ld %d %d\\n\", a, b, d, s.three - 6 < 0, s.three > -1);\n"
            "    printf(\"%ld %d %g\\n\", (long)(s.all - 2), s.all > -1, (double)(s.three - 6));\n"
            "    printf(\"%d %d %ld\\n\", t(&s, -4, 0), t(&s, -4, 1), (long)(s.wide - 10));\n"
            "    printf(\"%d %d %d %d\\n\", s.three++, s.three, --s.c, (s.neg += 9));\n"
            "    printf(\"%d %d\\n\", (s.three = 15) - 8 < 0, (s.three << 1) - 20 < 0);\n"
            "    return 0;\n"
            "}\n",
            0,
            "-5 -2 -1 1 1\n"
            "4294967295 0 -1\n"
            "1 0 -1\n"
            "5 6 2 6\n"
            "1 1\n",
        },
        {
            // Universal character names, spliced lines, code units of 16 bits, braces and arrays longer or shorter than the literal.
            "string_literal_forms",
            "#include <stdio.h>\n"
            "#include <wchar.h>\n"
            "static int sum(const void *p, int n) { const unsigned char *c = p; int r = 0; for (int i = 0; i < n; i += 1) r = r * 31 % 65521 + c[i]; return r; }\n"
            "int main(void) {\n"
            "    char a[] = \"\\u00e9\\x41\\101\" \"z\", b[] = { \"braced\" }, c[] = { \"comma\", }, d[8] = { \"de\" }, cut[3] = \"abcdef\";\n"
            "    wchar_t w[] = L\"a\\u00e9\";\n"
            "    unsigned short u[] = u\"\\U0001F600x\";\n"
            "    static const wchar_t sw[] = L\"st\";\n"
            "    static char exact[3] = \"abc\", longer[6] = \"abc\", less[2] = \"abc\", open[] = \"abc\", nested[2][3] = { \"abc\", \"d\" };\n"
            "    const char *spliced = \"ab\\\n"
            "c\";\n"
            "    printf(\"%d %d %d %d %d\\n\", (int)sizeof a, (int)sizeof b, (int)sizeof c, (int)sizeof w, (int)sizeof u);\n"
            "    printf(\"%d %d %d %d %d\\n\", sum(a, sizeof a), sum(w, sizeof w), sum(u, sizeof u), sum(d, sizeof d), sum(cut, sizeof cut));\n"
            "    printf(\"%s %s %s %d %d\\n\", spliced, b, c, (int)sizeof(\"x\\\n"
            "yz\"), (int)sizeof sw);\n"
            "    printf(\"%d %d %d\\n\", (int)sizeof u\"ab\"[0], u\"\\u00e9\"[0], U\"\\U0001F600\"[0]);\n"
            "    printf(\"%d %d %d %d %d\\n\", (int)sizeof exact, (int)sizeof longer, (int)sizeof less, (int)sizeof open, sum(nested, sizeof nested));\n"
            "    printf(\"%d %d %d %d\\n\", sum(exact, 3), sum(longer, 6), sum(less, 2), sum(open, 4));\n"
            "    return 0;\n"
            "}\n",
            0,
            "6 7 6 12 8\n"
            "8699 29843 41812 59155 30833\n"
            "abc braced comma 4 12\n"
            "2 233 128512\n"
            "3 6 2 4 37583\n"
            "30833 7004 3105 38529\n",
        },
        {
            // The current object of an initializer list after designators, left-out braces, ranges, anonymous members and GNU C's `field:`.
            "local_initializer_lists",
            "#include <stdio.h>\n"
            "struct P { int x, y; };\n"
            "struct M { char k, w; short v; };\n"
            "struct H { int n; struct M m[2]; };\n"
            "struct A { int a; struct { int b, c; }; union { int d; char e; }; int f; };\n"
            "static int sum(const void *p, int n) { const unsigned char *c = p; int r = 7; for (int i = 0; i < n; i += 1) r = (r * 31 + c[i]) % 65521; return r; }\n"
            "#define SHOW(x) printf(\"%d %d\\n\", (int)sizeof(x), sum(&x, sizeof(x)))\n"
            "int main(void) {\n"
            "    int s = 9;\n"
            "    struct P one = { 5, 6 };\n"
            "    struct P p[] = { 1, 2, 3, s, 5 }, q[] = { one, { 1 }, 7, 8, one };\n"
            "    struct M m[] = { [2].w = s, 2, 3, 4 }, n[] = { 1, [3] = 2, 3, [1].w = 4, 5, 6 };\n"
            "    struct H h[] = { 1, 2, 3, 4, 5, 6, 7, 8, { 9 } };\n"
            "    struct A a = { 1, { 2, s }, { 4 }, 5 }, b = { .c = 3, .d = 4, 6 };\n"
            "    int cube[][2][2] = { 1, 2, 3, 4, s }, r[] = { [1 ... 3] = s, 4 }, back[] = { 1, 2, 3, [1] = s };\n"
            "    struct P reset[2] = { { 1, 2 }, { 3, 4 }, [0] = { .y = 5 } }, old = { y: 3, x: 4 };\n"
            "    char text[2][4] = { \"ab\", \"cde\" }, over[2] = { 1, 2 };\n"
            "    int scalar = { 3 };\n"
            "    SHOW(p); SHOW(q); SHOW(m); SHOW(n); SHOW(h); SHOW(a); SHOW(b); SHOW(cube); SHOW(r); SHOW(back); SHOW(reset); SHOW(old); SHOW(text);\n"
            "    printf(\"%d %d %d\\n\", ((struct P[]){ 1, 2, s })[1].x, (int)sizeof((struct P[]){ 1, 2, s }), scalar + over[1]);\n"
            "    return 0;\n"
            "}\n",
            0,
            "24 41518\n"
            "32 23617\n"
            "16 9541\n"
            "16 60072\n"
            "24 39642\n"
            "20 42518\n"
            "20 48446\n"
            "32 39206\n"
            "20 22990\n"
            "12 16574\n"
            "16 60425\n"
            "8 7955\n"
            "8 13424\n"
            "9 16 5\n",
        },
        {
            // GNU C's `case 1 ... 4:`.
            "case_ranges",
            "#include <stdio.h>\n"
            "static int f(int v) { switch (v) { case 1 ... 4: return 10; case -3 ... -1: return 20; case 9: return 30; case 7 ... 7: return 40; default: return -1; } }\n"
            "int main(void) { for (int i = -4; i < 11; i += 1) printf(\"%d \", f(i)); printf(\"\\n\"); return 0; }\n",
            0,
            "-1 20 20 20 -1 10 10 10 10 -1 -1 40 -1 30 -1 \n",
        },
        {
            // _Generic tells long long from long, signed char from char and function pointers by their parameters.
            "generic_selection",
            "#include <stdio.h>\n"
            "#define T(x) _Generic((x), long long: 1, long: 2, signed char: 3, char: 4, int: 5, int (*)(int): 6, long (*)(long): 7, default: 0)\n"
            "static int f(int x) { return x; }\n"
            "static long g(long x) { return x; }\n"
            "int main(void) {\n"
            "    long long ll = 1; long l = 1; signed char sc = 1; char c = 1;\n"
            "    printf(\"%d %d %d %d %d %d %d\\n\", T(ll), T(l), T(sc), T(c), T(-sc), T(f), T(&g));\n"
            "    return 0;\n"
            "}\n",
            0,
            "1 2 3 4 5 6 7\n",
        },
        {
            // ++ and -- on _Atomic objects give the old and the new value.
            "atomic_updates",
            "#include <stdio.h>\n"
            "static _Atomic int g = 100;\n"
            "static _Atomic unsigned char c = 255;\n"
            "int main(void) {\n"
            "    int a = g++, b = ++g, d = g--, e = --g, f = (g += 7), h = c++, i = --c;\n"
            "    printf(\"%d %d %d %d %d %d %d %d\\n\", a, b, d, e, f, h, i, (int)g);\n"
            "    return 0;\n"
            "}\n",
            0,
            "100 102 102 100 107 255 255 107\n",
        },
        {
            // __builtin_expect's second argument is evaluated.
            "builtin_expect_reads",
            "#include <stdio.h>\n"
            "static int calls;\n"
            "static int hint(void) { calls += 1; return 1; }\n"
            "static int f(int x) { return (int)__builtin_expect(x, hint()); }\n"
            "int main(void) { int r = f(3); printf(\"%d %d\\n\", r, calls); return 0; }\n",
            0,
            "3 1\n",
        },
        {
            // A function passed where no prototype says its type is a pointer, not a value of its return type.
            "function_designator_args",
            "int printf(const char* format, ...);\n"
            "float half(float x) { return x / 2; }\n"
            "signed char low(int n) { return (signed char)n; }\n"
            "_Bool some(int n) { return n; }\n"
            "double twice(double x) { return x * 2; }\n"
            "struct wide { long a, b, c; };\n"
            "struct wide three(int n) { struct wide w = { n, n + 1, n + 2 }; return w; }\n"
            "int old(f, c, b, d, w) float (*f)(float); signed char (*c)(int); _Bool (*b)(int); double (*d)(double); struct wide (*w)(int);\n"
            "{\n"
            "    return (int)(f(9) * 2) + c(300) * 10 + b(7) * 1000 + (int)d(2.5) * 10000 + (int)w(5).c * 100000;\n"
            "}\n"
            "int many(int n, ...)\n"
            "{\n"
            "    __builtin_va_list ap;\n"
            "    __builtin_va_start(ap, n);\n"
            "    float (*f)(float) = __builtin_va_arg(ap, float (*)(float));\n"
            "    signed char (*c)(int) = __builtin_va_arg(ap, signed char (*)(int));\n"
            "    _Bool (*b)(int) = __builtin_va_arg(ap, _Bool (*)(int));\n"
            "    double (*d)(double) = __builtin_va_arg(ap, double (*)(double));\n"
            "    __builtin_va_end(ap);\n"
            "    return (int)(f((float)n) * 2) + c(300) * 10 + b(n) * 1000 + (int)d(n) * 10000;\n"
            "}\n"
            "int main(void)\n"
            "{\n"
            "    printf(\"%d %d\\n\", old(half, low, some, twice, three), many(3, half, low, some, twice));\n"
            "    printf(\"%d %d\\n\", old(&half, *low, **some, &twice, three), many(4, &half, *low, some, 1 ? twice : 0));\n"
            "    return 0;\n"
            "}\n",
            0,
            "751449 61443\n"
            "751449 81444\n",
        },
        {
            // A variable is known where it has a constant's value and nothing takes its address (#6123). -O0 answers 0, as clang's does.
            "known_variables",
            "int known(void) { int k = 4; long m = k * 2L; double d = 1.5; return __builtin_constant_p(k) + __builtin_constant_p((m)) * 2 + __builtin_constant_p(d) * 4; }\n"
            "int unknown(int p) { int k = p, m = 4, a = 5; int* q = &a; if (p) m = 6; return __builtin_constant_p(p) + __builtin_constant_p(k) * 2 + __builtin_constant_p(m) * 4 + __builtin_constant_p(a) * 8 + *q; }\n"
            "int main(int argc, char** argv) { return known() != 7 || unknown(argc) != 5; }\n",
            0,
            "",
        },
        {
            // The list has no value for y, and its first value may store one: the zeros can't go. The interpreter knows a byte that nothing wrote.
            "zeros_behind_stores",
            "struct P { int x, y, z[2]; };\n"
            "int pick(int c, int i) { struct P s = { ({ if (c) s.y = 1; 2; }), .z = { 3, 4 } }; return (s.x * 10 + s.y) * 10 + s.z[i]; }\n"
            "int main(void) { return pick(0, 1) != 204; }\n",
            0,
            "",
        },
        {
            "record_fields",
            NULL, // b1_record_source
            0,
            "",
        },
        {
            // The lexer packs 16 or more small numbers into one token where a round of it ends among them (#6593): here at 9, and the
            // expression stops the run at 15, one short.
            "before_packing",
            "unsigned pick(unsigned k) {unsigned char a[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24+k,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,};return sizeof(a)==41?a[k%41]:256;}\n"
            "int main(void){for(unsigned j=0;j<41;j++)if(pick(j)!=j+(j==24?j:0))return 1;return 0;}\n",
            0,
            "",
        },
        {
            // One place on, it packs exactly 16, with ordinary tokens on both sides.
            "packed_boundary",
            "unsigned pick(unsigned k) {unsigned char a[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25+k,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,};return sizeof(a)==41?a[k%41]:256;}\n"
            "int main(void){for(unsigned j=0;j<41;j++)if(pick(j)!=j+(j==25?j:0))return 1;return 0;}\n",
            0,
            "",
        },
        {
            "packed_fields",
            "struct M { unsigned char a; unsigned short b; int c; double d; _Bool e; };\n"
            "int main(void)\n"
            "{\n"
            "    struct M m[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,200};\n"
            "    if (sizeof m != 9 * sizeof *m) return 1;\n"
            "    for (int i = 0; i < 8; ++i)\n"
            "    {\n"
            "        int j = i * 5;\n"
            "        if (m[i].a != j || m[i].b != j+1 || m[i].c != j+2 || m[i].d != j+3 || m[i].e != 1) return 2;\n"
            "    }\n"
            "    return m[8].a != 200 || m[8].b || m[8].c || m[8].d || m[8].e;\n"
            "}\n",
            0,
            "",
        },
        {
            "packed_lanes",
            "typedef unsigned char Bytes __attribute__((vector_size(32)));\n"
            "int main(void)\n"
            "{\n"
            "    Bytes v = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,};\n"
            "    for (int i = 0; i < 32; ++i)\n"
            "        if (v[i] != i) return 1;\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            // Runs that go over from a member into a vector and from there into the next member. The lexer's rounds begin anew behind a directive.
            "packed_member_lanes",
            "typedef unsigned char Bytes __attribute__((vector_size(32)));\n"
            "struct S { int n; Bytes v; int m; };\n"
            "#define COUNT 3\n"
            "int main(void)\n"
            "{\n"
            "    struct S s[COUNT] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102};\n"
            "    for (int j = 0; j < 3; ++j)\n"
            "    {\n"
            "        for (int i = 0; i < 32; ++i)\n"
            "            if (s[j].v[i] != j * 34 + i + 2) return 1;\n"
            "        if (s[j].n != j * 34 + 1 || s[j].m != j * 34 + 34) return 2;\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            // More lanes than are values at once: a literal of this type is made in memory.
            "packed_many_lanes",
            "typedef unsigned short Many __attribute__((vector_size(512)));\n"
            "int main(void)\n"
            "{\n"
            "    Many v = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,149,150,151,152,153,154,155,156,157,158,159,160,161,162,163,164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,240,241,242,243,244,245,246,247,248,249,250,251,252,253,254,255};\n"
            "    Many w = v + (Many){ v[7], 1 };\n"
            "    for (int i = 0; i < 256; ++i)\n"
            "        if (v[i] != i || w[i] != i + (i == 0 ? 7 : i == 1 ? 1 : 0)) return 1;\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            // A range of rows, and values that take back some of a run's.
            "packed_rows",
            "int main(int argc, char** argv)\n"
            "{\n"
            "    int t[4][40] = { [1 ... 2] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39}, [2][3] = argc + 700, 800, [3] = {50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89} };\n"
            "    for (int i = 0; i < 40; ++i)\n"
            "    {\n"
            "        if (t[0][i] || t[1][i] != i || t[3][i] != i + 50) return 1;\n"
            "        if (t[2][i] != (i == 3 ? argc + 700 : i == 4 ? 800 : i)) return 2;\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            // An array too large for one image of its constants.
            "packed_large",
            "int main(void)\n"
            "{\n"
            "    unsigned short t[40000] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59, [39990] = 0,1,2,3,4,5,6,7,8,9};\n"
            "    for (int i = 0; i < 40000; ++i)\n"
            "        if (t[i] != (i < 60 ? i : i >= 39990 ? i - 39990 : 0)) return 1;\n"
            "    return 0;\n"
            "}\n",
            0,
            "",
        },
        {
            // Bit-fields, volatile elements and long double, which are stored one by one.
            "packed_kinds",
            "struct B { unsigned a : 3, b : 9; signed char c; float f; };\n"
            "int main(void)\n"
            "{\n"
            "    struct B t[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119};\n"
            "    volatile short v[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119};\n"
            "    long double x[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119};\n"
            "    for (int i = 0; i < 120; ++i)\n"
            "        if (v[i] != i || x[i] != i) return 1;\n"
            "    for (int i = 0; i < 30; ++i)\n"
            "        if (t[i].a != (unsigned)(i * 4 & 7) || t[i].b != (unsigned)(i * 4 + 1) || t[i].c != i * 4 + 2 || t[i].f != i * 4 + 3) return 2;\n"
            "    return sizeof t != 30 * sizeof *t;\n"
            "}\n",
            0,
            "",
        },
    };

    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vscratch;
    if (!wf_opt_mod_init(&mod, UINT64_C(32) << 20) ||
        !wf_opt_ssa_init(&ssa, UINT64_C(16) << 20) ||
        !wf_opt_ir_arena_init(&vscratch, UINT64_C(8) << 20))
    {
        fprintf(stderr, "FAIL [op_families]: allocation failed\n");
        ok = false;
    }
    else
    {
        const uint32_t ncases = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
        uint32_t passed = 0u;
        for (uint32_t ci = 0u; ci < ncases; ci += 1u)
        {
            const B1OpFamCase* const tc = &cases[ci];
            wf_opt_mod_reset(&mod);
            WfB1Stats st;
            memset(&st, 0, sizeof(st));
            if (!b1_compile_and_build_mem(tc->name, tc->src != NULL ? tc->src : b1_record_source(), &mod, &ssa, &st))
            {
                fprintf(stderr, "FAIL [op_families/%s]: compile/build failed (%s)\n",
                        tc->name, b1_eng.fail_reason != NULL ? b1_eng.fail_reason : "err");
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "func_name_semantics") == 0)
            {
                if (b1_eng.data_reloc_count == 0u || !b1_wide_func_name_rodata_ok(&mod))
                {
                    fprintf(stderr, "FAIL [op_families/%s]: func-name rodata alignment or relocation preservation failed\n",
                            tc->name);
                    ok = false;
                    continue;
                }
            }
            // Nothing here asked for members before the list did, so the table is what found them, not a walk over all for each.
            if (strcmp(tc->name, "record_fields") == 0 && ((b1_eng.structs[b1_eng.struct_count].overlap_flags & BUSTER_WF_STRUCT_MEMBERS_INDEXED) == 0u ||
                                                           b1_eng.memb_used < BUSTER_B1_RECORD_FIELDS || BUSTER_B1_RECORD_FIELDS <= BUSTER_WF_MEMB_START_SETS * 4u))
            {
                fprintf(stderr, "FAIL [op_families/record_fields]: %u of the members are in the table\n", b1_eng.memb_used);
                ok = false;
                continue;
            }
            // The packed_ cases are only of use while the lexer packs them, and before_packing while it doesn't.
            if ((strncmp(tc->name, "packed_", 7u) == 0 && b1_eng.raw_bytes_count == 0u) ||
                (strcmp(tc->name, "packed_boundary") == 0 && b1_eng.raw_bytes[0].length != 16u) ||
                (strcmp(tc->name, "before_packing") == 0 && b1_eng.raw_bytes_count != 0u))
            {
                fprintf(stderr, "FAIL [op_families/%s]: the lexer packs %u runs, and the first has %u values\n", tc->name, b1_eng.raw_bytes_count,
                        b1_eng.raw_bytes[0].length);
                ok = false;
                continue;
            }
            if (dump_ir)
            {
                char* const txt = (char*)malloc(1u << 20);
                size_t tlen = 0u;
                if (txt != NULL && wf_opt_print_ir(&mod, txt, 1u << 20, &tlen))
                {
                    printf("=== IR [%s] ===\n%.*s\n", tc->name, (int)tlen, txt);
                    fflush(stdout);
                }
                free(txt);
            }
            if (st.refused_fns != 0u)
            {
                fprintf(stderr, "FAIL [op_families/%s]: refused %u fns\n", tc->name, st.refused_fns);
                ok = false;
                continue;
            }
            const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
            if (!vr.ok)
            {
                fprintf(stderr, "FAIL [op_families/%s]: verify err=%u fn=%u bb=%u inst=%u (%s)\n",
                        tc->name, (unsigned)vr.err, vr.func_idx, vr.bb_idx, vr.inst_idx, vr.msg);
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "predicate_values") == 0 && !b1_predicate_values(&mod))
            {
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "tested_joins") == 0 && !b1_tested_joins(&mod))
            {
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "remainder_one") == 0 && !b1_remainder_one(&mod))
            {
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "byte_swaps") == 0 && !b1_byte_swaps(&mod))
            {
                ok = false;
                continue;
            }
            if (strcmp(tc->name, "chained_addr_and_rot2") == 0 && !b1_chained_addr_and_rot2(&mod))
            {
                ok = false;
                continue;
            }
            const char* fake_leaf = NULL;
            for (uint32_t fi = 0u; fi < mod.func_count && fake_leaf == NULL; fi += 1u)
            {
                const char* const fnm = mod.str_pool + mod.syms[mod.funcs[fi].sym_id].name_off;
                if (strcmp(tc->name, "short_edges") == 0 && strcmp(fnm, "main") != 0)
                {
                    const WfOptFunc* const fn = &mod.funcs[fi];
                    uint32_t joins = 0u;
                    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
                    {
                        joins += (uint32_t)(fn->insts[i].op == WF_IR_OP_PHI2);
                    }
                    if (joins != (uint32_t)(strcmp(fnm, "value") == 0))
                    {
                        fprintf(stderr, "FAIL [op_families/short_edges]: %s has %u logical joins\n", fnm, joins);
                        ok = false;
                    }
                }
                if (strncmp(fnm, "nonleaf_", 8u) == 0 && (mod.funcs[fi].flags & BUSTER_WF_IR_FN_LEAF) != 0u)
                {
                    fake_leaf = fnm;
                }
            }
            if (fake_leaf != NULL)
            {
                fprintf(stderr, "FAIL [op_families/%s]: %s claims LEAF despite an implicit helper call\n", tc->name, fake_leaf);
                ok = false;
                continue;
            }
            WfOptInterpResult ir;
            if (!b1_run_interp_main(&mod, tc->name, &ir))
            {
                fprintf(stderr, "FAIL [op_families/%s]: interp err=%u (%s)\n", tc->name, (unsigned)ir.err, ir.msg);
                wf_opt_interp_result_destroy(&ir);
                ok = false;
                continue;
            }
            const char* const got_out = ir.stdout_buf != NULL ? ir.stdout_buf : "";
            if (ir.exit_code != tc->expect_exit || strcmp(got_out, tc->expect_out) != 0)
            {
                fprintf(stderr, "FAIL [op_families/%s]: exit=%d (exp %d) out=[%s] (exp [%s])\n",
                        tc->name, ir.exit_code, tc->expect_exit, got_out, tc->expect_out);
                wf_opt_interp_result_destroy(&ir);
                ok = false;
                continue;
            }
            passed += 1u;
            printf("  [op_families/%s] PASS (fns=%u, insts=%llu, steps=%llu)\n",
                   tc->name, st.covered_fns, (unsigned long long)st.total_ir_insts, (unsigned long long)ir.steps);
            wf_opt_interp_result_destroy(&ir);
        }
        printf("[op_families] %u/%u PASS\n", passed, ncases);
        b1_print_b2("op_families");
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1b: binary128 refusal (#5600). The IR has no binary128 type, so B1 must refuse each function that computes with
// __float128 (an operation, a comparison, a conversion, a literal) as an unsupported expression and leave the base
// lowering to compile it; a plain function beside them still builds. A matching program result through the
// fallback-enabled driver cannot tell B1 support from fallback, so this checks the refusals themselves.
static bool b1_run_float128_refusal(void)
{
    static const char* const src =
        "typedef __float128 Q;\n"
        "int plain(int x) { return x * 3 + 1; }\n"
        "Q q_add(Q a, Q b) { return a + b; }\n"
        "int q_cmp(Q a, Q b) { return a < b; }\n"
        "Q q_from_int(int x) { return (Q)x; }\n"
        "double q_to_double(Q x) { return (double)x; }\n"
        "Q q_literal(void) { Q x; x = 0.1q; return x; }\n";
    static const char* const refused_names[5] = { "q_add", "q_cmp", "q_from_int", "q_to_double", "q_literal" };
    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vscratch;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) ||
        !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) ||
        !wf_opt_ir_arena_init(&vscratch, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [float128_refusal]: allocation failed\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        uint32_t fi = 0u;
        if (!b1_compile_and_build_mem("float128_refusal", src, &mod, &ssa, &st))
        {
            fprintf(stderr, "FAIL [float128_refusal]: compile/build failed (%s)\n",
                    b1_eng.fail_reason != NULL ? b1_eng.fail_reason : "err");
            ok = false;
        }
        else if (st.total_fns != 6u || st.refused_fns != 5u || st.refusal_counts[WF_B1_REFUSE_UNSUPPORTED_EXPR] != 5u)
        {
            fprintf(stderr, "FAIL [float128_refusal]: fns=%u refused=%u unsupported_expr=%u (want 6, 5, 5)\n",
                    st.total_fns, st.refused_fns, st.refusal_counts[WF_B1_REFUSE_UNSUPPORTED_EXPR]);
            ok = false;
        }
        else if (!b1_find_func_by_name(&mod, "plain", &fi))
        {
            fprintf(stderr, "FAIL [float128_refusal]: the plain function is missing from the IR module\n");
            ok = false;
        }
        else
        {
            for (uint32_t i = 0u; i < 5u; i += 1u)
            {
                if (b1_find_func_by_name(&mod, refused_names[i], &fi))
                {
                    fprintf(stderr, "FAIL [float128_refusal]: %s has an IR body\n", refused_names[i]);
                    ok = false;
                }
            }
            const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
            if (!vr.ok)
            {
                fprintf(stderr, "FAIL [float128_refusal]: verify err=%u (%s)\n", (unsigned)vr.err, vr.msg);
                ok = false;
            }
        }
        if (ok)
        {
            printf("[float128_refusal] PASS (5 of 6 fns refused as unsupported_expr, plain built)\n");
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1d: what B1 can't lower, which it must refuse rather than lower as something else (#5829). Each function whose
// name starts with r_ holds one such construct; the ones beside them, which hold its nearest relatives, must be built.
static bool b1_run_refusals(void)
{
    static const char* const src =
        "struct __attribute__((packed)) K { unsigned a : 7; int b : 29; int c : 4; };\n"
        "typedef int Wide __attribute__((aligned(32)));\n"
        "typedef int V __attribute__((vector_size(16)));\n"
        "typedef int V32 __attribute__((vector_size(32)));\n"
        "typedef __float128 Q;\n"
        "union U { int i; float f; };\n"
        "struct P { struct K *k; };\n"
        "_Atomic int at;\n"
        "_Atomic double ad;\n"
        "_Atomic _Bool ab;\n"
        "void done(int *);\n"
        "int k_near(struct K *k) { return k->a; }\n"
        "int k_straddles(struct K *k) { return k->b; }\n"
        "void k_straddling_store(struct K *k) { k->b = 5; }\n"
        "int k_atomic(void) { at += 2; at--; return at |= 1; }\n"
        "int r_atomic_mul(void) { return at *= 2; }\n"
        "int r_atomic_shift(void) { return at <<= 2; }\n"
        "double r_atomic_double(void) { return ad += 1; }\n"
        "int k_atomic_bool(void) { return ab |= 2; }\n"
        "int r_atomic_bool_add(void) { return ab += 1; }\n"
        "int r_atomic_bool_and(void) { return ab &= 2; }\n"
        "int r_atomic_bool_decrement(void) { return ab--; }\n"
        "int k_attribute(void) { int x __attribute__((unused)) = 3; __attribute__((__unused__)) static int y; return x + y; }\n"
        "int k_aligned(void) { int x __attribute__((aligned(64))) = 3; return x; }\n"
        "int k_alignas(void) { _Alignas(64) int x = 3; return x; }\n"
        "int k_aligned_typedef(void) { Wide x = 3; return x; }\n"
        "int r_mode(void) { typedef int B __attribute__((mode(QI))); return sizeof(B); }\n"
        "int r_cleanup(void) { int x __attribute__((cleanup(done))) = 3; return x; }\n"
        "int r_auto_type(int v) { __auto_type x = v; return x; }\n"
        "int k_empty_asm(int v) { __asm__ volatile(\"\" : \"+r\"(v) : : \"memory\"); return v; }\n"
        "int r_asm(int v) { __asm__ volatile(\"mfence\" : : : \"memory\"); return v; }\n"
        "void k_vector_asm(V* v) { V x = *v; __asm__(\"\" : \"+x\"(x)); *v = x; }\n"
        "int k_vector(V* v, V32* w, int i) { V x = *v + i; x[i & 3] = 2; w[1] = w[0] / 3 < w[1]; return (x > *v)[1] + w[1][i]; }\n"
        "V k_vector_list(int i) { return (V){ i, 2, i } << i; }\n"
        "V k_vector_builtin(V v) { return __builtin_shufflevector(v, v, 3, 2, 1, 0); }\n"
        "int r_builtin(double v) { return __builtin_signbit(v); }\n"
        "int r_register(int v) { register int x __asm__(\"r12\") = v; return x; }\n"
        "int k_builtin(unsigned v) { __builtin_prefetch(&v); return __builtin_popcount(v); }\n"
        "int k_vla(int n) { int a[n]; a[0] = n; return a[0]; }\n"
        "int k_vla_goto(int n) { int a[n]; a[0] = 0; more: a[0]++; if (a[0] < n) goto more; return a[0]; }\n"
        "int k_vla_block(int n) { int s = 1; if (n > 3) { s++; { int a[n]; a[0] = s; s += a[0]; } } while (n--) { s++; } return s; }\n"
        "int r_vla_do(int n) { int s = 0; do if (n > 3) { int a[n]; a[0] = s; s += a[0]; } while (n--); return s; }\n"
        "int r_vla_while(int n) { int s = 0; while (n--) { s++; { int a[n + 1]; a[0] = s; s += a[0]; } } return s; }\n"
        "int r_vla_else(int n) { int s = 0; for (; n--;) if (n > 3) s++; else { int a[n + 1]; a[0] = s; s += a[0]; } return s; }\n"
        "int r_vla_clause(int n) { int s = 0; for (int a[n], i = 0; i < n; i++) { a[i] = i; s += a[i]; } return s; }\n"
        "int r_vla_computed(int n) { static void *t[] = { &&x }; int a[n]; a[0] = 0; goto *t[a[0]]; x: return a[0]; }\n"
        "int r_vla_inner(int n) { int a[2][n]; a[0][0] = n; return a[0][0]; }\n"
        "int r_vla_extents(int n) { int a[n][n]; a[0][n - 1] = n; return a[0][n - 1]; }\n"
        "int k_vla_rows(int n) { int a[n][3]; a[1][2] = n; return a[1][2] + (int)sizeof a[0]; }\n"
        "int k_vla_effect(int *k, int n) { int a[(*k)++ + n][3], b = *k; a[1][2] = n; return a[1][2] + b; }\n"
        "int k_vla_parentheses(int n) { int (a)[n], (*(p))[3] = 0; a[1] = n; return a[1] + (p != 0); }\n"
        "int r_twice(int x) { extern int again(void *) __attribute__((returns_twice)); return again(&x) ? x : 1; }\n"
        "int k_seldom(int x) { extern int seldom(int) __attribute__((cold, noinline)); return x ? seldom(x) : 1; }\n"
        "int r_vla_block(int n) { int s = 0; for (int i = 0; i < n; i++) { int a[n]; a[0] = i; s += a[0]; } return s; }\n"
        "int r_vla_goto(int n) { int i = 0; again:; int a[n]; a[0] = i; if (i++ < n) goto again; return a[0]; }\n"
        "void *r_vla_address(int n) { int a[n]; a[0] = 1; return &a; }\n"
        "int r_vla_typeof(int n) { int a[n]; a[0] = 1; return sizeof(__typeof__(a)); }\n"
        "int r_vla_parameter(int n, int a[n][n]) { return a[1][0]; }\n"
        "int r_vla_entry(int n, int a[n++]) { return n; }\n"
        "int r_vla_sizeof(int n) { int a[n]; return sizeof a; }\n"
        "int r_vla_pointer(int n, void *p) { int (*q)[n] = p; return q[1][0]; }\n"
        "int k_proto(void) { int k_near(struct K *); struct K k = { 1 }; return k_near(&k); }\n"
        "int k_proto_later(void) { double later(float); return later(2); }\n"
        "int r_union_cast(int x) { return ((union U)x).i; }\n"
        "int r_null_by_builtin(int c, int x, int *p) { return *(c ? p : (void *)__builtin_constant_p(x)); }\n"
        "void *k_null_by_builtin(int c, int x, void *p) { return c ? p : (void *)__builtin_constant_p(x); }\n"
        "int k_struct_cast(struct P p) { return ((struct P)p).k->a; }\n"
        "int r_quad_and(Q a, Q b) { return a && b; }\n"
        "Q r_quad_pass(Q a) { return a; }\n";
    static const char* const refused[] = { "r_atomic_mul", "r_atomic_shift", "r_atomic_double", "r_mode",       "r_cleanup",
                                           "r_atomic_bool_add", "r_atomic_bool_and", "r_atomic_bool_decrement",
                                           "r_auto_type",  "r_asm",          "r_register",   "r_vla_inner",
                                           "r_vla_extents", "r_twice", "r_vla_block", "r_vla_goto", "r_vla_computed", "r_vla_clause", "r_vla_do", "r_vla_while", "r_vla_else", "r_vla_address", "r_vla_typeof", "r_vla_parameter", "r_vla_entry",
                                           "r_vla_sizeof", "r_vla_pointer",  "r_quad_and",   "r_quad_pass", "r_builtin",
                                           "r_union_cast", "r_null_by_builtin" };
    static const char* const built[] = { "k_near",      "k_straddles", "k_straddling_store", "k_atomic", "k_atomic_bool", "k_attribute", "k_aligned", "k_alignas",
                                         "k_aligned_typedef", "k_empty_asm", "k_builtin", "k_seldom", "k_vla", "k_vla_rows", "k_vla_effect", "k_vla_parentheses", "k_vla_goto", "k_vla_block", "k_proto", "k_proto_later", "k_vector", "k_vector_list", "k_vector_asm", "k_vector_builtin", "k_struct_cast", "k_null_by_builtin" };
    const uint32_t refused_count = (uint32_t)(sizeof(refused) / sizeof(refused[0]));
    const uint32_t built_count = (uint32_t)(sizeof(built) / sizeof(built[0]));
    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [refusals]: allocation failed\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("refusals", src, &mod, &ssa, &st) && st.total_fns == refused_count + built_count;
        for (uint32_t i = 0u; i < refused_count + built_count; i += 1u)
        {
            const bool refuse = i < refused_count;
            const char* const name = refuse ? refused[i] : built[i - refused_count];
            uint32_t fi = 0u;
            if (b1_find_func_by_name(&mod, name, &fi) == refuse)
            {
                fprintf(stderr, "FAIL [refusals]: %s %s\n", name, refuse ? "has an IR body" : "was refused");
                ok = false;
            }
        }
        if (ok)
        {
            printf("[refusals] PASS (%u functions refused, %u beside them built)\n", refused_count, built_count);
        }
        else
        {
            fprintf(stderr, "FAIL [refusals]: fns=%u refused=%u (want %u and %u)\n", st.total_fns, st.refused_fns,
                    refused_count + built_count, refused_count);
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1f: every access to a qualified object has its width, volatile and memory order in the IR (#6089). The machine code
// can't show that: `return *p;` is the same for int*, volatile int* and _Atomic int*. Each row is a function q_NAME and its
// memory operations in order, which are clang's at -O0, except that clang reads a bit-field by the byte and has atomic
// accesses of floating types.
typedef struct B1QualifierCase B1QualifierCase;
struct B1QualifierCase
{
    const char* name;
    const char* function; // @ is its name
    const char* accesses;
    const char* today; // what B1 makes instead, or NULL. The suite fails when that changes, so a fix deletes it
};

// Nothing before the functions needs the members of N, C and O, so they are still tokens when B1 starts.
static const char b1_qualifier_objects[] =
    "struct M { int m; short b : 5; int a[3]; volatile char v; _Atomic short t; };\n"
    "struct N { int id; volatile char v; _Atomic short t; };\n"
    "struct C { volatile struct M s; struct M* p; volatile struct M* q; int* volatile r; };\n"
    "struct O { struct M in; struct { _Atomic int n; }; _Atomic double d; };\n"
    "struct P { int m; int a[3]; };\n"
    "struct M2 { int b[2][3]; struct P s[2]; };\n"
    "const void* twice[] = { &(struct T { int w; volatile int v; }){ 1, 2 }, 0 };\n"
    "struct R { int p; volatile int a; struct { int q; volatile int u; }; struct { int i; volatile int j; } in; union { int x; volatile short y; }; };\n"
    "extern struct R r;\n"
    "typedef volatile int VI;\n"
    "typedef int AR[4];\n"
    "typedef int AR2[2][4];\n"
    "typedef int A64 __attribute__((aligned(64)));\n"
    "typedef struct { int x; } __attribute__((aligned(64))) A64S;\n"
    "#define WF_F8(p) int p##0, p##1, p##2, p##3, p##4, p##5, p##6, p##7;\n"
    "#define WF_F32(p) WF_F8(p##a) WF_F8(p##b) WF_F8(p##c) WF_F8(p##d)\n"
    "struct WideVol { WF_F32(w0) WF_F32(w1) WF_F32(w2) WF_F32(w3) volatile int tail; };\n"
    "struct WidePlain { WF_F32(p0) WF_F32(p1) WF_F32(p2) WF_F32(p3) int tail; };\n"
    "struct Deep0 { volatile int v; };\n"
    "struct Deep1 { struct Deep0 d; };\n"
    "struct Deep2 { struct Deep1 d; };\n"
    "struct Deep3 { struct Deep2 d; };\n"
    "struct Deep4 { struct Deep3 d; };\n"
    "struct Deep5 { struct Deep4 d; };\n"
    "struct Deep6 { struct Deep5 d; };\n"
    "struct Deep7 { struct Deep6 d; };\n"
    "struct Deep8 { struct Deep7 d; };\n"
    "struct Plain0 { int x; };\n"
    "struct Plain1 { struct Plain0 d; };\n"
    "struct Plain2 { struct Plain1 d; };\n"
    "extern volatile int vi;\n"
    "extern int pi;\n"
    "extern _Atomic int ai;\n"
    "extern _Atomic short as;\n"
    "extern volatile _Atomic int va;\n"
    "extern volatile struct M vm;\n"
    "extern volatile short vs[4];\n"
    "extern volatile AR vr;\n"
    "extern volatile AR2 vr2;\n"
    "extern volatile double vd;\n"
    "extern _Atomic long al;\n"
    "extern volatile unsigned char vb;\n"
    "extern _Atomic _Bool ab;\n"
    "extern _Atomic float af;\n"
    "extern _Atomic int aa[4];\n"
    "volatile int* vf(int);\n"
    "volatile int* vg(int);\n"
    "__typeof__(&vi) vf_typeof(void);\n"
    "extern __typeof__(&vi) gp_typeof;\n"
    "extern __typeof__(vi) gv_typeof;\n"
    "typedef __typeof__(&vi) vp_typeof_t;\n"
    "extern __typeof__(&vi) (*fp_typeof)(void);\n"
    "static inline int si_vol_param(volatile int* p) { return *p + *p; }\n"
    "static inline int si_typeof_param(__typeof__(&vi) p) { int a = *p; (void)a; return 1; }\n";

static const B1QualifierCase b1_qualifier_cases[] = {
    { "load", "int @(void) { return vi; }", "load i32 volatile", NULL },
    { "store", "void @(int v) { vi = v; }", "store i32 volatile", NULL },
    { "compound", "void @(void) { vi += 2; }", "load i32 volatile, store i32 volatile", NULL },
    { "post_increment", "int @(void) { return vi++; }", "load i32 volatile, store i32 volatile", NULL },
    { "pre_decrement", "int @(void) { return --vi; }", "load i32 volatile, store i32 volatile", NULL },
    { "narrow", "int @(void) { return vb; }", "load i8 volatile", NULL },
    { "narrow_compound", "void @(void) { vb += 2; }", "load i8 volatile, store i8 volatile", NULL },
    { "double_load", "double @(void) { return vd; }", "load f64 volatile", NULL },
    { "double_compound", "void @(void) { vd *= 2; }", "load f64 volatile, store f64 volatile", NULL },
    { "through_pointer", "int @(volatile int* p) { return *p; }", "load i32 volatile", NULL },
    { "store_through_pointer", "void @(volatile int* p) { *p = 1; }", "store i32 volatile", NULL },
    { "through_two", "int @(volatile int** p) { return **p; }", "load ptr, load i32 volatile", NULL },
    { "volatile_pointer", "int @(int* volatile* p) { return **p; }", "load ptr volatile, load i32", NULL },
    { "volatile_both", "int @(volatile int* volatile* p) { return **p; }", "load ptr volatile, load i32 volatile", NULL },
    { "through_cast", "int @(int* p) { return *(volatile int*)p; }", "load i32 volatile", NULL },
    { "cast_away", "int @(volatile int* p) { return *(int*)p; }", "load i32", NULL },
    { "typedef_name", "int @(VI* p) { return *p; }", "load i32 volatile", NULL },
    { "plain_beside", "int @(int* p) { return *p; }", "load i32", NULL },
    { "member", "int @(struct M* p) { return p->v; }", "load i8 volatile", NULL },
    { "plain_member", "int @(struct M* p) { return p->m; }", "load i32", NULL },
    { "member_of_volatile", "int @(volatile struct M* p) { return p->m; }", "load i32 volatile", NULL },
    { "store_member_of_volatile", "void @(volatile struct M* p) { p->m = 1; }", "store i32 volatile", NULL },
    { "bit_field", "int @(volatile struct M* p) { return p->b; }", "load i16 volatile", NULL },
    { "bit_field_store", "void @(volatile struct M* p) { p->b = 3; }", "load i16 volatile, store i16 volatile", NULL },
    { "member_behind_member", "int @(struct C* p) { return p->p->m; }", "load ptr, load i32", NULL },
    { "pointer_in_volatile", "int @(volatile struct C* p) { return p->p->m; }", "load ptr volatile, load i32", NULL },
    { "object_member", "int @(void) { return vm.m; }", "load i32 volatile", NULL },
    { "element", "int @(int i) { return vs[i]; }", "load i16 volatile", NULL },
    { "element_store", "void @(int i) { vs[i] = 1; }", "store i16 volatile", NULL },
    { "element_by_star", "int @(int i) { return *(vs + i); }", "load i16 volatile", NULL },
    { "row", "int @(volatile int (*p)[3], int i) { return p[i][1]; }", "load i32 volatile", NULL },
    { "stepped_pointer", "int @(volatile int* p) { return *p++; }", "load i32 volatile", NULL },
    { "void_cast", "void @(void) { (void)vi; }", "load i32 volatile", NULL },
    { "comma", "int @(void) { return (0, vi); }", "load i32 volatile", NULL },
    { "arm_values", "int @(int c) { return c ? vi : pi; }", "load i32 volatile, load i32", NULL },
    { "statement_expression", "int @(void) { return ({ vi; }); }", "load i32 volatile", NULL },
    { "local", "int @(void) { volatile int l = 1; l++; return l; }", "store i32 volatile, load i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "parameter", "int @(volatile int l) { return l; }", "store i32 volatile, load i32 volatile", NULL },
    { "struct_copy_to", "void @(volatile struct P* p, struct P* q) { *p = *q; }", "memcpy volatile", NULL },
    { "struct_copy_plain", "void @(struct P* p, struct P* q) { *p = *q; }", "memcpy", NULL },
    { "atomic_load", "int @(void) { return ai; }", "atomic.load i32 seq_cst", NULL },
    { "atomic_store", "void @(int v) { ai = v; }", "atomic.store i32 seq_cst", NULL },
    { "atomic_compound", "void @(void) { ai += 3; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_compound_value", "int @(void) { return ai += 3; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_or", "int @(void) { return ai |= 3; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_increment", "int @(_Atomic int* p) { return (*p)++; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_narrow", "int @(void) { return as; }", "atomic.load i16 seq_cst", NULL },
    { "atomic_narrow_compound", "void @(void) { as -= 2; }", "atomic.rmw i16 seq_cst", NULL },
    { "atomic_wide", "long @(void) { return al; }", "atomic.load i64 seq_cst", NULL },
    { "atomic_member", "int @(struct M* p) { return p->t; }", "atomic.load i16 seq_cst", NULL },
    { "atomic_member_store", "void @(struct M* p) { p->t = 4; }", "atomic.store i16 seq_cst", NULL },
    { "atomic_nested_member", "void @(struct O* p) { p->in.t += 4; }", "atomic.rmw i16 seq_cst", NULL },
    { "atomic_element", "void @(int i) { aa[i] += 1; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_pointer_to_pointer", "int @(int* _Atomic* p) { return **p; }", "atomic.load ptr seq_cst, load i32", NULL },
    { "atomic_through_two", "int @(_Atomic int** p) { return **p; }", "load ptr, atomic.load i32 seq_cst", NULL },
    { "volatile_atomic", "int @(void) { return va; }", "atomic.load i32 volatile seq_cst", NULL },
    { "volatile_atomic_store", "void @(void) { va = 1; }", "atomic.store i32 volatile seq_cst", NULL },
    { "volatile_atomic_compound", "void @(void) { va += 1; }", "atomic.rmw i32 volatile seq_cst", NULL },
    { "atomic_bool", "int @(void) { return ab; }", "atomic.load i8 seq_cst", NULL },
    { "atomic_member_of_unparsed", "void @(struct N* p) { p->t += 4; }", "atomic.rmw i16 seq_cst", NULL },
    { "atomic_anonymous_member", "void @(struct O* p) { p->n += 4; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_member_of_local", "void @(void* p) { struct L { int id; _Atomic int n; }* l = p; l->n += 4; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_address_and_back", "void @(void) { *&ai += 1; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_typeof", "void @(int* p) { *(__typeof__(ai)*)p += 1; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_arm", "int @(int c, _Atomic int* p, _Atomic int* q) { return *(c ? p : q); }", "atomic.load i32 seq_cst", NULL },
    { "atomic_arm_compound", "void @(int c, _Atomic int* p, _Atomic int* q) { *(c ? p : q) += 1; }", "atomic.rmw i32 seq_cst", NULL },
    { "atomic_float", "float @(void) { return af; }", "atomic.load i32 seq_cst", NULL },
    { "atomic_float_store", "void @(float v) { af = v; }", "atomic.store i32 seq_cst", NULL },
    { "atomic_double_member", "double @(struct O* p) { return p->d; }", "atomic.load i64 seq_cst", NULL },
    { "atomic_double_member_store", "void @(struct O* p, double v) { p->d = v; }", "atomic.store i64 seq_cst", NULL },
    { "atomic_local", "int @(int v) { _Atomic int x; x = v; return x; }", "atomic.store i32 seq_cst, atomic.load i32 seq_cst", NULL },
    { "atomic_local_by_typeof", "int @(int v) { __typeof__(ai) x; x = v; return x; }", "atomic.store i32 seq_cst, atomic.load i32 seq_cst", NULL },
    { "atomic_parameter", "int @(_Atomic int x) { return x; }", "store i32, atomic.load i32 seq_cst", NULL },
    { "atomic_initializer", "int @(int v) { _Atomic int x = v; return x; }", "store i32, atomic.load i32 seq_cst", NULL },
    { "atomic_list_initializer", "int @(int v) { struct { int id; _Atomic int n; } s = { 1, v }; return s.n; }", "store i32, store i32, atomic.load i32 seq_cst", NULL },
    { "atomic_bool_or", "void @(void) { ab |= 1; }", "atomic.rmw i8 seq_cst", NULL },
    { "builtin_acquire", "int @(int* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }", "atomic.load i32 acquire", NULL },
    { "builtin_release", "void @(int* p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }", "atomic.store i32 release", NULL },
    { "builtin_relaxed", "int @(int* p) { return __atomic_fetch_add(p, 1, __ATOMIC_RELAXED); }", "atomic.rmw i32 relaxed", NULL },
    { "builtin_exchange", "int @(int* p) { return __atomic_exchange_n(p, 1, __ATOMIC_ACQ_REL); }", "atomic.rmw i32 acq_rel", NULL },
    { "member_of_body_read_twice", "int @(struct T* p) { return p->v + p->w; }", "load i32 volatile, load i32", NULL },
    { "members_again", "int @(struct R* p) { return p->a + p->p + p->a + p->p; }", "load i32 volatile, load i32, load i32 volatile, load i32", NULL },
    { "members_of_object", "int @(void) { return r.a + r.p + r.a + r.p; }", "load i32 volatile, load i32, load i32 volatile, load i32", NULL },
    // A `?:` with a pointer arm points to a type with the qualifiers of both arms' (C17 6.5.15p6, #6148).
    { "address_and_back", "int @(void) { return *&vi; }", "load i32 volatile", NULL },
    { "address_of_member", "int @(volatile struct M* p) { return *&p->m; }", "load i32 volatile", NULL },
    { "address_stepped", "int @(int i) { return *(&vs[1] + i); }", "load i16 volatile", NULL },
    { "address_of_field", "int @(struct M* p) { return *&p->v; }", "load i8 volatile", NULL },
    { "address_plain", "int @(void) { return *&pi; }", "load i32", NULL },
    { "address_of_function", "int @(int c) { return *(&vf)(c); }", "load i32 volatile", NULL },
    { "arm_volatile_first", "int @(int c) { return *(c ? &vi : &pi); }", "load i32 volatile", NULL },
    { "arm_volatile_second", "int @(int c) { return *(c ? &pi : &vi); }", "load i32 volatile", NULL },
    { "arm_parameters", "int @(int c, int* p, volatile int* q) { return *(c ? p : q); }", "load i32 volatile", NULL },
    { "arm_null", "int @(int c, volatile int* q) { return *(c ? q : 0); }", "load i32 volatile", NULL },
    { "arm_null_first", "int @(int c, volatile int* q) { return *(c ? (void*)0 : q); }", "load i32 volatile", NULL },
    { "arm_condition", "int @(volatile int* p, int* q) { return *(p ?: q); }", "load i32 volatile", NULL },
    { "arm_condition_plain", "int @(int* p, volatile int* q) { return *(p ?: q); }", "load i32 volatile", NULL },
    { "arm_known", "int @(int* p, volatile int* q) { return *(1 ? p : q) + *(0 ? q : p); }", "load i32 volatile, load i32 volatile", NULL },
    { "arm_nested", "int @(int c, int d, int* p, volatile int* q) { return *(c ? p : d ? q : p); }", "load i32 volatile", NULL },
    { "arm_of_arrays", "int @(int c, short* p) { return (c ? vs : p)[1]; }", "load i16 volatile", NULL },
    { "arm_member", "int @(int c, struct M* p, volatile struct M* q) { return (c ? p : q)->m; }", "load i32 volatile", NULL },
    { "arm_through_two", "int @(int c, volatile int** p, volatile int** q) { return **(c ? p : q); }", "load ptr, load i32 volatile", NULL },
    { "arm_rows", "int @(int c, volatile int (*p)[3], volatile int (*q)[3]) { return (*(c ? p : q))[1]; }", "load i32 volatile", NULL },
    { "arm_functions", "int @(int c) { return *(c ? vf : vg)(c); }", "load i32 volatile", NULL },
    { "arm_store", "void @(int c, volatile int* q) { *(c ? q : &pi) = 1; }", "store i32 volatile", NULL },
    { "arm_plain", "int @(int c, int* p, const int* q) { return *(c ? p : q); }", "load i32", NULL },
    { "arm_cast_away", "int @(int c, volatile int* p) { return *(int*)(c ? p : &vi); }", "load i32", NULL },
    { "typeof", "int @(int* p) { __typeof__(vi)* q = p; return *q; }", "load i32 volatile", NULL },
    { "typeof_pointer", "int @(int* p) { __typeof__(&vi) q = p; return *q; }", "load i32 volatile", NULL },
    { "typeof_two", "int @(volatile int** p) { __typeof__(*p)* q = p; return **q; }", "load ptr, load i32 volatile", NULL },
    { "typeof_volatile_pointer", "int @(int** p) { __typeof__(int* volatile)* q = p; return **q; }", "load ptr volatile, load i32", NULL },
    { "typeof_array", "int @(int i) { __typeof__(vs)* q = &vs; return (*q)[i]; }", "load i16 volatile", NULL },
    { "typeof_cast", "int @(int* p) { return *(__typeof__(vi)*)p; }", "load i32 volatile", NULL },
    { "typeof_qualified", "int @(int* p) { const __typeof__(vi)* q = p; return *q; }", "load i32 volatile", NULL },
    { "typeof_plain", "int @(int* p) { __typeof__(pi)* q = p; return *q; }", "load i32", NULL },
    // #6229: volatile qualifiers through members, arrays, compound literals, copies, atomics and __typeof__.
    { "anonymous_members", "int @(struct R* p) { return p->u + p->q + p->u; }", "load i32 volatile, load i32, load i32 volatile", NULL },
    { "anonymous_members_of_object", "int @(void) { return r.u + r.q + r.u; }", "load i32 volatile, load i32, load i32 volatile", NULL },
    { "anonymous_union", "int @(struct R* p) { return p->y + p->x + p->y; }", "load i16 volatile, load i32, load i16 volatile", NULL },
    { "nested_members", "int @(struct R* p) { return p->in.j + p->in.i + p->in.j; }", "load i32 volatile, load i32, load i32 volatile", NULL },
    { "nested_members_of_object", "int @(void) { return r.in.j + r.in.i + r.in.j; }", "load i32 volatile, load i32, load i32 volatile", NULL },
    { "nested_member_store", "void @(struct R* p) { p->in.j = p->in.i = p->u = p->q; }", "load i32, store i32 volatile, store i32, store i32 volatile", NULL },
    { "member_of_unparsed", "int @(struct N* p) { return p->v; }", "load i8 volatile", NULL },
    { "member_array_of_volatile", "int @(volatile struct M* p, int i) { return p->a[i]; }", "load i32 volatile", NULL },
    { "nested_member", "int @(struct C* p) { return p->s.m; }", "load i32 volatile", NULL },
    { "volatile_behind_member", "int @(struct C* p) { return p->q->m; }", "load ptr, load i32 volatile", NULL },
    { "volatile_member_pointer", "int @(struct C* p) { return *p->r; }", "load ptr volatile, load i32", NULL },
    { "object_member_array", "int @(int i) { return vm.a[i]; }", "load i32 volatile", NULL },
    { "element_of_typedef", "int @(int i) { return vr[i]; }", "load i32 volatile", NULL },
    { "local_array", "int @(int i) { volatile int l[2]; l[0] = 1; l[1] = 2; return l[i]; }", "store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "compound_literal", "int @(int i) { return (volatile int[]){ 1, 2 }[i]; }", "store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "struct_copy_from", "void @(volatile struct P* p, struct P* q) { *q = *p; }", "memcpy volatile", NULL },
    { "builtin_volatile", "int @(volatile int* p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }", "atomic.load i32 volatile relaxed", NULL },
    { "builtin_volatile_store", "void @(volatile int* p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }", "atomic.store i32 volatile release", NULL },
    { "builtin_volatile_exchange", "int @(volatile int* p, int v) { return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL); }", "atomic.rmw i32 volatile acq_rel", NULL },
    { "builtin_volatile_fetch_add", "int @(volatile int* p) { return __atomic_fetch_add(p, 1, __ATOMIC_RELAXED); }", "atomic.rmw i32 volatile relaxed", NULL },
    { "builtin_volatile_cas", "int @(volatile int* p, int* e) { return __atomic_compare_exchange_n(p, e, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED); }", "load i32, atomic.cas i32 volatile seq_cst, store i32", NULL },
    { "builtin_volatile_array", "int @(void) { return __atomic_load_n(vr, __ATOMIC_RELAXED); }", "atomic.load i32 volatile relaxed", NULL },
    { "builtin_volatile_generic_load", "void @(volatile int* p, int* r) { __atomic_load(p, r, __ATOMIC_ACQUIRE); }", "atomic.load i32 volatile acquire, store i32", NULL },
    { "builtin_volatile_generic_store", "void @(volatile int* p, int* v) { __atomic_store(p, v, __ATOMIC_RELEASE); }", "load i32, atomic.store i32 volatile release", NULL },
    { "builtin_volatile_test_and_set", "int @(volatile char* p) { return __atomic_test_and_set(p, __ATOMIC_ACQ_REL); }", "atomic.rmw i8 volatile acq_rel", NULL },
    { "builtin_volatile_sync_add", "int @(volatile int* p) { return __sync_fetch_and_add(p, 1); }", "atomic.rmw i32 volatile seq_cst", NULL },
    { "builtin_volatile_c11_load", "int @(volatile _Atomic int* p) { return __c11_atomic_load(p, __ATOMIC_RELAXED); }", "atomic.load i32 volatile relaxed", NULL },
    { "local_pointer", "int @(int* v) { int* volatile l = v; return *l; }", "store ptr volatile, load ptr volatile, load i32", NULL },
    { "local_pointer_to_volatile", "int @(int* v) { volatile int* l = v; return *l; }", "load i32 volatile", NULL },
    { "local_pointers", "int @(int** v) { int *l = *v, *volatile *m = v, k = **m; return *l + k; }", "load ptr, load ptr volatile, load i32, load i32", NULL },
    { "local_static_pointer", "int @(void) { static int* volatile l; return *l; }", "load ptr volatile, load i32", NULL },
    { "parameter_in_brackets", "int @(int a[volatile 3]) { return a[1]; }", "store ptr volatile, load ptr volatile, load i32", NULL },
    { "atomic_member_pointer", "int @(struct { int* _Atomic p; }* s) { return *s->p; }", "atomic.load ptr seq_cst, load i32", NULL },
    { "atomic_pointer_stepped", "int @(volatile int* _Atomic* p) { return *(*p)++; }", "atomic.rmw i64 seq_cst, load i32 volatile", NULL },
    { "atomic_pointer_added", "int @(volatile int* _Atomic* p) { return *(*p += 2); }", "atomic.rmw i64 seq_cst, load i32 volatile", NULL },
    { "local_pointer_to_function", "void @(void (*f)(void)) { void (*volatile l)(void) = f; l(); }", "store ptr volatile, load ptr volatile", NULL },
    { "local_pointer_to_int_function", "int @(int (*f)(int)) { int (*volatile l)(int) = f; return (*l)(1); }", "store ptr volatile, load ptr volatile", NULL },
    { "parameter_pointer_to_function", "void @(void (*volatile f)(int)) { f(1); }", "store ptr volatile, load ptr volatile", NULL },
    { "pointer_to_pointer_to_function", "void @(void (*volatile* p)(int, ...)) { (*p)(1, 2); }", "load ptr volatile", NULL },
    { "function_with_volatile_result", "int @(volatile int* (*f)(void)) { return *f(); }", "load i32 volatile", NULL },
    { "arm_integer_first", "int @(int c, volatile int* q) { return *(c ? 0 : q); }", "load i32 volatile", NULL },
    { "typeof_param", "int @(__typeof__(&vi) p) { int a = *p; (void)a; return 1; }", "load i32 volatile", NULL },
    { "typeof_param_volatile", "int @(volatile __typeof__(&vi) p) { return *p; }", "store ptr volatile, load ptr volatile, load i32 volatile", NULL },
    { "typeof_return", "int @(void) { int a = *vf_typeof(); (void)a; return 1; }", "load i32 volatile", NULL },
    { "typeof_global_ptr", "int @(void) { return *gp_typeof; }", "load ptr, load i32 volatile", NULL },
    { "typeof_global_obj", "int @(void) { return gv_typeof; }", "load i32 volatile", NULL },
    { "typeof_typedef_param", "int @(vp_typeof_t p) { return *p; }", "load i32 volatile", NULL },
    { "typeof_fnptr_return", "int @(void) { return *fp_typeof(); }", "load ptr, load i32 volatile", NULL },
    { "static_inline_vol_param", "int @(volatile int* p) { return si_vol_param(p); }", "load i32 volatile, load i32 volatile", NULL },
    { "static_inline_typeof_param", "int @(__typeof__(&vi) p) { return si_typeof_param(p); }", "load i32 volatile", NULL },
    { "local_struct_members", "int @(void* raw) { struct LS { int a; volatile int b; struct { int c; volatile short d; }; }* p = raw; return p->b + p->a + p->d + p->c; }", "load i32 volatile, load i32, load i16 volatile, load i32", NULL },
    { "local_struct_object", "int @(void) { struct LO { int a; volatile int b; } s = { 1, 2 }; return s.b + s.b; }", "store i32, store i32 volatile, load i32 volatile, load i32 volatile", NULL },
    { "list_beside_volatile", "void @(int v) { struct M s = { .m = v, .v = 1 }; (void)s; }", "store i32, store i8 volatile", NULL },
    { "list_volatile_vector", "void @(int v) { struct { volatile int v __attribute__((vector_size(16))); int k; } s = { v, 1, 2, 3, 4 }; (void)s.k; }", "store v128 volatile, store i32", NULL },
    { "list_designated_again", "void @(int v) { volatile struct P s = { .a = { v, 2 }, .a[1] = v }; }", "store i32 volatile, store i32 volatile, store i32 volatile", NULL },
    { "list_volatile_range", "void @(int v) { volatile AR s = { [0 ... 2] = v, 3 }; }", "store i32 volatile, store i32 volatile, store i32 volatile, store i32 volatile", NULL },
    { "list_string", "void @(void) { volatile char s[4] = \"ab\"; }", "memcpy volatile", NULL },
    { "member_2d_array_of_volatile", "int @(volatile struct M2* p, int i, int j) { return p->b[i][j]; }", "load i32 volatile", NULL },
    { "member_struct_array_of_volatile", "int @(volatile struct M2* p, int i) { return p->s[i].m; }", "load i32 volatile", NULL },
    { "nested_member_array", "int @(struct C* p, int i) { return p->s.a[i]; }", "load i32 volatile", NULL },
    { "element_of_typedef_2d", "int @(int i, int j) { return vr2[i][j]; }", "load i32 volatile", NULL },
    { "local_array_2d", "int @(int i, int j) { volatile int l[2][2]; l[0][1] = 1; return l[i][j]; }", "store i32 volatile, load i32 volatile", NULL },
    { "compound_literal_2d", "int @(int i, int j) { return (volatile int[2][2]){ { 1, 2 }, { 3, 4 } }[i][j]; }", "store i32 volatile, store i32 volatile, store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "compound_literal_struct", "int @(int i) { return (volatile struct P){ 1, { 2, 3, 4 } }.a[i]; }", "store i32 volatile, store i32 volatile, store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "grouped_cast_array_ptr", "int @(int (*p)[3], int i) { volatile int (*q)[3] = (volatile int (*)[3])p; return q[0][i]; }", "load i32 volatile", NULL },
    { "grouped_local_array", "int @(int i) { volatile int (l)[2] = { 1, 2 }; return l[i]; }", "store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "compound_literal_aligned_volatile", "int @(void) { return (volatile A64){ 1 }; }", "store i32 volatile, load i32 volatile", NULL },
    { "compound_literal_aligned_array_volatile", "int @(int i) { return (volatile A64S[]){ { 1 }, { 2 } }[i].x; }", "store i32 volatile, store i32 volatile, load i32 volatile", NULL },
    { "struct_copy_with_volatile_member", "void @(struct R* p, struct R* q) { *q = *p; }", "memcpy volatile", NULL },
    { "struct_copy_wide_step_bound", "void @(struct WideVol* p, struct WideVol* q) { *q = *p; }", "memcpy volatile", NULL },
    { "struct_copy_wide_plain_bound", "void @(struct WidePlain* p, struct WidePlain* q) { *q = *p; }", "memcpy volatile", NULL },
    { "struct_copy_deep_stack_bound", "void @(struct Deep8* p, struct Deep8* q) { *q = *p; }", "memcpy volatile", NULL },
    { "struct_copy_nested_plain", "void @(struct Plain2* p, struct Plain2* q) { *q = *p; }", "memcpy", NULL },
    // #6230: an object is read where nobody uses its value.
    { "statement", "void @(void) { vi; }", "load i32 volatile", NULL },
    { "atomic_statement", "void @(void) { ai; }", "atomic.load i32 seq_cst", NULL },
    { "volatile_atomic_statement", "void @(void) { va; }", "atomic.load i32 volatile seq_cst", NULL },
    { "plain_statement", "void @(void) { pi; (void)pi; pi, 1; }", "", NULL },
    { "nested_member_statement", "void @(struct C* p) { p->s.m; }", "load i32 volatile", NULL },
    { "arm_statement", "void @(int c) { *(c ? &pi : &vi); }", "load i32 volatile", NULL },
    { "comma_left", "int @(void) { return vi, pi; }", "load i32 volatile, load i32", NULL },
    { "for_parts", "void @(void) { for (vi; ai; vs[1]) { } }", "load i32 volatile, atomic.load i32 seq_cst, load i16 volatile", NULL },
    { "void_cast_back", "void @(void) { (void)*&vi; }", "load i32 volatile", NULL },
    { "void_cast_assignment", "void @(volatile struct P* p, struct P* q) { (void)(*p = *q); }", "memcpy volatile", NULL },
    { "block_statements", "void @(void) { ({ vi; vb; }); }", "load i32 volatile, load i8 volatile", NULL },
    { "mixed_commas", "int @(int i) { return pi, vi, pi, vs[i], i; }", "load i32 volatile, load i16 volatile", NULL },
    { "mixed_members", "void @(struct M* p, volatile struct M* q) { p->m; q->m; p->v; (void)p->m; }", "load i32 volatile, load i8 volatile", NULL },
    { "mixed_arms", "void @(int c) { *(c ? &pi : &pi); c ? (void)vi : (void)pi; }", "load i32 volatile", NULL },
    { "array_names", "void @(int i) { vr; vm.a; vs + i; &vs[i]; }", "", NULL },
    { "elements", "void @(int i) { vs[i]; vm.a[i]; aa[i]; }", "load i16 volatile, load i32 volatile, atomic.load i32 seq_cst", NULL },
    // The typer has no type for this builtin, which B1 knows. The compile goes on, and what the pointer names is read.
    { "untyped_builtin", "void @(int* d, int* s) { ((volatile int*)__builtin_memcpy(d, s, 8))[1]; }", "load i32 volatile", NULL },
};

// The memory operations of FN: the operation, the type of what it moves, volatile and the memory order. A memset isn't among
// them, since B1 only zeroes an object with it before the initializer.
static void b1_accesses(const WfOptFunc* fn, char* text, size_t size)
{
    size_t n = 0u;
    text[0] = '\0';
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        const WfOptBlock* const block = &fn->blocks[b];
        for (uint32_t i = block->inst_off; i < block->inst_off + block->inst_count && n < size; i += 1u)
        {
            const WfOptInst* const ins = &fn->insts[i];
            const uint8_t op = ins->op;
            const bool stores = op == WF_IR_OP_STORE || op == WF_IR_OP_ATOMIC_STORE;
            const bool copies = op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_AGG_STORE;
            if (stores || copies || op == WF_IR_OP_LOAD || op == WF_IR_OP_ATOMIC_LOAD || op == WF_IR_OP_ATOMIC_RMW || op == WF_IR_OP_ATOMIC_CAS)
            {
                const uint8_t ty = stores ? (ins->op1 < fn->inst_count ? fn->insts[ins->op1].ty : WF_IR_TY_VOID) : ins->ty;
                const uint8_t order = wf_ir_get_mo(ins->flags);
                n += (size_t)snprintf(text + n, size - n, "%s%s%s%s%s%s%s", n != 0u ? ", " : "", wf_ir_op_names[op], copies ? "" : " ", copies ? "" : wf_ir_type_names[ty],
                                      (ins->flags & BUSTER_WF_IR_F_VOLATILE) != 0u ? " volatile" : "", order != WF_IR_MO_NONE ? " " : "",
                                      order != WF_IR_MO_NONE ? wf_ir_mo_names[order] : "");
            }
        }
    }
}

static bool b1_run_qualifiers(void)
{
    static char src[1u << 17];
    const uint32_t count = (uint32_t)(sizeof(b1_qualifier_cases) / sizeof(b1_qualifier_cases[0]));
    size_t n = (size_t)snprintf(src, sizeof(src), "%s", b1_qualifier_objects);
    for (uint32_t i = 0u; i < count && n < sizeof(src); i += 1u)
    {
        const B1QualifierCase* const c = &b1_qualifier_cases[i];
        const char* const at = strchr(c->function, '@');
        n += (size_t)snprintf(src + n, sizeof(src) - n, "%.*sq_%s%s\n", (int)(at - c->function), c->function, c->name, at + 1);
    }
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    uint32_t known = 0u;
    bool ok = n < sizeof(src) && wf_opt_mod_init(&mod, UINT64_C(8) << 20);
    if (!ok || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [qualifiers]: no room for the unit\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("qualifiers", src, &mod, &ssa, &st);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const B1QualifierCase* const c = &b1_qualifier_cases[i];
            const char* const want = c->today != NULL ? c->today : c->accesses;
            char name[64];
            char accesses[512] = "";
            uint32_t fi = 0u;
            snprintf(name, sizeof(name), "q_%s", c->name);
            const bool built = b1_find_func_by_name(&mod, name, &fi);
            if (built)
            {
                b1_accesses(&mod.funcs[fi], accesses, sizeof(accesses));
            }
            known += c->today != NULL ? 1u : 0u;
            if (!built || strcmp(accesses, want) != 0)
            {
                fprintf(stderr, "FAIL [qualifiers]: %s: `%s`, not `%s`%s\n    %s\n", c->name, built ? accesses : "refused", want,
                        built && strcmp(accesses, c->accesses) == 0 ? ": that is right now, so delete what its row says of today" : "", c->function);
                ok = false;
            }
        }
        if (ok)
        {
            printf("[qualifiers] PASS (%u functions at -O%u, %u of them known to be wrong)\n", count, b1_level == WF_OPT_O1 ? 1u : 2u, known);
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1f-asm: extended GNU asm memory-effect and volatile-template controls (#6802, #6803, #6940).
// Verifies exact IR memory op flags/count/order, inline_asm/keep presence, B2 live_bits retention vs DCE,
// and explicit refusal of _Atomic memory operands across volatile and ordinary non-volatile controls.
typedef struct B1AsmEffectCase B1AsmEffectCase;
struct B1AsmEffectCase
{
    const char* name;
    const char* function; // @ is its name
    const char* accesses;
    uint32_t inline_asm_cnt;
    uint32_t keep_cnt;
    uint32_t live_loads;
    uint32_t live_stores;
    uint32_t live_subs;
};

static const B1AsmEffectCase b1_asm_effect_cases[] = {
    {
        "vol_read2",
        "int @(volatile int* vp) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*vp) : \"cc\"); return r; }",
        "load i32 volatile, load i32 volatile",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "plain_read2",
        "int @(int* p) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*p) : \"cc\"); return r; }",
        "load i32, load i32",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "asmvol_read2",
        "int @(int* p) { int r; __asm__ volatile(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*p) : \"cc\"); return r; }",
        "load i32 volatile, load i32 volatile",
        2u,
        2u,
        2u,
        0u,
        0u,
    },
    {
        "vol_member_read2",
        "int @(volatile struct M* p) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(p->m) : \"cc\"); return r; }",
        "load i32 volatile, load i32 volatile",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "plain_member_read2",
        "int @(struct M* p) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(p->m) : \"cc\"); return r; }",
        "load i32, load i32",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "vol_field_read2",
        "int @(struct M* p) { int r; __asm__(\"movzbl %[m], %[o]; addb %[m], %b[o]\" : [o] \"=&q\"(r) : [m] \"m\"(p->v) : \"cc\"); return r; }",
        "load i8 volatile, load i8 volatile",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "vol_elem_read2",
        "int @(int i) { int r; __asm__(\"movzwl %[m], %[o]; addw %[m], %w[o]\" : [o] \"=&r\"(r) : [m] \"m\"(vs[i]) : \"cc\"); return r; }",
        "load i16 volatile, load i16 volatile",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "vol_arm_read2",
        "int @(int c, int* p, volatile int* q) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*(c ? p : q)) : \"cc\"); return r; }",
        "load i32 volatile, load i32 volatile",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "cast_away_read2",
        "int @(volatile int* vp) { int r; __asm__(\"movl %[m], %[o]; addl %[m], %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*(int*)vp) : \"cc\"); return r; }",
        "load i32, load i32",
        0u,
        0u,
        2u,
        0u,
        0u,
    },
    {
        "vol_write2",
        "void @(volatile int* vp, int a, int b) { __asm__(\"movl %[a], %[mo]; movl %[b], %[mo]\" : [mo] \"=m\"(*vp) : [a] \"r\"(a), [b] \"r\"(b)); }",
        "store i32 volatile, store i32 volatile",
        0u,
        0u,
        0u,
        2u,
        0u,
    },
    {
        "asmvol_write2",
        "void @(int* p, int a, int b) { __asm__ volatile(\"movl %[a], %[mo]; movl %[b], %[mo]\" : [mo] \"=m\"(*p) : [a] \"r\"(a), [b] \"r\"(b)); }",
        "store i32 volatile, store i32 volatile",
        2u,
        1u,
        0u,
        2u,
        0u,
    },
    {
        "plain_write2",
        "void @(int* p, int a, int b) { __asm__(\"movl %[a], %[mo]; movl %[b], %[mo]\" : [mo] \"=m\"(*p) : [a] \"r\"(a), [b] \"r\"(b)); }",
        "store i32, store i32",
        0u,
        0u,
        0u,
        2u,
        0u,
    },
    {
        "vol_local_write2",
        "int @(int a, int b) { volatile int x = 0; __asm__(\"movl %[a], %[mo]; movl %[b], %[mo]\" : [mo] \"=m\"(x) : [a] \"r\"(a), [b] \"r\"(b)); return x; }",
        "store i32 volatile, store i32 volatile, store i32 volatile, load i32 volatile",
        0u,
        0u,
        1u,
        3u,
        0u,
    },
    {
        "vol_rmw2",
        "void @(volatile int* vp, int a, int b) { __asm__(\"addl %[a], %[mo]; subl %[b], %[mo]\" : [mo] \"+m\"(*vp) : [a] \"r\"(a), [b] \"r\"(b) : \"cc\"); }",
        "load i32 volatile, store i32 volatile, load i32 volatile, store i32 volatile",
        0u,
        0u,
        2u,
        2u,
        1u,
    },
    {
        "plain_rmw2",
        "void @(int* p, int a, int b) { __asm__(\"addl %[a], %[mo]; subl %[b], %[mo]\" : [mo] \"+m\"(*p) : [a] \"r\"(a), [b] \"r\"(b) : \"cc\"); }",
        "load i32, store i32, load i32, store i32",
        0u,
        0u,
        2u,
        2u,
        1u,
    },
    {
        "vol_unused_reg",
        "void @(int a, int b) { int u; __asm__ volatile(\"movl %[a], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(u) : [a] \"r\"(a), [b] \"r\"(b) : \"cc\"); }",
        "",
        2u,
        1u,
        0u,
        0u,
        1u,
    },
    {
        "plain_unused_reg",
        "void @(int a, int b) { int u; __asm__(\"movl %[a], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(u) : [a] \"r\"(a), [b] \"r\"(b) : \"cc\"); }",
        "",
        0u,
        0u,
        0u,
        0u,
        0u,
    },
    {
        "vol_unused_reg_plain_mem",
        "void @(int* p, int b) { int u; __asm__ volatile(\"movl %[m], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(u) : [m] \"m\"(*p), [b] \"r\"(b) : \"cc\"); }",
        "load i32 volatile",
        2u,
        2u,
        1u,
        0u,
        1u,
    },
    {
        "plain_unused_reg_plain_mem",
        "void @(int* p, int b) { int u; __asm__(\"movl %[m], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(u) : [m] \"m\"(*p), [b] \"r\"(b) : \"cc\"); }",
        "load i32",
        0u,
        0u,
        0u,
        0u,
        0u,
    },
    {
        "plain_unused_reg_vol_mem",
        "void @(volatile int* vp, int b) { int u; __asm__(\"movl %[m], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(u) : [m] \"m\"(*vp), [b] \"r\"(b) : \"cc\"); }",
        "load i32 volatile",
        0u,
        0u,
        1u,
        0u,
        0u,
    },
    {
        "plain_unused_reg_vol_elem",
        "void @(volatile int* p) { int a; __asm__(\"movl %1,%0; addl $1,%0\" : \"=&r\"(a) : \"m\"(p[9]) : \"cc\"); }",
        "load i32 volatile",
        0u,
        0u,
        1u,
        0u,
        0u,
    },
    {
        "asmvol_local_write2",
        "int @(int a, int b) { int x = 0; __asm__ volatile(\"movl %[a], %[mo]; movl %[b], %[mo]\" : [mo] \"=m\"(x) : [a] \"r\"(a), [b] \"r\"(b)); return x; }",
        "store i32 volatile, store i32 volatile, load i32 volatile",
        2u,
        1u,
        1u,
        2u,
        0u,
    },
    {
        "lea_vol_mem",
        "long @(volatile int* vp) { long r; __asm__(\"leaq %[m], %[o]\" : [o] \"=r\"(r) : [m] \"m\"(*vp)); return r; }",
        "",
        0u,
        0u,
        0u,
        0u,
        0u,
    },
    {
        "atomic_reg_in",
        "int @(_Atomic int* ap, int b) { int r; __asm__(\"movl %[a], %[o]; subl %[b], %[o]\" : [o] \"=&r\"(r) : [a] \"r\"(*ap), [b] \"r\"(b) : \"cc\"); return r; }",
        "atomic.load i32 seq_cst",
        0u,
        0u,
        0u,
        0u,
        1u,
    },
};

static bool b1_run_asm_effects(void)
{
    static char src[1u << 16];
    const uint32_t count = (uint32_t)(sizeof(b1_asm_effect_cases) / sizeof(b1_asm_effect_cases[0]));
    size_t n = (size_t)snprintf(src, sizeof(src), "%s", b1_qualifier_objects);
    for (uint32_t i = 0u; i < count && n < sizeof(src); i += 1u)
    {
        const B1AsmEffectCase* const c = &b1_asm_effect_cases[i];
        const char* const at = strchr(c->function, '@');
        n += (size_t)snprintf(src + n, sizeof(src) - n, "%.*sae_%s%s\n", (int)(at - c->function), c->function, c->name, at + 1);
    }
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vscratch;
    memset(&vscratch, 0, sizeof(vscratch));
    bool ok = n < sizeof(src) && wf_opt_mod_init(&mod, UINT64_C(8) << 20);
    if (!ok || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) || !wf_opt_ir_arena_init(&vscratch, UINT64_C(64) << 20))
    {
        fprintf(stderr, "FAIL [asm_effects]: no room for the unit\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        B2xCode code;
        memset(&code, 0, sizeof(code));
        ok = b1_compile_and_build_mem("asm_effects", src, &mod, &ssa, &st) && st.refused_fns == 0u &&
             wf_opt_verify_module(&vscratch, &mod).ok && wf_b2_soa_build_from_mod(&mod, &code.soa, UINT64_C(64) << 20);
        code.soa_ok = ok;
        ok = ok && wf_b2_work_init_ex(&code.work, UINT64_C(64) << 20, false);
        code.work_ok = ok;
        if (ok)
        {
            code.work.syms = mod.syms;
        }
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            const B1AsmEffectCase* const c = &b1_asm_effect_cases[i];
            char name[64];
            char accesses[512] = "";
            uint32_t fi = 0u;
            snprintf(name, sizeof(name), "ae_%s", c->name);
            const bool built = b1_find_func_by_name(&mod, name, &fi);
            uint32_t inline_asm_cnt = 0u;
            uint32_t keep_cnt = 0u;
            uint32_t live_loads = 0u;
            uint32_t live_stores = 0u;
            uint32_t live_subs = 0u;
            WfOptB2VerifyErr verr;
            memset(&verr, 0, sizeof(verr));
            verr.ok = true;
            bool b2_ok = false;
            if (built)
            {
                const WfOptFunc* const fn = &mod.funcs[fi];
                WfOptB2FuncOut out;
                memset(&out, 0, sizeof(out));
                b1_accesses(fn, accesses, sizeof(accesses));
                const bool ran = wf_b2_soa_run_func(&code.work, &code.soa.funcs[fi], fi, WF_B2_K_ALL, true, &out);
                b2_ok = ran && wf_b2_verify_live_dce(&vscratch, fn, fi, &out, &verr) && wf_b2_verify_match(&vscratch, fn, fi, &out, &verr) &&
                        wf_b2_verify_ra(&vscratch, fn, fi, &out, &verr);
                for (uint32_t k = 0u; ran && k < fn->inst_count; k += 1u)
                {
                    const WfOptInst* const ins = &fn->insts[k];
                    const bool live = out.live_bits != NULL && wf_b2_bit_get(out.live_bits, k);
                    if (ins->op == WF_IR_OP_INLINE_ASM)
                    {
                        inline_asm_cnt += 1u;
                    }
                    else if (ins->op == WF_IR_OP_X86_SYS && wf_ir_vec_what(wf_ir_aux_lo(fn->aux[k].imm_u64)) == WF_X86_KEEP)
                    {
                        keep_cnt += 1u;
                    }
                    else if (live && ins->op == WF_IR_OP_LOAD)
                    {
                        live_loads += 1u;
                    }
                    else if (live && ins->op == WF_IR_OP_STORE)
                    {
                        live_stores += 1u;
                    }
                    else if (live && ins->op == WF_IR_OP_SUB)
                    {
                        live_subs += 1u;
                    }
                }
            }
            if (!built || !b2_ok || strcmp(accesses, c->accesses) != 0 || inline_asm_cnt != c->inline_asm_cnt || keep_cnt != c->keep_cnt ||
                live_loads != c->live_loads || live_stores != c->live_stores || live_subs != c->live_subs)
            {
                fprintf(stderr,
                        "FAIL [asm_effects]: %s: built=%u b2=%u(%s:%s) accesses=`%s` (want `%s`) iasm=%u/%u keep=%u/%u live=(ld=%u/%u st=%u/%u sub=%u/%u)\n",
                        c->name, (unsigned)built, (unsigned)b2_ok, verr.stage != NULL ? verr.stage : "-", verr.msg != NULL ? verr.msg : "-",
                        accesses, c->accesses, inline_asm_cnt, c->inline_asm_cnt, keep_cnt, c->keep_cnt,
                        live_loads, c->live_loads, live_stores, c->live_stores, live_subs, c->live_subs);
                ok = false;
            }
        }
        b2x_free(&code);
        // Also verify _Atomic memory operands are explicitly refused by B1 (never silently stripped of atomic ordering).
        if (ok)
        {
            static const char atomic_mem_src[] =
                "int ae_atomic_mem_in(_Atomic int* ap) { int r; __asm__(\"movl %[m], %[o]; addl $1, %[o]\" : [o] \"=&r\"(r) : [m] \"m\"(*ap) : \"cc\"); return r; }\n"
                "void ae_atomic_mem_out(_Atomic int* ap, int a) { __asm__(\"movl %[a], %[mo]; addl $1, %[mo]\" : [mo] \"=m\"(*ap) : [a] \"r\"(a) : \"cc\"); }\n";
            wf_opt_mod_reset(&mod);
            WfB1Stats ast;
            memset(&ast, 0, sizeof(ast));
            if (b1_compile_and_build_mem("asm_effects_atomic_mem", atomic_mem_src, &mod, &ssa, &ast))
            {
                ok = ast.total_fns == 2u && ast.refused_fns == 2u;
                if (!ok)
                {
                    fprintf(stderr, "FAIL [asm_effects]: _Atomic memory operands were not refused (total=%u refused=%u)\n", ast.total_fns, ast.refused_fns);
                }
            }
            else
            {
                // Front-end rejected _Atomic memory operands directly (expected when -O0 and B1 share wf_asm_ext_parse_cold).
                ok = b1_eng.failed;
            }
        }
        if (ok)
        {
            printf("[asm_effects] PASS (%u functions + 2 _Atomic memory refusals)\n", count);
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

typedef struct B1VolMemoCase
{
    const char* fn_name;
    const char* want_accesses;
    bool want_live_vol;
} B1VolMemoCase;

static bool b1_check_vol_memo_unit(const char* tag, const char* src, bool warm_reset,
                                   const B1VolMemoCase* cases, uint32_t case_count)
{
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vscratch;
    memset(&vscratch, 0, sizeof(vscratch));
    bool ok = wf_opt_mod_init(&mod, UINT64_C(8) << 20);
    if (!ok || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) || !wf_opt_ir_arena_init(&vscratch, UINT64_C(64) << 20))
    {
        fprintf(stderr, "FAIL [vol_memo:%s]: out of memory\n", tag);
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        if (warm_reset)
        {
            wf_engine_reset_warm(&b1_eng);
            ok = wf_load_source_buf_into_slab(&b1_eng, tag, (const uint8_t*)src, (uint64_t)strlen(src)) &&
                 wf_compile_memory(&b1_eng, false) && b1_build_unit(&b1_eng, &mod, &ssa, &st);
        }
        else
        {
            ok = b1_compile_and_build_mem(tag, src, &mod, &ssa, &st);
        }
        B2xCode code;
        memset(&code, 0, sizeof(code));
        ok = ok && st.refused_fns == 0u && wf_opt_verify_module(&vscratch, &mod).ok &&
             wf_b2_soa_build_from_mod(&mod, &code.soa, UINT64_C(64) << 20);
        code.soa_ok = ok;
        ok = ok && wf_b2_work_init_ex(&code.work, UINT64_C(64) << 20, false);
        code.work_ok = ok;
        if (ok)
        {
            code.work.syms = mod.syms;
        }
        for (uint32_t i = 0u; ok && i < case_count; i += 1u)
        {
            const B1VolMemoCase* const c = &cases[i];
            uint32_t fi = 0u;
            char accesses[512] = "";
            const bool built = b1_find_func_by_name(&mod, c->fn_name, &fi);
            WfOptB2VerifyErr verr;
            memset(&verr, 0, sizeof(verr));
            verr.ok = true;
            bool b2_ok = false;
            uint32_t live_vol = 0u;
            if (built)
            {
                const WfOptFunc* const fn = &mod.funcs[fi];
                WfOptB2FuncOut out;
                memset(&out, 0, sizeof(out));
                b1_accesses(fn, accesses, sizeof(accesses));
                const bool ran = wf_b2_soa_run_func(&code.work, &code.soa.funcs[fi], fi, WF_B2_K_ALL, true, &out);
                b2_ok = ran && wf_b2_verify_live_dce(&vscratch, fn, fi, &out, &verr) &&
                        wf_b2_verify_match(&vscratch, fn, fi, &out, &verr) &&
                        wf_b2_verify_ra(&vscratch, fn, fi, &out, &verr) && verr.ok;
                for (uint32_t k = 0u; ran && k < fn->inst_count; k += 1u)
                {
                    const WfOptInst* const ins = &fn->insts[k];
                    if ((ins->flags & BUSTER_WF_IR_F_VOLATILE) != 0u && out.live_bits != NULL &&
                        wf_b2_bit_get(out.live_bits, k))
                    {
                        live_vol += 1u;
                    }
                }
            }
            const bool vol_ok = c->want_live_vol ? (live_vol > 0u) : (live_vol == 0u);
            if (!built || !b2_ok || strcmp(accesses, c->want_accesses) != 0 || !vol_ok)
            {
                fprintf(stderr,
                        "FAIL [vol_memo:%s] %s: built=%u b2=%u(%s:%s) accesses=`%s` (want `%s`) live_vol=%u (want %s)\n",
                        tag, c->fn_name, (unsigned)built, (unsigned)b2_ok, verr.stage != NULL ? verr.stage : "-",
                        verr.msg != NULL ? verr.msg : "-", accesses, c->want_accesses, live_vol,
                        c->want_live_vol ? ">0" : "0");
                ok = false;
            }
        }
        b2x_free(&code);
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1f-volmemo: regression controls for module-scoped wf_b1_struct_has_volatile_cold memoization (#6523).
// Covers nested arrays/records, repeated cached positive & negative answers across multiple functions, delayed/late
// record definitions, function-local structs, bounded-walk conservative positives (depth>=8 and steps>=128), B2
// volatile effect survival vs ordinary non-volatile lowering, and multi-TU batch sid reuse via wf_engine_reset_warm.
static bool b1_run_volatile_struct_memo(void)
{
    static const char unit1_src[] =
        "#define WF_M8(p) int p##0, p##1, p##2, p##3, p##4, p##5, p##6, p##7;\n"
        "#define WF_M32(p) WF_M8(p##a) WF_M8(p##b) WF_M8(p##c) WF_M8(p##d)\n"
        "struct MemoVolLeaf { int a; volatile int v; };\n"
        "struct MemoVolArr { struct MemoVolLeaf items[2]; int tail; };\n"
        "struct MemoPlainLeaf { int a; int v; };\n"
        "struct MemoPlainArr { struct MemoPlainLeaf items[2]; int tail; };\n"
        "struct MemoSmallArrVol { volatile short s[2]; int a; };\n"
        "struct MemoSmallArrPlain { short s[2]; int a; };\n"
        "struct MemoWideBound { WF_M32(a0) WF_M32(a1) WF_M32(a2) WF_M32(a3) int extra; };\n"
        "struct MemoDeep0 { int x; };\n"
        "struct MemoDeep1 { struct MemoDeep0 d; };\n"
        "struct MemoDeep2 { struct MemoDeep1 d; };\n"
        "struct MemoDeep3 { struct MemoDeep2 d; };\n"
        "struct MemoDeep4 { struct MemoDeep3 d; };\n"
        "struct MemoDeep5 { struct MemoDeep4 d; };\n"
        "struct MemoDeep6 { struct MemoDeep5 d; };\n"
        "struct MemoDeep7 { struct MemoDeep6 d; };\n"
        "struct MemoDeep8 { struct MemoDeep7 d; };\n"
        "struct MemoLateVol;\n"
        "struct MemoLatePlain;\n"
        "struct MemoPlain12 { int a; int b; int c; };\n"
        "struct MemoVol12 { int a; volatile int b; int c; };\n"
        "extern struct MemoVolLeaf ext_get_vol(void);\n"
        "extern struct MemoPlainLeaf ext_get_plain(void);\n"
        "extern struct MemoVol12 ext_get_vol12(void);\n"
        "extern struct MemoPlain12 ext_get_plain12(void);\n"
        "int vm_early_anchor(struct MemoLateVol* a, struct MemoLatePlain* b) { return a != 0 && b != 0; }\n"
        "void vm_vol_arr_1(struct MemoVolArr* d, struct MemoVolArr* s) { *d = *s; }\n"
        "void vm_vol_arr_2(struct MemoVolArr* d, struct MemoVolArr* s) { *d = *s; }\n"
        "void vm_plain_arr_1(struct MemoPlainArr* d, struct MemoPlainArr* s) { *d = *s; }\n"
        "void vm_plain_arr_2(struct MemoPlainArr* d, struct MemoPlainArr* s) { *d = *s; }\n"
        "struct MemoVolLeaf vm_small_vol_ret_1(struct MemoVolLeaf* p) { return *p; }\n"
        "struct MemoVolLeaf vm_small_vol_ret_2(struct MemoVolLeaf* p) { return *p; }\n"
        "void vm_small_vol_store_1(struct MemoVolLeaf* p) { *p = ext_get_vol(); }\n"
        "void vm_small_vol_store_2(struct MemoVolLeaf* p) { *p = ext_get_vol(); }\n"
        "void vm_small_vol_discard_1(struct MemoVolLeaf* p) { struct MemoVolLeaf t = *p; (void)t; }\n"
        "void vm_small_vol_discard_2(struct MemoVolLeaf* p) { struct MemoVolLeaf t = *p; (void)t; }\n"
        "struct MemoPlainLeaf vm_small_plain_ret_1(struct MemoPlainLeaf* p) { return *p; }\n"
        "struct MemoPlainLeaf vm_small_plain_ret_2(struct MemoPlainLeaf* p) { return *p; }\n"
        "void vm_small_plain_store_1(struct MemoPlainLeaf* p) { *p = ext_get_plain(); }\n"
        "void vm_small_plain_store_2(struct MemoPlainLeaf* p) { *p = ext_get_plain(); }\n"
        "void vm_vol12_store_1(struct MemoVol12* p) { *p = ext_get_vol12(); }\n"
        "void vm_vol12_store_2(struct MemoVol12* p) { *p = ext_get_vol12(); }\n"
        "void vm_plain12_store_1(struct MemoPlain12* p) { *p = ext_get_plain12(); }\n"
        "void vm_plain12_store_2(struct MemoPlain12* p) { *p = ext_get_plain12(); }\n"
        "struct MemoSmallArrVol vm_arr_small_vol_1(struct MemoSmallArrVol* p) { return *p; }\n"
        "struct MemoSmallArrVol vm_arr_small_vol_2(struct MemoSmallArrVol* p) { return *p; }\n"
        "struct MemoSmallArrPlain vm_arr_small_plain_1(struct MemoSmallArrPlain* p) { return *p; }\n"
        "struct MemoSmallArrPlain vm_arr_small_plain_2(struct MemoSmallArrPlain* p) { return *p; }\n"
        "void vm_wide_bound_1(struct MemoWideBound* d, struct MemoWideBound* s) { *d = *s; }\n"
        "void vm_wide_bound_2(struct MemoWideBound* d, struct MemoWideBound* s) { *d = *s; }\n"
        "void vm_deep_bound_1(struct MemoDeep8* d, struct MemoDeep8* s) { *d = *s; }\n"
        "void vm_deep_bound_2(struct MemoDeep8* d, struct MemoDeep8* s) { *d = *s; }\n"
        "void vm_local_vol(void* d, void* s) { struct LV { int a; volatile int v; int b[4]; }; *(struct LV*)d = *(struct LV*)s; }\n"
        "void vm_local_plain(void* d, void* s) { struct LP { int a; int v; int b[4]; }; *(struct LP*)d = *(struct LP*)s; }\n"
        "struct MemoLateVol { int a; volatile int v; int pad[4]; };\n"
        "struct MemoLatePlain { int a; int v; int pad[4]; };\n"
        "struct MemoLateNestVol { struct MemoLateVol arr[2]; int z; };\n"
        "struct MemoLateNestPlain { struct MemoLatePlain arr[2]; int z; };\n"
        "void vm_late_vol_1(struct MemoLateVol* d, struct MemoLateVol* s) { *d = *s; }\n"
        "void vm_late_vol_2(struct MemoLateVol* d, struct MemoLateVol* s) { *d = *s; }\n"
        "void vm_late_plain_1(struct MemoLatePlain* d, struct MemoLatePlain* s) { *d = *s; }\n"
        "void vm_late_plain_2(struct MemoLatePlain* d, struct MemoLatePlain* s) { *d = *s; }\n"
        "void vm_late_nest_vol_1(struct MemoLateNestVol* d, struct MemoLateNestVol* s) { *d = *s; }\n"
        "void vm_late_nest_vol_2(struct MemoLateNestVol* d, struct MemoLateNestVol* s) { *d = *s; }\n"
        "void vm_late_nest_plain_1(struct MemoLateNestPlain* d, struct MemoLateNestPlain* s) { *d = *s; }\n"
        "void vm_late_nest_plain_2(struct MemoLateNestPlain* d, struct MemoLateNestPlain* s) { *d = *s; }\n";
    static const B1VolMemoCase unit1_cases[] = {
        { "vm_vol_arr_1", "memcpy volatile", true },
        { "vm_vol_arr_2", "memcpy volatile", true },
        { "vm_plain_arr_1", "memcpy", false },
        { "vm_plain_arr_2", "memcpy", false },
        { "vm_small_vol_ret_1", "agg.load volatile", true },
        { "vm_small_vol_ret_2", "agg.load volatile", true },
        { "vm_small_vol_store_1", "agg.store volatile", true },
        { "vm_small_vol_store_2", "agg.store volatile", true },
        { "vm_small_vol_discard_1", "memcpy volatile", true },
        { "vm_small_vol_discard_2", "memcpy volatile", true },
        { "vm_small_plain_ret_1", "agg.load", false },
        { "vm_small_plain_ret_2", "agg.load", false },
        { "vm_small_plain_store_1", "store i64", false },
        { "vm_small_plain_store_2", "store i64", false },
        { "vm_vol12_store_1", "agg.store volatile", true },
        { "vm_vol12_store_2", "agg.store volatile", true },
        { "vm_plain12_store_1", "store i64, store i32", false },
        { "vm_plain12_store_2", "store i64, store i32", false },
        { "vm_arr_small_vol_1", "agg.load volatile", true },
        { "vm_arr_small_vol_2", "agg.load volatile", true },
        { "vm_arr_small_plain_1", "agg.load", false },
        { "vm_arr_small_plain_2", "agg.load", false },
        { "vm_wide_bound_1", "memcpy volatile", true },
        { "vm_wide_bound_2", "memcpy volatile", true },
        { "vm_deep_bound_1", "memcpy volatile", true },
        { "vm_deep_bound_2", "memcpy volatile", true },
        { "vm_local_vol", "memcpy volatile", true },
        { "vm_local_plain", "memcpy", false },
        { "vm_late_vol_1", "memcpy volatile", true },
        { "vm_late_vol_2", "memcpy volatile", true },
        { "vm_late_plain_1", "memcpy", false },
        { "vm_late_plain_2", "memcpy", false },
        { "vm_late_nest_vol_1", "memcpy volatile", true },
        { "vm_late_nest_vol_2", "memcpy volatile", true },
        { "vm_late_nest_plain_1", "memcpy", false },
        { "vm_late_nest_plain_2", "memcpy", false },
    };

    // Multi-TU batch controls reusing the SAME WfEngine + WfOptCtx via wf_engine_reset_warm so sid=1..4 repeat
    // with inverted volatility across consecutive translation units.
    static const char batch_tu_a[] =
        "struct S0 { int a; volatile int v; };\n"
        "struct S1 { int a; int v; };\n"
        "struct S2 { struct S0 arr[2]; int z; };\n"
        "struct S3 { struct S1 arr[2]; int z; };\n"
        "struct S0 b_s0_1(struct S0* p) { return *p; }\n"
        "struct S0 b_s0_2(struct S0* p) { return *p; }\n"
        "struct S1 b_s1_1(struct S1* p) { return *p; }\n"
        "struct S1 b_s1_2(struct S1* p) { return *p; }\n"
        "void b_s2_1(struct S2* d, struct S2* s) { *d = *s; }\n"
        "void b_s2_2(struct S2* d, struct S2* s) { *d = *s; }\n"
        "void b_s3_1(struct S3* d, struct S3* s) { *d = *s; }\n"
        "void b_s3_2(struct S3* d, struct S3* s) { *d = *s; }\n";
    static const B1VolMemoCase batch_a_cases[] = {
        { "b_s0_1", "agg.load volatile", true },
        { "b_s0_2", "agg.load volatile", true },
        { "b_s1_1", "agg.load", false },
        { "b_s1_2", "agg.load", false },
        { "b_s2_1", "memcpy volatile", true },
        { "b_s2_2", "memcpy volatile", true },
        { "b_s3_1", "memcpy", false },
        { "b_s3_2", "memcpy", false },
    };
    static const char batch_tu_b[] =
        "struct S0 { int a; int v; };\n"
        "struct S1 { int a; volatile int v; };\n"
        "struct S2 { struct S0 arr[2]; int z; };\n"
        "struct S3 { struct S1 arr[2]; int z; };\n"
        "struct S0 b_s0_1(struct S0* p) { return *p; }\n"
        "struct S0 b_s0_2(struct S0* p) { return *p; }\n"
        "struct S1 b_s1_1(struct S1* p) { return *p; }\n"
        "struct S1 b_s1_2(struct S1* p) { return *p; }\n"
        "void b_s2_1(struct S2* d, struct S2* s) { *d = *s; }\n"
        "void b_s2_2(struct S2* d, struct S2* s) { *d = *s; }\n"
        "void b_s3_1(struct S3* d, struct S3* s) { *d = *s; }\n"
        "void b_s3_2(struct S3* d, struct S3* s) { *d = *s; }\n";
    static const B1VolMemoCase batch_b_cases[] = {
        { "b_s0_1", "agg.load", false },
        { "b_s0_2", "agg.load", false },
        { "b_s1_1", "agg.load volatile", true },
        { "b_s1_2", "agg.load volatile", true },
        { "b_s2_1", "memcpy", false },
        { "b_s2_2", "memcpy", false },
        { "b_s3_1", "memcpy volatile", true },
        { "b_s3_2", "memcpy volatile", true },
    };

    bool ok = b1_check_vol_memo_unit("unit1", unit1_src, false, unit1_cases,
                                     (uint32_t)(sizeof(unit1_cases) / sizeof(unit1_cases[0])));
    if (ok)
    {
        ok = b1_check_vol_memo_unit("batch_a", batch_tu_a, true, batch_a_cases,
                                    (uint32_t)(sizeof(batch_a_cases) / sizeof(batch_a_cases[0])));
    }
    if (ok)
    {
        ok = b1_check_vol_memo_unit("batch_b", batch_tu_b, true, batch_b_cases,
                                    (uint32_t)(sizeof(batch_b_cases) / sizeof(batch_b_cases[0])));
    }
    if (ok)
    {
        ok = b1_check_vol_memo_unit("batch_a2", batch_tu_a, true, batch_a_cases,
                                    (uint32_t)(sizeof(batch_a_cases) / sizeof(batch_a_cases[0])));
    }
    if (ok)
    {
        printf("[vol_memo] PASS (%u single-TU + 24 warm-reset batch functions across nested/late/bounded/flipped sids)\n",
               (unsigned)(sizeof(unit1_cases) / sizeof(unit1_cases[0])));
    }
    return ok;
}


// The records of b1_run_bit_fields: what is around a field `f` of WIDTH bits, behind LEAD bits of the same type. An even number of
// those has no name, and an odd WIDTH makes `f` signed, whatever the bits before it are.
typedef enum B1FieldShape : uint32_t
{
    B1_FIELD_ALONE,      // nothing: the type's whole unit is the run's
    B1_FIELD_BEHIND,     // a char before the bits
    B1_FIELD_BETWEEN,    // the same, and behind `f` a field that fills the unit, with which it may share a part
    B1_FIELD_BEFORE,     // a char behind `f`
    B1_FIELD_ZERO_WIDTH, // `char : 0;` before `f`, and a char behind it
    B1_FIELD_SHAPES,
} B1FieldShape;

// The first bit of `f` in such a record, or UINT32_MAX when it would not be in the type's first unit with what is behind it.
static uint32_t b1_field_bit(B1FieldShape shape, uint32_t unit, uint32_t lead, uint32_t width)
{
    const uint32_t bit = shape == B1_FIELD_BEHIND || shape == B1_FIELD_BETWEEN ? 8u + lead : shape == B1_FIELD_ZERO_WIDTH ? (lead + 7u) & ~7u : lead;
    const uint32_t room = shape == B1_FIELD_BEFORE || shape == B1_FIELD_ZERO_WIDTH ? unit - 8u : unit;
    const bool fits = bit + width <= room && (shape != B1_FIELD_ZERO_WIDTH || lead != 0u) && (shape != B1_FIELD_BETWEEN || bit + width < unit);
    return fits ? bit : UINT32_MAX;
}

// The bytes that FN loads and stores through its first parameter. False when it touches others or a second store takes a byte again.
static bool b1_field_bytes(const WfOptFunc* fn, uint32_t* loaded, uint32_t* stored)
{
    bool ok = true;
    *loaded = 0u;
    *stored = 0u;
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        const WfOptBlock* const block = &fn->blocks[b];
        for (uint32_t i = block->inst_off; i < block->inst_off + block->inst_count; i += 1u)
        {
            const WfOptInst* const ins = &fn->insts[i];
            if (ins->op == WF_IR_OP_LOAD || ins->op == WF_IR_OP_STORE)
            {
                const bool stores = ins->op == WF_IR_OP_STORE;
                uint64_t at = 0u;
                uint32_t ptr = ins->op0;
                while (fn->insts[ptr].op == WF_IR_OP_PTRADD && fn->insts[fn->insts[ptr].op1].op == WF_IR_OP_ICONST)
                {
                    at += fn->aux[fn->insts[ptr].op1].imm_u64;
                    ptr = fn->insts[ptr].op0;
                }
                const uint32_t bytes = wf_ir_type_bytes(stores ? fn->insts[ins->op1].ty : ins->ty);
                const uint32_t bits = at < 16u ? ((1u << bytes) - 1u) << at : 0u;
                ok = ok && fn->insts[ptr].op == WF_IR_OP_PARAM && bits != 0u && (!stores || (*stored & bits) == 0u);
                *loaded |= stores ? 0u : bits;
                *stored |= stores ? bits : 0u;
            }
        }
    }
    return ok;
}

// Suite 1d2: which bytes an access of a bit-field takes (#6255). For every field that fits beside a member of another kind, or alone
// in its type's unit: the layout puts it where the ABI does, its access has the field's bits and stays inside the run, and B1's
// load and store take those bytes, each stored once. buster-wf's wf_test_bit_field_words has -O0's half.
static bool b1_run_bit_fields(void)
{
    static const char* const types[3] = { "short", "int", "long" };
    static char src[1u << 20];
    uint32_t fields = 0u;
    uint32_t narrow = 0u;
    bool ok = true;
    for (uint32_t k = 0u; k < 3u * B1_FIELD_SHAPES && ok; k += 1u)
    {
        const B1FieldShape shape = (B1FieldShape)(k % B1_FIELD_SHAPES);
        const uint32_t unit = 16u << (k / B1_FIELD_SHAPES);
        const char* const type = types[k / B1_FIELD_SHAPES];
        size_t n = 0u;
        uint32_t count = 0u;
        for (uint32_t lead = 0u; lead < unit; lead += 1u)
        {
            for (uint32_t width = 1u; width <= unit; width += 1u)
            {
                if (b1_field_bit(shape, unit, lead, width) != UINT32_MAX && n < sizeof(src))
                {
                    char bits[64] = "";
                    if (lead != 0u)
                    {
                        snprintf(bits, sizeof(bits), "unsigned %s %s : %u;", type, (lead & 1u) != 0u ? "l" : "", lead);
                    }
                    char behind[64] = "";
                    if (shape == B1_FIELD_BETWEEN)
                    {
                        snprintf(behind, sizeof(behind), " %s t : %u;", type, unit - 8u - lead - width);
                    }
                    else if (shape == B1_FIELD_BEFORE || shape == B1_FIELD_ZERO_WIDTH)
                    {
                        snprintf(behind, sizeof(behind), " char e;");
                    }
                    n += (size_t)snprintf(src + n, sizeof(src) - n,
                                          "struct R%u { %s%s%s %s %s f : %u;%s };\n%s g%u(struct R%u* p) { return p->f; }\nvoid s%u(struct R%u* p, %s v) { p->f = v; }\n", count,
                                          shape == B1_FIELD_BEHIND || shape == B1_FIELD_BETWEEN ? "char b; " : "", bits, shape == B1_FIELD_ZERO_WIDTH ? " char : 0;" : "",
                                          (width & 1u) != 0u ? "signed" : "unsigned", type, width, behind, type,
                                          count, count, count, count, type);
                    count += 1u;
                }
            }
        }
        WfOptModule mod;
        WfOptSsaBuilder ssa;
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        ok = n < sizeof(src);
        if (count == 0u)
        {
            // No field of a short is behind another byte and before one more.
        }
        else if (ok && wf_opt_mod_init_ex(&mod, UINT64_C(64) << 20, 8192u, 8192u, 16384u, 1u << 18, 1u << 16, 1024u) && wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
        {
            ok = b1_compile_and_build_mem("bit-fields", src, &mod, &ssa, &st) && mod.func_count == 2u * count && b1_eng.struct_count >= count;
            uint32_t at = 0u;
            for (uint32_t lead = 0u; lead < unit && ok; lead += 1u)
            {
                for (uint32_t width = 1u; width <= unit && ok; width += 1u)
                {
                    const uint32_t bit = b1_field_bit(shape, unit, lead, width);
                    if (bit != UINT32_MAX)
                    {
                        // The unit's records are the last ones, in order, and `f` is the first bit-field of each with a name or the second.
                        const WfStructInfo* const si = &b1_eng.structs[b1_eng.struct_count - count + 1u + at];
                        uint32_t ty = 0u;
                        uint32_t from = 0u;
                        uint32_t before = lead & 1u;
                        for (uint32_t fi = si->first_field; fi != 0u; fi = b1_eng.struct_fields[fi].next_field)
                        {
                            const WfStructField* const f = &b1_eng.struct_fields[fi];
                            if (wf_ty_is_bitfield(f->field_type))
                            {
                                from = before == 0u ? f->byte_off : from;
                                ty = before == 0u ? f->field_type : ty;
                                before -= 1u;
                            }
                        }
                        const uint32_t to = from + wf_ty_bf_size(ty);
                        const uint32_t run_from = shape == B1_FIELD_BEHIND || shape == B1_FIELD_BETWEEN ? 1u : shape == B1_FIELD_ZERO_WIDTH ? bit / 8u : 0u;
                        const uint32_t run_to = shape == B1_FIELD_BEFORE || shape == B1_FIELD_ZERO_WIDTH ? (bit + width + 7u) / 8u : unit / 8u;
                        const bool placed = si->size == unit / 8u && from * 8u + wf_ty_bf_off(ty) == bit && wf_ty_bf_width(ty) == width && from >= run_from && to <= run_to &&
                                            from * 8u <= bit && to * 8u >= bit + width && (shape != B1_FIELD_ALONE || (from == 0u && to == unit / 8u));
                        const uint32_t all = ((1u << (to - from)) - 1u) << from;
                        uint32_t loaded[2] = { 0u, 0u };
                        uint32_t stored[2] = { 0u, 0u };
                        bool touched = true;
                        for (uint32_t s = 0u; s < 2u; s += 1u)
                        {
                            char name[16];
                            uint32_t fi = 2u * at + s; // the order of the source, but for a module that has another
                            snprintf(name, sizeof(name), "%c%u", s == 0u ? 'g' : 's', at);
                            const WfOptSymbol* const sym = &mod.syms[mod.funcs[fi].sym_id];
                            const bool here = sym->name_len == strlen(name) && memcmp(mod.str_pool + sym->name_off, name, sym->name_len) == 0;
                            touched = (here || b1_find_func_by_name(&mod, name, &fi)) && b1_field_bytes(&mod.funcs[fi], &loaded[s], &stored[s]) && touched;
                        }
                        if (!placed || !touched || loaded[0] != all || stored[0] != 0u || stored[1] != all || (loaded[1] & ~all) != 0u)
                        {
                            fprintf(stderr, "FAIL [bit-fields]: shape %u, %s, %u bits behind %u: the layout has %u bits from %u on in bytes %u to %u, the read loads %#x, the write loads %#x and stores %#x\n",
                                    (uint32_t)shape, type, width, lead, wf_ty_bf_width(ty), from * 8u + wf_ty_bf_off(ty), from, to, loaded[0], loaded[1], stored[1]);
                            ok = false;
                        }
                        narrow += wf_ty_bf_is_narrow(ty) ? 1u : 0u;
                        at += 1u;
                    }
                }
            }
            fields += count;
            wf_opt_ssa_destroy(&ssa);
            wf_opt_mod_destroy(&mod);
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            fprintf(stderr, "FAIL [bit-fields]: shape %u of %s, a unit of %u records\n", (uint32_t)shape, type, count);
        }
    }
    if (ok)
    {
        printf("[bit-fields] PASS (%u records, %u of them with a field that has fewer bytes than its type)\n", fields, narrow);
    }
    return ok;
}

// Suite 1e: every kind of object with thread storage duration has a symbol that says so (#5829), in the module and in one
// read back from its binary form. That is all the IR says of it: K-Emit makes an operand that names one this thread's.
static bool b1_run_tls_symbols(void)
{
    static const char* const src =
        "_Thread_local int t_data = 1;\n"
        "static _Thread_local int t_zero;\n"
        "extern _Thread_local int t_extern;\n"
        "int g_data = 2;\n"
        "extern int g_extern;\n"
        "int* f(int n)\n"
        "{\n"
        "    static _Thread_local int t_local = 3;\n"
        "    static int g_local = 4;\n"
        "    t_local += t_data + t_zero + t_extern;\n"
        "    g_local += g_data + g_extern;\n"
        "    return n ? &t_local : &g_local;\n"
        "}\n";
    bool ok = false;
    WfOptModule mod;
    WfOptModule read;
    WfOptSsaBuilder ssa;
    const size_t cap = (size_t)1 << 20;
    uint8_t* const bin = (uint8_t*)malloc(cap);
    if (bin == NULL || !wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_mod_init(&read, UINT64_C(8) << 20) ||
        !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [tls_symbols]: allocation failed\n");
    }
    else
    {
        WfB1Stats st;
        size_t len = 0u;
        char why[160];
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("tls_symbols", src, &mod, &ssa, &st) && st.refused_fns == 0u &&
             wf_opt_dump_bin(&mod, bin, cap, &len) && wf_opt_load_bin(bin, len, &read, why, sizeof(why));
        // The two locals have names of B1's own, in the order of their declarations.
        const WfOptModule* const mods[2] = { &mod, &read };
        for (uint32_t m = 0u; m < 2u && ok; m += 1u)
        {
            uint32_t named = 0u;
            uint32_t locals = 0u;
            for (uint32_t s = 0u; s < mods[m]->sym_count; s += 1u)
            {
                const WfOptSymbol* const sym = &mods[m]->syms[s];
                const char* const name = mods[m]->str_pool + sym->name_off;
                const bool local = sym->name_len > 9u && memcmp(name, "__wf_sloc", 9u) == 0;
                const bool object = sym->name_len > 2u && name[1] == '_' && (name[0] == 't' || name[0] == 'g');
                const bool want = local ? locals == 0u : name[0] == 't';
                if (local || object)
                {
                    ok = ok && ((sym->flags & BUSTER_WF_IR_SYM_TLS) != 0u) == want;
                    named += 1u;
                    locals += local ? 1u : 0u;
                }
            }
            ok = ok && named == 7u && locals == 2u;
        }
        if (ok)
        {
            printf("[tls_symbols] PASS (four thread-local objects marked, three others not, also after a binary round trip)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [tls_symbols]: an object's symbol is missing or says the wrong storage duration\n");
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&read);
        wf_opt_mod_destroy(&mod);
    }
    free(bin);
    return ok;
}

// Suite 1e2: a call of __builtin_memcpy, __builtin_memmove or __builtin_memset names the library's function, whatever stands behind the
// builtin's name in the source. One of a size that isn't constant calls it.
static bool b1_run_builtin_symbols(void)
{
    static const char* const src =
        "void f(char* d, char* s, long n)\n"
        "{\n"
        "    __builtin_memcpy(d, s, n);\n"
        "    __builtin_memmove (d, s, n);\n"
        "    __builtin_memset(d, 1, n);\n"
        "    __builtin_memcpy(s, d, n + 1);\n"
        "}\n";
    static const char* const names[4] = { "f", "memcpy", "memmove", "memset" };
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [builtin_symbols]: allocation failed\n");
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("builtin_symbols", src, &mod, &ssa, &st) && st.refused_fns == 0u && mod.sym_count == 4u;
        for (uint32_t i = 0u; i < 4u && ok; i += 1u)
        {
            ok = wf_opt_mod_find_sym(&mod, names[i], (uint32_t)strlen(names[i])) != BUSTER_WF_IR_SYM_NONE;
        }
        if (ok)
        {
            printf("[builtin_symbols] PASS (memcpy, memmove and memset, each once)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [builtin_symbols]: a symbol isn't named memcpy, memmove or memset\n");
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1e3: a call of the library through a builtin has the builtin's parameter types (#6341): a size of any integer type is a size_t and
// memset's value an int. Nothing declares the function, so the call itself can't know.
static bool b1_run_builtin_library_types(void)
{
    static const char* const src =
        "void f(long* d, const int* s, int n, short k, unsigned u, double v)\n"
        "{\n"
        "    __builtin_memcpy(d, s, n);\n"
        "    __builtin_memmove(d, s, k);\n"
        "    __builtin_memset(d, v, u);\n"
        "}\n";
    static const uint8_t second[3] = { WF_IR_TY_PTR, WF_IR_TY_PTR, WF_IR_TY_I32 };
    static const uint8_t extension[3] = { WF_IR_OP_SEXT, WF_IR_OP_SEXT, WF_IR_OP_ZEXT };
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [builtin_library_types]: allocation failed\n");
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("builtin_library_types", src, &mod, &ssa, &st) && st.refused_fns == 0u && mod.func_count == 1u;
        const WfOptFunc* const fn = &mod.funcs[0];
        uint32_t calls = 0u;
        for (uint32_t i = 0u; ok && i < fn->inst_count; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_CALL)
            {
                const uint32_t* const args = fn->call_args + wf_ir_aux_lo(fn->aux[i].imm_u64);
                ok = calls < 3u && wf_ir_aux_hi(fn->aux[i].imm_u64) == 3u && fn->insts[args[0]].ty == WF_IR_TY_PTR && fn->insts[args[1]].ty == second[calls] &&
                     fn->insts[args[2]].ty == WF_IR_TY_I64 && fn->insts[args[2]].op == extension[calls];
                calls += 1u;
            }
        }
        ok = ok && calls == 3u;
        if (ok)
        {
            printf("[builtin_library_types] PASS (memcpy, memmove and memset get a size of 64 bits and memset an int)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [builtin_library_types]: a call of the library doesn't have its builtin's parameter types\n");
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1f: the mark for a loop with two entries goes along with the body (#6090). B2 builds other intervals for a function that
// has one, and no program's output shows that it is missing.
static bool b1_run_inlined_goto(void)
{
    static const char* const src =
        "#define AI inline __attribute__((always_inline))\n"
        "AI int two(int n, int late)\n"
        "{\n"
        "    int s = 1, k = 0;\n"
        "    if (late) goto middle;\n"
        "    while (k < n) { s = s * 3 + k; middle: k += 1; }\n"
        "    return s;\n"
        "}\n"
        "AI int one(int n) { int s = 1; while (n > 0) { s = s * 3 + n; n -= 1; } return s; }\n"
        "int has_two(int n) { return two(n, n & 1); }\n"
        "int has_one(int n) { return one(n); }\n"
        // Nothing leads to the inner loop, so its end is no entry of the one around it (#6319).
        "int has_dead(int n) { int s = 1; while (n > 0) { s = s * 3 + n; n -= 1; if (0) { while (s > n) s -= n; } } return s; }\n";
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [inlined_goto]: allocation failed\n");
    }
    else
    {
        WfB1Stats st;
        uint32_t two = 0u;
        uint32_t one = 0u;
        uint32_t dead = 0u;
        memset(&st, 0, sizeof(st));
        ok = b1_compile_and_build_mem("inlined_goto", src, &mod, &ssa, &st) && st.refused_fns == 0u && b1_find_func_by_name(&mod, "has_two", &two) &&
             b1_find_func_by_name(&mod, "has_one", &one) && b1_find_func_by_name(&mod, "has_dead", &dead);
        const uint32_t both = BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
        ok = ok && (mod.funcs[two].flags & both) == both && (mod.funcs[one].flags & both) == BUSTER_WF_IR_FN_LEAF && mod.funcs[one].loop_count == 1u &&
             (mod.funcs[dead].flags & both) == BUSTER_WF_IR_FN_LEAF;
        if (ok)
        {
            printf("[inlined_goto] PASS (a loop with two entries is one in the function that takes its body, too, and one with a loop in it that can't run isn't)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [inlined_goto]: a body isn't inlined, or its loop with two entries isn't marked, or one around a loop that can't run is\n");
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1g: a function has the features of the command line's target (#6125).
static bool b1_run_function_features(void)
{
    static const char* const src = "int one(int x) { return x + 1; }\nint loop(int n) { int s = 0; while (n > 0) { s += n; n -= 1; } return s; }\n";
    static const uint64_t want[5] = { BUSTER_WF_ISA_MASK_X86_64, BUSTER_WF_ISA_MASK_V2, BUSTER_WF_ISA_MASK_V3, BUSTER_WF_ISA_MASK_V4, BUSTER_WF_ISA_MASK_ZNVER5 };
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [function_features]: allocation failed\n");
    }
    else
    {
        ok = true;
        for (uint32_t a = 0u; a < 5u && ok; a += 1u)
        {
            WfB1Stats st;
            memset(&st, 0, sizeof(st));
            wf_opt_mod_reset(&mod);
            b1_arch = (uint8_t)(WF_OPT_ARCH_X86_64 + a);
            ok = b1_compile_and_build_mem("function_features", src, &mod, &ssa, &st) && mod.func_count == 2u && mod.funcs[0].isa == want[a] && mod.funcs[1].isa == want[a];
        }
        b1_arch = WF_OPT_ARCH_X86_64;
        if (ok)
        {
            printf("[function_features] PASS (two functions have the features of each of five targets)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [function_features]: a function has other features than its target\n");
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1h: constants of 32 and 64 bytes go along with the body that has them, all their pieces and whether these repeat (#6125). No C
// source makes such a constant yet, so the callee's rows get them once they are finished. `main` says how many of 64 words are wrong. The
// same unit without the change has to say 22: only the first two words of each constant are there then.
static bool b1_run_inlined_constants(void)
{
    static const char* const src =
        "#define AI inline __attribute__((always_inline))\n"
        "typedef unsigned long long W __attribute__((vector_size(16)));\n"
        "unsigned long long out[64] __attribute__((aligned(64)));\n"
        "AI void put(unsigned long long* p)\n"
        "{\n"
        "    *(W*)(p + 0) = (W){ 1, 2 };\n"
        "    *(W*)(p + 8) = (W){ 11, 12 };\n"
        "    *(W*)(p + 16) = (W){ 21, 22 };\n"
        "    *(W*)(p + 24) = (W){ 31, 32 };\n"
        "    *(W*)(p + 32) = (W){ 41, 42 };\n"
        "    *(W*)(p + 40) = (W){ 51, 52 };\n"
        "}\n"
        "AI void after(void) {}\n"
        "int main(void)\n"
        "{\n"
        "    static const unsigned long long want[64] = { 1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14, 11, 12, 13, 14, 21, 22, 23, 24, 0, 0, 0, 0,\n"
        "        31, 32, 31, 32, 0, 0, 0, 0, 41, 42, 41, 42, 41, 42, 41, 42, 51, 52 };\n"
        "    int wrong = 0;\n"
        "    put(out);\n"
        "    after();\n"
        "    for (int i = 0; i < 64; i += 1) wrong += out[i] != want[i];\n"
        "    return wrong;\n"
        "}\n";
    static const int32_t exits[2] = { 0, 22 };
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) || !wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [inlined_constants]: allocation failed\n");
    }
    else
    {
        const bool runs_b2 = b1_run_b2;
        ok = true;
        b1_arch = WF_OPT_ARCH_V4;
        b1_run_b2 = true;
        for (uint32_t control = 0u; control < 2u && ok; control += 1u)
        {
            B1Widen w = { .change = control == 0u ? b1_widen_constants : NULL };
            WfB1Stats st;
            uint32_t entry = 0u;
            memset(&st, 0, sizeof(st));
            wf_opt_mod_reset(&mod);
            b1_widen = &w;
            ok = b1_compile_and_build_mem("inlined_constants", src, &mod, &ssa, &st) && st.refused_fns == 0u && w.changed == (control == 0u) && b1_find_func_by_name(&mod, "main", &entry);
            b1_widen = NULL;
            const WfOptVerifyResult v = ok ? wf_opt_verify_module(&scratch, &mod) : (WfOptVerifyResult){ .ok = false, .msg = "it doesn't compile" };
            // Without a call left in it, `main` has taken both bodies.
            if (v.ok && (mod.funcs[entry].flags & BUSTER_WF_IR_FN_LEAF) != 0u)
            {
                WfOptInterpResult r;
                ok = b1_run_interp_main(&mod, "inlined_constants", &r) && r.exit_code == exits[control];
                if (!ok)
                {
                    fprintf(stderr, "FAIL [inlined_constants]: %d of 64 words are wrong, and should be %d%s: %s\n", r.exit_code, exits[control], control != 0u ? " without the change" : "", r.msg);
                }
                wf_opt_interp_result_destroy(&r);
            }
            else
            {
                fprintf(stderr, "FAIL [inlined_constants]: %s\n", v.ok ? "a body stays a call" : v.msg);
                ok = false;
            }
        }
        b1_run_b2 = runs_b2;
        b1_arch = WF_OPT_ARCH_X86_64;
        if (ok)
        {
            printf("[inlined_constants] PASS (six constants of 16, 32 and 64 bytes with 1, 2 and 4 pieces are the callee's, in the IR and as B2's machine operations)\n");
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// How many rows of FN are operation OP, or if NEXT isn't WF_IR_OP_INVALID, have another one than that behind them.
static uint32_t b1_count_rows(const WfOptFunc* fn, uint8_t op, uint8_t next)
{
    uint32_t count = 0u;
    for (uint32_t i = 0u; i + 1u < fn->inst_count; i += 1u)
    {
        count += fn->insts[i].op == op && (next == WF_IR_OP_INVALID || fn->insts[i + 1u].op != next) ? 1u : 0u;
    }
    return count;
}

// Suite 1i: a gather and a scatter in a body that is inlined (#6125), as b1_run_inlined_constants has its constants. The body makes the
// address to scatter to between the scatter's two rows, from one that is a global's at the first call and a place in the frame at the
// second, which the inliner makes anew in the block that uses it. Both copies need the pair whole and nothing else between its rows. The
// third call's argument says that their block doesn't run, so that both rows stay behind. The unit without the change says 8: it moves two
// words at each of the first two calls.
static bool b1_run_inlined_scatter(void)
{
    static const char* const src =
        "#define AI inline __attribute__((always_inline))\n"
        "typedef unsigned long long W __attribute__((vector_size(16)));\n"
        "unsigned long long table[8] __attribute__((aligned(16))) = { 10, 11, 12, 13, 14, 15, 16, 17 };\n"
        "unsigned long long out[10] __attribute__((aligned(16)));\n"
        "W index[4];\n"
        "int mark;\n"
        "AI void move(W* from, W* to, int lanes, int go)\n"
        "{\n"
        "    index[0] = (W){ 101, 102 };\n"
        "    if (mark) mark = 1;\n"
        "    if (go)\n"
        "    {\n"
        "        int m = (signed char)lanes;\n"
        "        W picked = *from;\n"
        "        mark = m;\n"
        "        to[1] = picked;\n"
        "    }\n"
        "}\n"
        "AI void after(void) {}\n"
        "int main(void)\n"
        "{\n"
        "    static const unsigned long long want[2][8] = { { 0, 11, 12, 13, 14, 0, 16, 17 }, { 10, 0, 0, 0, 0, 15, 0, 0 } };\n"
        "    unsigned long long local[12] __attribute__((aligned(16))) = { 0 };\n"
        "    int wrong = 0;\n"
        "    move((W*)table, (W*)out, 0x6F, 1);\n"
        "    move((W*)table, (W*)(local + 2), 0x90, 1);\n"
        "    move((W*)table, (W*)(local + 2), 0x7F, 0);\n"
        "    after();\n"
        "    for (int i = 0; i < 8; i += 1) wrong += (out[i + 2] != want[0][i]) + (local[i + 4] != want[1][i]);\n"
        "    return wrong;\n"
        "}\n";
    static const int32_t exits[2] = { 0, 8 };
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) || !wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [inlined_scatter]: allocation failed\n");
    }
    else
    {
        const bool runs_b2 = b1_run_b2;
        ok = true;
        b1_arch = WF_OPT_ARCH_V4;
        b1_run_b2 = true;
        for (uint32_t control = 0u; control < 2u && ok; control += 1u)
        {
            B1Widen w = { .change = control == 0u ? b1_widen_accesses : NULL };
            WfB1Stats st;
            uint32_t entry = 0u;
            uint32_t body = 0u;
            memset(&st, 0, sizeof(st));
            wf_opt_mod_reset(&mod);
            b1_widen = &w;
            ok = b1_compile_and_build_mem("inlined_scatter", src, &mod, &ssa, &st) && st.refused_fns == 0u && w.changed == (control == 0u) && b1_find_func_by_name(&mod, "main", &entry) &&
                 b1_find_func_by_name(&mod, "move", &body);
            b1_widen = NULL;
            const WfOptVerifyResult v = ok ? wf_opt_verify_module(&scratch, &mod) : (WfOptVerifyResult){ .ok = false, .msg = "it doesn't compile" };
            // Without a call left in it, `main` has taken the bodies.
            const uint32_t pairs = control == 0u ? 2u : 0u;
            const uint32_t apart = v.ok ? b1_count_rows(&mod.funcs[body], WF_IR_OP_VEC_MASK, WF_IR_OP_VEC_SCATTER) : 0u;
            const uint32_t masks = v.ok ? b1_count_rows(&mod.funcs[entry], WF_IR_OP_VEC_MASK, WF_IR_OP_INVALID) : 0u;
            const uint32_t scatters = v.ok ? b1_count_rows(&mod.funcs[entry], WF_IR_OP_VEC_SCATTER, WF_IR_OP_INVALID) : 0u;
            if (v.ok && (mod.funcs[entry].flags & BUSTER_WF_IR_FN_LEAF) != 0u && apart == pairs / 2u && masks == pairs && scatters == pairs)
            {
                WfOptInterpResult r;
                ok = b1_run_interp_main(&mod, "inlined_scatter", &r) && r.exit_code == exits[control];
                if (!ok)
                {
                    fprintf(stderr, "FAIL [inlined_scatter]: %d words are wrong, and should be %d%s: %s\n", r.exit_code, exits[control], control != 0u ? " without the change" : "", r.msg);
                }
                wf_opt_interp_result_destroy(&r);
            }
            else
            {
                fprintf(stderr, "FAIL [inlined_scatter]: %s: %u and %u rows for %u scatters\n", v.ok ? "a body stays a call, no address is made between a scatter's rows, or one is in main that doesn't run" : v.msg, masks,
                        scatters, pairs);
                ok = false;
            }
        }
        b1_run_b2 = runs_b2;
        b1_arch = WF_OPT_ARCH_X86_64;
        if (ok)
        {
            printf("[inlined_scatter] PASS (a gather and a scatter whose address is made between its two rows do what they should in both places that take them, in the IR and as B2's machine operations, and neither row is where their block doesn't run)\n");
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1k: global symbol span tables sort lazily on first query and stay O(N) / O(N log N) on disordered inputs (#6594).
static bool b1_check_span_array(const WfB1DataSymSpan* spans, uint32_t count)
{
    bool ok = true;
    for (uint32_t i = 1u; i < count && ok; i += 1u)
    {
        const WfB1DataSymSpan prev = spans[i - 1u];
        const WfB1DataSymSpan cur = spans[i];
        ok = prev.off < cur.off || (prev.off == cur.off && prev.ir_sym < cur.ir_sym);
    }
    return ok;
}

static bool b1_run_span_sort_unit(void)
{
    bool ok = true;
    WfOptSsaBuilder ssa;
    WfOptIrArena map_ar;
    memset(&ssa, 0, sizeof(ssa));
    memset(&map_ar, 0, sizeof(map_ar));
    if (!wf_opt_ssa_init(&ssa, UINT64_C(1) << 20) || !wf_opt_ir_arena_init_ex(&map_ar, UINT64_C(1) << 20, false))
    {
        ok = false;
    }
    else
    {
        WfB1ModuleCtx mc;
        memset(&mc, 0, sizeof(mc));
        mc.ssa = &ssa;
        mc.map_arena = map_ar;

        // 1. Empty & single-element tables.
        WfB1DataSymSpan one_buf[2];
        WfB1SpanTable empty_tbl = {
            .spans = one_buf,
            .count = 0u,
            .last_off = 0u,
            .unsorted = false,
        };
        uint32_t base = 999u;
        ok = ok && wf_b1_find_span(&mc, &empty_tbl, 0u, &base) == BUSTER_WF_IR_SYM_NONE && base == 999u;
        wf_b1_span_push(&empty_tbl, 16u, 24u, 7u);
        ok = ok && !empty_tbl.unsorted && wf_b1_find_span(&mc, &empty_tbl, 16u, &base) == 7u && base == 16u &&
             wf_b1_find_span(&mc, &empty_tbl, 23u, &base) == 7u && base == 16u &&
             wf_b1_find_span(&mc, &empty_tbl, 15u, NULL) == BUSTER_WF_IR_SYM_NONE &&
             wf_b1_find_span(&mc, &empty_tbl, 24u, NULL) == BUSTER_WF_IR_SYM_NONE;

        // 2. Already-sorted table with equal offsets stays unsorted == false and picks the last span at equal offset.
        WfB1DataSymSpan asc_buf[64];
        WfB1SpanTable asc_tbl = {
            .spans = asc_buf,
            .count = 0u,
            .last_off = 0u,
            .unsorted = false,
        };
        for (uint32_t i = 0u; i < 32u; i += 1u)
        {
            wf_b1_span_push(&asc_tbl, i * 16u, i * 16u + 4u, 100u + i * 2u);
            wf_b1_span_push(&asc_tbl, i * 16u, i * 16u + 8u, 100u + i * 2u + 1u);
        }
        ok = ok && !asc_tbl.unsorted && wf_b1_find_span(&mc, &asc_tbl, 5u * 16u + 6u, &base) == 111u && base == 80u &&
             wf_b1_find_span(&mc, &asc_tbl, 5u * 16u + 12u, NULL) == BUSTER_WF_IR_SYM_NONE;

        // 3. Lazy sorting: unqueried section remains unsorted while queried section sorts across every scratch tier.
        const uint32_t sizes[5] = { 20u, 128u, 1024u, 512u, 512u };
        WfB1DataSymSpan* const bss_buf = (WfB1DataSymSpan*)malloc(1024u * sizeof(WfB1DataSymSpan));
        WfB1DataSymSpan* const work_buf = (WfB1DataSymSpan*)malloc(1024u * sizeof(WfB1DataSymSpan));
        WfB1DataSymSpan* const heap_buf = (WfB1DataSymSpan*)malloc(1024u * sizeof(WfB1DataSymSpan));
        if (bss_buf == NULL || work_buf == NULL || heap_buf == NULL)
        {
            ok = false;
        }
        else
        {
            mc.bss_spans = (WfB1SpanTable){
                .spans = bss_buf,
                .count = 0u,
                .last_off = 0u,
                .unsorted = false,
            };
            for (uint32_t i = 0u; i < 512u; i += 1u)
            {
                const uint32_t off = (511u - i) * 8u;
                wf_b1_span_push(&mc.bss_spans, off, off + 4u, 5000u + i);
            }
            ok = ok && mc.bss_spans.unsorted;
            for (uint32_t si = 0u; si < 5u && ok; si += 1u)
            {
                const uint32_t n = sizes[si];
                WfB1SpanTable tbl = {
                    .spans = work_buf,
                    .count = 0u,
                    .last_off = 0u,
                    .unsorted = false,
                };
                uint32_t rng = UINT32_C(0x9e3779b9) ^ (si * UINT32_C(0x85ebca6b));
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    uint32_t off = 0u;
                    if (si == 1u)
                    {
                        // Full 32-bit range across all 4 radix bytes with deliberate equal-offset collisions.
                        rng = rng * UINT32_C(1664525) + UINT32_C(1013904223);
                        off = (i & 3u) == 3u && i > 0u ? work_buf[i - 1u].off : (rng & UINT32_C(0xfffffff0));
                    }
                    else
                    {
                        const uint32_t grp = (n - 1u - i) >> 1;
                        off = grp * 16u;
                    }
                    const uint32_t end = off + ((i & 1u) != 0u ? 8u : 4u);
                    wf_b1_span_push(&tbl, off, end, 1000u + i);
                }
                memcpy(heap_buf, work_buf, (size_t)n * sizeof(WfB1DataSymSpan));
                const size_t ssa_used_before = ssa.scratch.used;
                const size_t map_used_before = mc.map_arena.used;
                mc.ssa = si == 3u ? NULL : &ssa;
                WfB1ModuleCtx* const sort_mc = si == 4u ? NULL : &mc;
                ok = ok && tbl.unsorted;
                const uint32_t q_off = heap_buf[0].off;
                const uint32_t got = wf_b1_find_span(sort_mc, &tbl, q_off, &base);
                ok = ok && !tbl.unsorted && got != BUSTER_WF_IR_SYM_NONE && base == q_off &&
                     ssa.scratch.used == ssa_used_before && mc.map_arena.used == map_used_before &&
                     b1_check_span_array(tbl.spans, n);
                wf_b1_heapsort_spans(heap_buf, n);
                ok = ok && memcmp(tbl.spans, heap_buf, (size_t)n * sizeof(WfB1DataSymSpan)) == 0;
                // Unqueried bss_spans must still be untouched and unsorted.
                ok = ok && mc.bss_spans.unsorted && mc.bss_spans.spans[0].off == 511u * 8u;
            }
            mc.ssa = &ssa;
            // Now query bss_spans once and verify lazy sort resolves every element.
            for (uint32_t i = 0u; i < 512u && ok; i += 1u)
            {
                const uint32_t off = (511u - i) * 8u;
                ok = ok && wf_b1_find_span(&mc, &mc.bss_spans, off + 2u, &base) == 5000u + i && base == off;
            }
            ok = ok && !mc.bss_spans.unsorted;
        }
        free(heap_buf);
        free(work_buf);
        free(bss_buf);
        map_ar = mc.map_arena;
    }
    wf_opt_ir_arena_destroy(&map_ar);
    wf_opt_ssa_destroy(&ssa);
    return ok;
}

// Local constant aggregate initializers materialize contiguous runs into .rodata + memcpy and drop redundant clears (#6600).
static bool b1_run_const_table_init(void)
{
    bool ok = true;
    char* const src = (char*)malloc(262144u);
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    memset(&mod, 0, sizeof(mod));
    memset(&ssa, 0, sizeof(ssa));
    memset(&scratch, 0, sizeof(scratch));
    if (src == NULL || !wf_opt_mod_init(&mod, UINT64_C(32) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(16) << 20) ||
        !wf_opt_ir_arena_init(&scratch, UINT64_C(16) << 20))
    {
        fprintf(stderr, "FAIL [const_table_init]: arena init failed\n");
        ok = false;
    }
    else
    {
        size_t u = 0u;
        u += (size_t)snprintf(src + u, 262144u - u,
                              "enum { F_A = 1, F_B = 2, F_C = 0x3020, E_SHADOW = 99 };\n"
                              "static int g_hits = 0;\n"
                              "static int bump(void) { g_hits += 1; return 77; }\n"
                              "unsigned pick_2048(unsigned k) {\n"
                              "  unsigned char a[2048] = {");
        for (uint32_t i = 0u; i < 2048u; i += 1u)
        {
            const uint32_t c = 65u + ((i * 37u + (i % 17u)) % 26u);
            u += (size_t)snprintf(src + u, 262144u - u, "'%c'%s", (int)c, i + 1u < 2048u ? "," : "");
        }
        u += (size_t)snprintf(src + u, 262144u - u,
                              "};\n  return a[k & 2047u];\n}\n"
                              "int pick_cfg(unsigned k) {\n"
                              "  int cfg[19] = { F_C, F_A | F_B, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, -1 };\n"
                              "  return cfg[k];\n}\n"
                              "unsigned pick_partial(unsigned k) {\n"
                              "  unsigned char p[256] = {");
        for (uint32_t i = 0u; i < 64u; i += 1u)
        {
            u += (size_t)snprintf(src + u, 262144u - u, "%u%s", (i * 3u + 1u) & 255u, i + 1u < 64u ? "," : "");
        }
        u += (size_t)snprintf(src + u, 262144u - u, "%s",
                              "};\n  return p[k & 255u];\n}\n"
                              "unsigned pick_edge(unsigned k, int E_SHADOW, int rt) {\n"
                              "  int mix[24] = { rt, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, E_SHADOW, rt + 1 };\n"
                              "  int rep[20] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, [0] = 42, [19] = 99 };\n"
                              "  int side[20] = { [0] = bump(), [1] = 1, [2] = 2, [3] = 3, [4] = 4, [5] = 5, [6] = 6, [7] = 7, [0] = 55 };\n"
                              "  int selfr[20] = { 10, 20, 30, 40, 50, 60, 70, 80, [8] = selfr[0] + selfr[1], 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 };\n"
                              "  _Bool flags[20] = { 0, 1, 2, -5, 0, 7, 8, 9, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0 };\n"
                              "  unsigned char rng[32] = { [0 ... 15] = 'X', [16 ... 31] = 'Y' };\n"
                              "  return (unsigned)(mix[k] + rep[k % 20u] + side[k % 20u] + selfr[k % 20u] + flags[k % 20u] + rng[k % 32u]);\n}\n"
                              "unsigned pick_vol(unsigned k) {\n"
                              "  volatile unsigned char v[24] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24 };\n"
                              "  return v[k % 24u];\n}\n"
                              "unsigned pick_vol_elided(unsigned k) {\n"
                              "  struct { volatile unsigned char a[24]; } s = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24 };\n"
                              "  return s.a[k % 24u];\n}\n"
                              "int pick_struct_pad(unsigned k) {\n"
                              "  struct { char c; int v; } s[8] = { {'A',1},{'B',2},{'C',3},{'D',4},{'E',5},{'F',6},{'G',7},{'H',8} };\n"
                              "  return s[k & 7u].c + s[k & 7u].v;\n}\n"
                              "int check_byte_boundaries(unsigned char rt) {\n"
                              "  unsigned char l5[2][8] = { 11, 22, 33, 44, 55 };\n"
                              "  unsigned char l6[2][8] = { 11, 22, 33, 44, 55, 66 };\n"
                              "  unsigned char l7[2][8] = { 11, 22, 33, 44, 55, 66, 77 };\n"
                              "  unsigned char l8[2][8] = { 11, 22, 33, 44, 55, 66, 77, 88 };\n"
                              "  unsigned char l9[2][8] = { 11, 22, 33, 44, 55, 66, 77, 88, 99 };\n"
                              "  unsigned char l7_big[64] = { 3, 5, 7, 11, 13, 17, 19 };\n"
                              "  unsigned char m5[16] = { 1, 2, 3, 4, 5, rt };\n"
                              "  unsigned char m6[16] = { 1, 2, 3, 4, 5, 6, rt };\n"
                              "  unsigned char m7[16] = { 1, 2, 3, 4, 5, 6, 7, rt };\n"
                              "  unsigned char m8[16] = { 1, 2, 3, 4, 5, 6, 7, 8, rt };\n"
                              "  unsigned char m9[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, rt };\n"
                              "  unsigned char r5[16] = { [0 ... 4] = 0x51 };\n"
                              "  unsigned char r6[16] = { [0 ... 5] = 0x52 };\n"
                              "  unsigned char r7[16] = { [0 ... 6] = 0x53 };\n"
                              "  unsigned char r8[16] = { [0 ... 7] = 0x54 };\n"
                              "  unsigned char r9[16] = { [0 ... 8] = 0x55 };\n"
                              "  unsigned char r7_off[16] = { [1 ... 7] = 0x5a, [8] = rt };\n"
                              "  _Bool b7[16] = { 2, -5, 1, 0, 7, 9, 3 };\n"
                              "  _Bool br7[16] = { [1 ... 7] = 4 };\n"
                              "  for (unsigned i = 0u; i < 16u; i += 1u) {\n"
                              "    unsigned char v = (unsigned char)((i + 1u) * 11u);\n"
                              "    if (l5[i >> 3][i & 7u] != (i < 5u ? v : 0u)) return 101;\n"
                              "    if (l6[i >> 3][i & 7u] != (i < 6u ? v : 0u)) return 102;\n"
                              "    if (l7[i >> 3][i & 7u] != (i < 7u ? v : 0u)) return 103;\n"
                              "    if (l8[i >> 3][i & 7u] != (i < 8u ? v : 0u)) return 104;\n"
                              "    if (l9[i >> 3][i & 7u] != (i < 9u ? v : 0u)) return 105;\n"
                              "    if (m5[i] != (i < 5u ? i + 1u : i == 5u ? rt : 0u)) return 106;\n"
                              "    if (m6[i] != (i < 6u ? i + 1u : i == 6u ? rt : 0u)) return 107;\n"
                              "    if (m7[i] != (i < 7u ? i + 1u : i == 7u ? rt : 0u)) return 108;\n"
                              "    if (m8[i] != (i < 8u ? i + 1u : i == 8u ? rt : 0u)) return 109;\n"
                              "    if (m9[i] != (i < 9u ? i + 1u : i == 9u ? rt : 0u)) return 110;\n"
                              "    if (r5[i] != (i < 5u ? 0x51u : 0u)) return 111;\n"
                              "    if (r6[i] != (i < 6u ? 0x52u : 0u)) return 112;\n"
                              "    if (r7[i] != (i < 7u ? 0x53u : 0u)) return 113;\n"
                              "    if (r8[i] != (i < 8u ? 0x54u : 0u)) return 114;\n"
                              "    if (r9[i] != (i < 9u ? 0x55u : 0u)) return 115;\n"
                              "    if (r7_off[i] != (i >= 1u && i <= 7u ? 0x5au : i == 8u ? rt : 0u)) return 116;\n"
                              "    if (b7[i] != (i < 7u && i != 3u)) return 117;\n"
                              "    if (br7[i] != (i >= 1u && i <= 7u)) return 118;\n"
                              "  }\n"
                              "  static const unsigned char want7[7] = { 3, 5, 7, 11, 13, 17, 19 };\n"
                              "  for (unsigned i = 0u; i < 64u; i += 1u) {\n"
                              "    if (l7_big[i] != (i < 7u ? want7[i] : 0u)) return 119;\n"
                              "  }\n"
                              "  return 0;\n}\n"
                              "typedef int v2 __attribute__((vector_size(8)));\n"
                              "int check_vec_casts(void) {\n"
                              "  v2 o[2] = { (v2)0x200000001LL, (v2)0x400000003LL };\n"
                              "  v2 op[2] = { ((v2)0x200000001LL), ((v2)0x400000003LL) };\n"
                              "  v2 vb[2] = { { 11, 22 }, { 33, 44 } };\n"
                              "  v2 ve[2] = { 51, 52, 53, 54 };\n"
                              "  struct { int a; v2 v; int b; } s = { 1, (v2)0x400000003LL, 8 };\n"
                              "  struct { int a; v2 v; int b; } sp = { 1, ((v2)0x400000003LL), 8 };\n"
                              "  struct { int a; v2 v; int b; } sb = { 1, { 3, 4 }, 8 };\n"
                              "  struct { int a; v2 v; int b; } se = { 1, 3, 4, 8 };\n"
                              "  struct { v2 v; int k; } sn[2] = { (v2)0x200000001LL, 9, ((v2)0x400000003LL), 10 };\n"
                              "  if (o[0][0] != 1 || o[0][1] != 2 || o[1][0] != 3 || o[1][1] != 4) return 120;\n"
                              "  if (op[0][0] != 1 || op[0][1] != 2 || op[1][0] != 3 || op[1][1] != 4) return 121;\n"
                              "  if (vb[0][0] != 11 || vb[0][1] != 22 || vb[1][0] != 33 || vb[1][1] != 44) return 122;\n"
                              "  if (ve[0][0] != 51 || ve[0][1] != 52 || ve[1][0] != 53 || ve[1][1] != 54) return 123;\n"
                              "  if (s.a != 1 || s.v[0] != 3 || s.v[1] != 4 || s.b != 8) return 124;\n"
                              "  if (sp.a != 1 || sp.v[0] != 3 || sp.v[1] != 4 || sp.b != 8) return 125;\n"
                              "  if (sb.a != 1 || sb.v[0] != 3 || sb.v[1] != 4 || sb.b != 8) return 126;\n"
                              "  if (se.a != 1 || se.v[0] != 3 || se.v[1] != 4 || se.b != 8) return 127;\n"
                              "  if (sn[0].v[0] != 1 || sn[0].v[1] != 2 || sn[0].k != 9 || sn[1].v[0] != 3 || sn[1].v[1] != 4 || sn[1].k != 10) return 128;\n"
                              "  return 0;\n}\n"
                              "int main(void) {\n"
                              "  for (unsigned i = 0; i < 2048u; i += 1u) {\n"
                              "    if (pick_2048(i) != 65u + ((i * 37u + (i % 17u)) % 26u)) return 1;\n"
                              "  }\n"
                              "  if (pick_cfg(0) != 0x3020 || pick_cfg(1) != 3 || pick_cfg(18) != -1) return 2;\n"
                              "  for (unsigned i = 0; i < 256u; i += 1u) {\n"
                              "    unsigned want = i < 64u ? ((i * 3u + 1u) & 255u) : 0u;\n"
                              "    if (pick_partial(i) != want) return 3;\n"
                              "  }\n"
                              "  if (pick_edge(0, 7, 100) != (unsigned)(100 + 42 + 55 + 10 + 0 + 'X')) return 4;\n"
                              "  if (pick_edge(22, 7, 100) != (unsigned)(7 + 3 + 2 + 30 + 1 + 'Y')) return 5;\n"
                              "  if (pick_edge(8, 7, 100) != (unsigned)(8 + 9 + 0 + 30 + 0 + 'X')) return 6;\n"
                              "  if (pick_edge(3, 7, 100) != (unsigned)(3 + 4 + 3 + 40 + 1 + 'X')) return 7;\n"
                              "  if (g_hits != 4) return 8;\n"
                              "  if (pick_vol(0) != 1 || pick_vol(23) != 24) return 9;\n"
                              "  if (pick_vol_elided(0) != 1 || pick_vol_elided(23) != 24) return 10;\n"
                              "  if (pick_struct_pad(0) != 'A' + 1 || pick_struct_pad(7) != 'H' + 8) return 11;\n"
                              "  int brc = check_byte_boundaries(0x7du);\n"
                              "  if (brc != 0) return brc;\n"
                              "  int vrc = check_vec_casts();\n"
                              "  if (vrc != 0) return vrc;\n"
                              "  return 0;\n}\n");
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        if (!b1_compile_and_build_mem("const_table_init", src, &mod, &ssa, &st) || st.refused_fns != 0u ||
            !wf_opt_verify_module(&scratch, &mod).ok)
        {
            fprintf(stderr, "FAIL [const_table_init]: build/verify failed\n");
            ok = false;
        }
        else
        {
            // Check IR shapes: pick_2048, pick_cfg, pick_struct_pad must use one memcpy with no memset or scalar stores;
            // pick_partial must use one memcpy and one tail memset with no scalar stores;
            // pick_vol and pick_vol_elided must keep scalar stores and emit no memcpy.
            const char* const names[6] = { "pick_2048", "pick_cfg", "pick_struct_pad", "pick_partial", "pick_vol", "pick_vol_elided" };
            uint32_t found = 0u;
            for (uint32_t fi = 0u; fi < mod.func_count; fi += 1u)
            {
                const WfOptFunc* const fn = &mod.funcs[fi];
                const char* const nm = fn->sym_id < mod.sym_count ? mod.str_pool + mod.syms[fn->sym_id].name_off : "";
                for (uint32_t t = 0u; t < 6u; t += 1u)
                {
                    if (strcmp(nm, names[t]) != 0)
                    {
                        continue;
                    }
                    found |= 1u << t;
                    uint32_t mcp = 0u;
                    uint32_t mset = 0u;
                    uint32_t stores = 0u;
                    for (uint32_t k = 0u; k < fn->inst_count; k += 1u)
                    {
                        const uint8_t op = fn->insts[k].op;
                        mcp += op == WF_IR_OP_MEMCPY ? 1u : 0u;
                        mset += op == WF_IR_OP_MEMSET ? 1u : 0u;
                        stores += op == WF_IR_OP_STORE ? 1u : 0u;
                    }
                    const bool shape_ok = t < 3u    ? (mcp == 1u && mset == 0u && stores == 0u)
                                          : t == 3u ? (mcp == 1u && mset == 1u && stores == 0u)
                                                    : (mcp == 0u && stores == 24u);
                    if (!shape_ok)
                    {
                        fprintf(stderr, "FAIL [const_table_init]: %s got memcpy=%u memset=%u stores=%u\n",
                                nm, mcp, mset, stores);
                        ok = false;
                    }
                }
            }
            if (found != 63u)
            {
                fprintf(stderr, "FAIL [const_table_init]: missing expected functions (mask=0x%x)\n", found);
                ok = false;
            }
            WfOptInterpResult r;
            memset(&r, 0, sizeof(r));
            if (ok && (!b1_run_interp_main(&mod, "const_table_init", &r) || r.exit_code != 0))
            {
                fprintf(stderr, "FAIL [const_table_init]: interp exit=%d (want 0)\n", r.exit_code);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
            // A list of GNU union casts must not be mistaken for scalar integer constants: B1 refuses it cleanly to -O0.
            if (ok)
            {
                static const char* const union_src =
                    "union U { long l; int p[2]; };\n"
                    "long check_union_list(void) {\n"
                    "  union U ua[4] = { (union U)5L, (union U)6L, ((union U)7L), (union U)0x200000008L };\n"
                    "  return ua[0].l + ua[1].l + ua[2].l + ua[3].p[0] + ua[3].p[1];\n"
                    "}\n";
                WfB1Stats ust;
                memset(&ust, 0, sizeof(ust));
                wf_opt_mod_reset(&mod);
                if (!b1_compile_and_build_mem("const_table_union_cast", union_src, &mod, &ssa, &ust) || ust.refused_fns != 1u)
                {
                    fprintf(stderr, "FAIL [const_table_init]: union cast list must refuse cleanly (refused=%u)\n", ust.refused_fns);
                    ok = false;
                }
            }
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    free(src);
    if (ok)
    {
        printf("[const_table_init] PASS: local constant tables materialize to .rodata + memcpy and preserve edge semantics\n");
    }
    return ok;
}

// Unsigned 64-bit FP<->int conversions must select a safe subtrahend/addend before FSUB/FADD so small exact
// inputs do not execute out-of-range arithmetic and spuriously raise FE_INEXACT under FENV_ACCESS ON (#6579).
static bool b1_run_fp_int_fenv(void)
{
    static const char* const src =
        "#pragma STDC FENV_ACCESS ON\n"
        "unsigned long d_to_u64(double x) { return (unsigned long)x; }\n"
        "unsigned long f_to_u64(float x) { return (unsigned long)x; }\n"
        "unsigned long ld_to_u64(long double x) { return (unsigned long)x; }\n"
        "long double u64_to_ld(unsigned long x) { return (long double)x; }\n"
        "int main(void) {\n"
        "  if (d_to_u64(0.0) != 0ul || d_to_u64(-0.0) != 0ul || d_to_u64(1.0) != 1ul) return 1;\n"
        "  if (d_to_u64(1.5) != 1ul || d_to_u64(0x1p63) != (1ul << 63)) return 2;\n"
        "  if (d_to_u64(0x1p63 + 2048.0) != (1ul << 63) + 2048ul) return 3;\n"
        "  if (f_to_u64(1.0f) != 1ul || f_to_u64(0x1p63f) != (1ul << 63)) return 4;\n"
        "  if (ld_to_u64(1.0L) != 1ul || ld_to_u64(0x1p63L) != (1ul << 63)) return 5;\n"
        "  if (ld_to_u64(0x1p64L - 1.0L) != ~0ul) return 6;\n"
        "  if (u64_to_ld(0ul) != 0.0L || u64_to_ld(1ul) != 1.0L) return 7;\n"
        "  if (u64_to_ld(1ul << 63) != 0x1p63L || u64_to_ld(~0ul) != 0x1p64L - 1.0L) return 8;\n"
        "  return 0;\n"
        "}\n";
    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    memset(&mod, 0, sizeof(mod));
    memset(&ssa, 0, sizeof(ssa));
    memset(&scratch, 0, sizeof(scratch));
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) ||
        !wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [fp_int_fenv]: arena init failed\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        if (!b1_compile_and_build_mem("fp_int_fenv", src, &mod, &ssa, &st) || st.refused_fns != 0u ||
            !wf_opt_verify_module(&scratch, &mod).ok)
        {
            fprintf(stderr, "FAIL [fp_int_fenv]: build/verify failed\n");
            ok = false;
        }
        else
        {
            static const char* const names[4] = { "d_to_u64", "f_to_u64", "ld_to_u64", "u64_to_ld" };
            uint32_t found = 0u;
            for (uint32_t fi = 0u; fi < mod.func_count; fi += 1u)
            {
                const WfOptFunc* const fn = &mod.funcs[fi];
                const char* const nm = fn->sym_id < mod.sym_count ? mod.str_pool + mod.syms[fn->sym_id].name_off : "";
                for (uint32_t t = 0u; t < 4u; t += 1u)
                {
                    if (strcmp(nm, names[t]) != 0)
                    {
                        continue;
                    }
                    found |= 1u << t;
                    const uint8_t want_op = t < 3u ? WF_IR_OP_FSUB : WF_IR_OP_FADD;
                    bool saw_selected_rhs = false;
                    for (uint32_t k = 0u; k < fn->inst_count; k += 1u)
                    {
                        const WfOptInst ins = fn->insts[k];
                        if (ins.op == want_op && ins.op1 < fn->inst_count &&
                            fn->insts[ins.op1].op == WF_IR_OP_SELECT)
                        {
                            saw_selected_rhs = true;
                        }
                    }
                    if (!saw_selected_rhs)
                    {
                        fprintf(stderr, "FAIL [fp_int_fenv]: %s must select subtrahend/addend before FSUB/FADD\n", nm);
                        ok = false;
                    }
                }
            }
            if (found != 15u)
            {
                fprintf(stderr, "FAIL [fp_int_fenv]: missing expected functions (mask=0x%x)\n", found);
                ok = false;
            }
            WfOptInterpResult r;
            memset(&r, 0, sizeof(r));
            if (ok && (!b1_run_interp_main(&mod, "fp_int_fenv", &r) || r.exit_code != 0))
            {
                fprintf(stderr, "FAIL [fp_int_fenv]: interp exit=%d (want 0)\n", r.exit_code);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    if (ok)
    {
        printf("[fp_int_fenv] PASS: fp<->u64 selects safe subtrahend/addend before FSUB/FADD (#6579)\n");
    }
    return ok;
}

// Streaming/codegen modules (all == false) leave file-scope globals in WfEngine's output object instead of copying
// their bytes and relocations into the IR module, while standalone IR builds (all == true) still copy everything (#6596).
static bool b1_run_in_place_globals(void)
{
    static const char* const src =
        "static unsigned char big[65536] = { 1, 2, 3 };\n"
        "int* anon_p = &(int){ 9 };\n"
        "static const char* const ro_ptr = \"hello world\";\n"
        "static const char ro[] = \"world\";\n"
        "static const int rtab[4] = { 10, 20, 30, 40 };\n"
        "static int zero_arr[128];\n"
        "static int regular_x = 13;\n"
        "static _Thread_local int tls_x = 42;\n"
        "static _Thread_local int* tls_p = &regular_x;\n"
        "int f(int i) {\n"
        "    static const void* const refs[3] = { ro, big + 1, zero_arr + 2 };\n"
        "    const unsigned char* const bp = (const unsigned char*)refs[1];\n"
        "    const char* const rp = (const char*)refs[0];\n"
        "    const int* const zp = (const int*)refs[2];\n"
        "    return (int)big[i] + *anon_p + (int)rp[0] + (int)ro_ptr[0] + rtab[i & 3] + *bp + *zp + tls_x + *tls_p;\n"
        "}\n"
        "int main(void) {\n"
        "    zero_arr[2] = 7;\n"
        "    const int v = f(0);\n"
        "    return v == (1 + 9 + 'w' + 'h' + 10 + 2 + 7 + 42 + 13) ? 0 : 1;\n"
        "}\n";
    bool ok = true;
    WfOptModule full_mod;
    WfOptModule in_place_mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    memset(&full_mod, 0, sizeof(full_mod));
    memset(&in_place_mod, 0, sizeof(in_place_mod));
    memset(&ssa, 0, sizeof(ssa));
    memset(&scratch, 0, sizeof(scratch));
    if (!wf_opt_mod_init(&full_mod, UINT64_C(16) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(8) << 20) ||
        !wf_opt_ir_arena_init(&scratch, UINT64_C(8) << 20))
    {
        fprintf(stderr, "FAIL [in_place_globals]: arena init failed\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        if (!b1_compile_and_build_mem("in_place_globals", src, &full_mod, &ssa, &st) || st.refused_fns != 0u ||
            !wf_opt_verify_module(&scratch, &full_mod).ok)
        {
            fprintf(stderr, "FAIL [in_place_globals]: standalone build/verify failed\n");
            ok = false;
        }
        else
        {
            WfOptInterpResult r;
            memset(&r, 0, sizeof(r));
            if (full_mod.data_used < 65536u || full_mod.reloc_count == 0u ||
                !b1_run_interp_main(&full_mod, "in_place_globals", &r) || r.exit_code != 0)
            {
                fprintf(stderr, "FAIL [in_place_globals]: standalone IR data=%u relocs=%u exit=%d\n",
                        full_mod.data_used, full_mod.reloc_count, r.exit_code);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }

        if (ok)
        {
            WfB1ModuleCtx mc;
            memset(&mc, 0, sizeof(mc));
            if (!wf_opt_mod_init_for_engine(&in_place_mod, &b1_eng, UINT64_C(16) << 20, false) ||
                !wf_b1_mod_ctx_init(&mc, &b1_eng, &in_place_mod, &ssa) || !wf_b1_import_unit_globals(&mc))
            {
                fprintf(stderr, "FAIL [in_place_globals]: in-place import failed\n");
                ok = false;
            }
            else
            {
                if (in_place_mod.data_used != 0u || in_place_mod.reloc_count != 0u ||
                    wf_opt_mod_find_sym(&in_place_mod, "__wf_data_anon", 14u) != BUSTER_WF_IR_SYM_NONE ||
                    wf_opt_mod_find_sym(&in_place_mod, "__wf_bss_anon", 13u) != BUSTER_WF_IR_SYM_NONE)
                {
                    fprintf(stderr, "FAIL [in_place_globals]: copied globals into IR (data_used=%u relocs=%u)\n",
                            in_place_mod.data_used, in_place_mod.reloc_count);
                    ok = false;
                }
                if (mc.sym_rodata == BUSTER_WF_IR_SYM_NONE || in_place_mod.syms[mc.sym_rodata].data_off != UINT32_MAX ||
                    wf_b1_object_ref(&mc, mc.sym_rodata) != BUSTER_WF_CE_SYM_RODATA ||
                    mc.data_spans.count == 0u || mc.bss_spans.count == 0u)
                {
                    fprintf(stderr, "FAIL [in_place_globals]: missing rodata/span metadata (sym_rodata=%u data_spans=%u bss_spans=%u)\n",
                            mc.sym_rodata, mc.data_spans.count, mc.bss_spans.count);
                    ok = false;
                }
                for (uint32_t i = 1u; i < b1_eng.sym_count && ok; i += 1u)
                {
                    const uint32_t sym = wf_b1_imported_sym(&mc, i);
                    if (sym >= in_place_mod.sym_count || wf_b1_object_ref(&mc, sym) != i)
                    {
                        fprintf(stderr, "FAIL [in_place_globals]: lost object symbol %u\n", i);
                        ok = false;
                    }
                }
                for (uint32_t si = 0u; si < in_place_mod.sym_count && ok; si += 1u)
                {
                    const WfOptSymbol* const s = &in_place_mod.syms[si];
                    if (s->data_off != UINT32_MAX || s->reloc_count != 0u)
                    {
                        fprintf(stderr, "FAIL [in_place_globals]: imported sym %u has data_off=%u reloc_count=%u\n",
                                si, s->data_off, s->reloc_count);
                        ok = false;
                    }
                }
                if (ok && wf_inl_begin(&mc) && mc.inl.fns != NULL)
                {
                    for (uint32_t fi = 0u; fi < b1_eng.opt->store.fn_count; fi += 1u)
                    {
                        wf_b1_enqueue_fn_desc(&mc, fi);
                    }
                    while (mc.fn_work_head < mc.fn_work_tail)
                    {
                        const uint32_t fi = mc.fn_worklist[mc.fn_work_head++];
                        wf_inl_prepare(&mc, fi, wf_inl_read_only, &mc);
                    }
                    if (mc.stats.refused_fns != 0u || !wf_opt_verify_module(&scratch, &in_place_mod).ok ||
                        in_place_mod.data_used == 0u || in_place_mod.data_used >= 1024u || in_place_mod.reloc_count != 3u ||
                        wf_b1_object_ref(&mc, in_place_mod.sym_count - 1u) != 0u)
                    {
                        fprintf(stderr, "FAIL [in_place_globals]: lowered in-place module refused=%u data=%u relocs=%u\n",
                                mc.stats.refused_fns, in_place_mod.data_used, in_place_mod.reloc_count);
                        ok = false;
                    }
                }
                else if (ok)
                {
                    fprintf(stderr, "FAIL [in_place_globals]: wf_inl_begin failed\n");
                    ok = false;
                }
                if (ok)
                {
                    uint8_t bytes[16384];
                    size_t used = 0u;
                    WfOptInterpResult r = { 0 };
                    if (wf_opt_dump_bin(&in_place_mod, bytes, sizeof(bytes), &used) ||
                        wf_opt_print_ir(&in_place_mod, (char*)bytes, sizeof(bytes), &used) ||
                        wf_opt_interp_run(&in_place_mod, "main", NULL, 0u, 0u, &r) || r.err != WF_INTERP_ERR_INVALID_IR)
                    {
                        fprintf(stderr, "FAIL [in_place_globals]: a standalone consumer accepted object-backed IR\n");
                        ok = false;
                    }
                    wf_opt_interp_result_destroy(&r);
                }
                wf_b1_mod_ctx_destroy(&mc);
            }
            // The import either owns every byte and pointer or refuses the snapshot. Corrupt only the
            // engine metadata, then put it back before the next case, including on an unexpected success.
            uint32_t obj = 1u;
            while (obj < b1_eng.sym_count && (b1_eng.syms[obj].shndx != BUSTER_WF_SH_DATA || b1_eng.syms[obj].size == 0u))
            {
                obj += 1u;
            }
            if (obj == b1_eng.sym_count || b1_eng.data_reloc_count == 0u)
            {
                fprintf(stderr, "FAIL [in_place_globals]: missing snapshot controls\n");
                ok = false;
            }
            for (uint32_t test = 0u; ok && test < 5u; test += 1u)
            {
                WfObjSym* const sym = &b1_eng.syms[obj];
                WfObjReloc* const rel = &b1_eng.data_relocs[0];
                const WfObjSym saved_sym = *sym;
                const WfObjReloc saved_rel = *rel;
                if (test == 0u)
                {
                    sym->value = b1_eng.data_used;
                }
                else if (test == 1u)
                {
                    sym->shndx = BUSTER_WF_SH_EXTRA | 1u;
                }
                else if (test == 2u)
                {
                    rel->sym_idx = b1_eng.sym_count;
                }
                else if (test == 3u)
                {
                    rel->offset = b1_eng.data_used - 1u;
                }
                else
                {
                    sym->size = 0u;
                }
                ok = wf_opt_mod_reuse_for_engine(&in_place_mod, &b1_eng, UINT64_C(16) << 20, true) &&
                     wf_b1_mod_ctx_init(&mc, &b1_eng, &in_place_mod, &ssa);
                if (ok)
                {
                    const bool imported = wf_b1_import_symbols(&mc);
                    if (test < 2u)
                    {
                        ok = !imported;
                    }
                    else if (test < 4u)
                    {
                        ok = imported && !wf_b1_snapshot_relocs(&mc) && in_place_mod.reloc_count == 0u;
                    }
                    else
                    {
                        const uint32_t id = wf_b1_imported_sym(&mc, obj);
                        ok = imported && id < in_place_mod.sym_count && in_place_mod.syms[id].data_size == 0u;
                    }
                    wf_b1_mod_ctx_destroy(&mc);
                }
                *sym = saved_sym;
                *rel = saved_rel;
                if (!ok)
                {
                    fprintf(stderr, "FAIL [in_place_globals]: snapshot metadata case %u\n", test);
                }
            }
            if (ok)
            {
                // Reuse the arena in standalone mode. A snapshot missing anonymous data must fail.
                ok = wf_opt_mod_reuse_for_engine(&in_place_mod, &b1_eng, UINT64_C(16) << 20, true) &&
                     wf_b1_mod_ctx_init(&mc, &b1_eng, &in_place_mod, &ssa) && wf_b1_import_symbols(&mc);
                if (ok)
                {
                    // A .tdata relocation can refer to anonymous .data even if .data has no relocations itself.
                    uint32_t anon = BUSTER_WF_IR_SYM_NONE;
                    const uint32_t count = in_place_mod.sym_count;
                    ok = wf_b1_snapshot_anon(&in_place_mod, &anon, NULL, 8u) == BUSTER_WF_IR_SYM_NONE &&
                         anon == BUSTER_WF_IR_SYM_NONE && in_place_mod.sym_count == count;
                    if (!ok)
                    {
                        fprintf(stderr, "FAIL [in_place_globals]: published anonymous data without its bytes\n");
                    }
                    in_place_mod.data_cap = in_place_mod.data_used;
                    in_place_mod.arena.cap = in_place_mod.arena.used;
                    ok = ok && !wf_b1_snapshot_relocs(&mc) && in_place_mod.reloc_count == 0u;
                }
                if (!ok)
                {
                    fprintf(stderr, "FAIL [in_place_globals]: incomplete standalone snapshot\n");
                }
                wf_b1_mod_ctx_destroy(&mc);
            }
            wf_opt_mod_destroy(&in_place_mod);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&full_mod);
    }
    if (ok)
    {
        printf("[in_place_globals] PASS: streaming mode skips global/reloc copies while static locals still resolve (#6596)\n");
    }
    return ok;
}

static bool b1_run_span_sort(void)
{
    bool ok = b1_run_span_sort_unit();
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    char* const src = (char*)malloc(262144u);
    if (src == NULL || !wf_opt_mod_init(&mod, UINT64_C(32) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(16) << 20) ||
        !wf_opt_ir_arena_init(&scratch, UINT64_C(16) << 20))
    {
        fprintf(stderr, "FAIL [span_sort]: allocation failed\n");
        ok = false;
    }
    else
    {
        // End-to-end forward and reverse cases for .bss, .data (with section-relative addends), static locals, and .tdata TLS relocs.
        for (uint32_t kind = 0u; kind < 4u && ok; kind += 1u)
        {
            for (uint32_t rev = 0u; rev < 2u && ok; rev += 1u)
            {
                size_t used = 0u;
                const uint32_t n = kind == 3u ? 128u : 512u;
                if (kind == 0u || kind == 1u)
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used, "extern int a%u[2];\n", i);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used, "int* ptrs[] = {\n");
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used, "&a%u[1],\n", i);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used, "};\n");
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        const uint32_t k = rev != 0u ? (n - 1u - i) : i;
                        if (kind == 0u)
                        {
                            used += (size_t)snprintf(src + used, 262144u - used, "int a%u[2];\n", k);
                        }
                        else
                        {
                            used += (size_t)snprintf(src + used, 262144u - used, "int a%u[2] = { %u, %u };\n", k, k, k + 3u);
                        }
                    }
                    if (kind == 0u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used,
                                                 "int main(void) { for (int i = 0; i < %u; i += 1) { if (*ptrs[i] != 0) return 1; } return 0; }\n",
                                                 n);
                    }
                    else
                    {
                        used += (size_t)snprintf(src + used, 262144u - used,
                                                 "int main(void) { for (int i = 0; i < %u; i += 1) { if (*ptrs[i] != i + 3) return 1; } return 0; }\n",
                                                 n);
                    }
                }
                else if (kind == 2u)
                {
                    // Static-local initializers referencing reversed static .data and .bss arrays with zero file-scope relocations.
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used, "static int sd%u[2];\nstatic int sb%u[2];\n", i, i);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used,
                                             "int check(void) { static int* pd = &sd0[1]; static int* pb = &sb0[1]; return *pd + *pb; }\n");
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        const uint32_t k = rev != 0u ? (n - 1u - i) : i;
                        used += (size_t)snprintf(src + used, 262144u - used, "static int sd%u[2] = { %u, %u };\n", k, k + 1u, k + 5u);
                    }
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        const uint32_t k = rev != 0u ? (n - 1u - i) : i;
                        used += (size_t)snprintf(src + used, 262144u - used, "static int sb%u[2];\n", k);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used, "int main(void) { sb0[1] = 11; return check() != 16; }\n");
                }
                else
                {
                    // Reversed _Thread_local .tdata variables with .tdata relocations.
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used, "int g%u = %u;\nextern _Thread_local int* tp%u;\n", i, i + 1u, i);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used, "int sum_tp(void) { int s = 0; ");
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        used += (size_t)snprintf(src + used, 262144u - used, "s += *tp%u; ", i);
                    }
                    used += (size_t)snprintf(src + used, 262144u - used, "return s; }\n");
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        const uint32_t k = rev != 0u ? (n - 1u - i) : i;
                        used += (size_t)snprintf(src + used, 262144u - used, "_Thread_local int* tp%u = &g%u;\n", k, k);
                    }
                }
                wf_opt_mod_reset(&mod);
                WfB1Stats st;
                memset(&st, 0, sizeof(st));
                const bool built = b1_compile_and_build_mem("span_sort", src, &mod, &ssa, &st) && st.refused_fns == 0u &&
                                   wf_opt_verify_module(&scratch, &mod).ok;
                if (!built)
                {
                    fprintf(stderr, "FAIL [span_sort]: kind=%u rev=%u failed build/verify\n", kind, rev);
                    ok = false;
                }
                else if (kind < 3u)
                {
                    WfOptInterpResult r;
                    memset(&r, 0, sizeof(r));
                    if (!b1_run_interp_main(&mod, "span_sort", &r) || r.exit_code != 0)
                    {
                        fprintf(stderr, "FAIL [span_sort]: kind=%u rev=%u interp exit=%d (want 0)\n", kind, rev, r.exit_code);
                        ok = false;
                    }
                    wf_opt_interp_result_destroy(&r);
                }
                else
                {
                    uint32_t tls_relocs = 0u;
                    for (uint32_t s = 0u; s < mod.sym_count; s += 1u)
                    {
                        if ((mod.syms[s].flags & BUSTER_WF_IR_SYM_TLS) != 0u)
                        {
                            tls_relocs += mod.syms[s].reloc_count;
                        }
                    }
                    if (tls_relocs != n)
                    {
                        fprintf(stderr, "FAIL [span_sort]: tls kind=3 rev=%u relocs=%u (want %u)\n", rev, tls_relocs, n);
                        ok = false;
                    }
                }
            }
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    free(src);
    if (ok)
    {
        printf("[span_sort] PASS (lazy sort, equal-offset stability, radix/heapsort parity, and .bss/.data/static-local/.tdata forward+reverse)\n");
    }
    return ok;
}

// Suite 1j: T3's census takes no loop for a scan that loads, stores, gathers or scatters under a mask (#6125). Its list has the rows with an
// effect by name, and what isn't there counts as none. No C source makes these rows yet, so the loops are written as IR.
static bool b1_run_scan_effects(void)
{
    static const char* const extra[5] = {
        "",
        "  %12:v128 = vec.load load.d %0, %3 imm 0\n",
        "  vec.store store.d %0, %1, %3 imm 0\n",
        "  %12:v128 = vec.gather gather.dd %0, %1, %3 imm 2\n",
        "  vec.mask %3\n  vec.scatter scatter.dd %0, %1, %1 imm 2\n",
    };
    char text[4096];
    char err[256] = "allocation failed";
    size_t used = 0u;
    for (uint32_t k = 0u; k < 5u; k += 1u)
    {
        const int n = snprintf(text + used, sizeof(text) - used,
                               "fn @scan_%u(ptr, v128, i8) -> i64 [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n  %%1:v128 = param 1\n  %%2:i8 = param 2\n  %%3:k8 = vec.un mask.from.int %%2 imm 0\n"
                               "  %%4:i64 = iconst 0\n  %%5:i64 = iconst 1\n  %%6:i8 = iconst 0\n  br bb1\nbb1:\n  %%7:i64 = phi2 %%4, %%10\n  %%8:ptr = ptradd %%0, %%7\n  %%9:i8 = load %%8 align 1 alias 0\n%s"
                               "  %%10:i64 = add %%7, %%5\n  %%11:i1 = icmp eq %%9, %%6\n  cond_br %%11, bb2, bb1\nbb2:\n  ret %%7\n}\n",
                               k, extra[k]);
        used += n > 0 && (size_t)n < sizeof(text) - used ? (size_t)n : 0u;
    }
    WfOptModule mod;
    WfT3Work work;
    WfT3Census census;
    memset(&work, 0, sizeof(work));
    memset(&census, 0, sizeof(census));
    const bool room = wf_opt_mod_init(&mod, UINT64_C(8) << 20);
    bool ok = room && wf_t3_work_init(&work) && wf_opt_parse_ir(text, used, &mod, err, sizeof(err));
    if (ok)
    {
        wf_t3_census_module(&mod, &work, &census, NULL, "scan_effects");
        ok = census.innermost == 5u && census.verdicts[WF_T3_SCAN] == 1u && census.verdicts[WF_T3_REFUSE_EFFECT] == 4u;
        snprintf(err, sizeof(err), "of %llu loops %llu are scans and %llu have an effect, not 1 and 4", (unsigned long long)census.innermost, (unsigned long long)census.verdicts[WF_T3_SCAN],
                 (unsigned long long)census.verdicts[WF_T3_REFUSE_EFFECT]);
    }
    if (ok)
    {
        printf("[scan_effects] PASS (a loop that loads, stores, gathers or scatters under a mask is no scan)\n");
    }
    else
    {
        fprintf(stderr, "FAIL [scan_effects]: %s\n", err);
    }
    wf_t3_work_destroy(&work);
    if (room)
    {
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static bool b1_run_scope_addr_scan(void)
{
    const size_t tile_sz = (sizeof(WfTileMemory) + 63u) & ~(size_t)63u;
    const size_t eng_sz = (sizeof(WfEngine) + 63u) & ~(size_t)63u;
    WfTileMemory* const memory = (WfTileMemory*)aligned_alloc(64u, tile_sz);
    bool ok = memory != NULL;
    if (ok)
    {
        memset(memory, 0, sizeof(WfTileMemory));
        WfTile* const tile = wf_tile_of(memory);
        tile->kind = tile->kind_buf0;
        tile->data = tile->base_data;
        tile->brace_depth = tile->tok_len_buf0;
        WfEngine* const eng = (WfEngine*)aligned_alloc(64u, eng_sz);
        ok = eng != NULL;
        if (ok)
        {
            memset(eng, 0, sizeof(WfEngine));
            eng->tile = tile;
            WfOptFnDesc fd;
            memset(&fd, 0, sizeof(fd));
            WfB1FnCtx fc;
            memset(&fc, 0, sizeof(fc));
            fc.eng = eng;
            fc.fn_desc = &fd;
            const uint32_t target_id = 42u;

            // 1. Clean nested scope (d=2, ends at tok 30), &x only outside at tok 40 -> false.
            fd.tok_count = 64u;
            memset(tile->brace_depth, 1, 64u);
            memset(tile->brace_depth + 4u, 2, 26u);
            memset(tile->kind, WF_TOK_SEMI, 64u);
            memset(tile->data, 0, 64u * sizeof(uint32_t));
            tile->kind[40] = WF_TOK_AMP;
            tile->kind[41] = WF_TOK_IDENT;
            tile->data[41] = target_id;
            const bool c1 = !wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 64u);

            // 2. Outer local (d=2) addressed inside a deeper nested block (bd=3) -> true.
            memset(tile->brace_depth + 12u, 3, 10u);
            tile->kind[16] = WF_TOK_AMP;
            tile->kind[17] = WF_TOK_IDENT;
            tile->data[17] = target_id;
            const bool c2 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 64u);

            // 3. Bounded scan overflow (!found_end past max_scan=1024): &x at tok 1100 -> true.
            fd.tok_count = 1200u;
            memset(tile->brace_depth, 2, 1200u);
            tile->brace_depth[1150] = 1u;
            memset(tile->kind, WF_TOK_SEMI, 1200u);
            memset(tile->data, 0, 1200u * sizeof(uint32_t));
            tile->kind[1100] = WF_TOK_AMP;
            tile->kind[1101] = WF_TOK_IDENT;
            tile->data[1101] = target_id;
            const bool c3 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 1200u);

            // 4. Brace-depth wraparound hazard (bd hits 250 then wraps to 0 < d before &x) -> true.
            fd.tok_count = 128u;
            memset(tile->brace_depth, 2, 128u);
            tile->brace_depth[20] = 250u;
            tile->brace_depth[21] = 0u;
            memset(tile->kind, WF_TOK_SEMI, 128u);
            memset(tile->data, 0, 128u * sizeof(uint32_t));
            tile->kind[30] = WF_TOK_AMP;
            tile->kind[31] = WF_TOK_IDENT;
            tile->data[31] = target_id;
            const bool c4 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 128u);

            // 5. Declaration itself at brace_depth >= 250 -> true.
            tile->brace_depth[5] = 250u;
            tile->brace_depth[20] = 250u;
            tile->kind[30] = WF_TOK_SEMI;
            const bool c5 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 128u);

            // 6. Big function (tok_count=3000 > 2048, max_scan=256): deeper &x inside 256 -> true,
            //    scope ending past 256 (!found_end) -> true, short clean scope ending at 80 -> false.
            fd.tok_count = 3000u;
            memset(tile->brace_depth, 2, 400u);
            tile->brace_depth[320] = 1u;
            memset(tile->brace_depth + 100u, 3, 120u);
            memset(tile->kind, WF_TOK_SEMI, 400u);
            memset(tile->data, 0, 400u * sizeof(uint32_t));
            tile->kind[200] = WF_TOK_AMP;
            tile->kind[201] = WF_TOK_IDENT;
            tile->data[201] = target_id;
            const bool c6a = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 400u);
            tile->kind[200] = WF_TOK_SEMI;
            const bool c6b = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 400u);
            tile->brace_depth[80] = 1u;
            const bool c6c = !wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 400u);

            // 7. &__extension__ x and &_Generic(0, int: x) inside nested scope -> true.
            fd.tok_count = 64u;
            memset(tile->brace_depth, 1, 64u);
            memset(tile->brace_depth + 4u, 2, 26u);
            memset(tile->kind, WF_TOK_SEMI, 64u);
            memset(tile->data, 0, 64u * sizeof(uint32_t));
            tile->kind[10] = WF_TOK_AMP;
            tile->kind[11] = WF_TOK_KW_EXTENSION;
            tile->kind[12] = WF_TOK_IDENT;
            tile->data[12] = target_id;
            const bool c7 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 64u);

            tile->kind[11] = WF_TOK_KW_GENERIC;
            tile->kind[12] = WF_TOK_LPAREN;
            tile->data[12] = 0u;
            const bool c8 = wf_b1_is_addr_taken_in_scope_cold(&fc, target_id, 5u, 64u);

            ok = c1 && c2 && c3 && c4 && c5 && c6a && c6b && c6c && c7 && c8;
            if (ok)
            {
                printf("[scope_addr_scan] PASS (10/10 nested, bounded-scan, wraparound, big-fn, __extension__ and _Generic controls)\n");
            }
            else
            {
                fprintf(stderr, "FAIL [scope_addr_scan]: c1=%d c2=%d c3=%d c4=%d c5=%d c6a=%d c6b=%d c6c=%d c7=%d c8=%d\n",
                        c1, c2, c3, c4, c5, c6a, c6b, c6c, c7, c8);
            }
            free(eng);
        }
        free(memory);
    }
    return ok;
}

// Suite 1c: the initializer reader resolves designators, gaps, full-width casts
// and additions of zero. Differences and nonzero offsets still take -O0. Check
// that a refusal after a valid table leaves no relocation to the missing body.
static bool b1_run_label_diff_refusal(void)
{
    static const char* const src =
        "int plain(int x) { static const void *const t[] = { &&a, &&b }; goto *t[x]; a: x += 2; b: return x; }\n"
        "int d_int(int x) { static const int t[] = { &&a - &&a, &&b - &&a }; goto *(&&a + t[x]); a: x += 2; b: return x; }\n"
        "int d_cast(int x) { static const long t[] = { (long)&&a, (long)&&b }; goto *(void *)t[x]; a: x += 2; b: return x; }\n"
        "int d_off(int x) { static const void *const t[] = { &&a + 0, &&b }; goto *t[x]; a: x += 2; b: return x; }\n"
        "int d_one(int x) { static const long t = &&b - &&a; goto *(&&a + t * x); a: x += 2; b: return x; }\n"
        "int plain_end(int x) { static const void *const t[] = { &&a, &&b, }; goto *t[x]; a: x += 2; b: return x; }\n"
        "int d_gap(int x) { static const void *const t[3] = { &&a, 0, &&b }; goto *t[x]; a: x += 2; b: return x; }\n"
        "int d_place(int x) { static const void *const t[2] = { [1] = &&a, [0] = &&b }; goto *t[x]; a: x += 2; b: return x; }\n"
        "int shifted(int x) { static void *t = &&a + 1; goto *(t-1); a: return x; }\n"
        "int mixed(int x) { static int (*call)(int) = plain; static void *t = &&a; static long d = &&a - &&b; goto *t; a: return call(x); b: return d; }\n"
        "int d_alone(int x) { static const void *const t = &&a; goto *t; a: x += 2; return x; }\n";
    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20))
    {
        fprintf(stderr, "FAIL [label_diff_refusal]: allocation failed\n");
        ok = false;
    }
    else
    {
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        uint32_t fi = 0u;
        ok = b1_compile_and_build_mem("label_diff_refusal", src, &mod, &ssa, &st) && st.total_fns == 11u && st.refused_fns == 4u &&
             st.refusal_counts[WF_B1_REFUSE_UNSUPPORTED_EXPR] == 4u && b1_find_func_by_name(&mod, "plain", &fi) &&
             b1_find_func_by_name(&mod, "plain_end", &fi) && b1_find_func_by_name(&mod, "d_cast", &fi) &&
             b1_find_func_by_name(&mod, "d_off", &fi) && b1_find_func_by_name(&mod, "d_gap", &fi) &&
             b1_find_func_by_name(&mod, "d_place", &fi) && b1_find_func_by_name(&mod, "d_alone", &fi);
        uint32_t labels = 0u;
        for (uint32_t i = 0u; i < mod.reloc_count; i += 1u)
        {
            labels += mod.relocs[i].target_sym == BUSTER_WF_IR_SYM_NONE ? 1u : 0u;
        }
        // The reference to plain before mixed's first label must be gone too.
        ok = ok && labels == 13u && mod.reloc_count == labels;
        if (ok)
        {
            printf("[label_diff_refusal] PASS (13 addresses kept in 7 functions, 4 refusals with none left behind)\n");
        }
        else
        {
            fprintf(stderr, "FAIL [label_diff_refusal]: fns=%u refused=%u unsupported_expr=%u labels=%u (want 11, 4, 4, 13)\n",
                    st.total_fns, st.refused_fns, st.refusal_counts[WF_B1_REFUSE_UNSUPPORTED_EXPR], labels);
        }
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Suite 1i: retries with more room. Each compare-exchange needs two more blocks (#6259), so 300 exceed the initial 512.
// The first unit runs out on the second block of an exchange. In the next, the three blocks of `?:` shift that to the first.
// Give each unit its own builders since they keep their enlarged buffers.
static bool b1_run_capacity_retries(void)
{
#define BUSTER_B1_EXCHANGES(BEFORE)                                                                          \
    "#define E __atomic_compare_exchange_n(p, p, *p + 1, 0, 5, 5),\n"                                        \
    "#define E10 E E E E E E E E E E\n"                                                                      \
    "#define E100 E10 E10 E10 E10 E10 E10 E10 E10 E10 E10\n"                                                 \
    "int many(int* p) { return " BEFORE " E100 E100 E100 *p; }\n"                                            \
    "int main(void) { int x = 5; int was = 4; int n = many(&x) + x; /* 610 */\n"                             \
    "                 n += __atomic_compare_exchange_n(&x, &was, 1, 0, 5, 5) * 1000; return n * 1000 + was; }\n"
    // Each ++*p takes eight instructions. The address of p in the final *p needs the first slot beyond the initial 8192.
    static const char load[] =
        "short g, *p = &g;\n"
        "#define X ++*p,\n"
        "#define X4 X X X X\n"
        "#define X16 X4 X4 X4 X4\n"
        "#define X64 X16 X16 X16 X16\n"
        "#define X256 X64 X64 X64 X64\n"
        "int main(void) { return X256 X256 X256 X256 *p; }\n";
    // 480 increments of a bit-field, then loads of a field that isn't at its object's start. PAD moves where the draft ends:
    // with two adds, at the address of g.b (the case of #6606's fix), and with none or one, at another instruction.
    // The increments add up to 29232 and the loads to 18.
#define BUSTER_B1_FIELD_LOADS(PAD)                                                                           \
    "struct S { unsigned f : 7; unsigned b : 7; };\n"                                                        \
    "struct G { int a; int b; };\n"                                                                          \
    "static struct G g = { 1, 3 };\n"                                                                        \
    "#define B r += ++s->b;\n"                                                                               \
    "#define B10 B B B B B B B B B B\n"                                                                      \
    "#define B80 B10 B10 B10 B10 B10 B10 B10 B10\n"                                                          \
    "int many(struct S* s) { int r = 0; B80 B80 B80 B80 B80 B80 " PAD                                        \
    " r += g.b + g.b + g.b + g.b + g.b + g.b; return r; }\n"                                                 \
    "int main(void) { struct S s = { 1, 2 }; return many(&s); }\n"
    static const struct
    {
        const char* name;
        const char* src;
        uint32_t functions;
        int result;
    } cases[] = {
        { "exchange_second_block", BUSTER_B1_EXCHANGES(""), 2u, 610305 },
        { "exchange_first_block", BUSTER_B1_EXCHANGES("*p ? 1 : 2,"), 2u, 610305 },
        { "load_after_full_draft", load, 1u, 1024 },
        { "field_load_after_full_draft", BUSTER_B1_FIELD_LOADS(""), 2u, 29250 },
        { "field_load_one_add_later", BUSTER_B1_FIELD_LOADS("r = r + 1;"), 2u, 29251 },
        { "field_load_two_adds_later", BUSTER_B1_FIELD_LOADS("r = r + 1; r = r + 1;"), 2u, 29252 },
    };
#undef BUSTER_B1_FIELD_LOADS
#undef BUSTER_B1_EXCHANGES
    bool ok = true;
    for (uint32_t u = 0u; u < sizeof(cases) / sizeof(cases[0]) && ok; u += 1u)
    {
        const char* const name = cases[u].name;
        WfOptModule mod;
        WfOptSsaBuilder ssa;
        WfOptIrArena scratch;
        if (!wf_opt_mod_init(&mod, UINT64_C(8) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) || !wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
        {
            fprintf(stderr, "FAIL [%s]: allocation failed\n", name);
            ok = false;
        }
        else
        {
            WfB1Stats st;
            WfOptInterpResult r;
            memset(&st, 0, sizeof(st));
            memset(&r, 0, sizeof(r));
            const bool built = b1_compile_and_build_mem(name, cases[u].src, &mod, &ssa, &st) && wf_opt_verify_module(&scratch, &mod).ok;
            ok = built && st.refused_fns == 1u && st.refusal_counts[WF_B1_REFUSE_CAP_EXCEEDED] == 1u && mod.func_count == cases[u].functions &&
                 b1_run_interp_main(&mod, name, &r) && r.exit_code == cases[u].result;
            if (!ok)
            {
                fprintf(stderr, "FAIL [%s]: %u refusals, %u of them for room, %u functions, main returns %d (want 1, 1, %u, %d)%s\n", name, st.refused_fns,
                        st.refusal_counts[WF_B1_REFUSE_CAP_EXCEEDED], mod.func_count, r.exit_code, cases[u].functions, cases[u].result,
                        built ? "" : ", and the unit isn't built or verified");
            }
            wf_opt_interp_result_destroy(&r);
            wf_opt_ir_arena_destroy(&scratch);
            wf_opt_ssa_destroy(&ssa);
            wf_opt_mod_destroy(&mod);
        }
    }
    if (ok)
    {
        printf("[capacity_retries] PASS (both exchange blocks, and loads of a global and of its field with a full instruction buffer)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Suite 2: c-testsuite 220/220 Single-Exec (Zero Fallback, Verify + Interp)
// ---------------------------------------------------------------------------

// c-testsuite programs whose C behaviour is undefined, so the interpreter refuses them by design (#5568): the
// program passes when interpretation stops with exactly this error.
typedef struct WfB1CtestRefusal WfB1CtestRefusal;
struct WfB1CtestRefusal
{
    const char* name;
    uint8_t err;
};

static const WfB1CtestRefusal b1_ctest_refusals[] = {
    // `int i, *q; ... i = i ? 0 : 0l;` branches on the uninitialized automatic `i`, whose address is never taken.
    { "00144.c", WF_INTERP_ERR_UNDEF_USE },
};

static uint8_t b1_ctest_expected_refusal(const char* base)
{
    uint8_t err = WF_INTERP_OK;
    for (size_t i = 0u; i < sizeof(b1_ctest_refusals) / sizeof(b1_ctest_refusals[0]); i += 1u)
    {
        if (strcmp(base, b1_ctest_refusals[i].name) == 0)
        {
            err = b1_ctest_refusals[i].err;
        }
    }
    return err;
}

static bool b1_run_ctest(const char* ctest_dir, const char* only_test, bool dump_ir, uint32_t max_fail)
{
    bool ok = false;
    char* files[512];
    uint32_t cnt = 0u;
    DIR* const d = opendir(ctest_dir);
    if (d == NULL)
    {
        fprintf(stderr, "[ctest] FAIL: cannot open %s\n", ctest_dir);
    }
    else
    {
        struct dirent* de = NULL;
        while ((de = readdir(d)) != NULL)
        {
            const size_t n = strlen(de->d_name);
            if (n > 2u && de->d_name[0] >= '0' && de->d_name[0] <= '9' && strcmp(de->d_name + n - 2u, ".c") == 0)
            {
                if (only_test == NULL || strcmp(de->d_name, only_test) == 0)
                {
                    char full[PATH_MAX];
                    snprintf(full, sizeof(full), "%s/%s", ctest_dir, de->d_name);
                    if (cnt < 512u)
                    {
                        files[cnt++] = strdup(full);
                    }
                }
            }
        }
        closedir(d);
        qsort(files, cnt, sizeof(char*), b1_cmp_strptr);

        WfOptModule mod;
        WfOptSsaBuilder ssa;
        WfOptIrArena vscratch;
        if (cnt == 0u ||
            !wf_opt_mod_init(&mod, UINT64_C(32) << 20) ||
            !wf_opt_ssa_init(&ssa, UINT64_C(16) << 20) ||
            !wf_opt_ir_arena_init(&vscratch, UINT64_C(8) << 20))
        {
            fprintf(stderr, "[ctest] FAIL: no tests or alloc failure (cnt=%u)\n", cnt);
        }
        else
        {
            uint32_t passed = 0u;
            uint32_t failed = 0u;
            uint32_t refused = 0u;
            uint64_t total_insts = 0u;
            uint64_t total_steps = 0u;
            uint64_t total_b1_ns = 0u;
            for (uint32_t i = 0u; i < cnt; i += 1u)
            {
                const char* base = strrchr(files[i], '/');
                base = base != NULL ? base + 1 : files[i];
                char exp_path[PATH_MAX];
                snprintf(exp_path, sizeof(exp_path), "%s.expected", files[i]);
                char* exp_buf = NULL;
                size_t exp_len = 0u;
                if (!b1_read_whole_file(exp_path, &exp_buf, &exp_len))
                {
                    fprintf(stderr, "  FAIL [%s]: missing .expected file\n", base);
                    failed += 1u;
                    continue;
                }
                wf_opt_mod_reset(&mod);
                WfB1Stats st;
                memset(&st, 0, sizeof(st));
                uint64_t fe_ns = 0u;
                uint64_t b1_ns = 0u;
                bool tc_ok = true;
                if (!b1_compile_and_build_file(files[i], NULL, 0u, false, &mod, &ssa, &st, &fe_ns, &b1_ns))
                {
                    fprintf(stderr, "  FAIL [%s]: compile/build failed (%s)\n",
                            base, b1_eng.fail_reason != NULL ? b1_eng.fail_reason : "err");
                    tc_ok = false;
                }
                if (dump_ir && tc_ok)
                {
                    char* const txt = (char*)malloc(2u << 20);
                    size_t tlen = 0u;
                    if (txt != NULL && wf_opt_print_ir(&mod, txt, 2u << 20, &tlen))
                    {
                        printf("=== IR [%s] ===\n%.*s\n", base, (int)tlen, txt);
                    }
                    free(txt);
                }
                if (tc_ok && st.refused_fns != 0u)
                {
                    fprintf(stderr, "  FAIL [%s]: refused %u/%u fns (first refusal counts:",
                            base, st.refused_fns, st.total_fns);
                    for (uint32_t r = 1u; r < WF_B1_REFUSE_COUNT; r += 1u)
                    {
                        if (st.refusal_counts[r] != 0u)
                        {
                            fprintf(stderr, " %s=%u", b1_refuse_name((uint8_t)r), st.refusal_counts[r]);
                        }
                    }
                    fprintf(stderr, ")\n");
                    tc_ok = false;
                }
                if (tc_ok)
                {
                    const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
                    if (!vr.ok)
                    {
                        fprintf(stderr, "  FAIL [%s]: verify err=%u fn=%u bb=%u inst=%u (%s)\n",
                                base, (unsigned)vr.err, vr.func_idx, vr.bb_idx, vr.inst_idx, vr.msg);
                        tc_ok = false;
                    }
                }
                const uint8_t expected_refusal = b1_ctest_expected_refusal(base);
                if (tc_ok && expected_refusal != WF_INTERP_OK)
                {
                    WfOptInterpResult ir;
                    if (b1_run_interp_main(&mod, base, &ir) || ir.err != expected_refusal)
                    {
                        fprintf(stderr, "  FAIL [%s]: expected interp refusal err=%u, got ok=%d err=%u (%s)\n",
                                base, (unsigned)expected_refusal, ir.ok ? 1 : 0, (unsigned)ir.err, ir.msg);
                        tc_ok = false;
                    }
                    else
                    {
                        refused += 1u;
                    }
                    wf_opt_interp_result_destroy(&ir);
                }
                else if (tc_ok)
                {
                    WfOptInterpResult ir;
                    if (!b1_run_interp_main(&mod, base, &ir))
                    {
                        const char* const ob = ir.stdout_buf != NULL ? ir.stdout_buf : "";
                        const uint32_t tail_off = ir.stdout_len > 140u ? (ir.stdout_len - 140u) : 0u;
                        fprintf(stderr, "  FAIL [%s]: interp err=%u (%s) stdout_tail=[%.*s]\n",
                                base, (unsigned)ir.err, ir.msg,
                                (int)(ir.stdout_len - tail_off), ob + tail_off);
                        tc_ok = false;
                    }
                    else if (ir.exit_code != 0)
                    {
                        fprintf(stderr, "  FAIL [%s]: exit_code=%d (expected 0)\n", base, ir.exit_code);
                        tc_ok = false;
                    }
                    else if (ir.stdout_len != exp_len || (exp_len != 0u && memcmp(ir.stdout_buf, exp_buf, exp_len) != 0))
                    {
                        const char* const ob = ir.stdout_buf != NULL ? ir.stdout_buf : "";
                        fprintf(stderr, "  FAIL [%s]: stdout mismatch (got %u B, exp %zu B)\n"
                                        "    got: [%.*s]\n    exp: [%.*s]\n",
                                base, ir.stdout_len, exp_len,
                                (int)(ir.stdout_len > 120u ? 120u : ir.stdout_len), ob,
                                (int)(exp_len > 120u ? 120u : exp_len), exp_buf);
                        tc_ok = false;
                    }
                    else
                    {
                        total_steps += ir.steps;
                    }
                    wf_opt_interp_result_destroy(&ir);
                }
                free(exp_buf);
                if (tc_ok)
                {
                    passed += 1u;
                    total_insts += st.total_ir_insts;
                    total_b1_ns += b1_ns;
                }
                else
                {
                    failed += 1u;
                    if (max_fail != 0u && failed >= max_fail)
                    {
                        break;
                    }
                }
            }
            printf("[ctest] %u/%u PASS (failed=%u, expected UB refusals=%u, insts=%llu, interp_steps=%llu, b1_ms=%.2f)\n",
                   passed, cnt, failed, refused, (unsigned long long)total_insts,
                   (unsigned long long)total_steps, (double)total_b1_ns / 1e6);
            b1_print_b2("ctest");
            ok = (failed == 0u && (only_test != NULL || passed >= 220u));
            wf_opt_ir_arena_destroy(&vscratch);
            wf_opt_ssa_destroy(&ssa);
            wf_opt_mod_destroy(&mod);
        }
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            free(files[i]);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Suite 3: Single File / Corpus Verification, Coverage & Dump Helper
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Suite 3: Loop transform T1 recognizer fixtures (#4967 T1.1, report-only)
// ---------------------------------------------------------------------------

typedef struct B1T1Case B1T1Case;
struct B1T1Case
{
    const char* name;
    const char* src;
    uint32_t expect[WF_T1_SHAPE_COUNT];
    uint32_t expect_mem_unit;
    uint32_t expect_contract_off;
};

static bool b1_t1_report = false;
static bool b1_t1_list = false;
static WfT1Census b1_t1_total;

#define BUSTER_B1_T1_PRELUDE "typedef unsigned long size_t;\n"

static bool b1_run_t1_self_test(void)
{
    // expect[] is fast, single, effect, bound, stride, unit. Each nest case fails exactly one of #4967's conditions
    // that the IR can show; the unit cases are the M0 suite's kernels (src/samples/compiler/opt/bench/track2_plain.c).
    static const B1T1Case cases[] = {
        {
            "matmul_f32_ijk",
            BUSTER_B1_T1_PRELUDE
            "void f(size_t n, const float* a, const float* b, float* c) {\n"
            "    for (size_t i = 0; i < n; i += 1)\n"
            "        for (size_t j = 0; j < n; j += 1) {\n"
            "            float s = 0.0f;\n"
            "            for (size_t k = 0; k < n; k += 1) s += a[i * n + k] * b[k * n + j];\n"
            "            c[i * n + j] = s;\n"
            "        }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            0u,
            0u,
        },
        {
            "matmul_f64_ijk",
            BUSTER_B1_T1_PRELUDE
            "void f(size_t n, const double* a, const double* b, double* c) {\n"
            "    for (size_t i = 0; i < n; i += 1)\n"
            "        for (size_t j = 0; j < n; j += 1) {\n"
            "            double s = 0.0;\n"
            "            for (size_t k = 0; k < n; k += 1) s += a[i * n + k] * b[k * n + j];\n"
            "            c[i * n + j] = s;\n"
            "        }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            0u,
            0u,
        },
        {
            "matmul_f32_contract_off",
            BUSTER_B1_T1_PRELUDE
            "#pragma STDC FP_CONTRACT OFF\n"
            "void f(size_t n, const float* a, const float* b, float* c) {\n"
            "    for (size_t i = 0; i < n; i += 1)\n"
            "        for (size_t j = 0; j < n; j += 1) {\n"
            "            float s = 0.0f;\n"
            "            for (size_t k = 0; k < n; k += 1) s += a[i * n + k] * b[k * n + j];\n"
            "            c[i * n + j] = s;\n"
            "        }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            0u,
            1u,
        },
        {
            "matmul_f32_memory_sum",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, const float* a, const float* b, float* c) {\n"
            "    for (int i = 0; i < n; i++)\n"
            "        for (int j = 0; j < n; j++)\n"
            "            for (int k = 0; k < n; k++) c[i * n + j] += a[i * n + k] * b[k * n + j];\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            1u,
            0u,
        },
        {
            "fir_f32",
            BUSTER_B1_T1_PRELUDE
            "void f(float* y, const float* x, const float* h, size_t outputs, size_t taps) {\n"
            "    for (size_t i = 0; i < outputs; i += 1) {\n"
            "        float s = 0.0f;\n"
            "        for (size_t j = 0; j < taps; j += 1) s += h[j] * x[i + j];\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            0u,
            0u,
        },
        {
            "fir_f32_window_moves_with_i",
            BUSTER_B1_T1_PRELUDE
            "void f(float* y, const float* x, const float* h, int outputs, int taps) {\n"
            "    for (int i = 0; i < outputs; i++) {\n"
            "        float s = 0.0f;\n"
            "        for (int j = i; j < i + taps; j++) s += h[j - i] * x[j];\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            0u,
            0u,
        },
        {
            "matvec_rows_not_contiguous",
            BUSTER_B1_T1_PRELUDE
            "void f(size_t n, const float* a, const float* x, float* y) {\n"
            "    for (size_t i = 0; i < n; i += 1) {\n"
            "        float s = 0.0f;\n"
            "        for (size_t k = 0; k < n; k += 1) s += a[i * n + k] * x[k];\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 1u, 0u},
            0u,
            0u,
        },
        {
            "operand_stride_two",
            BUSTER_B1_T1_PRELUDE
            "void f(float* y, const float* x, const float* h, int outputs, int taps) {\n"
            "    for (int i = 0; i < outputs; i++) {\n"
            "        float s = 0.0f;\n"
            "        for (int j = 0; j < taps; j++) s += h[j] * x[2 * i + j];\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 1u, 0u},
            0u,
            0u,
        },
        {
            "result_transposed",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, const float* a, const float* b, float* c) {\n"
            "    for (int i = 0; i < n; i++)\n"
            "        for (int j = 0; j < n; j++) {\n"
            "            float s = 0.0f;\n"
            "            for (int k = 0; k < n; k++) s += a[i * n + k] * b[k * n + j];\n"
            "            c[j * n + i] = s;\n"
            "        }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 1u, 0u},
            0u,
            0u,
        },
        {
            "triangular_bound",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, const double* a, const double* x, double* y) {\n"
            "    for (int i = 0; i < n; i++) {\n"
            "        double s = 0.0;\n"
            "        for (int k = 0; k < i; k++) s += a[k] * x[i + k];\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 0u, 1u, 0u, 0u},
            0u,
            0u,
        },
        {
            "call_in_inner_loop",
            BUSTER_B1_T1_PRELUDE
            "float g(float);\n"
            "void f(float* y, const float* x, int outputs, int taps) {\n"
            "    for (int i = 0; i < outputs; i++) {\n"
            "        float s = 0.0f;\n"
            "        for (int j = 0; j < taps; j++) s += g(x[i + j]);\n"
            "        y[i] = s;\n"
            "    }\n"
            "}\n",
            {0u, 0u, 1u, 0u, 0u, 0u},
            0u,
            0u,
        },
        {
            "second_store_in_inner_loop",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, const double* a, const double* p, const double* r, double* s, double* q) {\n"
            "    for (int i = 0; i < n; i++) {\n"
            "        q[i] = 0.0;\n"
            "        for (int j = 0; j < n; j++) {\n"
            "            s[j] = s[j] + r[i] * a[i * n + j];\n"
            "            q[i] = q[i] + a[i * n + j] * p[j];\n"
            "        }\n"
            "    }\n"
            "}\n",
            {0u, 0u, 1u, 0u, 0u, 0u},
            0u,
            0u,
        },
        {
            "memory_difference_lu",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, double* a) {\n"
            "    for (int i = 0; i < n; i++)\n"
            "        for (int j = i; j < n; j++)\n"
            "            for (int k = 0; k < i; k++) a[i * n + j] -= a[i * n + k] * a[k * n + j];\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 1u},
            1u,
            0u,
        },
        {
            "single_sum",
            BUSTER_B1_T1_PRELUDE
            "double f(const double* x, size_t n) {\n"
            "    double s = 0.0;\n"
            "    for (size_t i = 0; i < n; i += 1) s += x[i];\n"
            "    return s;\n"
            "}\n",
            {0u, 1u, 0u, 0u, 0u, 0u},
            0u,
            0u,
        },
        {
            "no_sum",
            BUSTER_B1_T1_PRELUDE
            "void f(int n, const float* a, const float* b, float* c, int* t) {\n"
            "    for (int i = 0; i < n; i++)\n"
            "        for (int k = 0; k < n; k++)\n"
            "            for (int j = 0; j < n; j++) c[i * n + j] += a[i * n + k] * b[k * n + j];\n"
            "    for (int i = 0; i < n; i++) { int s = 0; for (int j = 0; j < n; j++) s += t[i + j]; t[i] = s; }\n"
            "    for (int i = 0; i < n; i++) { float s = 0; for (int j = 0; j < n; j++) { s += a[i + j]; c[j] = s; } }\n"
            "}\n",
            {0u, 0u, 0u, 0u, 0u, 0u},
            0u,
            0u,
        },
    };
    bool ok = true;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena scratch;
    if (!wf_opt_mod_init(&mod, UINT64_C(64) << 20) || !wf_opt_ssa_init(&ssa, UINT64_C(32) << 20) ||
        !wf_opt_ir_arena_init(&scratch, UINT64_C(64) << 20))
    {
        fprintf(stderr, "FAIL [t1]: arena init\n");
        ok = false;
    }
    else
    {
        const uint32_t ncases = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
        uint32_t passed = 0u;
        for (uint32_t ci = 0u; ci < ncases; ci += 1u)
        {
            const B1T1Case* const tc = &cases[ci];
            WfB1Stats st;
            memset(&st, 0, sizeof(st));
            wf_opt_mod_reset(&mod);
            WfT1Census cen;
            memset(&cen, 0, sizeof(cen));
            cen.label = tc->name;
            cen.list_candidates = b1_t1_list;
            cen.list_out = stdout;
            bool case_ok = b1_compile_and_build_mem(tc->name, tc->src, &mod, &ssa, &st) && st.refused_fns == 0u;
            if (case_ok)
            {
                const WfOptVerifyResult vr = wf_opt_verify_module(&scratch, &mod);
                case_ok = vr.ok;
            }
            if (case_ok)
            {
                wf_t1_scan_module(&scratch, &mod, &cen);
                for (uint32_t s = 0u; s < WF_T1_SHAPE_COUNT; s += 1u)
                {
                    case_ok = case_ok && wf_t1_shape_total(&cen, s) == tc->expect[s];
                }
                const uint64_t mem_unit = cen.sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_MEM][WF_T1_FTY_F32] +
                                          cen.sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_MEM][WF_T1_FTY_F64];
                case_ok = case_ok && mem_unit == tc->expect_mem_unit && cen.unit_contract_off == tc->expect_contract_off;
            }
            if (case_ok)
            {
                passed += 1u;
            }
            else
            {
                fprintf(stderr, "FAIL [t1/%s]: (build %s) ", tc->name, b1_eng.fail_reason != NULL ? b1_eng.fail_reason : "ok");
                wf_t1_print_census(stderr, tc->name, &cen);
                ok = false;
            }
        }
        printf("[t1] %u/%u PASS\n", passed, ncases);
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static void b1_t1_scan(const char* label, const WfOptModule* mod, bool print_unit)
{
    WfOptIrArena scratch;
    if (wf_opt_ir_arena_init(&scratch, UINT64_C(256) << 20))
    {
        WfT1Census cen;
        memset(&cen, 0, sizeof(cen));
        cen.label = label;
        cen.list_candidates = b1_t1_list;
        cen.list_out = stdout;
        const uint64_t t0 = b1_now_ns();
        wf_t1_scan_module(&scratch, mod, &cen);
        const uint64_t t1 = b1_now_ns();
        if (print_unit)
        {
            // A second scan on the now-faulted scratch: the cost a persistent arena would see.
            WfT1Census warm;
            memset(&warm, 0, sizeof(warm));
            const uint64_t t2 = b1_now_ns();
            wf_t1_scan_module(&scratch, mod, &warm);
            const uint64_t t3 = b1_now_ns();
            wf_t1_print_census(stdout, label, &cen);
            printf("  t1 scan: %.3f ms first, %.3f ms warm\n", (double)(t1 - t0) / 1e6, (double)(t3 - t2) / 1e6);
        }
        wf_t1_census_add(&b1_t1_total, &cen);
        wf_opt_ir_arena_destroy(&scratch);
    }
}


static bool b1_run_single_unit(const char* label, const char* path, char* const* extra_args, uint32_t extra_argc,
                               bool unity_lazy_static, const char* const* req_fns, uint32_t req_fn_cnt,
                               double min_tok_cov_pct, const char* dump_fn_name, const char* dump_fn_path,
                               const char* dump_bin_path)
{
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vscratch;
    memset(&mod, 0, sizeof(mod));
    memset(&ssa, 0, sizeof(ssa));
    memset(&vscratch, 0, sizeof(vscratch));
    if (b1_eng_inited)
    {
        wf_engine_destroy(&b1_eng);
        memset(&b1_eng, 0, sizeof(b1_eng));
        b1_eng_inited = false;
    }
    const WfOptCfg cfg = b1_default_opt_cfg();
    WfCli cli;
    memset(&cli, 0, sizeof(cli));
    cli.tool = "wf_opt_b1_test";
    char* argv_copy[128];
    uint32_t ac = 0u;
    argv_copy[ac++] = (char*)"wf_opt_b1_test";
    for (uint32_t i = 0u; i < extra_argc && ac + 2u < 128u; i += 1u)
    {
        argv_copy[ac++] = extra_args[i];
    }
    argv_copy[ac++] = (char*)path;
    argv_copy[ac] = NULL;
    cli.in_files = argv_copy + 1;
    for (int ai = 1; ai < (int)ac; ai += 1)
    {
        wf_cli_take(&cli, (int)ac, argv_copy, &ai);
    }

    if (cli.error_count != 0u ||
        !wf_engine_init_ex(&b1_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) ||
        !wf_opt_init_cold(&b1_eng, &b1_opt, &cfg))
    {
        fprintf(stderr, "[%s] FAIL: engine init failed\n", label);
    }
    else
    {
        b1_eng_inited = true;
        wf_cli_apply(&cli, &b1_eng);
        b1_eng.lazy_static_fns = unity_lazy_static;
        if (b1_close_hdr_fds)
        {
            b1_eng.hdr_fd_checked = true;
            b1_eng.hdr_fd_keep = 0u;
        }
        const uint64_t t0 = b1_now_ns();
        const bool fe_ok = wf_read_source_into_slab(&b1_eng, path) && wf_compile_memory(&b1_eng, false);
        const uint64_t t1 = b1_now_ns();
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        bool built_ok = fe_ok;
        if (fe_ok && !b1_fe_only)
        {
            const uint32_t tok_tot = b1_eng.opt != NULL ? b1_eng.opt->store.tok_kind_used : 0u;
            const size_t arena_sz = tok_tot > 800000u ? (UINT64_C(512) << 20) : (UINT64_C(128) << 20);
            const size_t ssa_sz = tok_tot > 800000u ? (UINT64_C(64) << 20) : (UINT64_C(32) << 20);
            if (!wf_opt_mod_init_for_engine(&mod, &b1_eng, arena_sz, true) ||
                !wf_opt_ssa_init_sub_top(&ssa, &mod, ssa_sz))
            {
                fprintf(stderr, "[%s] FAIL: WfOptModule single-slab init failed\n", label);
                built_ok = false;
            }
            else
            {
                built_ok = b1_build_unit(&b1_eng, &mod, &ssa, &st);
            }
        }
        const uint64_t t2 = b1_now_ns();
        const uint64_t fe_ns = t1 - t0;
        const uint64_t b1_ns = t2 - t1;
        if (!built_ok)
        {
            fprintf(stderr, "[%s] FAIL: compile/build failed (%s)\n",
                    label, b1_eng.fail_reason != NULL ? b1_eng.fail_reason : "err");
        }
        else
        {
            const uint64_t tv0 = b1_now_ns();
            WfOptVerifyResult vr;
            memset(&vr, 0, sizeof(vr));
            if (b1_no_verify || b1_fe_only)
            {
                vr.ok = true;
            }
            else if (wf_opt_ir_arena_init(&vscratch, UINT64_C(64) << 20))
            {
                vr = wf_opt_verify_module(&vscratch, &mod);
            }
            const uint64_t tv1 = b1_now_ns();
            const double tok_cov = st.total_body_toks != 0u
                                       ? (100.0 * (double)st.covered_body_toks / (double)st.total_body_toks)
                                       : 100.0;
            const double fn_cov = st.total_fns != 0u ? (100.0 * (double)st.covered_fns / (double)st.total_fns) : 100.0;
            printf("[%s] fns=%u/%u (%.2f%%) body_toks=%llu/%llu (%.2f%%) ir_insts=%llu ir_bbs=%llu "
                   "fe=%.2fms b1=%.2fms verify=%.2fms verify_ok=%d\n",
                   label, st.covered_fns, st.total_fns, fn_cov,
                   (unsigned long long)st.covered_body_toks, (unsigned long long)st.total_body_toks, tok_cov,
                   (unsigned long long)st.total_ir_insts, (unsigned long long)st.total_ir_blocks,
                   (double)fe_ns / 1e6, (double)b1_ns / 1e6, (double)(tv1 - tv0) / 1e6, vr.ok ? 1 : 0);
            if (st.refused_fns != 0u)
            {
                printf("  refusals (%u):", st.refused_fns);
                for (uint32_t r = 1u; r < WF_B1_REFUSE_COUNT; r += 1u)
                {
                    if (st.refusal_counts[r] != 0u)
                    {
                        printf(" %s=%u", b1_refuse_name((uint8_t)r), st.refusal_counts[r]);
                    }
                }
                printf("\n");
            }
            ok = vr.ok && tok_cov >= min_tok_cov_pct;
            if (vr.ok && !b1_fe_only)
            {
                b1_t3_unit(&mod, label);
            }
            if (vr.ok && !b1_fe_only && b1_t1_report)
            {
                b1_t1_scan(label, &mod, true);
            }
            if (!vr.ok)
            {
                const char* fnm = "?";
                if (vr.func_idx < mod.func_count)
                {
                    const WfOptSymbol* const s = &mod.syms[mod.funcs[vr.func_idx].sym_id];
                    fnm = mod.str_pool + s->name_off;
                }
                fprintf(stderr, "  VERIFY FAIL: err=%u fn=%u (%s) bb=%u inst=%u (%s)\n",
                        (unsigned)vr.err, vr.func_idx, fnm, vr.bb_idx, vr.inst_idx, vr.msg);
            }
            for (uint32_t ri = 0u; ri < req_fn_cnt; ri += 1u)
            {
                uint32_t fi = UINT32_MAX;
                if (b1_find_func_by_name(&mod, req_fns[ri], &fi))
                {
                    const WfOptFunc* const fn = &mod.funcs[fi];
                    printf("  mandatory [%s]: OK (bbs=%u insts=%u loops=%u acyclic=%u leaf=%u)\n",
                           req_fns[ri], fn->block_count, fn->inst_count, fn->loop_count,
                           (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u ? 1u : 0u,
                           (fn->flags & BUSTER_WF_IR_FN_LEAF) != 0u ? 1u : 0u);
                }
                else
                {
                    fprintf(stderr, "  mandatory [%s]: MISSING!\n", req_fns[ri]);
                    ok = false;
                }
            }
            if (ok && dump_fn_name != NULL && dump_fn_path != NULL)
            {
                uint32_t fi = UINT32_MAX;
                if (b1_find_func_by_name(&mod, dump_fn_name, &fi))
                {
                    // Print full module or single function into buffer.
                    const size_t tcap = UINT64_C(64) << 20;
                    char* const txt = (char*)malloc(tcap);
                    size_t tlen = 0u;
                    if (txt != NULL && wf_opt_print_func_ir(&mod, fi, txt, tcap, &tlen))
                    {
                        if (!b1_write_whole_file(dump_fn_path, txt, tlen))
                        {
                            fprintf(stderr, "  FAIL: could not write %s\n", dump_fn_path);
                            ok = false;
                        }
                        else
                        {
                            printf("  dumped canonical IR of %s -> %s (%zu B)\n", dump_fn_name, dump_fn_path, tlen);
                        }
                    }
                    free(txt);
                }
            }
            if (ok && dump_bin_path != NULL)
            {
                const size_t bcap = UINT64_C(128) << 20;
                uint8_t* const bin = (uint8_t*)malloc(bcap);
                size_t blen = 0u;
                if (bin != NULL && wf_opt_dump_bin(&mod, bin, bcap, &blen))
                {
                    if (!b1_write_whole_file(dump_bin_path, bin, blen))
                    {
                        fprintf(stderr, "  FAIL: could not write %s\n", dump_bin_path);
                        ok = false;
                    }
                    else
                    {
                        printf("  dumped binary IR version %u -> %s (%zu B)\n", BUSTER_WF_IR_BIN_VERSION, dump_bin_path, blen);
                    }
                }
                free(bin);
            }
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// The end of a statement with many values that no constant expression has is searched once, whichever they are and however they lie in one another. A search from
// each of them would take 32,000 looks for 4,096 of them.
static bool b1_run_statement_ends(void)
{
    static const struct
    {
        const char* name;
        const char* open;
        const char* part; // so many times
        const char* close;
        uint32_t tokens;  // of a part
        uint32_t ends;    // the statements in it
    } forms[] = {
        { "commas", "int f(int i) { return (i, ", "0, ", "0); }\n", 2u, 0u },
        { "conditions", "int f(int i) { return (", "i && 0, ", "0); }\n", 4u, 0u },
        { "commas of commas", "int f(int i) { return (i, ", "(i, 0), ", "0); }\n", 6u, 0u },
        { "statement expressions", "int f(int i) { return (i, 0, ", "({ i, 0; }), ", "0); }\n", 9u, 1u },
        { "statement expressions in front", "int f(int i) { return (", "({ i, 0; }), ", "i, 0); }\n", 9u, 1u },
        { "lists", "struct S { int a, b; }; int f(int i) { return (i, 0, ", "(struct S){ (i, 0), 1 }.a, ", "0); }\n", 16u, 0u },
        { "loops", "int f(int i) { int* p = 0; ", "for (; i; i = (i, 0)) if (i) i = 1; else i = 2; ", "return p == 0; }\n", 28u, 4u },
    };
    const size_t room = 1u << 20;
    char* const text = (char*)malloc(room);
    bool ok = text != NULL;
    for (uint32_t i = 0u; i < sizeof(forms) / sizeof(forms[0]) && ok; i += 1u)
    {
        for (uint32_t n = 512u; n <= 4096u && n * forms[i].tokens < 100000u && ok; n *= 2u) // B1 refuses larger functions
        {
            size_t at = strlen(forms[i].open);
            const size_t part = strlen(forms[i].part);
            memcpy(text, forms[i].open, at);
            ok = at + part * n + strlen(forms[i].close) < room;
            for (uint32_t k = 0u; k < n && ok; k += 1u, at += part)
            {
                memcpy(text + at, forms[i].part, part);
            }
            memcpy(text + (ok ? at : 0u), forms[i].close, strlen(forms[i].close) + 1u);
            WfOptModule mod;
            WfOptSsaBuilder ssa;
            WfB1Stats st;
            memset(&st, 0, sizeof(st));
            wf_opt_test_metrics.statement_looks = 0u;
            const bool made = wf_opt_mod_init(&mod, UINT64_C(8) << 20);
            const bool compiled = made && wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) && b1_compile_and_build_mem(forms[i].name, text, &mod, &ssa, &st);
            if (made)
            {
                wf_opt_ssa_destroy(&ssa);
                wf_opt_mod_destroy(&mod);
            }
            const uint64_t looks = wf_opt_test_metrics.statement_looks;
            const uint64_t most = 2u * ((uint64_t)n * forms[i].tokens / 64u + (uint64_t)n * forms[i].ends + 8u); // twice: a function is read again with more room for its rows
            ok = compiled && looks != 0u && looks <= most;
            if (!ok)
            {
                fprintf(stderr, "FAIL: %u %s: %s, %llu looks for the statement's end, %llu at most\n", n, forms[i].name, compiled ? "compiled" : "refused", (unsigned long long)looks,
                        (unsigned long long)most);
            }
        }
    }
    free(text);
    return ok;
}

// Only a function that converts a doubtful 0 to a pointer is read by -O0's reader as well. RAD's macros for loops and lists had 204 of raddbg's functions read twice, 7% of its time.
static bool b1_run_doubtful_zeros(void)
{
#define BUSTER_TEST_LIST "struct N { struct N* next; }; struct N *first, *last; void g(int);"
    static const struct
    {
        const char* name;
        const char* text;
        uint32_t unread;
    } forms[] = {
        { "behind a loop whose step has a comma", "int* f(void) { for (int i = 0; !i; i += 1, 0) { } int* p = 0; return p; }\n", 0u },
        { "behind a loop whose parts have commas", BUSTER_TEST_LIST "int* f(void) { for (int i = (g(1), 0); !i; i += 1, (g(2), 0)) { g(3); } int* p; p = 0; return p; }\n", 0u },
        { "in the body of such a loop", BUSTER_TEST_LIST "void f(struct N* n) { for (int i = (g(1), 0); !i; i += 1, 0) { n->next = 0; first = 0; } }\n", 0u },
        { "a list's end", BUSTER_TEST_LIST "void f(struct N* n) { first == 0 ? ((first = last = n), (n->next = 0)) : ((last->next = n), (last = n), (n->next = 0)); }\n", 0u },
        { "a loop in a loop's step", "int* f(int* p) { for (int i = 0; !i; i += 1, ({ for (int k = 0; !k; k += 1, 0) { } p = 0; })) { } p = 0; return p; }\n", 0u },
        { "beside `(i, 0)`", "void f(int* p, int i) { (i, 0), p = 0; }\n", 1u },
        { "in a step", "int* f(int* p) { for (int i = 0; !i; i += (i, 0) + 1, p = 0) { } return p; }\n", 1u },
        { "behind a loop in a statement expression", "int* f(int i) { int* p; (i, 0) + ({ for (; !i; i += 1, 0) { } p = (0); 1; }); return p; }\n", 1u },
    };
#undef BUSTER_TEST_LIST
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(forms) / sizeof(forms[0]); i += 1u)
    {
        WfOptModule mod;
        WfOptSsaBuilder ssa;
        WfB1Stats st;
        memset(&st, 0, sizeof(st));
        wf_opt_test_metrics.unread_functions = 0u;
        const bool made = wf_opt_mod_init(&mod, UINT64_C(8) << 20);
        const bool compiled = made && wf_opt_ssa_init(&ssa, UINT64_C(4) << 20) && b1_compile_and_build_mem(forms[i].name, forms[i].text, &mod, &ssa, &st);
        if (made)
        {
            wf_opt_ssa_destroy(&ssa);
            wf_opt_mod_destroy(&mod);
        }
        const uint32_t unread = (uint32_t)wf_opt_test_metrics.unread_functions;
        if (!compiled || unread != forms[i].unread)
        {
            fprintf(stderr, "FAIL: a 0 %s: %s, %u functions for -O0's reader, not %u\n", forms[i].name, compiled ? "compiled" : "refused", unread, forms[i].unread);
            ok = false;
        }
    }
    return ok;
}

int main(int argc, char** argv)
{
    int rc = 0;
    const char* ctest_dir = NULL;
    const char* only_test = NULL;
    const char* single_file = NULL;
    const char* batch_file = NULL;
    const char* dump_fn_name = NULL;
    const char* dump_fn_path = NULL;
    const char* dump_bin_path = NULL;
    const char* req_fns[8];
    uint32_t req_fn_cnt = 0u;
    char* extra_args[96];
    uint32_t extra_argc = 0u;
    bool run_op_fam = false;
    bool run_t1_self = false;
    bool dump_ir = false;
    bool unity_lazy = false;
    uint32_t max_fail = 10u;
    double min_cov = 0.0;

    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--op-families") == 0)
        {
            run_op_fam = true;
        }
        else if (strcmp(argv[i], "--run-b2") == 0)
        {
            b1_run_b2 = true;
        }
        else if (strcmp(argv[i], "--ctest") == 0 && i + 1 < argc)
        {
            ctest_dir = argv[++i];
        }
        else if (strcmp(argv[i], "--only-test") == 0 && i + 1 < argc)
        {
            only_test = argv[++i];
        }
        else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc)
        {
            single_file = argv[++i];
        }
        else if (strcmp(argv[i], "--require-fn") == 0 && i + 1 < argc && req_fn_cnt < 8u)
        {
            req_fns[req_fn_cnt++] = argv[++i];
        }
        else if (strcmp(argv[i], "--min-cov") == 0 && i + 1 < argc)
        {
            min_cov = atof(argv[++i]);
        }
        else if (strcmp(argv[i], "--dump-ir") == 0)
        {
            dump_ir = true;
        }
        else if (strcmp(argv[i], "--log-refusals") == 0)
        {
            b1_log_refusals = true;
        }
        else if (strcmp(argv[i], "--no-verify") == 0)
        {
            b1_no_verify = true;
        }
        else if (strcmp(argv[i], "--fe-only") == 0)
        {
            b1_fe_only = true;
        }
        else if (strcmp(argv[i], "--skip-finalize") == 0)
        {
            b1_skip_finalize = true;
        }
        else if (strcmp(argv[i], "--unity-lazy") == 0)
        {
            unity_lazy = true;
        }
        else if (strcmp(argv[i], "--max-fail") == 0 && i + 1 < argc)
        {
            max_fail = (uint32_t)atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--dump-fn") == 0 && i + 2 < argc)
        {
            dump_fn_name = argv[++i];
            dump_fn_path = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-bin") == 0 && i + 1 < argc)
        {
            dump_bin_path = argv[++i];
        }
        else if (strcmp(argv[i], "--t3-expect") == 0)
        {
            b1_t3_tsv = tmpfile();
            b1_t3_on = b1_t3_tsv != NULL && wf_t3_work_init(&b1_t3_work);
            b1_t3_expect = true;
            b1_t3_failed = !b1_t3_on;
        }
        else if (strcmp(argv[i], "--t3-report") == 0 && i + 1 < argc)
        {
            const char* const t3_path = argv[++i];
            b1_t3_tsv = fopen(t3_path, "a");
            b1_t3_on = b1_t3_tsv != NULL && wf_t3_work_init(&b1_t3_work);
            if (!b1_t3_on)
            {
                fprintf(stderr, "cannot open %s or reserve the T3 scratch\n", t3_path);
                b1_t3_failed = true;
            }
        }
        else if (strcmp(argv[i], "--t1-self-test") == 0)
        {
            run_t1_self = true;
        }
        else if (strcmp(argv[i], "--t1-report") == 0)
        {
            b1_t1_report = true;
        }
        else if (strcmp(argv[i], "--t1-list") == 0)
        {
            b1_t1_report = true;
            b1_t1_list = true;
        }
        else if (strcmp(argv[i], "--batch") == 0 && i + 1 < argc)
        {
            batch_file = argv[++i];
        }
        else if (strncmp(argv[i], "-march=", 7u) == 0)
        {
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                b1_arch = strcmp(argv[i] + 7, wf_ir_isa_levels[k].name) == 0 ? (uint8_t)(WF_OPT_ARCH_V2 + k) : b1_arch;
            }
        }
        else if (extra_argc < 96u)
        {
            extra_args[extra_argc++] = argv[i];
        }
    }

    if (!run_op_fam && !run_t1_self && ctest_dir == NULL && single_file == NULL && batch_file == NULL)
    {
        run_op_fam = true;
    }

    bool all_ok = true;
    if (run_op_fam)
    {
        if (!b1_run_op_families(dump_ir))
        {
            all_ok = false;
        }
        if (!b1_run_float128_refusal())
        {
            all_ok = false;
        }
        if (!b1_run_refusals())
        {
            all_ok = false;
        }
        if (!b1_run_statement_ends() || !b1_run_doubtful_zeros())
        {
            all_ok = false;
        }
        // -O1 and -O2 once read local declarations in two ways.
        for (b1_level = WF_OPT_O2; b1_level >= WF_OPT_O1; b1_level -= 1u)
        {
            all_ok = b1_run_qualifiers() && all_ok;
        }
        b1_level = WF_OPT_O1;
        if (!b1_run_asm_effects())
        {
            all_ok = false;
        }
        if (!b1_run_volatile_struct_memo())
        {
            all_ok = false;
        }
        if (!b1_run_bit_fields())
        {
            all_ok = false;
        }
        if (!b1_run_tls_symbols())
        {
            all_ok = false;
        }
        if (!b1_run_builtin_symbols())
        {
            all_ok = false;
        }
        if (!b1_run_builtin_library_types())
        {
            all_ok = false;
        }
        if (!b1_run_function_features())
        {
            all_ok = false;
        }
        if (!b1_run_label_diff_refusal())
        {
            all_ok = false;
        }
        if (!b1_run_capacity_retries())
        {
            all_ok = false;
        }
        if (!b1_run_inlined_goto())
        {
            all_ok = false;
        }
        if (!b1_run_inlined_constants())
        {
            all_ok = false;
        }
        if (!b1_run_inlined_scatter())
        {
            all_ok = false;
        }
        if (!b1_run_scan_effects())
        {
            all_ok = false;
        }
        if (!b1_run_scope_addr_scan())
        {
            all_ok = false;
        }
        if (!b1_run_span_sort())
        {
            all_ok = false;
        }
        if (!b1_run_const_table_init())
        {
            all_ok = false;
        }
        if (!b1_run_fp_int_fenv())
        {
            all_ok = false;
        }
        if (!b1_run_in_place_globals())
        {
            all_ok = false;
        }
    }
    if (run_t1_self && !b1_run_t1_self_test())
    {
        all_ok = false;
    }
    if (ctest_dir != NULL)
    {
        b1_close_hdr_fds = true;
        if (!b1_run_ctest(ctest_dir, only_test, dump_ir, max_fail))
        {
            all_ok = false;
        }
        b1_close_hdr_fds = false;
    }
    if (single_file != NULL)
    {
        if (!b1_run_single_unit(single_file, single_file, extra_args, extra_argc, unity_lazy,
                                req_fns, req_fn_cnt, min_cov, dump_fn_name, dump_fn_path, dump_bin_path))
        {
            all_ok = false;
        }
    }
    if (batch_file != NULL)
    {
        b1_close_hdr_fds = true;
        FILE* const bf = fopen(batch_file, "r");
        WfOptModule mod;
        WfOptSsaBuilder ssa;
        WfOptIrArena vscratch;
        if (bf == NULL || !wf_opt_mod_init(&mod, UINT64_C(64) << 20) ||
            !wf_opt_ssa_init(&ssa, UINT64_C(32) << 20) || !wf_opt_ir_arena_init(&vscratch, UINT64_C(16) << 20))
        {
            fprintf(stderr, "[batch] FAIL: cannot open %s or init arenas\n", batch_file);
            if (bf != NULL)
            {
                fclose(bf);
            }
            all_ok = false;
        }
        else
        {
            char line[PATH_MAX];
            uint32_t u_tot = 0u;
            uint32_t u_ok = 0u;
            uint32_t v_fail = 0u;
            uint32_t fe_fail = 0u;
            uint64_t cov_fns = 0u, tot_fns = 0u, cov_toks = 0u, tot_toks = 0u, tot_insts = 0u, tot_bbs = 0u;
            uint64_t fe_ns_sum = 0u, b1_ns_sum = 0u;
            uint32_t ref_cnts[WF_B1_REFUSE_COUNT];
            memset(ref_cnts, 0, sizeof(ref_cnts));
            while (fgets(line, (int)sizeof(line), bf) != NULL)
            {
                size_t ll = strlen(line);
                while (ll > 0u && (line[ll - 1u] == '\n' || line[ll - 1u] == '\r'))
                {
                    line[--ll] = '\0';
                }
                if (ll == 0u)
                {
                    continue;
                }
                u_tot += 1u;
                wf_opt_mod_reset(&mod);
                WfB1Stats st;
                memset(&st, 0, sizeof(st));
                uint64_t fns = 0u, bns = 0u;
                if (!b1_compile_and_build_file(line, extra_args, extra_argc, unity_lazy, &mod, &ssa, &st, &fns, &bns))
                {
                    fe_fail += 1u;
                    if (fe_fail <= 5u)
                    {
                        fprintf(stderr, "  [batch fe_fail] %s: %s\n", line, b1_eng.fail_reason ? b1_eng.fail_reason : "err");
                    }
                    continue;
                }
                fe_ns_sum += fns;
                b1_ns_sum += bns;
                cov_fns += st.covered_fns;
                tot_fns += st.total_fns;
                cov_toks += st.covered_body_toks;
                tot_toks += st.total_body_toks;
                tot_insts += st.total_ir_insts;
                tot_bbs += st.total_ir_blocks;
                for (uint32_t r = 1u; r < WF_B1_REFUSE_COUNT; r += 1u)
                {
                    ref_cnts[r] += st.refusal_counts[r];
                }
                bool vok = true;
                if (!b1_no_verify && !b1_fe_only)
                {
                    const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
                    vok = vr.ok;
                    if (!vr.ok)
                    {
                        v_fail += 1u;
                        if (v_fail <= 10u)
                        {
                            fprintf(stderr, "  [batch verify_fail] %s: err=%u (%s)\n", line, (unsigned)vr.err, vr.msg);
                        }
                    }
                }
                if (vok)
                {
                    u_ok += 1u;
                    b1_t3_unit(&mod, line);
                    if (b1_t1_report)
                    {
                        b1_t1_scan(line, &mod, false);
                    }
                }
            }
            fclose(bf);
            printf("[batch %s] units=%u/%u (fe_fail=%u v_fail=%u) fns=%llu/%llu (%.2f%%) "
                   "body_toks=%llu/%llu (%.2f%%) ir_insts=%llu ir_bbs=%llu fe=%.2fms b1=%.2fms\n",
                   batch_file, u_ok, u_tot, fe_fail, v_fail,
                   (unsigned long long)cov_fns, (unsigned long long)tot_fns,
                   tot_fns != 0u ? 100.0 * (double)cov_fns / (double)tot_fns : 100.0,
                   (unsigned long long)cov_toks, (unsigned long long)tot_toks,
                   tot_toks != 0u ? 100.0 * (double)cov_toks / (double)tot_toks : 100.0,
                   (unsigned long long)tot_insts, (unsigned long long)tot_bbs,
                   (double)fe_ns_sum / 1e6, (double)b1_ns_sum / 1e6);
            uint32_t rtot = 0u;
            for (uint32_t r = 1u; r < WF_B1_REFUSE_COUNT; r += 1u)
            {
                rtot += ref_cnts[r];
            }
            if (rtot != 0u)
            {
                printf("  refusals (%u):", rtot);
                for (uint32_t r = 1u; r < WF_B1_REFUSE_COUNT; r += 1u)
                {
                    if (ref_cnts[r] != 0u)
                    {
                        printf(" %s=%u", b1_refuse_name((uint8_t)r), ref_cnts[r]);
                    }
                }
                printf("\n");
            }
            if (b1_t1_report)
            {
                wf_t1_print_census(stdout, batch_file, &b1_t1_total);
            }
            if (fe_fail != 0u || v_fail != 0u)
            {
                all_ok = false;
            }
            wf_opt_ir_arena_destroy(&vscratch);
            wf_opt_ssa_destroy(&ssa);
            wf_opt_mod_destroy(&mod);
        }
    }

    if (b1_eng_inited)
    {
        wf_engine_destroy(&b1_eng);
        b1_eng_inited = false;
    }
    if (b1_t3_on && b1_t3_expect && (single_file == NULL || !b1_t3_check_expectations(single_file, b1_t3_tsv)))
    {
        b1_t3_failed = true;
    }
    if (b1_t3_on)
    {
        wf_t3_print_census(stdout, single_file != NULL ? single_file : batch_file != NULL ? batch_file : "units", &b1_t3_census);
        wf_t3_work_destroy(&b1_t3_work);
    }
    if (b1_t3_tsv != NULL)
    {
        fclose(b1_t3_tsv);
    }
    rc = all_ok && !b1_t3_failed ? 0 : 1;
    return rc;
}
