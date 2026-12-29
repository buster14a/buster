// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unit & negative test suite for Wavefront optimizing seam (#5520, #5522 Opt-1.1 through Opt-1.4), and the program of
// tests/compiler/opt/ir.c's and tests/compiler/constant.c's suites, so that the engine is compiled once for all
// (#5966).
//   wf_opt_test [--opt1 | --ir]    one suite, or both without an argument
//   wf_opt_test --const DIR        constant values (tests/compiler/constant.c, which has more options)
#define _GNU_SOURCE
#define BUSTER_WF_ENABLE_TRACE 0
#define BUSTER_WF_OPT 1
// Work counters for the IR suite's complexity guards; the engine's code is otherwise the same.
#define BUSTER_WF_OPT_TEST_METRICS 1
#include <buster/compiler/unit.c>
#include <buster/compiler/cli.c>
#include <buster/compiler/opt/cli.c>
#include "ir.c"
#include <tests/compiler/constant.c>

static WfEngine t_eng;
static WfOptCtx t_opt;

static WfOptCfg wf_opt_test_default_cfg(void)
{
    WfOptCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opt_active = true;
    cfg.opt_level = WF_OPT_O2;
    cfg.arch = WF_OPT_ARCH_X86_64;
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    return cfg;
}

static bool wf_opt_test_compile_mem(const char* src, const WfOptCfg* cfg, uint32_t tile_target)
{
    bool ok = false;
    wf_engine_destroy(&t_eng);
    memset(&t_eng, 0, sizeof(t_eng));
    if (wf_engine_init_ex(&t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) &&
        wf_opt_init_cold(&t_eng, &t_opt, cfg))
    {
        t_eng.tile_target = tile_target;
        const size_t len = strlen(src);
        ok = wf_load_source_buf_into_slab(&t_eng, "opt_test.c", (const uint8_t*)src, (uint64_t)len) &&
             wf_compile_memory(&t_eng, false);
    }
    return ok;
}

static uint32_t wf_opt_test_find_ident(const WfEngine* eng, const char* name)
{
    uint32_t found = 0u;
    const size_t nlen = strlen(name);
    for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
    {
        if (eng->ident_str_len[id] == nlen && memcmp(wf_ident_ptr(eng, id), name, nlen) == 0)
        {
            found = id;
            break;
        }
    }
    return found;
}

static const WfOptFnDesc* wf_opt_test_find_fn(const WfEngine* eng, const char* name)
{
    const WfOptFnDesc* found = NULL;
    const uint32_t nid = wf_opt_test_find_ident(eng, name);
    if (nid != 0u && eng->opt != NULL)
    {
        const WfOptUnitStore* const s = &eng->opt->store;
        for (uint32_t i = 0u; i < s->fn_count; i += 1u)
        {
            if (s->fns[i].name_id == nid)
            {
                found = &s->fns[i];
                break;
            }
        }
    }
    return found;
}

static const WfOptType* wf_opt_test_type_of(WfEngine* eng, const char* name)
{
    const WfOptType* out = NULL;
    const uint32_t nid = wf_opt_test_find_ident(eng, name);
    if (nid != 0u && eng->opt != NULL && nid < eng->opt->ident_meta_cap)
    {
        wf_opt_ensure_ident_meta(eng, nid);
        const WfOptTypeId tid = eng->opt->ident_meta[nid].opt_ty;
        if (tid != 0u && tid < eng->opt->type_count)
        {
            out = &eng->opt->types[tid];
        }
    }
    return out;
}

// Test 1: Opt-1.2 persistent WfOptUnitStore capture across multi-tile boundaries, pragma pack,
// deferred static inline, the names of a definition, and fallback ref tracking.
static bool test_opt1_capture_store(void)
{
    bool ok = true;
    const char* const src =
        "extern int g_arr[];\n"
        "static int dead_helper(int x) { return x * 7; }\n"
        "static inline int used_inl(int x) { return x + 3; }\n"
        "static inline int unused_inl(int x) { return x + 99; }\n"
        "static int cb_target(int x) { return x + 1; }\n"
        "#pragma pack(push, 1)\n"
        "int f_packed(int x) {\n"
        "    struct LP { char a; int b; };\n"
        "    return (int)sizeof(struct LP) + used_inl(x) + g_arr[0] + __LINE__;\n"
        "}\n"
        "#pragma pack(pop)\n"
        "int g_arr[4] = { 10, 20, 30, 40 };\n"
        "int (*get_cb(void))(int) { return cb_target; }\n"
        "int f_after(int x) { return (int)sizeof(g_arr) + dead_helper(x); }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    // Force tiny tile target (64 tokens) to exercise tile reuse and recycling!
    if (!wf_opt_test_compile_mem(src, &cfg, 64u))
    {
        fprintf(stderr, "FAIL [capture_store]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const WfOptFnDesc* const f_pack = wf_opt_test_find_fn(&t_eng, "f_packed");
        const WfOptFnDesc* const f_after = wf_opt_test_find_fn(&t_eng, "f_after");
        const WfOptFnDesc* const f_getcb = wf_opt_test_find_fn(&t_eng, "get_cb");
        const WfOptFnDesc* const f_used_inl = wf_opt_test_find_fn(&t_eng, "used_inl");
        const WfOptFnDesc* const f_unused_inl = wf_opt_test_find_fn(&t_eng, "unused_inl");
        const uint32_t g_arr_id = wf_opt_test_find_ident(&t_eng, "g_arr");
        const uint32_t cb_id = wf_opt_test_find_ident(&t_eng, "cb_target");
        const uint32_t dead_id = wf_opt_test_find_ident(&t_eng, "dead_helper");

        if (f_pack == NULL || f_after == NULL || f_getcb == NULL || f_used_inl == NULL || f_unused_inl == NULL)
        {
            fprintf(stderr, "FAIL [capture_store]: missing captured functions\n");
            ok = false;
        }
        else
        {
            if (f_pack->pragma_pack != 1u || f_after->pragma_pack != 0u)
            {
                fprintf(stderr, "FAIL [capture_store]: pragma_pack mismatch (pack=%u after=%u)\n",
                        f_pack->pragma_pack, f_after->pragma_pack);
                ok = false;
            }
            if ((f_used_inl->flags & BUSTER_WF_OPT_FN_EMITTED) == 0u ||
                (f_unused_inl->flags & BUSTER_WF_OPT_FN_EMITTED) != 0u)
            {
                fprintf(stderr, "FAIL [capture_store]: deferred inline emission mismatch (used=%x unused=%x)\n",
                        f_used_inl->flags, f_unused_inl->flags);
                ok = false;
            }
            if ((f_pack->flags & BUSTER_WF_OPT_FN_FELL_BACK_O0) == 0u ||
                (f_getcb->flags & BUSTER_WF_OPT_FN_FELL_BACK_O0) == 0u)
            {
                fprintf(stderr, "FAIL [capture_store]: fell_back_to_o0 flag not recorded\n");
                ok = false;
            }
            // The names of a definition: `extern int g_arr[]` before f_packed, and `int g_arr[4]` before f_after.
            uint32_t sizes[2] = { 0u, 0u };
            const WfOptFnDesc* const both[2] = { f_pack, f_after };
            for (uint32_t k = 0u; k < 2u; k += 1u)
            {
                (void)wf_opt_names_for(&t_eng, both[k]->fn_index);
                const uint32_t ty = t_opt.ident_meta[g_arr_id].opt_ty;
                sizes[k] = ty != 0u ? t_opt.types[ty].aux : 999u;
                sizes[k] += wf_type_byte_size(&t_eng, wf_val_type(t_eng.binds[g_arr_id])) << 16;
            }
            (void)wf_opt_names_for(&t_eng, BUSTER_WF_OPT_NAMES_END);
            if (sizes[0] != 0u || sizes[1] != (16u << 16 | 4u))
            {
                fprintf(stderr, "FAIL [capture_store]: g_arr's size and elements are %x before its definition and %x after\n", sizes[0], sizes[1]);
                ok = false;
            }
            // Verify fallback ref list contains `cb_target` for `get_cb` and `dead_helper` for `f_after`.
            const uint32_t cb_sym = t_eng.ident_sym_idx[cb_id];
            const uint32_t dead_sym = t_eng.ident_sym_idx[dead_id];
            bool found_cb = false;
            bool found_dead = false;
            for (uint32_t i = 0u; i < f_getcb->fallback_ref_count; i += 1u)
            {
                if (t_opt.store.fallback_refs[f_getcb->fallback_ref_off + i] == cb_sym)
                {
                    found_cb = true;
                }
            }
            for (uint32_t i = 0u; i < f_after->fallback_ref_count; i += 1u)
            {
                if (t_opt.store.fallback_refs[f_after->fallback_ref_off + i] == dead_sym)
                {
                    found_dead = true;
                }
            }
            if (!found_cb || !found_dead)
            {
                fprintf(stderr, "FAIL [capture_store]: fallback_refs missing internal refs (cb=%d dead=%d)\n",
                        found_cb ? 1 : 0, found_dead ? 1 : 0);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_capture_store] PASS (fns=%u, toks=%u, name_log=%u, fallback_refs=%u)\n",
               t_opt.stats.captured_fns, t_opt.stats.captured_body_toks,
               t_opt.stats.name_log_entries, t_opt.stats.fallback_refs_total);
    }
    return ok;
}

// Test 2: Opt-1.3 qualifiers at every indirection level, typedef qualifier merging, and C17 _Atomic.
static bool test_opt1_qualifiers_and_atomic(void)
{
    bool ok = true;
    const char* const src =
        "const int * volatile * restrict p_multi;\n"
        "_Atomic int a_qual;\n"
        "_Atomic(unsigned long) a_spec;\n"
        "_Atomic(const int *) a_ptr;\n"
        "typedef int *IntPtr;\n"
        "const IntPtr cp_td;\n"
        "volatile const double vcd;\n"
        "int read_a(_Atomic int *p) { return *p; }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [qualifiers_atomic]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const WfOptType* const pm = wf_opt_test_type_of(&t_eng, "p_multi");
        if (pm == NULL || pm->kind != WF_OPT_TY_POINTER || pm->quals != BUSTER_WF_OPT_Q_RESTRICT)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: p_multi outer pointer mismatch\n");
            ok = false;
        }
        else
        {
            const WfOptType* const pm1 = &t_opt.types[pm->target];
            const WfOptType* const pm2 = &t_opt.types[pm1->target];
            if (pm1->kind != WF_OPT_TY_POINTER || pm1->quals != BUSTER_WF_OPT_Q_VOLATILE ||
                pm2->kind != WF_OPT_TY_INT || pm2->quals != BUSTER_WF_OPT_Q_CONST)
            {
                fprintf(stderr, "FAIL [qualifiers_atomic]: p_multi inner levels mismatch\n");
                ok = false;
            }
        }
        const WfOptType* const aq = wf_opt_test_type_of(&t_eng, "a_qual");
        const WfOptType* const as = wf_opt_test_type_of(&t_eng, "a_spec");
        const WfOptType* const ap = wf_opt_test_type_of(&t_eng, "a_ptr");
        const WfOptType* const cp = wf_opt_test_type_of(&t_eng, "cp_td");
        const WfOptType* const vc = wf_opt_test_type_of(&t_eng, "vcd");
        if (aq == NULL || aq->kind != WF_OPT_TY_INT || (aq->quals & BUSTER_WF_OPT_Q_ATOMIC) == 0u)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: _Atomic int mismatch\n");
            ok = false;
        }
        if (as == NULL || as->kind != WF_OPT_TY_ULONG || (as->quals & BUSTER_WF_OPT_Q_ATOMIC) == 0u)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: _Atomic(unsigned long) mismatch\n");
            ok = false;
        }
        if (ap == NULL || ap->kind != WF_OPT_TY_POINTER || (ap->quals & BUSTER_WF_OPT_Q_ATOMIC) == 0u ||
            t_opt.types[ap->target].kind != WF_OPT_TY_INT || (t_opt.types[ap->target].quals & BUSTER_WF_OPT_Q_CONST) == 0u)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: _Atomic(const int *) mismatch\n");
            ok = false;
        }
        if (cp == NULL || cp->kind != WF_OPT_TY_POINTER || cp->quals != BUSTER_WF_OPT_Q_CONST ||
            t_opt.types[cp->target].quals != 0u)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: const typedef-ptr qualifier placement mismatch\n");
            ok = false;
        }
        if (vc == NULL || vc->kind != WF_OPT_TY_DOUBLE || vc->quals != (BUSTER_WF_OPT_Q_CONST | BUSTER_WF_OPT_Q_VOLATILE))
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: volatile const double mismatch\n");
            ok = false;
        }
        const WfOptFnDesc* const rf = wf_opt_test_find_fn(&t_eng, "read_a");
        if (rf == NULL || rf->nparams != 1u)
        {
            fprintf(stderr, "FAIL [qualifiers_atomic]: read_a param missing\n");
            ok = false;
        }
        else
        {
            const WfOptType* const pt = &t_opt.types[t_opt.store.param_opt_tys[rf->param_off]];
            if (pt->kind != WF_OPT_TY_POINTER || (t_opt.types[pt->target].quals & BUSTER_WF_OPT_Q_ATOMIC) == 0u)
            {
                fprintf(stderr, "FAIL [qualifiers_atomic]: read_a _Atomic param pointee mismatch\n");
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_qualifiers_and_atomic] PASS\n");
    }
    return ok;
}

// Test 3: Opt-1.3 distinct C17 types & TBAA alias classes (long vs long long, char variants, void*, enum, may_alias).
static bool test_opt1_distinct_types_and_tbaa(void)
{
    bool ok = true;
    const char* const src =
        "char g_c;\n"
        "signed char g_sc;\n"
        "unsigned char g_uc;\n"
        "long g_l;\n"
        "long long g_ll;\n"
        "unsigned long g_ul;\n"
        "unsigned long long g_ull;\n"
        "void *g_vp;\n"
        "char *g_cp;\n"
        "int *g_ip;\n"
        "enum Color { C_RED = 1, C_BLUE = 2 } g_enum;\n"
        "struct S1 { int a; } g_s1;\n"
        "struct S2 { int a; } g_s2;\n"
        "union U1 { int a; float b; } g_u1;\n"
        "typedef int AliasInt __attribute__((may_alias));\n"
        "AliasInt g_alias;\n"
        "int keep(void) { return g_s1.a + g_s2.a + g_u1.a; }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [distinct_types_tbaa]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const WfOptType* const tc = wf_opt_test_type_of(&t_eng, "g_c");
        const WfOptType* const tsc = wf_opt_test_type_of(&t_eng, "g_sc");
        const WfOptType* const tuc = wf_opt_test_type_of(&t_eng, "g_uc");
        const WfOptType* const tl = wf_opt_test_type_of(&t_eng, "g_l");
        const WfOptType* const tll = wf_opt_test_type_of(&t_eng, "g_ll");
        const WfOptType* const tul = wf_opt_test_type_of(&t_eng, "g_ul");
        const WfOptType* const tull = wf_opt_test_type_of(&t_eng, "g_ull");
        const WfOptType* const tvp = wf_opt_test_type_of(&t_eng, "g_vp");
        const WfOptType* const tcp = wf_opt_test_type_of(&t_eng, "g_cp");
        const WfOptType* const tip = wf_opt_test_type_of(&t_eng, "g_ip");
        const WfOptType* const ten = wf_opt_test_type_of(&t_eng, "g_enum");
        const WfOptType* const ts1 = wf_opt_test_type_of(&t_eng, "g_s1");
        const WfOptType* const ts2 = wf_opt_test_type_of(&t_eng, "g_s2");
        const WfOptType* const tu1 = wf_opt_test_type_of(&t_eng, "g_u1");
        const WfOptType* const tal = wf_opt_test_type_of(&t_eng, "g_alias");

        if (tc == NULL || tsc == NULL || tuc == NULL || tc->kind != WF_OPT_TY_CHAR ||
            tsc->kind != WF_OPT_TY_SCHAR || tuc->kind != WF_OPT_TY_UCHAR ||
            tc->tbaa_class != BUSTER_WF_TBAA_UNIVERSAL || tsc->tbaa_class != BUSTER_WF_TBAA_UNIVERSAL ||
            tuc->tbaa_class != BUSTER_WF_TBAA_UNIVERSAL)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: char/schar/uchar distinction or universal TBAA mismatch\n");
            ok = false;
        }
        if (tl == NULL || tll == NULL || tul == NULL || tull == NULL ||
            tl->kind != WF_OPT_TY_LONG || tll->kind != WF_OPT_TY_LLONG ||
            tul->kind != WF_OPT_TY_ULONG || tull->kind != WF_OPT_TY_ULLONG ||
            tl->tbaa_class == tll->tbaa_class)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: long vs long long distinction or TBAA mismatch\n");
            ok = false;
        }
        if (tvp == NULL || tcp == NULL || tip == NULL ||
            t_opt.types[tvp->target].kind != WF_OPT_TY_VOID ||
            t_opt.types[tcp->target].kind != WF_OPT_TY_CHAR ||
            t_opt.types[tip->target].kind != WF_OPT_TY_INT)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: void* vs char* vs int* mismatch\n");
            ok = false;
        }
        if (ten == NULL || ten->kind != WF_OPT_TY_ENUM)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: enum mismatch\n");
            ok = false;
        }
        if (ts1 == NULL || ts2 == NULL || tu1 == NULL ||
            ts1->kind != WF_OPT_TY_STRUCT || ts2->kind != WF_OPT_TY_STRUCT || tu1->kind != WF_OPT_TY_UNION ||
            ts1->tbaa_class == ts2->tbaa_class || ts1->tbaa_class == tu1->tbaa_class ||
            ts1->tbaa_class == BUSTER_WF_TBAA_UNIVERSAL)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: struct/union distinct TBAA classes mismatch\n");
            ok = false;
        }
        if (tal == NULL || (tal->flags & BUSTER_WF_OPT_TF_MAY_ALIAS) == 0u || tal->tbaa_class != BUSTER_WF_TBAA_UNIVERSAL)
        {
            fprintf(stderr, "FAIL [distinct_types_tbaa]: may_alias universal TBAA mismatch\n");
            ok = false;
        }
    }
    if (ok)
    {
        printf("  [opt1_distinct_types_and_tbaa] PASS\n");
    }
    return ok;
}

// Test 4: Opt-1.3 array extents: known-size array & T[static N] vs plain decayed T[N] / T* refusal (T4/T5 legality).
static bool test_opt1_array_extent_t4_t5(void)
{
    bool ok = true;
    const char* const src =
        "unsigned char g_tbl[256];\n"
        "int g_mat[4][8];\n"
        "int f_ext(const unsigned char a[static 256],\n"
        "          const unsigned char b[const static restrict 16],\n"
        "          const unsigned char c[256],\n"
        "          const unsigned char *d)\n"
        "{\n"
        "    return a[0] + b[0] + c[0] + d[0];\n"
        "}\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [array_extent]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const uint32_t tbl_id = wf_opt_test_find_ident(&t_eng, "g_tbl");
        const uint32_t mat_id = wf_opt_test_find_ident(&t_eng, "g_mat");
        wf_opt_ensure_ident_meta(&t_eng, tbl_id);
        wf_opt_ensure_ident_meta(&t_eng, mat_id);
        const WfOptTypeId tbl_ty = t_opt.ident_meta[tbl_id].opt_ty;
        const WfOptTypeId mat_ty = t_opt.ident_meta[mat_id].opt_ty;
        if (wf_opt_proven_extent(&t_opt, tbl_ty) != 256u ||
            wf_opt_proven_extent(&t_opt, mat_ty) != 4u ||
            wf_opt_proven_extent(&t_opt, t_opt.types[mat_ty].target) != 8u)
        {
            fprintf(stderr, "FAIL [array_extent]: global array extents mismatch\n");
            ok = false;
        }
        const WfOptFnDesc* const fn = wf_opt_test_find_fn(&t_eng, "f_ext");
        if (fn == NULL || fn->nparams != 4u)
        {
            fprintf(stderr, "FAIL [array_extent]: f_ext missing\n");
            ok = false;
        }
        else
        {
            const WfOptTypeId p0 = t_opt.store.param_opt_tys[fn->param_off + 0u];
            const WfOptTypeId p1 = t_opt.store.param_opt_tys[fn->param_off + 1u];
            const WfOptTypeId p2 = t_opt.store.param_opt_tys[fn->param_off + 2u];
            const WfOptTypeId p3 = t_opt.store.param_opt_tys[fn->param_off + 3u];
            if (wf_opt_proven_extent(&t_opt, p0) != 256u)
            {
                fprintf(stderr, "FAIL [array_extent]: a[static 256] extent=%u (want 256)\n", wf_opt_proven_extent(&t_opt, p0));
                ok = false;
            }
            if (wf_opt_proven_extent(&t_opt, p1) != 16u ||
                t_opt.types[p1].quals != (BUSTER_WF_OPT_Q_CONST | BUSTER_WF_OPT_Q_RESTRICT))
            {
                fprintf(stderr, "FAIL [array_extent]: b[const static restrict 16] extent/quals mismatch\n");
                ok = false;
            }
            // Plain decayed `c[256]` and `*d` MUST report proven_extent == 0 (refusal!).
            if (wf_opt_proven_extent(&t_opt, p2) != 0u ||
                (t_opt.types[p2].flags & BUSTER_WF_OPT_TF_DECAYED_PARAM) == 0u ||
                wf_opt_proven_extent(&t_opt, p3) != 0u)
            {
                fprintf(stderr, "FAIL [array_extent]: plain decayed c[256] or *d must refuse extent proof\n");
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_array_extent_t4_t5] PASS\n");
    }
    return ok;
}

// Test 5: Opt-1.3 complete function-pointer signatures (WfOptFnSig).
static bool test_opt1_fnptr_sigs(void)
{
    bool ok = true;
    const char* const src =
        "int (*fp1)(const double * restrict a, unsigned long n);\n"
        "long (*fp_var)(const char *fmt, ...);\n"
        "int (**fpp)(short s);\n"
        "int apply(int (*cb)(double, long), double x, long y) { return cb(x, y); }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [fnptr_sigs]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const WfOptType* const t1 = wf_opt_test_type_of(&t_eng, "fp1");
        if (t1 == NULL || t1->kind != WF_OPT_TY_POINTER || t_opt.types[t1->target].kind != WF_OPT_TY_FUNC)
        {
            fprintf(stderr, "FAIL [fnptr_sigs]: fp1 not pointer-to-func\n");
            ok = false;
        }
        else
        {
            const WfOptFnSig* const sig = &t_opt.fn_sigs[t_opt.types[t1->target].target];
            const WfOptType* const p0 = sig->nparams >= 1u ? &t_opt.types[t_opt.fn_sig_params[sig->param_off + 0u]] : NULL;
            const WfOptType* const p1 = sig->nparams >= 2u ? &t_opt.types[t_opt.fn_sig_params[sig->param_off + 1u]] : NULL;
            if (t_opt.types[sig->ret_ty].kind != WF_OPT_TY_INT || sig->nparams != 2u || sig->is_variadic != 0u ||
                p0 == NULL || p0->kind != WF_OPT_TY_POINTER || p0->quals != BUSTER_WF_OPT_Q_RESTRICT ||
                t_opt.types[p0->target].kind != WF_OPT_TY_DOUBLE || t_opt.types[p0->target].quals != BUSTER_WF_OPT_Q_CONST ||
                p1 == NULL || p1->kind != WF_OPT_TY_ULONG)
            {
                fprintf(stderr, "FAIL [fnptr_sigs]: fp1 signature mismatch\n");
                ok = false;
            }
        }
        const WfOptType* const tv = wf_opt_test_type_of(&t_eng, "fp_var");
        if (tv == NULL || tv->kind != WF_OPT_TY_POINTER || t_opt.types[tv->target].kind != WF_OPT_TY_FUNC)
        {
            fprintf(stderr, "FAIL [fnptr_sigs]: fp_var not pointer-to-func\n");
            ok = false;
        }
        else
        {
            const WfOptFnSig* const sig = &t_opt.fn_sigs[t_opt.types[tv->target].target];
            if (t_opt.types[sig->ret_ty].kind != WF_OPT_TY_LONG || sig->nparams != 1u || sig->is_variadic != 1u)
            {
                fprintf(stderr, "FAIL [fnptr_sigs]: fp_var variadic signature mismatch\n");
                ok = false;
            }
        }
        const WfOptType* const tpp = wf_opt_test_type_of(&t_eng, "fpp");
        if (tpp == NULL || tpp->kind != WF_OPT_TY_POINTER || t_opt.types[tpp->target].kind != WF_OPT_TY_POINTER ||
            t_opt.types[t_opt.types[tpp->target].target].kind != WF_OPT_TY_FUNC)
        {
            fprintf(stderr, "FAIL [fnptr_sigs]: fpp double-pointer-to-func mismatch\n");
            ok = false;
        }
        const WfOptFnDesc* const af = wf_opt_test_find_fn(&t_eng, "apply");
        if (af == NULL || af->nparams != 3u)
        {
            fprintf(stderr, "FAIL [fnptr_sigs]: apply missing\n");
            ok = false;
        }
        else
        {
            const WfOptType* const cbt = &t_opt.types[t_opt.store.param_opt_tys[af->param_off]];
            if (cbt->kind != WF_OPT_TY_POINTER || t_opt.types[cbt->target].kind != WF_OPT_TY_FUNC)
            {
                fprintf(stderr, "FAIL [fnptr_sigs]: apply cb param not pointer-to-func\n");
                ok = false;
            }
            else
            {
                const WfOptFnSig* const sig = &t_opt.fn_sigs[t_opt.types[cbt->target].target];
                if (sig->nparams != 2u ||
                    t_opt.types[t_opt.fn_sig_params[sig->param_off + 0u]].kind != WF_OPT_TY_DOUBLE ||
                    t_opt.types[t_opt.fn_sig_params[sig->param_off + 1u]].kind != WF_OPT_TY_LONG)
                {
                    fprintf(stderr, "FAIL [fnptr_sigs]: apply cb param signature mismatch\n");
                    ok = false;
                }
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_fnptr_sigs] PASS\n");
    }
    return ok;
}

// A function definition's section attribute (#5572): wavefront keeps functions in .text, so the compile fails
// naming the attribute instead of dropping the placement.
static bool test_opt1_fn_section_refused(void)
{
    bool ok = true;
    const char* const src = "void sec_fn(void) __attribute__((section(\".text.custom\"))) {}\n";
    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (wf_opt_test_compile_mem(src, &cfg, 0u) || t_eng.fail_reason == NULL ||
        strstr(t_eng.fail_reason, "section attribute on a function") == NULL)
    {
        fprintf(stderr, "FAIL [fn_section]: a function's section attribute was not refused\n");
        ok = false;
    }
    return ok;
}

// What the rest of a unit says of a function (#6080). The attributes of its earlier declarations are its own, and a C17
// inline definition isn't static: another unit may have the external one, and a declaration in this unit can make one
// (6.7.4p7). The definitions with and without parameters are captured in two places.
static bool test_opt1_fn_declared(void)
{
    typedef struct WfOptDeclared WfOptDeclared;
    struct WfOptDeclared
    {
        const char* name;
        uint32_t flags;
        uint32_t attrs;
    };
    static const char src[] =
        "static int hidden(int x) __attribute__((noinline));\n"
        "static int hidden(int x) { return x + 1; }\n"
        "static inline int helper(int x) __attribute__((cold));\n"
        "static inline int helper(int x) { return x + 2; }\n"
        "static inline int nothing(void) { return 3; }\n"
        "inline __attribute__((always_inline)) int only(int x);\n"
        "inline int only(int x) { return x + 4; }\n"
        "inline __attribute__((always_inline)) int only_nothing(void);\n"
        "inline int only_nothing(void) { return 5; }\n"
        "inline int later(int x) { return x + 6; }\n"
        "extern int later(int x);\n"
        "int plain(int x) __attribute__((pure));\n"
        "int plain(int x) { return hidden(x) + helper(x) + nothing() + only(x) + only_nothing() + later(x); }\n";
    static const WfOptDeclared declared[] = {
        { "hidden", BUSTER_WF_OPT_FN_STATIC, BUSTER_WF_OPT_ATTR_NOINLINE },
        { "helper", BUSTER_WF_OPT_FN_STATIC | BUSTER_WF_OPT_FN_INLINE, BUSTER_WF_OPT_ATTR_COLD },
        { "nothing", BUSTER_WF_OPT_FN_STATIC | BUSTER_WF_OPT_FN_INLINE, 0u },
        { "only", BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE, BUSTER_WF_OPT_ATTR_ALWAYS_INLINE },
        { "only_nothing", BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE, BUSTER_WF_OPT_ATTR_ALWAYS_INLINE },
        { "later", BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE, 0u },
        { "plain", 0u, BUSTER_WF_OPT_ATTR_PURE },
    };
    const uint32_t flag_mask = BUSTER_WF_OPT_FN_STATIC | BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE;
    const uint32_t attr_mask = BUSTER_WF_OPT_ATTR_NOINLINE | BUSTER_WF_OPT_ATTR_COLD | BUSTER_WF_OPT_ATTR_ALWAYS_INLINE | BUSTER_WF_OPT_ATTR_PURE;
    const WfOptCfg cfg = wf_opt_test_default_cfg();
    bool ok = wf_opt_test_compile_mem(src, &cfg, 0u);
    if (!ok)
    {
        fprintf(stderr, "FAIL [fn_declared]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
    }
    for (uint32_t i = 0u; i < sizeof(declared) / sizeof(declared[0]) && !t_eng.failed; i += 1u)
    {
        const WfOptFnDesc* const fn = wf_opt_test_find_fn(&t_eng, declared[i].name);
        const uint32_t flags = fn != NULL ? fn->flags & flag_mask : 0u;
        const uint32_t attrs = fn != NULL ? fn->attr_flags & attr_mask : 0u;
        if (fn == NULL || flags != declared[i].flags || attrs != declared[i].attrs)
        {
            fprintf(stderr, "FAIL [fn_declared]: %s has flags %#x and attributes %#x, not %#x and %#x\n", declared[i].name, flags, attrs,
                    declared[i].flags, declared[i].attrs);
            ok = false;
        }
    }
    if (ok)
    {
        printf("  [opt1_fn_declared] PASS\n");
    }
    return ok;
}

// Test 6: Opt-1.3 function & struct-field attributes (noreturn, returns_twice, pure, const, always_inline,
// noinline, cold, hot, packed, aligned, may_alias, target). A function's section attribute fails the compile, since
// the engine keeps functions in .text (#5572); test_opt1_fn_section_refused checks that. test_opt1_fn_declared has the
// attributes that come from another declaration.
static bool test_opt1_attrs_and_struct_fields(void)
{
    bool ok = true;
    const char* const src =
        "void die(void) __attribute__((noreturn, cold));\n"
        "_Noreturn void die2(void);\n"
        "int my_setjmp(void *buf) __attribute__((returns_twice));\n"
        "int sq(int x) __attribute__((const, hot, always_inline));\n"
        "int peek(const int *p) __attribute__((pure, noinline));\n"
        "void vec_fn(void) __attribute__((target(\"avx512f,avx512vbmi\"), aligned(64))) {}\n"
        "struct __attribute__((packed)) SField {\n"
        "    volatile unsigned char a;\n"
        "    const int * restrict p;\n"
        "    long __attribute__((aligned(16), may_alias)) b;\n"
        "};\n"
        "int use_s(struct SField *s) { return (int)s->a + *s->p + (int)s->b; }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [attrs_fields]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const uint32_t die_id = wf_opt_test_find_ident(&t_eng, "die");
        const uint32_t die2_id = wf_opt_test_find_ident(&t_eng, "die2");
        const uint32_t sj_id = wf_opt_test_find_ident(&t_eng, "my_setjmp");
        const uint32_t sq_id = wf_opt_test_find_ident(&t_eng, "sq");
        const uint32_t pk_id = wf_opt_test_find_ident(&t_eng, "peek");
        wf_opt_ensure_ident_meta(&t_eng, die_id);
        wf_opt_ensure_ident_meta(&t_eng, die2_id);
        wf_opt_ensure_ident_meta(&t_eng, sj_id);
        wf_opt_ensure_ident_meta(&t_eng, sq_id);
        wf_opt_ensure_ident_meta(&t_eng, pk_id);
        const WfOptFnDesc* const vf = wf_opt_test_find_fn(&t_eng, "vec_fn");
        if ((t_opt.ident_meta[die_id].attr_flags & (BUSTER_WF_OPT_ATTR_NORETURN | BUSTER_WF_OPT_ATTR_COLD)) !=
            (BUSTER_WF_OPT_ATTR_NORETURN | BUSTER_WF_OPT_ATTR_COLD))
        {
            fprintf(stderr, "FAIL [attrs_fields]: die noreturn/cold missing\n");
            ok = false;
        }
        if ((t_opt.ident_meta[die2_id].attr_flags & BUSTER_WF_OPT_ATTR_NORETURN) == 0u)
        {
            fprintf(stderr, "FAIL [attrs_fields]: die2 _Noreturn missing\n");
            ok = false;
        }
        if ((t_opt.ident_meta[sj_id].attr_flags & BUSTER_WF_OPT_ATTR_RETURNS_TWICE) == 0u)
        {
            fprintf(stderr, "FAIL [attrs_fields]: my_setjmp returns_twice missing\n");
            ok = false;
        }
        if ((t_opt.ident_meta[sq_id].attr_flags & (BUSTER_WF_OPT_ATTR_CONST | BUSTER_WF_OPT_ATTR_HOT | BUSTER_WF_OPT_ATTR_ALWAYS_INLINE)) !=
            (BUSTER_WF_OPT_ATTR_CONST | BUSTER_WF_OPT_ATTR_HOT | BUSTER_WF_OPT_ATTR_ALWAYS_INLINE))
        {
            fprintf(stderr, "FAIL [attrs_fields]: sq const/hot/always_inline missing\n");
            ok = false;
        }
        if ((t_opt.ident_meta[pk_id].attr_flags & (BUSTER_WF_OPT_ATTR_PURE | BUSTER_WF_OPT_ATTR_NOINLINE)) !=
            (BUSTER_WF_OPT_ATTR_PURE | BUSTER_WF_OPT_ATTR_NOINLINE))
        {
            fprintf(stderr, "FAIL [attrs_fields]: peek pure/noinline missing\n");
            ok = false;
        }
        if (vf == NULL || vf->attr_idx == 0u)
        {
            fprintf(stderr, "FAIL [attrs_fields]: vec_fn attr missing\n");
            ok = false;
        }
        else
        {
            const WfOptDeclAttr* const da = &t_opt.attrs[vf->attr_idx];
            if ((da->flags & (BUSTER_WF_OPT_ATTR_TARGET | BUSTER_WF_OPT_ATTR_ALIGNED)) !=
                    (BUSTER_WF_OPT_ATTR_TARGET | BUSTER_WF_OPT_ATTR_ALIGNED) ||
                da->align != 64u ||
                strcmp(t_opt.str_pool + da->target_off, "avx512f,avx512vbmi") != 0)
            {
                fprintf(stderr, "FAIL [attrs_fields]: vec_fn target/align mismatch\n");
                ok = false;
            }
        }
        // Check struct SField metadata & field metadata.
        const uint32_t stag = wf_opt_test_find_ident(&t_eng, "SField");
        const uint32_t sid = wf_tag_struct_sid(&t_eng, stag);
        if (sid == 0u || t_opt.struct_meta[sid].is_packed == 0u || t_opt.struct_meta[sid].fields_captured == 0u)
        {
            fprintf(stderr, "FAIL [attrs_fields]: SField struct_meta packed/captured missing\n");
            ok = false;
        }
        else
        {
            const uint32_t fa_id = wf_opt_test_find_ident(&t_eng, "a");
            const uint32_t fp_id = wf_opt_test_find_ident(&t_eng, "p");
            const uint32_t fb_id = wf_opt_test_find_ident(&t_eng, "b");
            bool got_a = false;
            bool got_p = false;
            bool got_b = false;
            for (uint32_t fi = t_eng.structs[sid].first_field; fi != 0u; fi = t_eng.struct_fields[fi].next_field)
            {
                const uint32_t fid = t_eng.struct_fields[fi].field_id;
                const WfOptFieldMeta* const fm = &t_opt.field_meta[fi];
                const WfOptType* const ft = fm->opt_ty != 0u ? &t_opt.types[fm->opt_ty] : NULL;
                if (fid == fa_id && ft != NULL && ft->kind == WF_OPT_TY_UCHAR && ft->quals == BUSTER_WF_OPT_Q_VOLATILE)
                {
                    got_a = true;
                }
                else if (fid == fp_id && ft != NULL && ft->kind == WF_OPT_TY_POINTER && ft->quals == BUSTER_WF_OPT_Q_RESTRICT &&
                         t_opt.types[ft->target].kind == WF_OPT_TY_INT && t_opt.types[ft->target].quals == BUSTER_WF_OPT_Q_CONST)
                {
                    got_p = true;
                }
                else if (fid == fb_id && ft != NULL && ft->kind == WF_OPT_TY_LONG &&
                         (ft->flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u && ft->tbaa_class == BUSTER_WF_TBAA_UNIVERSAL &&
                         fm->align == 16u)
                {
                    got_b = true;
                }
            }
            if (!got_a || !got_p || !got_b)
            {
                fprintf(stderr, "FAIL [attrs_fields]: SField field_meta mismatch (a=%d p=%d b=%d)\n",
                        got_a ? 1 : 0, got_p ? 1 : 0, got_b ? 1 : 0);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_attrs_and_struct_fields] PASS\n");
    }
    ok = test_opt1_fn_section_refused() && ok;
    ok = test_opt1_fn_declared() && ok;
    return ok;
}

// Test 7: #5278 / #5412 / 49f771766 address-taken precision on captured function tokens in WfOptUnitStore.
static bool test_opt1_addr_taken_5278(void)
{
    bool ok = true;
    const char* const src =
        "struct Pair { int f; int g; };\n"
        "int sink(void *p);\n"
        "int f_addr_cases(struct Pair *p_ptee, int *a_ptee, int x_paren, int y_direct, struct Pair *p_outer)\n"
        "{\n"
        "    struct Pair s_loc = { 1, 2 };\n"
        "    int r = sink(&p_ptee->f) + sink(&a_ptee[2]) + sink(&((p_ptee))->g) + sink(&((a_ptee)[1]));\n"
        "    r += sink(&((x_paren))) + sink(&y_direct) + sink(&s_loc.f) + sink((&p_outer)[0]);\n"
        "    return r;\n"
        "}\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [addr_taken_5278]: compile failed\n");
        ok = false;
    }
    else
    {
        const WfOptFnDesc* const fn = wf_opt_test_find_fn(&t_eng, "f_addr_cases");
        if (fn == NULL)
        {
            fprintf(stderr, "FAIL [addr_taken_5278]: function missing\n");
            ok = false;
        }
        else
        {
            // Replay wf_structure_tile + wf_scan_addr_taken directly on WfOptUnitStore tokens!
            WfTile* const tile = t_eng.tile;
            uint8_t* const okind = tile->kind;
            uint32_t* const odata = tile->data;
            tile->kind = t_opt.store.tok_kind + fn->tok_off;
            tile->data = t_opt.store.tok_data + fn->data_off;
            tile->count = fn->tok_count;
            t_eng.carry_brace = 0u;
            t_eng.carry_paren = 0u;
            wf_structure_tile(&t_eng);
            wf_scan_addr_taken(&t_eng, 0u, fn->tok_count - 1u);
            tile->kind = okind;
            tile->data = odata;

            const uint32_t id_pptee = wf_opt_test_find_ident(&t_eng, "p_ptee");
            const uint32_t id_aptee = wf_opt_test_find_ident(&t_eng, "a_ptee");
            const uint32_t id_xp = wf_opt_test_find_ident(&t_eng, "x_paren");
            const uint32_t id_yd = wf_opt_test_find_ident(&t_eng, "y_direct");
            const uint32_t id_sl = wf_opt_test_find_ident(&t_eng, "s_loc");
            const uint32_t id_po = wf_opt_test_find_ident(&t_eng, "p_outer");

            const bool at_pptee = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_pptee);
            const bool at_aptee = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_aptee);
            const bool at_xp = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_xp);
            const bool at_yd = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_yd);
            const bool at_sl = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_sl);
            const bool at_po = wf_is_addr_taken(t_eng.addr_taken_ids, t_eng.fn_nat, id_po);
            if (at_pptee || at_aptee || !at_xp || !at_yd || !at_sl || !at_po)
            {
                fprintf(stderr, "FAIL [addr_taken_5278]: p_ptee=%d a_ptee=%d x_paren=%d y_direct=%d s_loc=%d p_outer=%d\n",
                        at_pptee ? 1 : 0, at_aptee ? 1 : 0, at_xp ? 1 : 0, at_yd ? 1 : 0, at_sl ? 1 : 0, at_po ? 1 : 0);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_addr_taken_5278] PASS\n");
    }
    return ok;
}

// Test 8: Opt-1.4 CLI, Clang 23.1.4 predefine matrix, --bisect-fn, --opt-strict, and incompatible-flag refusals.
static bool test_opt1_cli_predefs_and_fallback(void)
{
    bool ok = true;
    const char* const predef_probe =
        "enum {\n"
        "  M_OPT =\n"
        "#ifdef __OPTIMIZE__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_OSZ =\n"
        "#ifdef __OPTIMIZE_SIZE__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_NOINL =\n"
        "#ifdef __NO_INLINE__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_FASTM =\n"
        "#ifdef __FAST_MATH__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_NOERR =\n"
        "#ifdef __NO_MATH_ERRNO__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_FINITE = __FINITE_MATH_ONLY__,\n"
        "  M_SSE42 =\n"
        "#ifdef __SSE4_2__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_AVX2 =\n"
        "#ifdef __AVX2__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_AVX512F =\n"
        "#ifdef __AVX512F__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_VBMI =\n"
        "#ifdef __AVX512VBMI__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_VBMI2 =\n"
        "#ifdef __AVX512VBMI2__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_VPCLMUL =\n"
        "#ifdef __VPCLMULQDQ__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_PCLMUL =\n"
        "#ifdef __PCLMUL__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_ZNVER5 =\n"
        "#ifdef __znver5__\n"
        "    1\n"
        "#else\n"
        "    0\n"
        "#endif\n"
        "};\n";

    const char* const target_probe =
        "enum {\n"
        "  M_SSE =\n"
        "#ifdef __SSE__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SSE2 =\n"
        "#ifdef __SSE2__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_MMX =\n"
        "#ifdef __MMX__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_FXSR =\n"
        "#ifdef __FXSR__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SSEM =\n"
        "#ifdef __SSE_MATH__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SSE2M =\n"
        "#ifdef __SSE2_MATH__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_K8 =\n"
        "#ifdef __k8__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_K8S =\n"
        "#ifdef __k8\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_FDEC = __FLT_DECIMAL_DIG__,\n"
        "  M_DDEC = __DBL_DECIMAL_DIG__,\n"
        "  M_LDBL_MANT = __LDBL_MANT_DIG__,\n"
        "  M_LDBL_DIG = __LDBL_DIG__,\n"
        "  M_LDBL_MIN_EXP = __LDBL_MIN_EXP__,\n"
        "  M_LDBL_MIN_10_EXP = __LDBL_MIN_10_EXP__,\n"
        "  M_LDBL_MAX_EXP = __LDBL_MAX_EXP__,\n"
        "  M_LDBL_MAX_10_EXP = __LDBL_MAX_10_EXP__,\n"
        "  M_LDBL_DEC = __LDBL_DECIMAL_DIG__,\n"
        "  M_DEC = __DECIMAL_DIG__,\n"
        "  M_LDBL_DENORM = __LDBL_HAS_DENORM__,\n"
        "  M_LDBL_INF = __LDBL_HAS_INFINITY__,\n"
        "  M_LDBL_NAN = __LDBL_HAS_QUIET_NAN__,\n"
        "  M_LDBL_MAXSZ = sizeof(__LDBL_MAX__),\n"
        "  M_LDBL_NORMSZ = sizeof(__LDBL_NORM_MAX__),\n"
        "  M_LDBL_MINSZ = sizeof(__LDBL_MIN__),\n"
        "  M_LDBL_EPSSZ = sizeof(__LDBL_EPSILON__),\n"
        "  M_LDBL_DENORMSZ = sizeof(__LDBL_DENORM_MIN__),\n"
        "  M_F128SZ = __SIZEOF_FLOAT128__,\n"
        "  M_SYNC4 =\n"
        "#ifdef __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_ATLOCK = __GCC_ATOMIC_CHAR16_T_LOCK_FREE,\n"
        "  M_TESTVAL =\n"
        "#ifdef __GCC_ATOMIC_TEST_AND_SET_TRUEVAL\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SYNC16 =\n"
        "#ifdef __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_NOATOMICS = __STDC_NO_ATOMICS__,\n"
        "  M_LEAST8W = __INT_LEAST8_WIDTH__,\n"
        "  M_FLT16 =\n"
        "#ifdef __FLT16_MANT_DIG__\n"
        "    __FLT16_MANT_DIG__\n"
        "#else\n"
        "    0\n"
        "#endif\n"
        "    ,\n"
        "  M_REDEF =\n"
        "#ifdef __PRAGMA_REDEFINE_EXTNAME\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_ASMFLAG =\n"
        "#ifdef __GCC_ASM_FLAG_OUTPUTS__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_CFIASM =\n"
        "#ifdef __GCC_HAVE_DWARF2_CFI_ASM\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_EMBED =\n"
        "#ifdef __STDC_EMBED_FOUND__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SEGFS =\n"
        "#ifdef __SEG_FS\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_SEGGS =\n"
        "#ifdef __SEG_GS\n"
        "    1\n"
        "#else\n"
        "    0\n"
        "#endif\n"
        "};\n";

    typedef struct PredefCase PredefCase;
    struct PredefCase
    {
        const char* name;
        uint8_t opt_level;
        uint8_t arch;
        uint64_t isa_on;
        uint64_t isa_off;
        bool fast_math;
        bool no_math_errno;
        int want_opt;
        int want_osz;
        int want_noinl;
        int want_fastm;
        int want_noerr;
        int want_finite;
        int want_sse42;
        int want_avx2;
        int want_512f;
        int want_vbmi;
        int want_vbmi2;
        int want_vpclmul;
        int want_pclmul;
        int want_znver5;
    };
    static const PredefCase cases[] = {
        { "-O0 x86-64", WF_OPT_O0, WF_OPT_ARCH_X86_64, 0u, 0u, false, false, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { "-O2 x86-64-v2", WF_OPT_O2, WF_OPT_ARCH_V2, 0u, 0u, false, false, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
        { "-O3 x86-64-v3", WF_OPT_O3, WF_OPT_ARCH_V3, 0u, 0u, false, false, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0 },
        // Generic x86-64-v4 MUST NOT define VBMI, VBMI2, VPCLMULQDQ, or PCLMUL (#5525/#5522)!
        { "-Os x86-64-v4", WF_OPT_OS, WF_OPT_ARCH_V4, 0u, 0u, false, true, 1, 1, 0, 0, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0 },
        // Explicit -m<isa> feature flags enable those extensions on top of x86-64-v4.
        { "-O2 v4+vbmi+vpclmul", WF_OPT_O2, WF_OPT_ARCH_V4,
          BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_VPCLMULQDQ, 0u, false, false,
          1, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 1, 0 },
        { "-Oz znver5 -mno-avx512vbmi", WF_OPT_OZ, WF_OPT_ARCH_ZNVER5, 0u, BUSTER_WF_ISA_AVX512VBMI, false, false,
          1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1 },
        { "-O2 znver5 -mno-avx512f (reverse cascade)", WF_OPT_O2, WF_OPT_ARCH_ZNVER5, 0u, BUSTER_WF_ISA_AVX512F, false, false,
          1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1 },
        // Note: predef_probe has 0 functions, so -ffast-math parses predefs cleanly without hitting fallback!
        { "-O2 -ffast-math", WF_OPT_O2, WF_OPT_ARCH_X86_64, 0u, 0u, true, true, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0 },
    };

    for (uint32_t ci = 0u; ci < (uint32_t)(sizeof(cases) / sizeof(cases[0])); ci += 1u)
    {
        const PredefCase* const tc = &cases[ci];
        WfOptCfg cfg = wf_opt_test_default_cfg();
        cfg.opt_level = tc->opt_level;
        cfg.arch = tc->arch;
        cfg.isa_on = tc->isa_on;
        cfg.isa_off = tc->isa_off;
        cfg.fast_math = tc->fast_math;
        cfg.no_math_errno = tc->no_math_errno;
        char probe_src[8192];
        snprintf(probe_src, sizeof(probe_src), "%s%s", predef_probe, target_probe);
        if (!wf_opt_test_compile_mem(probe_src, &cfg, 0u))
        {
            fprintf(stderr, "FAIL [predefs %s]: compile failed: %s\n", tc->name, t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
            ok = false;
            continue;
        }
        const char* const enames[54] = {
            "M_OPT", "M_OSZ", "M_NOINL", "M_FASTM", "M_NOERR", "M_FINITE",
            "M_SSE42", "M_AVX2", "M_AVX512F", "M_VBMI", "M_VBMI2", "M_VPCLMUL", "M_PCLMUL", "M_ZNVER5",
            "M_SSE", "M_SSE2", "M_MMX", "M_FXSR", "M_SSEM", "M_SSE2M", "M_K8", "M_K8S", "M_FDEC", "M_DDEC",
            "M_LDBL_MANT", "M_LDBL_DIG", "M_LDBL_MIN_EXP", "M_LDBL_MIN_10_EXP", "M_LDBL_MAX_EXP",
            "M_LDBL_MAX_10_EXP", "M_LDBL_DEC", "M_DEC", "M_LDBL_DENORM", "M_LDBL_INF", "M_LDBL_NAN",
            "M_LDBL_MAXSZ", "M_LDBL_NORMSZ", "M_LDBL_MINSZ", "M_LDBL_EPSSZ", "M_LDBL_DENORMSZ", "M_F128SZ",
            "M_SYNC4", "M_ATLOCK", "M_TESTVAL", "M_LEAST8W", "M_FLT16",
            "M_REDEF", "M_ASMFLAG", "M_CFIASM", "M_EMBED", "M_SEGFS", "M_SEGGS", "M_SYNC16", "M_NOATOMICS",
        };
        const int wants[54] = {
            tc->want_opt, tc->want_osz, tc->want_noinl, tc->want_fastm, tc->want_noerr, tc->want_finite,
            tc->want_sse42, tc->want_avx2, tc->want_512f, tc->want_vbmi, tc->want_vbmi2, tc->want_vpclmul, tc->want_pclmul, tc->want_znver5,
            1, 1, 1, 1, 1, 1, tc->arch == WF_OPT_ARCH_X86_64, tc->arch == WF_OPT_ARCH_X86_64, 9, 17,
            64, 18, -16381, -4931, 16384, 4932, 21, 21, 1, 1, 1,
            16, 16, 16, 16, 16, 16,
            0, 2, 0, 8, 0,
            0, 0, 0, 0, 0, 0, 0, 1,
        };
        for (uint32_t k = 0u; k < 54u; k += 1u)
        {
            const uint32_t eid = wf_opt_test_find_ident(&t_eng, enames[k]);
            const int got = eid != 0u ? wf_val_disp(t_eng.binds[eid]) : -1;
            if (got != wants[k])
            {
                fprintf(stderr, "FAIL [predefs %s]: %s got %d want %d\n", tc->name, enames[k], got, wants[k]);
                ok = false;
            }
        }
    }

    // Negative Fallback Compatibility Contract & --opt-strict / --bisect-fn tests:
    const char* const two_fns = "int f0(int x) { return x + 1; }\nint f1(int x) { return x + 2; }\n";
    typedef struct NegCase NegCase;
    struct NegCase
    {
        const char* name;
        bool opt_strict;
        bool pic;
        bool pie;
        bool debug_info;
        bool fast_math;
        uint8_t fp_contract;
        bool bisect_active;
        uint32_t bisect_lo;
        uint32_t bisect_hi;
        bool want_fail;
        const char* substr;
    };
    static const NegCase negs[] = {
        { "--opt-strict refuses fallback", true, false, false, false, false, WF_OPT_FP_CONTRACT_ON, false, 0u, 0u, true, "--opt-strict" },
        { "-fPIC refuses fallback", false, true, false, false, false, WF_OPT_FP_CONTRACT_ON, false, 0u, 0u, true, "-fPIC" },
        { "-fPIE refuses fallback", false, false, true, false, false, WF_OPT_FP_CONTRACT_ON, false, 0u, 0u, true, "-fPIE" },
        { "-g refuses fallback", false, false, false, true, false, WF_OPT_FP_CONTRACT_ON, false, 0u, 0u, true, "-g" },
        { "-ffast-math refuses fallback", false, false, false, false, true, WF_OPT_FP_CONTRACT_ON, false, 0u, 0u, true, "-ffast-math" },
        { "-ffp-contract=fast refuses fallback", false, false, false, false, false, WF_OPT_FP_CONTRACT_FAST, false, 0u, 0u, true, "-ffp-contract=fast" },
        { "--bisect-fn=1..1 --opt-strict fails on fn 1", true, false, false, false, false, WF_OPT_FP_CONTRACT_ON, true, 1u, 1u, true, "--opt-strict" },
        { "--bisect-fn=99..100 --opt-strict allows non-bisected fallback", true, false, false, false, false, WF_OPT_FP_CONTRACT_ON, true, 99u, 100u, false, NULL },
    };
    for (uint32_t ni = 0u; ni < (uint32_t)(sizeof(negs) / sizeof(negs[0])); ni += 1u)
    {
        const NegCase* const nc = &negs[ni];
        WfOptCfg cfg = wf_opt_test_default_cfg();
        cfg.opt_strict = nc->opt_strict;
        cfg.pic = nc->pic;
        cfg.pie = nc->pie;
        cfg.debug_info = nc->debug_info;
        cfg.fast_math = nc->fast_math;
        cfg.fp_contract = nc->fp_contract;
        cfg.bisect_active = nc->bisect_active;
        cfg.bisect_lo = nc->bisect_lo;
        cfg.bisect_hi = nc->bisect_hi;
        const bool compiled = wf_opt_test_compile_mem(two_fns, &cfg, 0u);
        if (nc->want_fail)
        {
            if (compiled || t_eng.fail_reason == NULL || strstr(t_eng.fail_reason, nc->substr) == NULL)
            {
                fprintf(stderr, "FAIL [neg %s]: compiled=%d reason='%s' want substr '%s'\n",
                        nc->name, compiled ? 1 : 0, t_eng.fail_reason != NULL ? t_eng.fail_reason : "(null)", nc->substr);
                ok = false;
            }
        }
        else if (!compiled)
        {
            fprintf(stderr, "FAIL [neg %s]: unexpectedly failed: %s\n",
                    nc->name, t_eng.fail_reason != NULL ? t_eng.fail_reason : "(null)");
            ok = false;
        }
    }

    // Complex types compile as with buster-cc (#5956): the feature macro is undefined, and a declaration that nothing
    // uses, such as those in clang's avx512fp16intrin.h, doesn't fail the unit.
    {
        const char* const complex_cases[5] = {
            "#ifdef __STDC_NO_COMPLEX__\n#error __STDC_NO_COMPLEX__ is defined\n#endif\nint f(void) { return 0; }\n",
            "double _Complex g_cx = 1.0 + 2.0i;\nfloat _Complex g_cf = 0x1p+5i;\nlong double _Complex g_cl;\n",
            "#define STR(x) #x\n#define IGNORE(x) 0\nconst char *g_str = STR(1.0iF);\nint g_unused = IGNORE(1.0i);\n",
            "static __inline__ int half(_Float16 _Complex h) { return sizeof(h); }\nint f(int x) { return x; }\n",
            "double f(double _Complex z) { return __real__ z; }\ndouble _Complex g(double x) { return x * 1.0i; }\n",
        };
        for (uint32_t ci = 0u; ci < 5u; ci += 1u)
        {
            const WfOptCfg complex_cfg = wf_opt_test_default_cfg();
            if (!wf_opt_test_compile_mem(complex_cases[ci], &complex_cfg, 0u))
            {
                fprintf(stderr, "FAIL [complex %u]: %s\n", ci, t_eng.fail_reason != NULL ? t_eng.fail_reason : "(null)");
                ok = false;
            }
        }
    }
    // Unknown __builtin_* names must be refused before a call of an undefined function is made (#5567), in buster-cc's words,
    // while -O0's builtins stay accepted.
    {
        const char* const unknown_builtin_cases[2] = {
            "int f(void) { return (int)__builtin_readcyclecounter(); }\n",
            "int f(void) { return __builtin_reduce_add(0); }\n",
        };
        const char* const unknown_builtin_names[2] = {
            "__builtin_readcyclecounter",
            "__builtin_reduce_add",
        };
        const WfOptCfg bcfg = wf_opt_test_default_cfg();
        for (uint32_t bi = 0u; bi < 2u; bi += 1u)
        {
            const bool compiled_bad = wf_opt_test_compile_mem(unknown_builtin_cases[bi], &bcfg, 0u);
            if (compiled_bad || t_eng.fail_reason == NULL ||
                strstr(t_eng.fail_reason, unknown_builtin_names[bi]) == NULL ||
                strstr(t_eng.fail_reason, "unknown builtin") == NULL)
            {
                fprintf(stderr, "FAIL [unknown_builtin %s]: compiled=%d reason='%s'\n",
                        unknown_builtin_names[bi], compiled_bad ? 1 : 0,
                        t_eng.fail_reason != NULL ? t_eng.fail_reason : "(null)");
                ok = false;
            }
        }
        const char* const supported_builtins =
            "int f(int x) { return __builtin_clz(x) + __builtin_popcount(x) + __builtin_expect(x, 1); }\n";
        if (!wf_opt_test_compile_mem(supported_builtins, &bcfg, 0u))
        {
            fprintf(stderr, "FAIL [unknown_builtin supported]: compile failed: %s\n",
                    t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
            ok = false;
        }
    }

    // CLI parser unit checks: valid flags + invalid -march / --bisect-fn diagnostics.
    WfCli cli;
    WfOptCfg ccfg;
    memset(&cli, 0, sizeof(cli));
    memset(&ccfg, 0, sizeof(ccfg));
    cli.tool = "wf_opt_test";
    char* argv_ok[] = {
        "buster-opt", "--wf-opt", "-O3", "-march=x86-64-v4", "-mavx512vbmi", "-mvpclmulqdq",
        "-ffp-contract=off", "-fno-math-errno", "-fno-strict-aliasing", "-fwrapv",
        "--opt-strict", "--opt-verify=checks.jsonl", "--bisect-fn=2..7", "-c", "dummy.c", NULL,
    };
    for (int i = 1; argv_ok[i] != NULL; i += 1)
    {
        if (!wf_opt_cli_take(&cli, &ccfg, 15, argv_ok, &i))
        {
            wf_cli_take(&cli, 15, argv_ok, &i);
        }
    }
    if (cli.error_count != 0u || ccfg.opt_level != WF_OPT_O3 || ccfg.arch != WF_OPT_ARCH_V4 ||
        ccfg.fp_contract != WF_OPT_FP_CONTRACT_OFF || !ccfg.no_math_errno ||
        !ccfg.strict_aliasing_explicit || ccfg.strict_aliasing || !ccfg.wrapv ||
        !ccfg.opt_strict || !ccfg.opt_verify || ccfg.record_path == NULL || strcmp(ccfg.record_path, "checks.jsonl") != 0 || !ccfg.bisect_active || ccfg.bisect_lo != 2u || ccfg.bisect_hi != 7u ||
        (ccfg.isa_on & (BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_VPCLMULQDQ)) !=
            (BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_VPCLMULQDQ))
    {
        fprintf(stderr, "FAIL [cli]: valid opt CLI parsing mismatch (errors=%u)\n", cli.error_count);
        ok = false;
    }

    // C edition and strictness CLI parser checks (#6740): documented aliases, -ansi, last-option-wins, unknown/C2Y rejection.
    {
        typedef struct StdCliCase StdCliCase;
        struct StdCliCase
        {
            const char* f0;
            const char* f1;
            uint8_t want_std;
            bool want_strict;
            bool want_err;
        };
        static const StdCliCase std_cases[] = {
            { NULL, NULL, WF_C_STD_DEFAULT, false, false },
            { "-ansi", NULL, WF_C_STD_90, true, false },
            { "-std=c89", NULL, WF_C_STD_90, true, false },
            { "-std=c90", NULL, WF_C_STD_90, true, false },
            { "-std=iso9899:1990", NULL, WF_C_STD_90, true, false },
            { "-std=gnu89", NULL, WF_C_STD_90, false, false },
            { "-std=gnu90", NULL, WF_C_STD_90, false, false },
            { "-std=iso9899:199409", NULL, WF_C_STD_95, true, false },
            { "-std=c23", NULL, WF_C_STD_23, true, false },
            { "-std=c2x", NULL, WF_C_STD_23, true, false },
            { "-std=iso9899:2024", NULL, WF_C_STD_23, true, false },
            { "-std=gnu23", NULL, WF_C_STD_23, false, false },
            { "-std=gnu2x", NULL, WF_C_STD_23, false, false },
            { "-ansi", "-std=c23", WF_C_STD_23, true, false },
            { "-std=c23", "-ansi", WF_C_STD_90, true, false },
            { "-std=c17", "-std=gnu23", WF_C_STD_23, false, false },
            { "-std=c90", "-std=gnu90", WF_C_STD_90, false, false },
            { "-std=c2y", NULL, WF_C_STD_DEFAULT, false, true },
            { "-std=gnu2y", NULL, WF_C_STD_DEFAULT, false, true },
            { "-std=c95", NULL, WF_C_STD_DEFAULT, false, true },
            { "-std=bogus", NULL, WF_C_STD_DEFAULT, false, true },
        };
        for (uint32_t si = 0u; si < (uint32_t)(sizeof(std_cases) / sizeof(std_cases[0])); si += 1u)
        {
            WfCli scli;
            WfOptCfg scfg;
            memset(&scli, 0, sizeof(scli));
            memset(&scfg, 0, sizeof(scfg));
            scli.tool = "wf_opt_test";
            char* sav[6];
            int sac = 0;
            sav[sac++] = "buster-opt";
            sav[sac++] = "-O2";
            if (std_cases[si].f0 != NULL)
            {
                sav[sac++] = (char*)std_cases[si].f0;
            }
            if (std_cases[si].f1 != NULL)
            {
                sav[sac++] = (char*)std_cases[si].f1;
            }
            sav[sac++] = "-c";
            sav[sac++] = "dummy.c";
            for (int k = 1; k < sac; k += 1)
            {
                if (!wf_opt_cli_take(&scli, &scfg, sac, sav, &k))
                {
                    wf_cli_take(&scli, sac, sav, &k);
                }
            }
            const bool has_err = scli.error_count != 0u;
            if (has_err != std_cases[si].want_err ||
                (!has_err && (scli.c_std != std_cases[si].want_std || scli.strict_ansi != std_cases[si].want_strict)))
            {
                fprintf(stderr, "FAIL [cli std %u]: err=%u std=%u strict=%d\n",
                        si, scli.error_count, (unsigned)scli.c_std, (int)scli.strict_ansi);
                ok = false;
            }
        }
    }

    if (ok)
    {
        printf("  [opt1_cli_predefs_and_fallback] PASS (8 predef profiles + 8 fallback/strict/bisect + 2 unknown-builtin refusals + CLI)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 9: #pragma STDC FP_CONTRACT / FENV_ACCESS capture + Multi-Unit Warm Reset
// ---------------------------------------------------------------------------
static bool test_opt1_pragma_and_batch_reset(void)
{
    bool ok = true;
    const char* const u1 =
        "#pragma STDC FP_CONTRACT OFF\n"
        "double f_off(double a, double b, double c) { return a * b + c; }\n"
        "#pragma STDC FP_CONTRACT ON\n"
        "#pragma STDC FENV_ACCESS ON\n"
        "double f_on_fenv(double a, double b, double c) { return a * b + c; }\n"
        "#pragma STDC FP_CONTRACT DEFAULT\n"
        "#pragma STDC FENV_ACCESS OFF\n"
        "double f_default(double a, double b, double c) { return a * b + c; }\n";
    const char* const u2 =
        "const volatile int g_u2 = 42;\n"
        "int f_u2(int x) { return x + g_u2; }\n";

    WfOptCfg cfg = wf_opt_test_default_cfg();
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    if (!wf_opt_test_compile_mem(u1, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [pragma_batch]: unit 1 failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        const WfOptFnDesc* const f0 = wf_opt_test_find_fn(&t_eng, "f_off");
        const WfOptFnDesc* const f1 = wf_opt_test_find_fn(&t_eng, "f_on_fenv");
        const WfOptFnDesc* const f2 = wf_opt_test_find_fn(&t_eng, "f_default");
        if (f0 == NULL || f0->fp_contract != WF_OPT_FP_CONTRACT_OFF || f0->fenv_access != 0u)
        {
            fprintf(stderr, "FAIL [pragma_batch]: f_off pragma state mismatch\n");
            ok = false;
        }
        if (f1 == NULL || f1->fp_contract != WF_OPT_FP_CONTRACT_ON || f1->fenv_access != 1u)
        {
            fprintf(stderr, "FAIL [pragma_batch]: f_on_fenv pragma state mismatch\n");
            ok = false;
        }
        if (f2 == NULL || f2->fp_contract != WF_OPT_FP_CONTRACT_ON || f2->fenv_access != 0u)
        {
            fprintf(stderr, "FAIL [pragma_batch]: f_default pragma state mismatch\n");
            ok = false;
        }

        // Reuse the SAME WfEngine + WfOptCtx across a warm reset (multi-unit batch path).
        wf_engine_reset_warm(&t_eng);
        if (!wf_load_source_buf_into_slab(&t_eng, "opt_test_u2.c", (const uint8_t*)u2, (uint64_t)strlen(u2)) ||
            !wf_compile_memory(&t_eng, false))
        {
            fprintf(stderr, "FAIL [pragma_batch]: unit 2 warm reset compile failed: %s\n",
                    t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
            ok = false;
        }
        else
        {
            if (t_opt.store.fn_count != 1u || wf_opt_test_find_fn(&t_eng, "f_u2") == NULL ||
                wf_opt_test_find_fn(&t_eng, "f_off") != NULL)
            {
                fprintf(stderr, "FAIL [pragma_batch]: stale functions leaked across warm reset (fn_count=%u)\n",
                        t_opt.store.fn_count);
                ok = false;
            }
            const WfOptType* const gt = wf_opt_test_type_of(&t_eng, "g_u2");
            if (gt == NULL || gt->kind != WF_OPT_TY_INT ||
                gt->quals != (BUSTER_WF_OPT_Q_CONST | BUSTER_WF_OPT_Q_VOLATILE))
            {
                fprintf(stderr, "FAIL [pragma_batch]: unit 2 qualifier metadata lost after warm reset\n");
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_pragma_and_batch_reset] PASS\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 10: pragmas inside a body (#6124). The floating-point ones hold for the whole function and no other, and may only take a
// permission away. A pack, or a visibility push whose pop is outside, holds for what follows the function, as the unit's own
// _Static_assert's check.
// ---------------------------------------------------------------------------
static bool test_opt1_body_pragmas(void)
{
    typedef struct WfPragmaRow WfPragmaRow;
    struct WfPragmaRow
    {
        const char* fn;
        uint8_t contract;
        uint8_t fenv;
        uint8_t pack;
    };
    static const WfPragmaRow rows[] = {
        { "none", WF_OPT_FP_CONTRACT_ON, 0u, 0u },
        { "body_fenv", WF_OPT_FP_CONTRACT_ON, 1u, 0u },
        { "body_off", WF_OPT_FP_CONTRACT_OFF, 0u, 0u },
        { "body_both", WF_OPT_FP_CONTRACT_OFF, 1u, 0u },
        { "after", WF_OPT_FP_CONTRACT_ON, 0u, 0u },
        { "stricter", WF_OPT_FP_CONTRACT_OFF, 1u, 0u },
        { "opens", WF_OPT_FP_CONTRACT_ON, 0u, 0u },
        { "closes", WF_OPT_FP_CONTRACT_ON, 0u, 1u },
        { "sets", WF_OPT_FP_CONTRACT_ON, 0u, 0u },
        { "under", WF_OPT_FP_CONTRACT_ON, 0u, 2u },
        { "hides", WF_OPT_FP_CONTRACT_ON, 0u, 0u },
    };
    // A long body, whose pragma is past its first 64 tokens.
    const char* const unit =
        "double none(double a, double b) { return a * b + a; }\n"
        "double body_fenv(double a, double b) { double r = a / b; {\n#pragma STDC FENV_ACCESS ON\n r += b; } return r; }\n"
        "double body_off(double a, double b) {\n#pragma STDC FP_CONTRACT OFF\n return a * b + a; }\n"
        "double body_both(double a, double b) { a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b; a += b;\n"
        " a += b; a += b; a += b; a += b; a += b; { _Pragma(\"STDC FP_CONTRACT OFF\") a = a * b + a; } {\n#pragma STDC FENV_ACCESS ON\n a /= b; } return a; }\n"
        "double after(double a, double b) { return a * b + a; }\n"
        "#pragma STDC FENV_ACCESS ON\n#pragma STDC FP_CONTRACT OFF\n"
        "double stricter(double a, double b) {\n#pragma STDC FENV_ACCESS OFF\n#pragma STDC FP_CONTRACT ON\n return a * b + a; }\n"
        "#pragma STDC FENV_ACCESS OFF\n#pragma STDC FP_CONTRACT DEFAULT\n"
        "int opens(void) {\n#pragma pack(push, 1)\n struct S { char c; double d; }; return sizeof(struct S); }\n"
        "struct Between { char c; double d; };\n_Static_assert(sizeof(struct Between) == 9, \"a push in a body\");\n"
        "int closes(void) {\n#pragma pack(pop)\n struct S { char c; double d; }; return sizeof(struct S); }\n"
        "struct Closed { char c; double d; };\n_Static_assert(sizeof(struct Closed) == 16, \"a pop in a body\");\n"
        "int sets(void) {\n#pragma pack(2)\n return 1; }\n"
        "struct Set { char c; double d; };\n_Static_assert(sizeof(struct Set) == 10, \"a pack in a body\");\n"
        "int under(void) { struct S { char c; double d; }; return sizeof(struct S); }\n#pragma pack()\n"
        "int hides(void) {\n#pragma GCC visibility push(hidden)\n return 1; }\nint hidden(void) { return 2; }\n#pragma GCC visibility pop\n";
    WfOptCfg cfg = wf_opt_test_default_cfg();
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    bool ok = wf_opt_test_compile_mem(unit, &cfg, 0u);
    if (!ok)
    {
        fprintf(stderr, "FAIL [body_pragmas]: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
    }
    for (uint32_t i = 0u; i < sizeof(rows) / sizeof(rows[0]) && ok; i += 1u)
    {
        const WfOptFnDesc* const f = wf_opt_test_find_fn(&t_eng, rows[i].fn);
        if (f == NULL || f->fp_contract != rows[i].contract || f->fenv_access != rows[i].fenv || f->pragma_pack != rows[i].pack)
        {
            fprintf(stderr, "FAIL [body_pragmas]: %s has contraction %u, FENV_ACCESS %u and packing %u\n", rows[i].fn, f != NULL ? f->fp_contract : 255u,
                    f != NULL ? f->fenv_access : 255u, f != NULL ? f->pragma_pack : 255u);
            ok = false;
        }
    }
    return ok;
}

// The loops that copy a body's tokens and look for names in them, for every length up to three vectors and more, with BUSTER_WF_TILE_PAD tokens
// between the last one and a page that nothing may touch. Behind the last token are an identifier and a pragma that don't count.
static bool test_opt1_store_tokens(void)
{
    enum
    {
        MOST = 200,
        PAGE = 4096,
        IDS = 4096,
    };
    const char* why = NULL;
    uint8_t* const map = (uint8_t*)mmap(NULL, 8u * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    static uint8_t to_kinds[MOST + 2u * BUSTER_WF_TILE_PAD];
    static uint32_t to_datas[MOST + 2u * BUSTER_WF_TILE_PAD];
    static uint8_t is[IDS + 1u];
    if (map == MAP_FAILED || mprotect(map + PAGE, PAGE, PROT_NONE) != 0 || mprotect(map + 7u * PAGE, PAGE, PROT_NONE) != 0)
    {
        why = "no memory";
    }
    uint32_t seed = 1u;
    for (uint32_t n = 1u; n <= MOST && why == NULL; n += 1u)
    {
        uint8_t* const kinds = map + PAGE - (n + BUSTER_WF_TILE_PAD);
        uint32_t* const datas = (uint32_t*)(void*)(map + 7u * PAGE) - (n + BUSTER_WF_TILE_PAD);
        uint32_t highest = 0u;
        const uint32_t pragma_at = n % 3u == 0u ? n / 3u : n;
        const uint32_t attribute_at = n % 5u == 0u ? n - 1u - n / 5u : n;
        for (uint32_t i = 0u; i < n + BUSTER_WF_TILE_PAD; i += 1u)
        {
            seed = seed * 1103515245u + 12345u;
            const bool ident = (seed >> 16 & 3u) != 0u || i + 1u == n;
            kinds[i] = (uint8_t)(i == pragma_at ? WF_TOK_PRAGMA_PACK : i == attribute_at ? WF_TOK_KW_ATTRIBUTE : ident ? WF_TOK_IDENT : WF_TOK_INT);
            datas[i] = i >= n ? IDS : 1u + (seed >> 18) % (IDS - 2u);
            highest = i < n && kinds[i] == WF_TOK_IDENT && datas[i] > highest ? datas[i] : highest;
        }
        WfOptUnitStore s = { .tok_kind = to_kinds, .tok_data = to_datas, .name_is = is, .name_floor = IDS / 2u };
        const uint32_t holds = wf_opt_store_tokens(&s, 0u, 0u, kinds, datas, n);
        memset(is, 0, sizeof(is));
        WfOptLateNames late;
        late.count = 0u;
        wf_opt_mark_names(&s, &late, kinds, datas, n);
        wf_opt_mark_late_names(&s, &late);
        bool marked = true;
        for (uint32_t id = 0u; id <= IDS; id += 1u)
        {
            bool named = false;
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                named = named || (kinds[i] == WF_TOK_IDENT && datas[i] == id && id > s.name_floor);
            }
            marked = marked && named == (is[id] != 0u);
        }
        why = memcmp(to_kinds, kinds, n) != 0 || memcmp(to_datas, datas, (size_t)n * sizeof(uint32_t)) != 0 ? "a token isn't copied"
              : ((holds & BUSTER_WF_OPT_BODY_PRAGMA) != 0u) != (pragma_at < n)                             ? "the pragma"
              : ((holds & BUSTER_WF_OPT_BODY_ATTRIBUTE) != 0u) != (attribute_at < n)                       ? "the attribute"
              : s.name_top != highest || wf_opt_highest_name(kinds, datas, n) != highest                    ? "the highest name"
              : !marked                                                                                       ? "the marks"
                                                                                                              : NULL;
        if (why != NULL)
        {
            fprintf(stderr, "FAIL [opt1_store_tokens]: %s, for %u tokens\n", why, n);
        }
    }
    if (map != MAP_FAILED)
    {
        munmap(map, 8u * PAGE);
    }
    if (why == NULL)
    {
        printf("  [opt1_store_tokens] PASS (bodies of 1 to 200 tokens in front of a guard page)\n");
    }
    return why == NULL;
}

// ---------------------------------------------------------------------------
// Test 12: where a declarator and its initializer end, and where a parenthesis closes. Each case also runs with up to 130 names put in at each place, which change nothing but
// the distance, so that every token comes to stand at each place in a block of 64.
// ---------------------------------------------------------------------------
static bool test_opt1_decl_item_end(void)
{
    static const struct
    {
        const char* tokens;  // `i` is a name
        uint32_t header_end;
        uint32_t item_end;
        uint32_t closes; // where the first `(` does, or 0 if none does
    } cases[] = {
        { "i", 1u, 1u, 0u },
        { "i;", 1u, 1u, 0u },
        { "i,i", 1u, 1u, 0u },
        { "=i,i", 0u, 2u, 0u },
        { "i=,i", 1u, 2u, 0u },
        { "i=i", 1u, 3u, 0u },
        { "i(i,i)i((i(i,i,i)))", 19u, 19u, 5u }, // a prototype and its __attribute__
        { "i(i,i)i((i)),i", 12u, 12u, 5u },
        { "i(((i)))(i),i", 11u, 11u, 7u },
        { "i((i),i),i", 8u, 8u, 7u },
        { "i=i(i,i),i", 1u, 8u, 7u },
        { "i=(i,i)=i,i", 1u, 9u, 6u }, // only the first `=` counts,
        { "i(i;i=i),i=i", 8u, 8u, 7u }, // and none in parentheses
        { "i[i,i]={i,{i;i},i},i", 6u, 18u, 0u },
        { "i={i}{i,i},i", 1u, 10u, 0u },
        { "i=({i,i;}),i", 1u, 10u, 9u },
        { "i{i,i;},i", 7u, 7u, 0u },
        { "i={i,i", 1u, 6u, 0u }, // What isn't closed goes on to the end,
        { "i((i,i", 6u, 6u, 0u },
        { "i([)i,i", 7u, 7u, 3u },
        { "i{(},i", 6u, 6u, 0u },
        { "i={(},i", 1u, 5u, 0u }, // but an initializer ends with its brace.
        { "i([i,i)],i", 8u, 8u, 6u }, // each kind is counted by itself,
        { "i)](i,i),i", 8u, 8u, 7u }, // and what wasn't opened isn't closed.
        { "i(),i", 3u, 3u, 2u },      // empty parens: `)` at offset 0
        { "i(", 2u, 2u, 0u },         // `(` at end of slice: p == limit
    };
    enum
    {
        MOST = 130,
        FROM = 3,
        SIZE = 2 * BUSTER_WF_TILE_PAD + MOST + 64,
    };
    static WfTile tile;
    static uint8_t kinds[SIZE];
    bool ok = true;
    uint32_t runs = 0u;
    tile.kind = kinds;
    tile.semi_mask = tile.backing.semis;
    tile.top_end_mask = tile.backing.ends;
    for (uint32_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); c += 1u)
    {
        const uint32_t n = (uint32_t)strlen(cases[c].tokens);
        for (uint32_t place = 0u; place <= n; place += 1u)
        {
            for (uint32_t names = 0u; names <= MOST && ok; names += 1u)
            {
                uint32_t depth = 0u;
                // `,` in front and behind: neither is part of it.
                memset(kinds, WF_TOK_COMMA, sizeof(kinds));
                memset(tile.top_end_mask, 0, (SIZE + 63u) / 64u * sizeof(uint64_t));
                tile.top_end_mask[(SIZE + 63u) / 64u] = ~UINT64_C(0); // which ends every search, as in a real tile
                for (uint32_t i = 0u; i < n + names; i += 1u)
                {
                    const bool put_in = i >= place && i < place + names;
                    const char t = put_in ? 'i' : cases[c].tokens[i < place ? i : i - names];
                    const uint32_t at = FROM + i;
                    kinds[at] = (uint8_t)(t == '(' ? WF_TOK_LPAREN : t == ')' ? WF_TOK_RPAREN : t == '[' ? WF_TOK_LBRACKET : t == ']' ? WF_TOK_RBRACKET
                                          : t == '{' ? WF_TOK_LBRACE : t == '}' ? WF_TOK_RBRACE : t == ',' ? WF_TOK_COMMA : t == ';' ? WF_TOK_SEMI
                                          : t == '=' ? WF_TOK_ASSIGN : WF_TOK_IDENT);
                    depth += t == '{' ? 1u : 0u;
                    depth -= t == '}' ? 1u : 0u;
                    tile.top_end_mask[at / 64u] |= (uint64_t)(t == '}' && depth == 0u) << (at % 64u);
                }
                const uint32_t want_header = cases[c].header_end + (cases[c].header_end >= place ? names : 0u);
                const uint32_t want_end = cases[c].item_end + (cases[c].item_end >= place ? names : 0u);
                uint32_t header = 0u;
                const uint32_t end = wf_opt_decl_item_end(&tile, FROM, FROM + n + names, &header) - FROM;
                runs += 1u;
                // The first `(` closes where the case says, or not at all.
                const char* const open = strchr(cases[c].tokens, '(');
                const uint32_t after = open != NULL ? (uint32_t)(open - cases[c].tokens) + 1u : 0u;
                const uint32_t closes = cases[c].closes != 0u ? cases[c].closes : n;
                const uint32_t want_close = closes + (closes >= place ? names : 0u);
                const uint32_t from = FROM + after + (after > place ? names : 0u);
                if (open != NULL && wf_opt_find_matching_rparen(kinds, from, FROM + n + names) - FROM != want_close)
                {
                    fprintf(stderr, "FAIL [opt1_decl_item_end]: %s with %u names at %u closes at %u, want %u\n", cases[c].tokens, names, place,
                            wf_opt_find_matching_rparen(kinds, from, FROM + n + names) - FROM, want_close);
                    ok = false;
                }
                if (end != want_end || header - FROM != want_header)
                {
                    fprintf(stderr, "FAIL [opt1_decl_item_end]: %s with %u names at %u ends at %u and %u, want %u and %u\n", cases[c].tokens, names, place,
                            header - FROM, end, want_header, want_end);
                    ok = false;
                }
            }
        }
    }
    if (ok)
    {
        printf("  [opt1_decl_item_end] PASS (%u token lists)\n", runs);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 13: BUSTER_WF_CHECK_LABELS' check of prologues (#6396): .eh_frame says of the optimizer's functions what it says of -O0's, though they have blocks
// behind the `leave; ret`, no `sub` or no end. A function of -O0's with any of these is refused, in buster-opt too, where some of the
// unit's functions are the one and some the other.
// ---------------------------------------------------------------------------
static bool test_opt1_prologue_check(void)
{
    bool ok = true;
#if BUSTER_WF_CHECK_LABELS
    static const struct
    {
        const char* name;
        uint8_t code[32];
        uint8_t size;
        uint8_t pushes;
        bool base;      // -O0's may be so
        bool optimized; // the optimizer's may
    } cases[] = {
        { "ordinary", { 0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x48u, 0x81u, 0xecu, 0x10u, 0u, 0u, 0u, 0xc9u, 0xc3u }, 14u, 0u, true, true },
        { "two pushes", { 0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x40u, 0x53u, 0x41u, 0x55u, 0x48u, 0x83u, 0xecu, 0x10u, 0xc9u, 0xc3u }, 15u, 2u, true, true },
        { "a block behind the end", { 0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x48u, 0x83u, 0xecu, 0x40u, 0xc9u, 0xc3u, 0xebu, 0xf0u }, 13u, 0u, false, true },
        { "no frame", { 0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x31u, 0xc0u, 0xc9u, 0xc3u }, 9u, 0u, false, true },
        { "no end", { 0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x48u, 0x83u, 0xecu, 0x10u, 0x0fu, 0x0bu }, 11u, 0u, false, true },
        { "another prologue", { 0x55u, 0x48u, 0x89u, 0xe5u, 0x48u, 0x81u, 0xecu, 0x10u, 0u, 0u, 0u, 0xc9u, 0xc3u }, 13u, 0u, false, false },
    };
    const uint32_t count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    const __m128i pattern = _mm_load_si128((const __m128i*)(const void*)wf_eh_prologue_pattern);
    // Functions at 0, 64, 128 and so on, of which every second one is the optimizer's: each case is once one and once the other.
    wf_eh_optimized_count = 0u;
    for (uint32_t i = 0u; i < 2u * count; i += 2u)
    {
        wf_eh_note_optimized(64u * i);
    }
    for (uint32_t i = 0u; i < 2u * count && ok; i += 1u)
    {
        uint32_t valid = 1u;
        const uint32_t optimized = wf_eh_is_optimized(64u * i);
        const uint32_t pushes = wf_eh_prologue_assigned(cases[i / 2u].code, cases[i / 2u].size, &valid, pattern, optimized);
        const bool wanted = (i & 1u) == 0u ? cases[i / 2u].optimized : cases[i / 2u].base;
        ok = optimized == ((i & 1u) ^ 1u) && (valid != 0u) == wanted && (!wanted || pushes == cases[i / 2u].pushes);
        if (!ok)
        {
            fprintf(stderr, "FAIL [opt1_prologue_check]: %s as %s: valid %u, %u pushes\n", cases[i / 2u].name, (i & 1u) == 0u ? "the optimizer's" : "-O0's", valid, pushes);
        }
    }
    ok = ok && wf_eh_is_optimized(64u * 2u * count) == 0u && wf_eh_is_optimized(16u) == 0u;
    wf_eh_optimized_count = 0u;
    if (ok)
    {
        printf("  [opt1_prologue_check] PASS (%u prologues and ends, each as -O0's and as the optimizer's)\n", count);
    }
#endif
    return ok;
}

// ---------------------------------------------------------------------------
// Test 14: C edition, strictness and trigraph isolation across warm resets (#6740)
// ---------------------------------------------------------------------------
static bool test_opt1_c_std_isolation(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_opt_c_std_XXXXXX";
    if (mkdtemp(dir) != NULL)
    {
        char hdr_path[PATH_MAX];
        char unit_path[PATH_MAX];
        char inc_flag[PATH_MAX];
        snprintf(hdr_path, sizeof(hdr_path), "%s/shared.h", dir);
        snprintf(unit_path, sizeof(unit_path), "%s/unit.c", dir);
        snprintf(inc_flag, sizeof(inc_flag), "-I%s", dir);
        static const char hdr_src[] =
            "static const char opt_hdr_tri[] = \"\?\?=\";\n"
            "#ifdef __STDC_VERSION__\n"
            "#if __STDC_VERSION__ == 199409L\n"
            "#define OPT_VER 1\n"
            "#elif __STDC_VERSION__ == 199901L\n"
            "#define OPT_VER 2\n"
            "#elif __STDC_VERSION__ == 201112L\n"
            "#define OPT_VER 3\n"
            "#elif __STDC_VERSION__ == 201710L\n"
            "#define OPT_VER 4\n"
            "#elif __STDC_VERSION__ == 202311L\n"
            "#define OPT_VER 5\n"
            "#else\n"
            "#define OPT_VER 6\n"
            "#endif\n"
            "#else\n"
            "#define OPT_VER 0\n"
            "#endif\n"
            "#ifdef __STRICT_ANSI__\n"
            "#define OPT_STRICT 1\n"
            "#else\n"
            "#define OPT_STRICT 0\n"
            "#endif\n"
            "#ifdef linux\n"
            "#define OPT_LINUX 1\n"
            "#else\n"
            "#define OPT_LINUX 0\n"
            "#endif\n";
        static const char unit_src[] =
            "#include \"shared.h\"\n"
            "static const char opt_main_tri[] = \"\?\?=\";\n"
            "#ifdef __STRICT_ANSI__\n"
            "static int opt_iso_kw(void) { int asm = 1; return asm; }\n"
            "#else\n"
            "static int opt_iso_kw(void) { typeof(1) x = 1; return x; }\n"
            "#endif\n"
            "enum {\n"
            "    OPT_ISO_CODE = (int)sizeof(CLI_TRI) * 1000000 + OPT_VER * 100000 + OPT_STRICT * 10000 +\n"
            "                   OPT_LINUX * 1000 + __STDC_HOSTED__ * 100 +\n"
            "                   (int)sizeof(opt_hdr_tri) * 10 + (int)sizeof(opt_main_tri)\n"
            "};\n"
            "int opt_iso_fn(void) { return OPT_ISO_CODE + opt_iso_kw(); }\n";
        FILE* const hf = fopen(hdr_path, "wb");
        FILE* const uf = fopen(unit_path, "wb");
        const bool wrote = hf != NULL && uf != NULL &&
                           fwrite(hdr_src, 1u, sizeof(hdr_src) - 1u, hf) == sizeof(hdr_src) - 1u &&
                           fwrite(unit_src, 1u, sizeof(unit_src) - 1u, uf) == sizeof(unit_src) - 1u;
        if (hf != NULL)
        {
            fclose(hf);
        }
        if (uf != NULL)
        {
            fclose(uf);
        }
        if (wrote)
        {
            wf_engine_destroy(&t_eng);
            memset(&t_eng, 0, sizeof(t_eng));
            memset(&t_opt, 0, sizeof(t_opt));
            WfOptCfg cfg = wf_opt_test_default_cfg();
            if (wf_engine_init_ex(&t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH) &&
                wf_opt_init_cold(&t_eng, &t_opt, &cfg))
            {
                t_eng.batch_mode = true;
                typedef struct OptIsoStep OptIsoStep;
                struct OptIsoStep
                {
                    const char* f0;
                    const char* f1;
                    bool reset_before_apply;
                    int want;
                };
                static const OptIsoStep steps[] = {
                    { "-std=c17", NULL, false, 2410122 },
                    { "-std=c23", NULL, false, 4510144 },
                    { "-std=c90", NULL, true, 2010122 },
                    { "-std=gnu90", NULL, false, 4001144 },
                    { "-std=iso9899:199409", NULL, true, 2110122 },
                    { "-std=gnu17", NULL, false, 4401144 },
                    { "-std=c23", "-ffreestanding", false, 4510044 },
                    { "-std=c23", "-fhosted", true, 4510144 },
                };
                ok = true;
                for (uint32_t s = 0u; ok && s < (uint32_t)(sizeof(steps) / sizeof(steps[0])); s += 1u)
                {
                    if (s != 0u && steps[s].reset_before_apply)
                    {
                        wf_engine_reset_warm(&t_eng);
                    }
                    WfCli scli;
                    memset(&scli, 0, sizeof(scli));
                    scli.tool = "buster-opt";
                    char* sav[8];
                    int sac = 0;
                    sav[sac++] = "buster-opt";
                    sav[sac++] = "-c";
                    sav[sac++] = inc_flag;
                    sav[sac++] = "-DCLI_TRI=\"\?\?=\"";
                    if (steps[s].f0 != NULL)
                    {
                        sav[sac++] = (char*)steps[s].f0;
                    }
                    if (steps[s].f1 != NULL)
                    {
                        sav[sac++] = (char*)steps[s].f1;
                    }
                    sav[sac++] = unit_path;
                    for (int k = 1; k < sac; k += 1)
                    {
                        wf_cli_take(&scli, sac, sav, &k);
                    }
                    wf_cli_apply(&scli, &t_eng);
                    if (s != 0u && !steps[s].reset_before_apply)
                    {
                        wf_engine_reset_warm(&t_eng);
                    }
                    const bool built = wf_read_source_into_slab(&t_eng, unit_path) && wf_compile_memory(&t_eng, false);
                    const uint32_t eid = built ? wf_opt_test_find_ident(&t_eng, "OPT_ISO_CODE") : 0u;
                    const int got = eid != 0u ? (int)wf_val_disp(t_eng.binds[eid]) : -1;
                    if (!built || got != steps[s].want)
                    {
                        fprintf(stderr, "FAIL [opt1_c_std_isolation step %u]: built=%d got=%d want=%d reason=%s\n",
                                s, (int)built, got, steps[s].want,
                                t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }
            if (ok)
            {
                printf("  [opt1_c_std_isolation] PASS (8 cross-mode warm-reset isolation steps)\n");
            }
        }
        (void)unlink(hdr_path);
        (void)unlink(unit_path);
        (void)rmdir(dir);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 15: In-place -D/-U mutation at identical pointer addresses under -O2 (#6740 review)
// ---------------------------------------------------------------------------
static bool test_opt1_predef_reuse_same_ptr(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_opt_ptr_XXXXXX";
    if (mkdtemp(dir) != NULL)
    {
        char hdr_path[PATH_MAX];
        char unit_path[PATH_MAX];
        snprintf(hdr_path, sizeof(hdr_path), "%s/shared.h", dir);
        snprintf(unit_path, sizeof(unit_path), "%s/unit.c", dir);
        static const char hdr_src[] =
            "static const char opt_p_hdr_tri[] = \"\?\?=\";\n"
            "#ifdef OPT_MUT_VAL\n"
            "#if OPT_MUT_VAL == 1\n"
            "#define OPT_P_HDR_BRANCH 1\n"
            "#elif OPT_MUT_VAL == 2\n"
            "#define OPT_P_HDR_BRANCH 2\n"
            "#elif OPT_MUT_VAL == 7\n"
            "#define OPT_P_HDR_BRANCH 3\n"
            "#else\n"
            "#define OPT_P_HDR_BRANCH 4\n"
            "#endif\n"
            "#else\n"
            "#define OPT_P_HDR_BRANCH 0\n"
            "#endif\n"
            "#ifdef __STDC_HOSTED__\n"
            "#define OPT_P_HOSTED __STDC_HOSTED__\n"
            "#else\n"
            "#define OPT_P_HOSTED 9\n"
            "#endif\n"
            "#ifdef __STRICT_ANSI__\n"
            "#define OPT_P_STRICT 1\n"
            "#else\n"
            "#define OPT_P_STRICT 0\n"
            "#endif\n"
            "#ifdef __STDC_VERSION__\n"
            "#if __STDC_VERSION__ == 202311L\n"
            "#define OPT_P_VER 2\n"
            "#else\n"
            "#define OPT_P_VER 1\n"
            "#endif\n"
            "#else\n"
            "#define OPT_P_VER 0\n"
            "#endif\n";
        static const char unit_src[] =
            "#include \"shared.h\"\n"
            "#ifdef OPT_MUT_VAL\n"
            "#define OPT_P_VAL OPT_MUT_VAL\n"
            "#else\n"
            "#define OPT_P_VAL 0\n"
            "#endif\n"
            "enum {\n"
            "    OPT_P_CODE = OPT_P_VER * 1000000 + OPT_P_STRICT * 100000 + OPT_P_HOSTED * 10000 +\n"
            "                 (int)sizeof(opt_p_hdr_tri) * 1000 + OPT_P_HDR_BRANCH * 100 + OPT_P_VAL\n"
            "};\n"
            "int opt_p_fn(void) { return OPT_P_CODE; }\n";
        FILE* const hf = fopen(hdr_path, "wb");
        FILE* const uf = fopen(unit_path, "wb");
        const bool wrote = hf != NULL && uf != NULL &&
                           fwrite(hdr_src, 1u, sizeof(hdr_src) - 1u, hf) == sizeof(hdr_src) - 1u &&
                           fwrite(unit_src, 1u, sizeof(unit_src) - 1u, uf) == sizeof(unit_src) - 1u;
        if (hf != NULL)
        {
            fclose(hf);
        }
        if (uf != NULL)
        {
            fclose(uf);
        }
        if (wrote)
        {
            wf_engine_destroy(&t_eng);
            memset(&t_eng, 0, sizeof(t_eng));
            memset(&t_opt, 0, sizeof(t_opt));
            WfOptCfg cfg = wf_opt_test_default_cfg();
            if (wf_engine_init_ex(&t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH) &&
                wf_opt_init_cold(&t_eng, &t_opt, &cfg))
            {
                char def_buf[64];
                char undef_buf[64];
                t_eng.batch_mode = true;
                t_eng.inc_dirs[0] = dir;
                t_eng.inc_dir_count = 1u;
                t_eng.cli_defines[0] = def_buf;
                t_eng.cli_undefs[0] = undef_buf;

                typedef struct OptPtrStep OptPtrStep;
                struct OptPtrStep
                {
                    const char* label;
                    uint8_t c_std;
                    bool strict;
                    const char* def_text;
                    const char* undef_text;
                    bool reset_before_mutate;
                    int want;
                };
                static const OptPtrStep steps[] = {
                    { "opt_seed", WF_C_STD_17, true, "OPT_MUT_VAL=1", "OPT_NOOP_AA", false, 1112101 },
                    { "opt_def_mut_same_ptr", WF_C_STD_17, true, "OPT_MUT_VAL=2", "OPT_NOOP_AA", true, 1112202 },
                    { "opt_lazy_mut_same_ptr", WF_C_STD_17, true, "OPT_MUT_VAL=3+4", "OPT_NOOP_AA", true, 1112307 },
                    { "opt_undef_mut_same_ptr", WF_C_STD_17, true, "OPT_MUT_VAL=3+4", "OPT_MUT_VAL", true, 1112000 },
                    { "opt_hosted_0", WF_C_STD_23, true, "__STDC_HOSTED__=0", "OPT_NOOP_AA", false, 2104000 },
                    { "opt_hosted_1_same_ptr", WF_C_STD_23, true, "__STDC_HOSTED__=1", "OPT_NOOP_AA", true, 2114000 },
                    { "opt_hosted_undef_same_ptr", WF_C_STD_23, true, "__STDC_HOSTED__=1", "__STDC_HOSTED__", true, 2194000 },
                    { "opt_zero_cli_c17", WF_C_STD_17, true, NULL, NULL, false, 1112000 },
                    { "opt_zero_cli_c23", WF_C_STD_23, true, NULL, NULL, true, 2114000 },
                    { "opt_zero_cli_c90", WF_C_STD_90, true, NULL, NULL, true, 112000 },
                    { "opt_zero_cli_gnu17", WF_C_STD_17, false, NULL, NULL, true, 1014000 },
                };
                ok = true;
                for (uint32_t s = 0u; ok && s < (uint32_t)(sizeof(steps) / sizeof(steps[0])); s += 1u)
                {
                    const OptPtrStep* const st = &steps[s];
                    if (s != 0u && st->reset_before_mutate)
                    {
                        wf_engine_reset_warm(&t_eng);
                        if (!t_eng.pp_predefs_seeded || t_eng.predef_snap == NULL || !t_eng.predef_snap->valid)
                        {
                            fprintf(stderr, "FAIL [opt1_predef_reuse_same_ptr %s]: expected restored predef_snap\n", st->label);
                            ok = false;
                        }
                    }
                    if (ok)
                    {
                        t_eng.pp_c_std = st->c_std;
                        t_eng.pp_strict_ansi = st->strict;
                        if (st->def_text != NULL)
                        {
                            snprintf(def_buf, sizeof(def_buf), "%s", st->def_text);
                            t_eng.cli_define_count = 1u;
                        }
                        else
                        {
                            t_eng.cli_define_count = 0u;
                        }
                        if (st->undef_text != NULL)
                        {
                            snprintf(undef_buf, sizeof(undef_buf), "%s", st->undef_text);
                            t_eng.cli_undef_count = 1u;
                        }
                        else
                        {
                            t_eng.cli_undef_count = 0u;
                        }
                        if ((t_eng.cli_define_count != 0u && t_eng.cli_defines[0] != def_buf) ||
                            (t_eng.cli_undef_count != 0u && t_eng.cli_undefs[0] != undef_buf))
                        {
                            fprintf(stderr, "FAIL [opt1_predef_reuse_same_ptr %s]: pointer changed\n", st->label);
                            ok = false;
                        }
                    }
                    if (ok)
                    {
                        if (s != 0u && !st->reset_before_mutate)
                        {
                            wf_engine_reset_warm(&t_eng);
                        }
                        const bool built = wf_read_source_into_slab(&t_eng, unit_path) && wf_compile_memory(&t_eng, false);
                        const uint32_t eid = built ? wf_opt_test_find_ident(&t_eng, "OPT_P_CODE") : 0u;
                        const int got = eid != 0u ? (int)wf_val_disp(t_eng.binds[eid]) : -1;
                        if (!built || got != st->want || t_opt.store.fn_count != 1u)
                        {
                            fprintf(stderr, "FAIL [opt1_predef_reuse_same_ptr %u (%s)]: built=%d got=%d want=%d fns=%u reason=%s\n",
                                    s, st->label, (int)built, got, st->want, t_opt.store.fn_count,
                                    t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                            ok = false;
                        }
                    }
                }
            }
            if (ok)
            {
                printf("  [opt1_predef_reuse_same_ptr] PASS (11 in-place -D/-U and zero-CLI cache steps under -O2)\n");
            }
        }
        (void)unlink(hdr_path);
        (void)unlink(unit_path);
        (void)rmdir(dir);
    }
    return ok;
}

// Test 16: Lazy optimizer file-scope declaration parsing (#6546):
// - unused prototypes, typedefs, and globals stay unparsed in pending_decl_head;
// - chained redeclarations preserve earlier attributes and later types (including across single-tile and multi-tile);
// - transitive typedef chains materialize cleanly even when a local variable shadows the typedef name;
// - errors in unused declarations are still reported by -O0.
static bool test_opt1_lazy_file_decls(void)
{
    bool ok = true;
    const char* const src =
        "typedef long base_t;\n"
        "typedef base_t __attribute__((may_alias)) alias_t;\n"
        "typedef int unused_td;\n"
        "extern int unused_proto(int a, const char *b) __attribute__((pure));\n"
        "extern int unused_global;\n"
        "extern void redecl_fn(alias_t x) __attribute__((noreturn, cold));\n"
        "extern void redecl_fn(alias_t x);\n"
        "extern alias_t used_fn(alias_t x) __attribute__((noinline));\n"
        "extern int g_mid[];\n"
        "int f_before(void) { int alias_t = 3; return (int)used_fn(alias_t) + g_mid[0]; }\n"
        "int g_mid[5] = { 1, 2, 3, 4, 5 };\n"
        "int f_after(void) { return (int)sizeof(g_mid); }\n";

    const WfOptCfg cfg = wf_opt_test_default_cfg();
    for (uint32_t pass = 0u; pass < 2u && ok; pass += 1u)
    {
        const uint32_t tile_toks = pass == 0u ? 0u : 64u;
        if (!wf_opt_test_compile_mem(src, &cfg, tile_toks))
        {
            fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: compile failed: %s\n", pass,
                    t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
            ok = false;
        }
        else
        {
            const uint32_t unused_p = wf_opt_test_find_ident(&t_eng, "unused_proto");
            const uint32_t unused_t = wf_opt_test_find_ident(&t_eng, "unused_td");
            const uint32_t unused_g = wf_opt_test_find_ident(&t_eng, "unused_global");
            const uint32_t redecl_f = wf_opt_test_find_ident(&t_eng, "redecl_fn");
            const uint32_t used_f = wf_opt_test_find_ident(&t_eng, "used_fn");
            const uint32_t alias_id = wf_opt_test_find_ident(&t_eng, "alias_t");
            const uint32_t mid_id = wf_opt_test_find_ident(&t_eng, "g_mid");
            if (pass == 0u)
            {
                if (t_opt.pending_decl_head[unused_p] == 0u || t_opt.ident_meta[unused_p].opt_ty != 0u ||
                    t_opt.pending_decl_head[unused_t] == 0u || t_opt.ident_meta[unused_t].opt_ty != 0u ||
                    t_opt.pending_decl_head[unused_g] == 0u || t_opt.ident_meta[unused_g].opt_ty != 0u)
                {
                    fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: unused decls were eagerly parsed\n", pass);
                    ok = false;
                }
            }
            else if (t_opt.pending_decl_active != 0u || t_opt.pending_decl_count != 1u)
            {
                fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: multi-tile unit unexpectedly deferred %u decls\n",
                        pass, t_opt.pending_decl_active);
                ok = false;
            }
            // Materialize redecl_fn (chained attributes + transitive alias_t -> base_t) and used_fn.
            wf_opt_ensure_ident_meta(&t_eng, redecl_f);
            wf_opt_ensure_ident_meta(&t_eng, used_f);
            const uint32_t rf_attrs = t_opt.ident_meta[redecl_f].attr_flags;
            const WfOptTypeId rf_ty = t_opt.ident_meta[redecl_f].opt_ty;
            const WfOptTypeId al_ty = t_opt.ident_meta[alias_id].opt_ty;
            if ((rf_attrs & (BUSTER_WF_OPT_ATTR_NORETURN | BUSTER_WF_OPT_ATTR_COLD)) !=
                    (BUSTER_WF_OPT_ATTR_NORETURN | BUSTER_WF_OPT_ATTR_COLD) ||
                rf_ty == 0u || t_opt.types[rf_ty].kind != WF_OPT_TY_FUNC ||
                al_ty == 0u || (t_opt.types[al_ty].flags & BUSTER_WF_OPT_TF_MAY_ALIAS) == 0u ||
                (t_opt.ident_meta[used_f].attr_flags & BUSTER_WF_OPT_ATTR_NOINLINE) == 0u)
            {
                fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: materialized attrs/typedef mismatch\n", pass);
                ok = false;
            }
            // Verify g_mid name_log saw int[] before f_before and int[5] before f_after.
            const WfOptFnDesc* const fb = wf_opt_test_find_fn(&t_eng, "f_before");
            const WfOptFnDesc* const fa = wf_opt_test_find_fn(&t_eng, "f_after");
            if (fb == NULL || fa == NULL)
            {
                fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: missing f_before/f_after\n", pass);
                ok = false;
            }
            else
            {
                (void)wf_opt_names_for(&t_eng, fb->fn_index);
                const uint32_t ty0 = t_opt.ident_meta[mid_id].opt_ty;
                const uint32_t n0 = ty0 != 0u ? t_opt.types[ty0].aux : 999u;
                (void)wf_opt_names_for(&t_eng, fa->fn_index);
                const uint32_t ty1 = t_opt.ident_meta[mid_id].opt_ty;
                const uint32_t n1 = ty1 != 0u ? t_opt.types[ty1].aux : 999u;
                (void)wf_opt_names_for(&t_eng, BUSTER_WF_OPT_NAMES_END);
                if (n0 != 0u || n1 != 5u)
                {
                    fprintf(stderr, "FAIL [lazy_file_decls pass=%u]: g_mid extents (%u, %u), want (0, 5)\n", pass, n0, n1);
                    ok = false;
                }
            }
        }
    }

    // Error in an unused file-scope declaration must still be diagnosed.
    const char* const bad_src =
        "extern unknown_type_6546 unused_bad(int x);\n"
        "int ok_fn(void) { return 0; }\n";
    if (wf_opt_test_compile_mem(bad_src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [lazy_file_decls]: unused invalid declaration was not rejected\n");
        ok = false;
    }

    // Shared sibling typedefs in both parameter orderings (diamond dependency) must materialize C before B before A.
    const char* const diamond_src =
        "typedef volatile int C;\n"
        "typedef C B;\n"
        "typedef C (*A1)(B);\n"
        "typedef B (*A2)(C);\n"
        "extern void take1(A1 p);\n"
        "extern void take2(A2 p);\n"
        "int use_diamond(void) { take1(0); take2(0); return 0; }\n";
    for (uint32_t pass = 0u; pass < 2u && ok; pass += 1u)
    {
        if (!wf_opt_test_compile_mem(diamond_src, &cfg, pass == 0u ? 0u : 32u))
        {
            fprintf(stderr, "FAIL [lazy_file_decls diamond pass=%u]: compile failed\n", pass);
            ok = false;
        }
        else
        {
            const uint32_t id_a1 = wf_opt_test_find_ident(&t_eng, "A1");
            const uint32_t id_a2 = wf_opt_test_find_ident(&t_eng, "A2");
            const uint32_t id_b = wf_opt_test_find_ident(&t_eng, "B");
            wf_opt_ensure_ident_meta(&t_eng, id_a1);
            wf_opt_ensure_ident_meta(&t_eng, id_a2);
            const WfOptTypeId tb = t_opt.ident_meta[id_b].opt_ty;
            const WfOptTypeId ta1 = t_opt.ident_meta[id_a1].opt_ty;
            const WfOptTypeId ta2 = t_opt.ident_meta[id_a2].opt_ty;
            const bool b_vol = tb != 0u && (t_opt.types[tb].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u;
            const WfOptTypeId fn1 = ta1 != 0u && t_opt.types[ta1].kind == WF_OPT_TY_POINTER ? t_opt.types[ta1].target : 0u;
            const WfOptTypeId fn2 = ta2 != 0u && t_opt.types[ta2].kind == WF_OPT_TY_POINTER ? t_opt.types[ta2].target : 0u;
            const uint32_t s1 = fn1 != 0u && t_opt.types[fn1].kind == WF_OPT_TY_FUNC ? t_opt.types[fn1].target : 0u;
            const uint32_t s2 = fn2 != 0u && t_opt.types[fn2].kind == WF_OPT_TY_FUNC ? t_opt.types[fn2].target : 0u;
            const WfOptTypeId p1 = s1 != 0u && t_opt.fn_sigs[s1].nparams == 1u ? t_opt.fn_sig_params[t_opt.fn_sigs[s1].param_off] : 0u;
            const WfOptTypeId r2 = s2 != 0u ? t_opt.fn_sigs[s2].ret_ty : 0u;
            if (!b_vol || p1 == 0u || (t_opt.types[p1].quals & BUSTER_WF_OPT_Q_VOLATILE) == 0u ||
                r2 == 0u || (t_opt.types[r2].quals & BUSTER_WF_OPT_Q_VOLATILE) == 0u)
            {
                fprintf(stderr, "FAIL [lazy_file_decls diamond pass=%u]: volatile lost across shared sibling typedefs\n", pass);
                ok = false;
            }
        }
    }

    // Typedef chain deeper than the 256-entry DFS stack must peel across rounds without losing volatile.
    static char deep_buf[16384];
    size_t dpos = (size_t)snprintf(deep_buf, sizeof(deep_buf), "typedef volatile int T0;\n");
    for (uint32_t k = 1u; k <= 300u && dpos + 64u < sizeof(deep_buf); k += 1u)
    {
        dpos += (size_t)snprintf(deep_buf + dpos, sizeof(deep_buf) - dpos, "typedef T%u T%u;\n", k - 1u, k);
    }
    (void)snprintf(deep_buf + dpos, sizeof(deep_buf) - dpos, "int g_deep(T300* p) { (void)*p; return *p - *p; }\n");
    if (!wf_opt_test_compile_mem(deep_buf, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [lazy_file_decls deep]: compile failed\n");
        ok = false;
    }
    else
    {
        const uint32_t id_t300 = wf_opt_test_find_ident(&t_eng, "T300");
        wf_opt_ensure_ident_meta(&t_eng, id_t300);
        const WfOptTypeId ty300 = t_opt.ident_meta[id_t300].opt_ty;
        if (ty300 == 0u || (t_opt.types[ty300].quals & BUSTER_WF_OPT_Q_VOLATILE) == 0u)
        {
            fprintf(stderr, "FAIL [lazy_file_decls deep]: T300 lost volatile qualifier\n");
            ok = false;
        }
    }

    // Redeclaration through typeof in both directions must preserve volatile on both names.
    const char* const typeof_redecl_src =
        "extern volatile int *a;\n"
        "extern __typeof__(a) b;\n"
        "extern __typeof__(b) a;\n"
        "int f_tr(void) { (void)*a; (void)*b; return *b - *b; }\n";
    if (!wf_opt_test_compile_mem(typeof_redecl_src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [lazy_file_decls typeof_redecl]: compile failed\n");
        ok = false;
    }
    else
    {
        const uint32_t id_a = wf_opt_test_find_ident(&t_eng, "a");
        const uint32_t id_b = wf_opt_test_find_ident(&t_eng, "b");
        wf_opt_ensure_ident_meta(&t_eng, id_a);
        wf_opt_ensure_ident_meta(&t_eng, id_b);
        const WfOptTypeId ta = t_opt.ident_meta[id_a].opt_ty;
        const WfOptTypeId tb = t_opt.ident_meta[id_b].opt_ty;
        const WfOptTypeId pa = ta != 0u && t_opt.types[ta].kind == WF_OPT_TY_POINTER ? t_opt.types[ta].target : 0u;
        const WfOptTypeId pb = tb != 0u && t_opt.types[tb].kind == WF_OPT_TY_POINTER ? t_opt.types[tb].target : 0u;
        if (pa == 0u || (t_opt.types[pa].quals & BUSTER_WF_OPT_Q_VOLATILE) == 0u ||
            pb == 0u || (t_opt.types[pb].quals & BUSTER_WF_OPT_Q_VOLATILE) == 0u)
        {
            fprintf(stderr, "FAIL [lazy_file_decls typeof_redecl]: volatile lost on a/b\n");
            ok = false;
        }
    }

    // --opt-eager-decls switch disables deferral completely.
    WfOptCfg eager_cfg = cfg;
    eager_cfg.eager_decls = true;
    if (!wf_opt_test_compile_mem(src, &eager_cfg, 0u) || t_opt.pending_decl_count != 1u)
    {
        fprintf(stderr, "FAIL [lazy_file_decls eager]: expected 0 pending decls, got %u\n",
                t_opt.pending_decl_count > 0u ? t_opt.pending_decl_count - 1u : 0u);
        ok = false;
    }

    if (ok)
    {
        printf("  [opt1_lazy_file_decls] PASS (single-tile + multi-tile + shadow + redecl + diamond + 300-deep + eager + unused error)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 17: C23 `auto` file-scope Opt-1 metadata & cross-mode isolation (#6763)
// ---------------------------------------------------------------------------
static bool test_opt1_c23_auto(void)
{
    bool ok = false;
    wf_engine_destroy(&t_eng);
    memset(&t_eng, 0, sizeof(t_eng));
    memset(&t_opt, 0, sizeof(t_opt));
    WfOptCfg cfg = wf_opt_test_default_cfg();
    if (wf_engine_init_ex(&t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH) &&
        wf_opt_init_cold(&t_eng, &t_opt, &cfg))
    {
        t_eng.batch_mode = true;
        t_eng.pp_c_std = WF_C_STD_23;
        t_eng.pp_strict_ansi = true;
        static const char src[] =
            "static const int g_ci = 5;\n"
            "static volatile int g_vi = 7;\n"
            "static volatile int g_vmat[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };\n"
            "static volatile int *g_vptr = &g_vi;\n"
            "static int g_plain = 42;\n"
            "static long long g_llv = 9LL;\n"
            "static unsigned long long g_ullv = 11ULL;\n"
            "static signed char g_scv = -1;\n"
            "static void void_target(int *out) { *out += 7; }\n"
            "static void (*volatile g_vvfn)(int *) = void_target;\n"
            "struct __attribute__((may_alias)) AutoMS { int v; };\n"
            "static struct AutoMS g_ms = { 1 };\n"
            "auto g_l = 3L;\n"
            "const auto g_ll = 9LL;\n"
            "volatile auto g_sc = (signed char)-1;\n"
            "auto (g_cp) = &g_ci;\n"
            "auto g_vp = &g_vi;\n"
            "auto g_vfn = void_target;\n"
            "auto g_vfn_pp = &g_vfn;\n"
            "auto (g_vvfn_pp) = &g_vvfn;\n"
            "auto g_vmatp = g_vmat;\n"
            "auto g_vpp = &g_vptr;\n"
            "_Atomic auto g_ap = &g_plain;\n"
            "auto g_llp = &g_llv;\n"
            "auto g_ullp = &g_ullv;\n"
            "auto g_scp = &g_scv;\n"
            "auto g_msp = &g_ms;\n"
            "auto g_msv = (struct AutoMS){ 1 };\n"
            "auto g_unused_pending = 77L;\n"
            "int f(void) { auto v = 3L; return (int)(g_l + g_ll + g_sc + *g_cp + *g_vp + v); }\n";
        const size_t len = sizeof(src) - 1u;
        bool lazy_meta_ok = false;
        bool eager_meta_ok = false;
        bool lazy_deferred_ok = false;
        bool c17_rejected = false;
        bool c23_ok = false;
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            const bool eager = pass == 1u;
            if (pass != 0u)
            {
                wf_engine_reset_warm(&t_eng);
            }
            t_opt.cfg.eager_decls = eager;
            t_eng.pp_c_std = WF_C_STD_23;
            t_eng.pp_strict_ansi = true;
            if (wf_load_source_buf_into_slab(&t_eng, "opt_test.c", (const uint8_t*)src, (uint64_t)len) &&
                wf_compile_memory(&t_eng, false))
            {
                const uint32_t id_l = wf_opt_test_find_ident(&t_eng, "g_l");
                const uint32_t id_ll = wf_opt_test_find_ident(&t_eng, "g_ll");
                const uint32_t id_sc = wf_opt_test_find_ident(&t_eng, "g_sc");
                const uint32_t id_cp = wf_opt_test_find_ident(&t_eng, "g_cp");
                const uint32_t id_vp = wf_opt_test_find_ident(&t_eng, "g_vp");
                const uint32_t id_vfn = wf_opt_test_find_ident(&t_eng, "g_vfn");
                const uint32_t id_vfn_pp = wf_opt_test_find_ident(&t_eng, "g_vfn_pp");
                const uint32_t id_vvfn_pp = wf_opt_test_find_ident(&t_eng, "g_vvfn_pp");
                const uint32_t id_vmatp = wf_opt_test_find_ident(&t_eng, "g_vmatp");
                const uint32_t id_vpp = wf_opt_test_find_ident(&t_eng, "g_vpp");
                const uint32_t id_ap = wf_opt_test_find_ident(&t_eng, "g_ap");
                const uint32_t id_llp = wf_opt_test_find_ident(&t_eng, "g_llp");
                const uint32_t id_ullp = wf_opt_test_find_ident(&t_eng, "g_ullp");
                const uint32_t id_scp = wf_opt_test_find_ident(&t_eng, "g_scp");
                const uint32_t id_msp = wf_opt_test_find_ident(&t_eng, "g_msp");
                const uint32_t id_msv = wf_opt_test_find_ident(&t_eng, "g_msv");
                const uint32_t id_unused = wf_opt_test_find_ident(&t_eng, "g_unused_pending");
                if (!eager)
                {
                    lazy_deferred_ok = id_vfn != 0u && t_opt.pending_decl_head[id_vfn] != 0u &&
                                       id_msp != 0u && t_opt.pending_decl_head[id_msp] != 0u &&
                                       id_unused != 0u && t_opt.pending_decl_head[id_unused] != 0u;
                }
                const uint32_t ids[16] = {
                    id_l, id_ll, id_sc, id_cp, id_vp, id_vfn, id_vfn_pp, id_vvfn_pp,
                    id_vmatp, id_vpp, id_ap, id_llp, id_ullp, id_scp, id_msp, id_msv,
                };
                for (uint32_t k = 0u; k < 16u; k += 1u)
                {
                    if (ids[k] != 0u)
                    {
                        wf_opt_ensure_ident_meta(&t_eng, ids[k]);
                    }
                }
                const WfOptType* const tl = id_l != 0u && t_opt.ident_meta[id_l].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_l].opt_ty] : NULL;
                const WfOptType* const tll = id_ll != 0u && t_opt.ident_meta[id_ll].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_ll].opt_ty] : NULL;
                const WfOptType* const tsc = id_sc != 0u && t_opt.ident_meta[id_sc].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_sc].opt_ty] : NULL;
                const WfOptType* const tcp = id_cp != 0u && t_opt.ident_meta[id_cp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_cp].opt_ty] : NULL;
                const WfOptType* const tvp = id_vp != 0u && t_opt.ident_meta[id_vp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vp].opt_ty] : NULL;
                const WfOptType* const tvfn = id_vfn != 0u && t_opt.ident_meta[id_vfn].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vfn].opt_ty] : NULL;
                const WfOptType* const tvfn_pp = id_vfn_pp != 0u && t_opt.ident_meta[id_vfn_pp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vfn_pp].opt_ty] : NULL;
                const WfOptType* const tvvfn_pp = id_vvfn_pp != 0u && t_opt.ident_meta[id_vvfn_pp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vvfn_pp].opt_ty] : NULL;
                const WfOptType* const tvmatp = id_vmatp != 0u && t_opt.ident_meta[id_vmatp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vmatp].opt_ty] : NULL;
                const WfOptType* const tvpp = id_vpp != 0u && t_opt.ident_meta[id_vpp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_vpp].opt_ty] : NULL;
                const WfOptType* const tap = id_ap != 0u && t_opt.ident_meta[id_ap].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_ap].opt_ty] : NULL;
                const WfOptType* const tllp = id_llp != 0u && t_opt.ident_meta[id_llp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_llp].opt_ty] : NULL;
                const WfOptType* const tullp = id_ullp != 0u && t_opt.ident_meta[id_ullp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_ullp].opt_ty] : NULL;
                const WfOptType* const tscp = id_scp != 0u && t_opt.ident_meta[id_scp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_scp].opt_ty] : NULL;
                const WfOptType* const tmsp = id_msp != 0u && t_opt.ident_meta[id_msp].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_msp].opt_ty] : NULL;
                const WfOptType* const tmsv = id_msv != 0u && t_opt.ident_meta[id_msv].opt_ty != 0u ? &t_opt.types[t_opt.ident_meta[id_msv].opt_ty] : NULL;
                const bool vfn_pp_ok = tvfn_pp != NULL && tvfn_pp->kind == WF_OPT_TY_POINTER && tvfn_pp->target != 0u &&
                                       t_opt.types[tvfn_pp->target].kind == WF_OPT_TY_FUNC &&
                                       (t_opt.types[tvfn_pp->target].flags & BUSTER_WF_OPT_TF_RETURNS_VOID) != 0u &&
                                       tvvfn_pp != NULL && tvvfn_pp->kind == WF_OPT_TY_POINTER && tvvfn_pp->target != 0u &&
                                       t_opt.types[tvvfn_pp->target].kind == WF_OPT_TY_FUNC &&
                                       (t_opt.types[tvvfn_pp->target].flags & BUSTER_WF_OPT_TF_RETURNS_VOID) != 0u &&
                                       (t_opt.types[tvvfn_pp->target].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u;
                const bool may_alias_ok = tmsv != NULL && tmsv->kind == WF_OPT_TY_STRUCT &&
                                          (tmsv->flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u &&
                                          tmsv->tbaa_class == BUSTER_WF_TBAA_UNIVERSAL &&
                                          tmsp != NULL && tmsp->kind == WF_OPT_TY_POINTER && tmsp->target != 0u &&
                                          t_opt.types[tmsp->target].kind == WF_OPT_TY_STRUCT &&
                                          (t_opt.types[tmsp->target].flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u &&
                                          t_opt.types[tmsp->target].tbaa_class == BUSTER_WF_TBAA_UNIVERSAL;
                const bool vmat_ok = tvmatp != NULL && tvmatp->kind == WF_OPT_TY_POINTER && tvmatp->target != 0u &&
                                     t_opt.types[tvmatp->target].kind == WF_OPT_TY_ARRAY &&
                                     t_opt.types[tvmatp->target].aux == 3u && t_opt.types[tvmatp->target].target != 0u &&
                                     (t_opt.types[t_opt.types[tvmatp->target].target].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u;
                const bool vpp_ok = tvpp != NULL && tvpp->kind == WF_OPT_TY_POINTER && tvpp->target != 0u &&
                                    t_opt.types[tvpp->target].kind == WF_OPT_TY_POINTER &&
                                    t_opt.types[tvpp->target].target != 0u &&
                                    (t_opt.types[t_opt.types[tvpp->target].target].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u;
                const bool ap_ok = tap != NULL && tap->kind == WF_OPT_TY_POINTER &&
                                   (tap->quals & BUSTER_WF_OPT_Q_ATOMIC) != 0u && tap->target != 0u &&
                                   t_opt.types[tap->target].kind == WF_OPT_TY_INT;
                const bool tbaa_ptr_ok = tllp != NULL && tllp->kind == WF_OPT_TY_POINTER && tllp->target != 0u &&
                                         t_opt.types[tllp->target].kind == WF_OPT_TY_LLONG &&
                                         tullp != NULL && tullp->kind == WF_OPT_TY_POINTER && tullp->target != 0u &&
                                         t_opt.types[tullp->target].kind == WF_OPT_TY_ULLONG &&
                                         tscp != NULL && tscp->kind == WF_OPT_TY_POINTER && tscp->target != 0u &&
                                         t_opt.types[tscp->target].kind == WF_OPT_TY_SCHAR;
                const bool meta_ok =
                    tl != NULL && tl->kind == WF_OPT_TY_LONG && tl->quals == 0u &&
                    tll != NULL && tll->kind == WF_OPT_TY_LLONG && (tll->quals & BUSTER_WF_OPT_Q_CONST) != 0u &&
                    tsc != NULL && tsc->kind == WF_OPT_TY_SCHAR && (tsc->quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u &&
                    tcp != NULL && tcp->kind == WF_OPT_TY_POINTER && tcp->target != 0u &&
                    (t_opt.types[tcp->target].quals & BUSTER_WF_OPT_Q_CONST) != 0u &&
                    tvp != NULL && tvp->kind == WF_OPT_TY_POINTER && tvp->target != 0u &&
                    (t_opt.types[tvp->target].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u &&
                    tvfn != NULL && tvfn->kind == WF_OPT_TY_FUNC &&
                    (tvfn->flags & BUSTER_WF_OPT_TF_RETURNS_VOID) != 0u &&
                    vfn_pp_ok && may_alias_ok && vmat_ok && vpp_ok && ap_ok && tbaa_ptr_ok &&
                    (eager ? t_opt.pending_decl_count == 1u : (id_unused != 0u && t_opt.pending_decl_head[id_unused] != 0u));
                if (!eager)
                {
                    lazy_meta_ok = meta_ok;
                }
                else
                {
                    eager_meta_ok = meta_ok;
                }
            }
            else
            {
                fprintf(stderr, "FAIL [opt1_c23_auto]: C23 compile failed (eager=%d): %s\n",
                        (int)eager, t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
            }
        }
        // Warm-reset into C17 must drop pending auto decls and reject bare `auto`, then C23 must succeed cleanly.
        t_opt.cfg.eager_decls = false;
        wf_engine_reset_warm(&t_eng);
        t_eng.pp_c_std = WF_C_STD_17;
        t_eng.pp_strict_ansi = true;
        static const char c17_src[] = "int f(void) { auto v = 3L; return (int)v; }\n";
        const bool c17_loaded = t_opt.pending_decl_active == 0u &&
                                wf_load_source_buf_into_slab(&t_eng, "opt_c17.c", (const uint8_t*)c17_src, (uint64_t)(sizeof(c17_src) - 1u));
        c17_rejected = c17_loaded && !wf_compile_memory(&t_eng, false);
        wf_engine_reset_warm(&t_eng);
        t_eng.pp_c_std = WF_C_STD_23;
        t_eng.pp_strict_ansi = true;
        const bool c23_loaded = wf_load_source_buf_into_slab(&t_eng, "opt_c23.c", (const uint8_t*)c17_src, (uint64_t)(sizeof(c17_src) - 1u));
        c23_ok = c23_loaded && wf_compile_memory(&t_eng, false) && t_eng.auto_infer_depth == 0u;
        ok = lazy_deferred_ok && lazy_meta_ok && eager_meta_ok && c17_rejected && c23_ok;
        if (!ok)
        {
            fprintf(stderr, "FAIL [opt1_c23_auto]: deferred=%d lazy=%d eager=%d c17_rejected=%d c23_ok=%d\n",
                    (int)lazy_deferred_ok, (int)lazy_meta_ok, (int)eager_meta_ok, (int)c17_rejected, (int)c23_ok);
        }
        else
        {
            printf("  [opt1_c23_auto] PASS (pending lazy + eager file-scope auto Opt-1 metadata + C23/C17 warm-reset isolation)\n");
        }
    }
    return ok;
}

static bool wf_opt1_test_run(void)
{
    printf("=== Wavefront Opt-1 (#5522) Unit & Negative Tests ===\n");
    bool ok = true;
    ok = test_opt1_capture_store() && ok;
    ok = test_opt1_qualifiers_and_atomic() && ok;
    ok = test_opt1_distinct_types_and_tbaa() && ok;
    ok = test_opt1_array_extent_t4_t5() && ok;
    ok = test_opt1_fnptr_sigs() && ok;
    ok = test_opt1_attrs_and_struct_fields() && ok;
    ok = test_opt1_addr_taken_5278() && ok;
    ok = test_opt1_cli_predefs_and_fallback() && ok;
    ok = test_opt1_pragma_and_batch_reset() && ok;
    ok = test_opt1_body_pragmas() && ok;
    ok = test_opt1_store_tokens() && ok;
    ok = test_opt1_decl_item_end() && ok;
    ok = test_opt1_prologue_check() && ok;
    ok = test_opt1_c_std_isolation() && ok;
    ok = test_opt1_predef_reuse_same_ptr() && ok;
    ok = test_opt1_lazy_file_decls() && ok;
    ok = test_opt1_c23_auto() && ok;
    wf_engine_destroy(&t_eng);
    if (ok)
    {
        printf("=== Wavefront Opt-1 (#5522): ALL 17 TEST GROUPS PASS ===\n");
    }
    else
    {
        fprintf(stderr, "=== Wavefront Opt-1 (#5522): FAILED ===\n");
    }
    return ok;
}

int main(int argc, char** argv)
{
    int rc = wf_const_test_main(argc, argv);
    const bool opt1 = argc == 1 || (argc == 2 && strcmp(argv[1], "--opt1") == 0);
    const bool ir = argc == 1 || (argc == 2 && strcmp(argv[1], "--ir") == 0);
    if (rc >= 0)
    {
    }
    else if (!opt1 && !ir)
    {
        fprintf(stderr, "usage: wf_opt_test [--opt1 | --ir | --const DIR | --const-random CLANG COUNT SEED | --const-refresh CLANG DIR | --const-row CLANG OP LEFT RIGHT]\n");
        rc = 2;
    }
    else
    {
        const bool opt1_ok = !opt1 || wf_opt1_test_run();
        const bool ir_ok = !ir || wf_opt_ir_test_run();
        rc = opt1_ok && ir_ok ? 0 : 1;
    }
    return rc;
}
