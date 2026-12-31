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
#include <tests/compiler/specs.c>
#include <tests/compiler/type_work.c>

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
                sizes[k] = wf_type_byte_size(&t_eng, wf_val_type(t_eng.binds[g_arr_id]));
            }
            (void)wf_opt_names_for(&t_eng, BUSTER_WF_OPT_NAMES_END);
            if (sizes[0] != 0u || sizes[1] != 16u)
            {
                fprintf(stderr, "FAIL [capture_store]: g_arr's size is %u before its definition and %u after\n", sizes[0], sizes[1]);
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

// Test 2: a function definition's section attribute (#5792): emits the function in its own executable section with an FDE.
static bool test_opt1_fn_section(void)
{
    bool ok = true;
    const char* const src = "int sec_fn(int x) __attribute__((section(\".text.custom\"))) { return x + 1; }\n";
    const WfOptCfg cfg = wf_opt_test_default_cfg();
    if (!wf_opt_test_compile_mem(src, &cfg, 0u))
    {
        fprintf(stderr, "FAIL [fn_section]: a function's section attribute failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
        ok = false;
    }
    else
    {
        const uint8_t* const elf = t_eng.elf_out;
        const Elf64_Ehdr* const eh = (const Elf64_Ehdr*)elf;
        const Elf64_Shdr* const sh = (const Elf64_Shdr*)(elf + eh->e_shoff);
        const char* const shstr = (const char*)(elf + sh[eh->e_shstrndx].sh_offset);
        bool found = false;
        for (uint16_t i = 0u; i < eh->e_shnum; i += 1u)
        {
            if (strcmp(shstr + sh[i].sh_name, ".text.custom") == 0 && sh[i].sh_type == SHT_PROGBITS &&
                (sh[i].sh_flags & (SHF_ALLOC | SHF_EXECINSTR)) == (SHF_ALLOC | SHF_EXECINSTR) && sh[i].sh_size != 0u)
            {
                found = true;
            }
        }
        if (!found)
        {
            fprintf(stderr, "FAIL [fn_section]: .text.custom AX section not emitted\n");
            ok = false;
        }
    }
    return ok;
}

// What the declarations of a function say of its calls, whichever of them says it, in every place where an attribute can stand (#6080), and what
// kind of definition it has. A C17 inline definition isn't static: another unit may have the external one, and a declaration in this
// unit can make one (6.7.4p7). The definitions with and without parameters are captured in two places, and a prototype is mostly read by its phrase.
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
        "int constant_arg(int x) __attribute__((__const__));\n"
        "int constant_arg(int x) { return x + 3; }\n"
        "int plain(int x) __attribute__((pure));\n"
        "int plain(int x) { return hidden(x) + helper(x) + nothing() + only(x) + only_nothing() + later(x); }\n"
        "__attribute__((__noinline__)) static int in_front(int x) { return x; }\n"
        "static __attribute__((noipa)) int behind_static(int x) { return x; }\n"
        "static int __attribute__((optnone)) behind_type(int x) { return x; }\n"
        "static int (__attribute__((noinline)) *in_declarator(int x))(int) { return x ? in_front : behind_static; }\n"
        "static inline __attribute__((__cold__, unused)) int inline_list(int x) { return x; }\n"
        "static inline __attribute__((cold)) int inline_nothing(void) { return 1; }\n"
        "__attribute__((noinline)) int old_style(x) int x; { return x; }\n"
        "int both(int x) __attribute__((cold));\n"
        "int both(int x) __attribute__((noinline));\n"
        "int both(int x) { return x; }\n"
        "extern __attribute__((target(\"sse4.2\"))) int by_phrase(int x);\n"
        "int by_phrase(int x) { return x; }\n"
        "int twice(void* p) __attribute__((returns_twice));\n"
        "int twice(void* p) { return p != 0; }\n"
        "int uses(int x) { return in_front(x) + behind_static(x) + behind_type(x) + in_declarator(x)(x) + inline_list(x) + inline_nothing(); }\n";
    enum
    {
        STATIC = BUSTER_WF_OPT_FN_STATIC,
        INLINE = BUSTER_WF_OPT_FN_INLINE,
        C99 = BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE,
        NOINLINE = BUSTER_WF_LINK_NOINLINE,
        COLD = BUSTER_WF_LINK_COLD,
        TWICE = BUSTER_WF_LINK_RETURNS_TWICE,
        TARGET = BUSTER_WF_LINK_TARGET,
    };
    static const WfOptDeclared declared[] = {
        { "hidden", STATIC, NOINLINE },
        { "helper", STATIC | INLINE, COLD },
        { "nothing", STATIC | INLINE, 0u },
        { "only", C99, 0u },
        { "only_nothing", C99, 0u },
        { "later", C99, 0u },
        { "constant_arg", 0u, BUSTER_WF_LINK_SIDE_EFFECT_FREE },
        { "plain", 0u, BUSTER_WF_LINK_SIDE_EFFECT_FREE },
        { "in_front", STATIC, NOINLINE },
        { "behind_static", STATIC, NOINLINE },
        { "behind_type", STATIC, NOINLINE },
        { "in_declarator", STATIC, NOINLINE },
        { "inline_list", STATIC | INLINE, COLD },
        { "inline_nothing", STATIC | INLINE, COLD },
        { "old_style", 0u, NOINLINE },
        { "both", 0u, COLD | NOINLINE },
        { "by_phrase", 0u, TARGET },
        { "twice", 0u, TWICE },
        { "uses", 0u, 0u },
    };
    const uint32_t flag_mask = BUSTER_WF_OPT_FN_STATIC | BUSTER_WF_OPT_FN_INLINE | BUSTER_WF_OPT_FN_C99_INLINE;
    const WfOptCfg cfg = wf_opt_test_default_cfg();
    bool ok = true;
    // The second time in many tiles, and the third in a warm engine, where nothing may be left of the names.
    for (uint32_t pass = 0u; pass < 3u && ok; pass += 1u)
    {
        static const char plain[] =
            "int hidden(int x) { return x; }\n"
            "int both(int x) { return x; }\n"
            "int twice(void* p) { return p != 0; }\n"
            "int plain(int x) { return x; }\n"
            "int constant_arg(int x) { return x; }\n";
        const char* const text = pass == 2u ? plain : src;
        if (pass == 2u)
        {
            wf_engine_reset_warm(&t_eng);
            ok = wf_load_source_buf_into_slab(&t_eng, "opt_test.c", (const uint8_t*)text, (uint64_t)strlen(text)) && wf_compile_memory(&t_eng, false);
        }
        else
        {
            ok = wf_opt_test_compile_mem(text, &cfg, pass == 0u ? 0u : 64u);
        }
        if (!ok)
        {
            fprintf(stderr, "FAIL [fn_declared]: compile failed: %s\n", t_eng.fail_reason != NULL ? t_eng.fail_reason : "err");
        }
        uint32_t found = 0u;
        for (uint32_t i = 0u; i < sizeof(declared) / sizeof(declared[0]) && !t_eng.failed; i += 1u)
        {
            const WfOptFnDesc* const fn = wf_opt_test_find_fn(&t_eng, declared[i].name);
            const uint32_t flags = fn != NULL ? fn->flags & flag_mask : 0u;
            const uint32_t attrs = fn != NULL ? t_opt.ident_meta[fn->name_id].attr_flags : 0u;
            const uint32_t want_flags = pass == 2u ? 0u : declared[i].flags;
            const uint32_t want_attrs = pass == 2u ? 0u : declared[i].attrs;
            found += fn != NULL ? 1u : 0u;
            if ((fn == NULL && pass != 2u) || (fn != NULL && (flags != want_flags || attrs != want_attrs)))
            {
                fprintf(stderr, "FAIL [fn_declared]: %s has flags %#x and attributes %#x, not %#x and %#x, in pass %u\n", declared[i].name, flags, attrs,
                        want_flags, want_attrs, pass);
                ok = false;
            }
        }
        ok = ok && (pass != 2u || found == 5u);
    }
    if (ok)
    {
        printf("  [opt1_fn_declared] PASS\n");
    }
    return ok;
}

// Test 3: #5278 / #5412 / 49f771766 address-taken precision on captured function tokens in WfOptUnitStore.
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

            const bool at_pptee = wf_is_addr_taken_fast(&t_eng, id_pptee);
            const bool at_aptee = wf_is_addr_taken_fast(&t_eng, id_aptee);
            const bool at_xp = wf_is_addr_taken_fast(&t_eng, id_xp);
            const bool at_yd = wf_is_addr_taken_fast(&t_eng, id_yd);
            const bool at_sl = wf_is_addr_taken_fast(&t_eng, id_sl);
            const bool at_po = wf_is_addr_taken_fast(&t_eng, id_po);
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

// Test 4: Opt-1.4 CLI, Clang 23.1.4 predefine matrix, --bisect-fn, --opt-strict, and incompatible-flag refusals.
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
        "  M_NOATOMICS =\n"
        "#ifdef __STDC_NO_ATOMICS__\n"
        "    1,\n"
        "#else\n"
        "    0,\n"
        "#endif\n"
        "  M_CLANG_ATLOCK = __CLANG_ATOMIC_INT_LOCK_FREE,\n"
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
        const char* const enames[55] = {
            "M_OPT", "M_OSZ", "M_NOINL", "M_FASTM", "M_NOERR", "M_FINITE",
            "M_SSE42", "M_AVX2", "M_AVX512F", "M_VBMI", "M_VBMI2", "M_VPCLMUL", "M_PCLMUL", "M_ZNVER5",
            "M_SSE", "M_SSE2", "M_MMX", "M_FXSR", "M_SSEM", "M_SSE2M", "M_K8", "M_K8S", "M_FDEC", "M_DDEC",
            "M_LDBL_MANT", "M_LDBL_DIG", "M_LDBL_MIN_EXP", "M_LDBL_MIN_10_EXP", "M_LDBL_MAX_EXP",
            "M_LDBL_MAX_10_EXP", "M_LDBL_DEC", "M_DEC", "M_LDBL_DENORM", "M_LDBL_INF", "M_LDBL_NAN",
            "M_LDBL_MAXSZ", "M_LDBL_NORMSZ", "M_LDBL_MINSZ", "M_LDBL_EPSSZ", "M_LDBL_DENORMSZ", "M_F128SZ",
            "M_SYNC4", "M_ATLOCK", "M_TESTVAL", "M_LEAST8W", "M_FLT16",
            "M_REDEF", "M_ASMFLAG", "M_CFIASM", "M_EMBED", "M_SEGFS", "M_SEGGS", "M_SYNC16", "M_NOATOMICS", "M_CLANG_ATLOCK",
        };
        const int wants[55] = {
            tc->want_opt, tc->want_osz, tc->want_noinl, tc->want_fastm, tc->want_noerr, tc->want_finite,
            tc->want_sse42, tc->want_avx2, tc->want_512f, tc->want_vbmi, tc->want_vbmi2, tc->want_vpclmul, tc->want_pclmul, tc->want_znver5,
            1, 1, 1, 1, 1, 1, tc->arch == WF_OPT_ARCH_X86_64, tc->arch == WF_OPT_ARCH_X86_64, 9, 17,
            64, 18, -16381, -4931, 16384, 4932, 21, 21, 1, 1, 1,
            16, 16, 16, 16, 16, 16,
            1, 2, 1, 8, 0,
            0, 0, 0, 0, 0, 0, tc->want_sse42, 0, 2,
        };
        for (uint32_t k = 0u; k < 55u; k += 1u)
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
// Test 5: #pragma STDC FP_CONTRACT / FENV_ACCESS capture + Multi-Unit Warm Reset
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
        }
    }
    if (ok)
    {
        printf("  [opt1_pragma_and_batch_reset] PASS\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 6: pragmas inside a body (#6124). The floating-point ones hold for the whole function and no other, and may only take a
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
// Test 8: BUSTER_WF_CHECK_LABELS' check of prologues (#6396): .eh_frame says of the optimizer's functions what it says of -O0's, though they have blocks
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

// ---------------------------------------------------------------------------
// Test 16: Opt predefine key reuse across every ordered pair of settings (#7193)
// ---------------------------------------------------------------------------
typedef struct WfOptMacroEntry WfOptMacroEntry;
struct WfOptMacroEntry
{
    char* name;
    char* body;
};

typedef struct WfOptMacroSnap WfOptMacroSnap;
struct WfOptMacroSnap
{
    WfOptMacroEntry* items;
    uint32_t count;
    uint32_t cap;
};

static int wf_opt_macro_entry_cmp(const void* a, const void* b)
{
    const WfOptMacroEntry* const ma = (const WfOptMacroEntry*)a;
    const WfOptMacroEntry* const mb = (const WfOptMacroEntry*)b;
    return strcmp(ma->name, mb->name);
}

static bool wf_opt_sbuf_append(char** buf, size_t* used, size_t* cap, const char* text, size_t len)
{
    bool ok = true;
    const size_t need = *used + len + 1u;
    if (need > *cap)
    {
        size_t ncap = *cap != 0u ? *cap * 2u : 128u;
        while (ncap < need)
        {
            ncap *= 2u;
        }
        char* const nb = (char*)realloc(*buf, ncap);
        if (nb == NULL)
        {
            ok = false;
        }
        else
        {
            *buf = nb;
            *cap = ncap;
        }
    }
    if (ok)
    {
        if (len != 0u)
        {
            memcpy(*buf + *used, text, len);
            *used += len;
        }
        (*buf)[*used] = '\0';
    }
    return ok;
}

static bool wf_opt_sbuf_append_fmt(char** buf, size_t* used, size_t* cap, const char* fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    return n >= 0 && (size_t)n < sizeof(tmp) && wf_opt_sbuf_append(buf, used, cap, tmp, (size_t)n);
}

static bool wf_opt_snap_append_tok(const WfEngine* eng, uint8_t kind, uint32_t data, uint8_t len, uint8_t flags,
                                   char** buf, size_t* used, size_t* cap)
{
    bool ok = true;
    const unsigned sp = (flags & BUSTER_WF_PP_SPACE) != 0u ? 1u : 0u;
    if (kind == WF_TOK_IDENT || kind == WF_TOK_MACRO_IDENT || kind == WF_TOK_PP_NUMBER)
    {
        const uint8_t ktag = kind == WF_TOK_PP_NUMBER ? WF_TOK_PP_NUMBER : WF_TOK_IDENT;
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:I:", (unsigned)ktag, sp);
        if (ok && data >= 1u && data <= eng->ident_count)
        {
            ok = wf_opt_sbuf_append(buf, used, cap, (const char*)wf_ident_ptr(eng, data), (size_t)eng->ident_str_len[data]);
        }
        else if (ok)
        {
            ok = wf_opt_sbuf_append_fmt(buf, used, cap, "#%u", data);
        }
        ok = ok && wf_opt_sbuf_append(buf, used, cap, "]", 1u);
    }
    else if (kind >= WF_TOK_KW_FIRST && kind <= WF_TOK_KW_LAST)
    {
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:K:", (unsigned)kind, sp);
        if (ok && data >= 1u && data <= eng->ident_count)
        {
            ok = wf_opt_sbuf_append(buf, used, cap, (const char*)wf_ident_ptr(eng, data), (size_t)eng->ident_str_len[data]);
        }
        ok = ok && wf_opt_sbuf_append(buf, used, cap, "]", 1u);
    }
    else if (kind == WF_TOK_INT)
    {
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:N:%u]", (unsigned)kind, sp, data);
    }
    else if (kind == WF_TOK_INT64)
    {
        if (data < eng->i64_count)
        {
            ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:L:%llu:%u:%u]", (unsigned)kind, sp,
                                        (unsigned long long)eng->i64_pool[data], eng->i64_type[data],
                                        (unsigned)eng->i64_is_ll[data]);
        }
        else
        {
            ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:L?#%u]", (unsigned)kind, sp, data);
        }
    }
    else if (kind == WF_TOK_FLOAT)
    {
        if (data < eng->f64_count)
        {
            ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:F:%llu:%u:%u]", (unsigned)kind, sp,
                                        (unsigned long long)eng->f64_pool[data], (unsigned)eng->f64_kind[data],
                                        (unsigned)eng->f64_ld_hi[data]);
        }
        else
        {
            ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:F?#%u]", (unsigned)kind, sp, data);
        }
    }
    else if (kind == WF_TOK_STR || kind == WF_TOK_CHAR || kind == WF_TOK_SPELL || kind == WF_TOK_OTHER)
    {
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:R:%u:", (unsigned)kind, sp, (unsigned)len);
        if (ok && (uint64_t)data + (uint64_t)len <= eng->src_arena_cap)
        {
            ok = wf_opt_sbuf_append(buf, used, cap, (const char*)(eng->src + data), (size_t)len);
        }
        ok = ok && wf_opt_sbuf_append(buf, used, cap, "]", 1u);
    }
    else if (kind == WF_TOK_PP_PARAM)
    {
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:P:%u:%u]", (unsigned)kind, sp, data, (unsigned)flags);
    }
    else
    {
        ok = wf_opt_sbuf_append_fmt(buf, used, cap, "[%u:%u:X:%u]", (unsigned)kind, sp, data);
    }
    return ok;
}

static void wf_opt_macro_snap_free(WfOptMacroSnap* snap)
{
    for (uint32_t i = 0u; i < snap->count; i += 1u)
    {
        free(snap->items[i].name);
        free(snap->items[i].body);
    }
    free(snap->items);
    snap->items = NULL;
    snap->count = 0u;
    snap->cap = 0u;
}

static bool wf_opt_macro_snap_capture(WfEngine* eng, WfOptMacroSnap* out)
{
    bool ok = true;
    memset(out, 0, sizeof(*out));
    if (eng->pp_baked_lazy)
    {
        wf_materialize_baked_pp_cold(eng);
    }
    if (eng->late_live != 0u)
    {
        fprintf(stderr, "FAIL [predef_reuse_snap]: unexpected waiting late_live=%u\n", eng->late_live);
        ok = false;
    }
    for (uint32_t id = 1u; ok && id <= eng->ident_count; id += 1u)
    {
        const bool bit_def = ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & UINT64_C(1)) != 0u;
        const bool bit_mac = ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & UINT64_C(1)) != 0u;
        const uint32_t mid = bit_mac ? wf_mid_of(eng, id) : eng->macro_of_ident[id];
        const bool is_query = bit_def && !bit_mac && mid == 0u;
        if (!is_query && (bit_def != (mid != 0u) || bit_mac != (mid != 0u)))
        {
            fprintf(stderr, "FAIL [predef_reuse_snap]: macro table inconsistent for id=%u bit_def=%d bit_mac=%d mid=%u\n",
                    id, bit_def ? 1 : 0, bit_mac ? 1 : 0, mid);
            ok = false;
        }
        else if (bit_def)
        {
            const uint32_t nlen = (uint32_t)eng->ident_str_len[id];
            char* const name = (char*)malloc((size_t)nlen + 1u);
            char* body = NULL;
            size_t bused = 0u;
            size_t bcap = 0u;
            if (name == NULL)
            {
                ok = false;
            }
            else if (is_query)
            {
                memcpy(name, wf_ident_ptr(eng, id), nlen);
                name[nlen] = '\0';
                ok = wf_opt_sbuf_append(&body, &bused, &bcap, "Q", 1u);
            }
            else
            {
                const WfMacro* const m = &eng->macros[mid];
                memcpy(name, wf_ident_ptr(eng, id), nlen);
                name[nlen] = '\0';
                if (m->mac_kind == WF_MAC_EMPTY)
                {
                    ok = wf_opt_sbuf_append(&body, &bused, &bcap, "E", 1u);
                }
                else if (m->mac_kind == WF_MAC_DYNAMIC)
                {
                    ok = wf_opt_sbuf_append_fmt(&body, &bused, &bcap, "D:%u", (unsigned)m->dyn_kind);
                }
                else if (m->mac_kind == WF_MAC_SINGLE)
                {
                    ok = wf_opt_sbuf_append(&body, &bused, &bcap, "S:", 2u) &&
                         wf_opt_snap_append_tok(eng, m->single_kind, m->single_data, m->single_len, 0u, &body, &bused, &bcap);
                }
                else if (m->mac_kind == WF_MAC_OBJECT)
                {
                    ok = wf_opt_sbuf_append_fmt(&body, &bused, &bcap, "O:%u:", m->tok_count);
                    for (uint32_t ti = 0u; ok && ti < m->tok_count; ti += 1u)
                    {
                        const uint32_t at = m->tok_start + ti;
                        ok = wf_opt_snap_append_tok(eng, eng->pp_tok_kind[at], eng->pp_tok_data[at], eng->pp_tok_len[at],
                                                    eng->pp_tok_flags[at], &body, &bused, &bcap);
                    }
                }
                else if (m->mac_kind == WF_MAC_FUNC)
                {
                    const unsigned var = (m->flags & BUSTER_WF_MAC_VARIADIC) != 0u ? 1u : 0u;
                    ok = wf_opt_sbuf_append_fmt(&body, &bused, &bcap, "F:%u:%u:%u:", (unsigned)m->param_count, var, m->tok_count);
                    for (uint32_t pi = 0u; ok && pi < (uint32_t)m->param_count; pi += 1u)
                    {
                        const uint32_t pid = eng->pp_param_ids[m->param_start + pi];
                        ok = wf_opt_sbuf_append(&body, &bused, &bcap, "(", 1u);
                        if (ok && pid >= 1u && pid <= eng->ident_count)
                        {
                            ok = wf_opt_sbuf_append(&body, &bused, &bcap, (const char*)wf_ident_ptr(eng, pid),
                                                    (size_t)eng->ident_str_len[pid]);
                        }
                        ok = ok && wf_opt_sbuf_append(&body, &bused, &bcap, ")", 1u);
                    }
                    for (uint32_t ti = 0u; ok && ti < m->tok_count; ti += 1u)
                    {
                        const uint32_t at = m->tok_start + ti;
                        ok = wf_opt_snap_append_tok(eng, eng->pp_tok_kind[at], eng->pp_tok_data[at], eng->pp_tok_len[at],
                                                    eng->pp_tok_flags[at], &body, &bused, &bcap);
                    }
                }
                else if (m->mac_kind == WF_MAC_LAZY)
                {
                    ok = wf_opt_sbuf_append_fmt(&body, &bused, &bcap, "Z:%u:", m->tok_count);
                    if (ok && (uint64_t)m->tok_start + (uint64_t)m->tok_count <= eng->src_arena_cap)
                    {
                        ok = wf_opt_sbuf_append(&body, &bused, &bcap, (const char*)(eng->src + m->tok_start), (size_t)m->tok_count);
                    }
                }
                else
                {
                    ok = wf_opt_sbuf_append_fmt(&body, &bused, &bcap, "U:%u", (unsigned)m->mac_kind);
                }
            }
            if (name != NULL)
            {
                if (ok && out->count == out->cap)
                {
                    const uint32_t ncap = out->cap != 0u ? out->cap * 2u : 512u;
                    WfOptMacroEntry* const ni = (WfOptMacroEntry*)realloc(out->items, (size_t)ncap * sizeof(*ni));
                    if (ni == NULL)
                    {
                        ok = false;
                    }
                    else
                    {
                        out->items = ni;
                        out->cap = ncap;
                    }
                }
                if (ok)
                {
                    out->items[out->count].name = name;
                    out->items[out->count].body = body;
                    out->count += 1u;
                }
                else
                {
                    free(name);
                    free(body);
                }
            }
        }
    }
    if (ok && out->count > 1u)
    {
        qsort(out->items, out->count, sizeof(out->items[0]), wf_opt_macro_entry_cmp);
    }
    if (!ok)
    {
        wf_opt_macro_snap_free(out);
    }
    return ok;
}

static bool wf_opt_macro_snap_equal(const WfOptMacroSnap* want, const WfOptMacroSnap* got, const char* ctx)
{
    bool ok = true;
    uint32_t wi = 0u;
    uint32_t gi = 0u;
    uint32_t diffs = 0u;
    while (wi < want->count || gi < got->count)
    {
        if (wi < want->count && gi < got->count)
        {
            const int cmp = strcmp(want->items[wi].name, got->items[gi].name);
            if (cmp == 0)
            {
                if (strcmp(want->items[wi].body, got->items[gi].body) != 0)
                {
                    if (diffs < 8u)
                    {
                        fprintf(stderr, "FAIL [%s]: macro '%s' body mismatch: got='%s' want='%s'\n",
                                ctx, want->items[wi].name, got->items[gi].body, want->items[wi].body);
                    }
                    diffs += 1u;
                }
                wi += 1u;
                gi += 1u;
            }
            else if (cmp < 0)
            {
                if (diffs < 8u)
                {
                    fprintf(stderr, "FAIL [%s]: macro '%s' missing in reused engine (want='%s')\n",
                            ctx, want->items[wi].name, want->items[wi].body);
                }
                diffs += 1u;
                wi += 1u;
            }
            else
            {
                if (diffs < 8u)
                {
                    fprintf(stderr, "FAIL [%s]: unexpected stale macro '%s' in reused engine (got='%s')\n",
                            ctx, got->items[gi].name, got->items[gi].body);
                }
                diffs += 1u;
                gi += 1u;
            }
        }
        else if (wi < want->count)
        {
            if (diffs < 8u)
            {
                fprintf(stderr, "FAIL [%s]: macro '%s' missing in reused engine (want='%s')\n",
                        ctx, want->items[wi].name, want->items[wi].body);
            }
            diffs += 1u;
            wi += 1u;
        }
        else
        {
            if (diffs < 8u)
            {
                fprintf(stderr, "FAIL [%s]: unexpected stale macro '%s' in reused engine (got='%s')\n",
                        ctx, got->items[gi].name, got->items[gi].body);
            }
            diffs += 1u;
            gi += 1u;
        }
    }
    if (diffs != 0u)
    {
        fprintf(stderr, "FAIL [%s]: total macro mismatches=%u (want_count=%u got_count=%u)\n",
                ctx, diffs, want->count, got->count);
        ok = false;
    }
    return ok;
}

#define BUSTER_WF_REUSE_ENUM_COUNT 53u

static const char* const wf_opt_reuse_enum_names[BUSTER_WF_REUSE_ENUM_COUNT] = {
    "R_OPT", "R_OSZ", "R_NOINL", "R_FASTM", "R_FINITE", "R_NOERR",
    "R_PIC", "R_pic", "R_PIE", "R_pie",
    "R_K8", "R_K8U", "R_ZNVER5", "R_ZNVER5U", "R_TUNE_ZNVER5",
    "R_SSE3", "R_SSSE3", "R_SSE41", "R_SSE42", "R_POPCNT", "R_CX16", "R_LAHF_SAHF", "R_CRC32",
    "R_AVX", "R_AVX2", "R_BMI", "R_BMI2", "R_FMA", "R_F16C", "R_LZCNT", "R_MOVBE", "R_XSAVE",
    "R_AVX512F", "R_AVX512BW", "R_AVX512CD", "R_AVX512DQ", "R_AVX512VL",
    "R_PCLMUL", "R_VPCLMULQDQ", "R_AVX512VBMI", "R_AVX512VBMI2", "R_AVX512VNNI",
    "R_AVX512BITALG", "R_AVX512VPOPCNTDQ", "R_AVX512IFMA", "R_AVX512BF16",
    "R_AES", "R_VAES", "R_GFNI", "R_ADX", "R_SHA",
    "R_SSE2", "R_STRICT",
};

static const char wf_opt_reuse_probe_body[] =
    "enum {\n"
    "#ifdef __OPTIMIZE__\n  R_OPT = __OPTIMIZE__,\n#else\n  R_OPT = 0,\n#endif\n"
    "#ifdef __OPTIMIZE_SIZE__\n  R_OSZ = __OPTIMIZE_SIZE__,\n#else\n  R_OSZ = 0,\n#endif\n"
    "#ifdef __NO_INLINE__\n  R_NOINL = __NO_INLINE__,\n#else\n  R_NOINL = 0,\n#endif\n"
    "#ifdef __FAST_MATH__\n  R_FASTM = __FAST_MATH__,\n#else\n  R_FASTM = 0,\n#endif\n"
    "#ifdef __FINITE_MATH_ONLY__\n  R_FINITE = __FINITE_MATH_ONLY__,\n#else\n  R_FINITE = -1,\n#endif\n"
    "#ifdef __NO_MATH_ERRNO__\n  R_NOERR = __NO_MATH_ERRNO__,\n#else\n  R_NOERR = 0,\n#endif\n"
    "#ifdef __PIC__\n  R_PIC = __PIC__,\n#else\n  R_PIC = 0,\n#endif\n"
    "#ifdef __pic__\n  R_pic = __pic__,\n#else\n  R_pic = 0,\n#endif\n"
    "#ifdef __PIE__\n  R_PIE = __PIE__,\n#else\n  R_PIE = 0,\n#endif\n"
    "#ifdef __pie__\n  R_pie = __pie__,\n#else\n  R_pie = 0,\n#endif\n"
    "#ifdef __k8\n  R_K8 = __k8,\n#else\n  R_K8 = 0,\n#endif\n"
    "#ifdef __k8__\n  R_K8U = __k8__,\n#else\n  R_K8U = 0,\n#endif\n"
    "#ifdef __znver5\n  R_ZNVER5 = __znver5,\n#else\n  R_ZNVER5 = 0,\n#endif\n"
    "#ifdef __znver5__\n  R_ZNVER5U = __znver5__,\n#else\n  R_ZNVER5U = 0,\n#endif\n"
    "#ifdef __tune_znver5__\n  R_TUNE_ZNVER5 = __tune_znver5__,\n#else\n  R_TUNE_ZNVER5 = 0,\n#endif\n"
    "#ifdef __SSE3__\n  R_SSE3 = __SSE3__,\n#else\n  R_SSE3 = 0,\n#endif\n"
    "#ifdef __SSSE3__\n  R_SSSE3 = __SSSE3__,\n#else\n  R_SSSE3 = 0,\n#endif\n"
    "#ifdef __SSE4_1__\n  R_SSE41 = __SSE4_1__,\n#else\n  R_SSE41 = 0,\n#endif\n"
    "#ifdef __SSE4_2__\n  R_SSE42 = __SSE4_2__,\n#else\n  R_SSE42 = 0,\n#endif\n"
    "#ifdef __POPCNT__\n  R_POPCNT = __POPCNT__,\n#else\n  R_POPCNT = 0,\n#endif\n"
    "#ifdef __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16\n  R_CX16 = __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16,\n#else\n  R_CX16 = 0,\n#endif\n"
    "#ifdef __LAHF_SAHF__\n  R_LAHF_SAHF = __LAHF_SAHF__,\n#else\n  R_LAHF_SAHF = 0,\n#endif\n"
    "#ifdef __CRC32__\n  R_CRC32 = __CRC32__,\n#else\n  R_CRC32 = 0,\n#endif\n"
    "#ifdef __AVX__\n  R_AVX = __AVX__,\n#else\n  R_AVX = 0,\n#endif\n"
    "#ifdef __AVX2__\n  R_AVX2 = __AVX2__,\n#else\n  R_AVX2 = 0,\n#endif\n"
    "#ifdef __BMI__\n  R_BMI = __BMI__,\n#else\n  R_BMI = 0,\n#endif\n"
    "#ifdef __BMI2__\n  R_BMI2 = __BMI2__,\n#else\n  R_BMI2 = 0,\n#endif\n"
    "#ifdef __FMA__\n  R_FMA = __FMA__,\n#else\n  R_FMA = 0,\n#endif\n"
    "#ifdef __F16C__\n  R_F16C = __F16C__,\n#else\n  R_F16C = 0,\n#endif\n"
    "#ifdef __LZCNT__\n  R_LZCNT = __LZCNT__,\n#else\n  R_LZCNT = 0,\n#endif\n"
    "#ifdef __MOVBE__\n  R_MOVBE = __MOVBE__,\n#else\n  R_MOVBE = 0,\n#endif\n"
    "#ifdef __XSAVE__\n  R_XSAVE = __XSAVE__,\n#else\n  R_XSAVE = 0,\n#endif\n"
    "#ifdef __AVX512F__\n  R_AVX512F = __AVX512F__,\n#else\n  R_AVX512F = 0,\n#endif\n"
    "#ifdef __AVX512BW__\n  R_AVX512BW = __AVX512BW__,\n#else\n  R_AVX512BW = 0,\n#endif\n"
    "#ifdef __AVX512CD__\n  R_AVX512CD = __AVX512CD__,\n#else\n  R_AVX512CD = 0,\n#endif\n"
    "#ifdef __AVX512DQ__\n  R_AVX512DQ = __AVX512DQ__,\n#else\n  R_AVX512DQ = 0,\n#endif\n"
    "#ifdef __AVX512VL__\n  R_AVX512VL = __AVX512VL__,\n#else\n  R_AVX512VL = 0,\n#endif\n"
    "#ifdef __PCLMUL__\n  R_PCLMUL = __PCLMUL__,\n#else\n  R_PCLMUL = 0,\n#endif\n"
    "#ifdef __VPCLMULQDQ__\n  R_VPCLMULQDQ = __VPCLMULQDQ__,\n#else\n  R_VPCLMULQDQ = 0,\n#endif\n"
    "#ifdef __AVX512VBMI__\n  R_AVX512VBMI = __AVX512VBMI__,\n#else\n  R_AVX512VBMI = 0,\n#endif\n"
    "#ifdef __AVX512VBMI2__\n  R_AVX512VBMI2 = __AVX512VBMI2__,\n#else\n  R_AVX512VBMI2 = 0,\n#endif\n"
    "#ifdef __AVX512VNNI__\n  R_AVX512VNNI = __AVX512VNNI__,\n#else\n  R_AVX512VNNI = 0,\n#endif\n"
    "#ifdef __AVX512BITALG__\n  R_AVX512BITALG = __AVX512BITALG__,\n#else\n  R_AVX512BITALG = 0,\n#endif\n"
    "#ifdef __AVX512VPOPCNTDQ__\n  R_AVX512VPOPCNTDQ = __AVX512VPOPCNTDQ__,\n#else\n  R_AVX512VPOPCNTDQ = 0,\n#endif\n"
    "#ifdef __AVX512IFMA__\n  R_AVX512IFMA = __AVX512IFMA__,\n#else\n  R_AVX512IFMA = 0,\n#endif\n"
    "#ifdef __AVX512BF16__\n  R_AVX512BF16 = __AVX512BF16__,\n#else\n  R_AVX512BF16 = 0,\n#endif\n"
    "#ifdef __AES__\n  R_AES = __AES__,\n#else\n  R_AES = 0,\n#endif\n"
    "#ifdef __VAES__\n  R_VAES = __VAES__,\n#else\n  R_VAES = 0,\n#endif\n"
    "#ifdef __GFNI__\n  R_GFNI = __GFNI__,\n#else\n  R_GFNI = 0,\n#endif\n"
    "#ifdef __ADX__\n  R_ADX = __ADX__,\n#else\n  R_ADX = 0,\n#endif\n"
    "#ifdef __SHA__\n  R_SHA = __SHA__,\n#else\n  R_SHA = 0,\n#endif\n"
    "#ifdef __SSE2__\n  R_SSE2 = __SSE2__,\n#else\n  R_SSE2 = 0,\n#endif\n"
    "#ifdef __STRICT_ANSI__\n  R_STRICT = __STRICT_ANSI__\n#else\n  R_STRICT = 0\n#endif\n"
    "};\n";

static bool wf_opt_reuse_read_enums(const WfEngine* eng, int out_vals[BUSTER_WF_REUSE_ENUM_COUNT], const char* ctx)
{
    bool seen[BUSTER_WF_REUSE_ENUM_COUNT];
    memset(seen, 0, sizeof(seen));
    for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
    {
        const uint32_t len = (uint32_t)eng->ident_str_len[id];
        if (len >= 4u && eng->binds[id] != 0u)
        {
            const uint8_t* const p = wf_ident_ptr(eng, id);
            if (p[0] == 'R' && p[1] == '_')
            {
                for (uint32_t k = 0u; k < BUSTER_WF_REUSE_ENUM_COUNT; k += 1u)
                {
                    if (!seen[k] && strlen(wf_opt_reuse_enum_names[k]) == len &&
                        memcmp(p, wf_opt_reuse_enum_names[k], len) == 0)
                    {
                        out_vals[k] = (int)wf_val_disp(eng->binds[id]);
                        seen[k] = true;
                        break;
                    }
                }
            }
        }
    }
    bool ok = true;
    for (uint32_t k = 0u; k < BUSTER_WF_REUSE_ENUM_COUNT; k += 1u)
    {
        if (!seen[k])
        {
            fprintf(stderr, "FAIL [%s]: missing enum binding '%s'\n", ctx, wf_opt_reuse_enum_names[k]);
            out_vals[k] = -999;
            ok = false;
        }
    }
    return ok;
}

// Computes independent expected enum values directly from the ground-truth WfOptCfg so deleting any input from
// wf_opt_predef_key (which affects both fresh and reused engines) cannot accidentally pass.
static void wf_opt_reuse_expected_enums(const WfOptCfg* cfg, int wants[BUSTER_WF_REUSE_ENUM_COUNT])
{
    const uint64_t isa = cfg->isa_mask;
    const bool opt = cfg->opt_level != WF_OPT_O0;
    const bool osz = cfg->opt_level == WF_OPT_OS || cfg->opt_level == WF_OPT_OZ;
    const bool noinl = !opt || cfg->no_inline;
    const bool fastm = cfg->fast_math;
    const bool noerr = cfg->fast_math || cfg->no_math_errno;
    const int pic_val = (cfg->pic || cfg->pie) ? 2 : 0;
    const int pie_val = (!cfg->pic && cfg->pie) ? 2 : 0;
    const int k8_val = cfg->arch == WF_OPT_ARCH_X86_64 ? 1 : 0;
    const int zn5 = (isa & BUSTER_WF_ISA_ZNVER5_TUNE) != 0u ? 1 : 0;
    const uint64_t bits[36] = {
        BUSTER_WF_ISA_SSE3, BUSTER_WF_ISA_SSSE3, BUSTER_WF_ISA_SSE4_1, BUSTER_WF_ISA_SSE4_2,
        BUSTER_WF_ISA_POPCNT, BUSTER_WF_ISA_CX16, BUSTER_WF_ISA_LAHF_SAHF, BUSTER_WF_ISA_CRC32,
        BUSTER_WF_ISA_AVX, BUSTER_WF_ISA_AVX2, BUSTER_WF_ISA_BMI, BUSTER_WF_ISA_BMI2,
        BUSTER_WF_ISA_FMA, BUSTER_WF_ISA_F16C, BUSTER_WF_ISA_LZCNT, BUSTER_WF_ISA_MOVBE, BUSTER_WF_ISA_XSAVE,
        BUSTER_WF_ISA_AVX512F, BUSTER_WF_ISA_AVX512BW, BUSTER_WF_ISA_AVX512CD, BUSTER_WF_ISA_AVX512DQ, BUSTER_WF_ISA_AVX512VL,
        BUSTER_WF_ISA_PCLMUL, BUSTER_WF_ISA_VPCLMULQDQ, BUSTER_WF_ISA_AVX512VBMI, BUSTER_WF_ISA_AVX512VBMI2, BUSTER_WF_ISA_AVX512VNNI,
        BUSTER_WF_ISA_AVX512BITALG, BUSTER_WF_ISA_AVX512VPOPCNTDQ, BUSTER_WF_ISA_AVX512IFMA, BUSTER_WF_ISA_AVX512BF16,
        BUSTER_WF_ISA_AES, BUSTER_WF_ISA_VAES, BUSTER_WF_ISA_GFNI, BUSTER_WF_ISA_ADX, BUSTER_WF_ISA_SHA,
    };
    wants[0] = opt ? 1 : 0;
    wants[1] = osz ? 1 : 0;
    wants[2] = noinl ? 1 : 0;
    wants[3] = fastm ? 1 : 0;
    wants[4] = fastm ? 1 : 0;
    wants[5] = noerr ? 1 : 0;
    wants[6] = pic_val;
    wants[7] = pic_val;
    wants[8] = pie_val;
    wants[9] = pie_val;
    wants[10] = k8_val;
    wants[11] = k8_val;
    wants[12] = zn5;
    wants[13] = zn5;
    wants[14] = zn5;
    for (uint32_t i = 0u; i < 36u; i += 1u)
    {
        wants[15u + i] = (isa & bits[i]) != 0u ? 1 : 0;
    }
    wants[51] = 1;
    wants[52] = 0;
}

static bool wf_opt_reuse_compare_enums(const int want[BUSTER_WF_REUSE_ENUM_COUNT], const int got[BUSTER_WF_REUSE_ENUM_COUNT],
                                       const char* ctx)
{
    bool ok = true;
    for (uint32_t k = 0u; k < BUSTER_WF_REUSE_ENUM_COUNT; k += 1u)
    {
        if (got[k] != want[k])
        {
            fprintf(stderr, "FAIL [%s]: enum %s got %d want %d\n", ctx, wf_opt_reuse_enum_names[k], got[k], want[k]);
            ok = false;
        }
    }
    return ok;
}

typedef struct WfOptReuseCase WfOptReuseCase;
struct WfOptReuseCase
{
    const char* label;
    const char* argv[4];
    bool internal_override;
    uint8_t internal_arch;
    uint64_t internal_isa_mask;
};

static bool wf_opt_reuse_build_cfg(const WfOptReuseCase* spec, WfOptCfg* out)
{
    bool ok = true;
    WfOptCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opt_active = true;
    cfg.opt_level = WF_OPT_O0;
    cfg.arch = WF_OPT_ARCH_X86_64;
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;
    WfCli cli;
    memset(&cli, 0, sizeof(cli));
    cli.tool = "wf_opt_test";
    char* av[5];
    int ac = 0;
    for (uint32_t i = 0u; i < 4u && spec->argv[i] != NULL; i += 1u)
    {
        av[ac++] = (char*)spec->argv[i];
    }
    for (int i = 0; i < ac; i += 1)
    {
        if (!wf_opt_cli_take(&cli, &cfg, ac, av, &i))
        {
            fprintf(stderr, "FAIL [predef_reuse_cfg %s]: unrecognized option '%s'\n", spec->label, av[i]);
            ok = false;
        }
    }
    if (cli.error_count != 0u)
    {
        fprintf(stderr, "FAIL [predef_reuse_cfg %s]: cli errors=%u\n", spec->label, cli.error_count);
        ok = false;
    }
    if (spec->internal_override)
    {
        cfg.arch = spec->internal_arch;
        cfg.isa_mask = spec->internal_isa_mask;
    }
    else
    {
        cfg.isa_mask = wf_opt_resolve_isa_mask_cold(&cfg);
    }
    *out = cfg;
    return ok;
}

static bool wf_opt_reuse_init_engine(WfEngine* eng, WfOptCtx* opt, const WfOptCfg* cfg, const char* inc_dir, bool batch)
{
    wf_engine_destroy(eng);
    memset(eng, 0, sizeof(*eng));
    memset(opt, 0, sizeof(*opt));
    bool ok = wf_engine_init_ex(eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO | (batch ? BUSTER_WF_INIT_BATCH : 0u));
    if (ok)
    {
        eng->batch_mode = batch;
        ok = wf_opt_init_cold(eng, opt, cfg);
    }
    if (ok)
    {
        opt->cfg = *cfg;
        eng->target_cx16 = (opt->cfg.isa_mask & BUSTER_WF_ISA_CX16) != 0u;
        eng->tu_target_mask = wf_opt_tu_target_mask_cold(&opt->cfg);
        eng->elf_direct_data = true;
        if (inc_dir != NULL)
        {
            eng->inc_dirs[0] = inc_dir;
            eng->inc_dir_count = 1u;
        }
    }
    return ok;
}

static void wf_opt_reuse_switch_cfg(WfEngine* eng, WfOptCtx* opt, const WfOptCfg* cfg)
{
    opt->cfg = *cfg;
    eng->target_cx16 = (opt->cfg.isa_mask & BUSTER_WF_ISA_CX16) != 0u;
    eng->tu_target_mask = wf_opt_tu_target_mask_cold(&opt->cfg);
}

// Iterative Hierholzer tour over the complete directed graph K_n: emits n*(n-1)+1 vertices visiting every ordered
// unequal pair (u, v) with u != v exactly once.
static uint32_t wf_opt_reuse_euler_tour(uint32_t n, uint32_t* tour, uint32_t tour_cap)
{
    uint32_t next_nbr[64];
    uint32_t stack[4096];
    uint32_t sp = 0u;
    uint32_t out_len = 0u;
    const uint32_t want_len = n * (n - 1u) + 1u;
    if (n >= 2u && n <= 64u && want_len <= tour_cap && want_len <= 4096u)
    {
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            next_nbr[i] = 0u;
        }
        stack[sp++] = 0u;
        while (sp > 0u)
        {
            const uint32_t u = stack[sp - 1u];
            uint32_t v = next_nbr[u];
            if (v == u)
            {
                v += 1u;
            }
            if (v < n)
            {
                next_nbr[u] = v + 1u;
                stack[sp++] = v;
            }
            else
            {
                tour[out_len++] = u;
                sp -= 1u;
            }
        }
        for (uint32_t i = 0u; i < out_len / 2u; i += 1u)
        {
            const uint32_t tmp = tour[i];
            tour[i] = tour[out_len - 1u - i];
            tour[out_len - 1u - i] = tmp;
        }
    }
    return out_len;
}

static bool test_opt1_predef_key_reuse(void)
{
    bool ok = false;
    static const WfOptReuseCase specs[] = {
        { "-O0", { "-O0", NULL, NULL, NULL }, false, 0u, 0u },
        { "-O1", { "-O1", NULL, NULL, NULL }, false, 0u, 0u },
        { "-O2", { "-O2", NULL, NULL, NULL }, false, 0u, 0u },
        { "-O3", { "-O3", NULL, NULL, NULL }, false, 0u, 0u },
        { "-Os", { "-Os", NULL, NULL, NULL }, false, 0u, 0u },
        { "-Oz", { "-Oz", NULL, NULL, NULL }, false, 0u, 0u },
        { "-Og", { "-Og", NULL, NULL, NULL }, false, 0u, 0u },
        { "-O2 -fno-inline", { "-O2", "-fno-inline", NULL, NULL }, false, 0u, 0u },
        { "-O2 -ffast-math", { "-O2", "-ffast-math", NULL, NULL }, false, 0u, 0u },
        { "-O2 -fno-math-errno", { "-O2", "-fno-math-errno", NULL, NULL }, false, 0u, 0u },
        { "-O2 -fPIC", { "-O2", "-fPIC", NULL, NULL }, false, 0u, 0u },
        { "-O2 -fPIE", { "-O2", "-fPIE", NULL, NULL }, false, 0u, 0u },
        { "-O0 -fPIE", { "-O0", "-fPIE", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=x86-64-v2", { "-O2", "-march=x86-64-v2", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=x86-64-v3", { "-O2", "-march=x86-64-v3", NULL, NULL }, false, 0u, 0u },
        { "-O0 -march=x86-64-v3", { "-O0", "-march=x86-64-v3", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=x86-64-v4", { "-O2", "-march=x86-64-v4", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=znver5", { "-O2", "-march=znver5", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=native", { "-O2", "-march=native", NULL, NULL }, false, 0u, 0u },
        { "-O2 -march=x86-64 -mavx2", { "-O2", "-march=x86-64", "-mavx2", NULL }, false, 0u, 0u },
        { "-O2 -march=x86-64-v4 -mavx512vbmi -mvpclmulqdq", { "-O2", "-march=x86-64-v4", "-mavx512vbmi", "-mvpclmulqdq" }, false, 0u, 0u },
        { "-O2 -march=znver5 -mno-avx512f", { "-O2", "-march=znver5", "-mno-avx512f", NULL }, false, 0u, 0u },
        { "-O2 -ffp-contract=off", { "-O2", "-ffp-contract=off", NULL, NULL }, false, 0u, 0u },
        { "-O2 -fwrapv", { "-O2", "-fwrapv", NULL, NULL }, false, 0u, 0u },
        { "internal(-O2 arch=v2 isa=x86-64)", { "-O2", NULL, NULL, NULL }, true, WF_OPT_ARCH_V2, BUSTER_WF_ISA_MASK_X86_64 },
        { "internal(-O2 arch=x86-64 isa=v2)", { "-O2", NULL, NULL, NULL }, true, WF_OPT_ARCH_X86_64, BUSTER_WF_ISA_MASK_V2 },
        { "-O2 -fpic", { "-O2", "-fpic", NULL, NULL }, false, 0u, 0u },
        { "-O2 -fpie", { "-O2", "-fpie", NULL, NULL }, false, 0u, 0u },
    };
    const uint32_t n = (uint32_t)(sizeof(specs) / sizeof(specs[0]));
    const uint32_t total_pairs = n * (n - 1u);

    char dir[] = "/tmp/wf_opt_predef_reuse_XXXXXX";
    if (mkdtemp(dir) != NULL)
    {
        char direct_path[PATH_MAX];
        char hdr_path[PATH_MAX];
        char via_hdr_path[PATH_MAX];
        char fail_direct_path[PATH_MAX];
        char fail_hdr_path[PATH_MAX];
        snprintf(direct_path, sizeof(direct_path), "%s/direct.c", dir);
        snprintf(hdr_path, sizeof(hdr_path), "%s/probe.h", dir);
        snprintf(via_hdr_path, sizeof(via_hdr_path), "%s/via_hdr.c", dir);
        snprintf(fail_direct_path, sizeof(fail_direct_path), "%s/fail_direct.c", dir);
        snprintf(fail_hdr_path, sizeof(fail_hdr_path), "%s/fail_hdr.c", dir);

        char hdr_src[sizeof(wf_opt_reuse_probe_body) + 512u];
        snprintf(hdr_src, sizeof(hdr_src),
                 "#ifndef WF_7193_PROBE_H\n#define WF_7193_PROBE_H\n"
                 "#ifdef __OPTIMIZE__\n#define WF_HDR_OPT __OPTIMIZE__\n#endif\n"
                 "#ifdef __NO_INLINE__\n#define WF_HDR_NOINL 1\n#endif\n"
                 "#ifdef __FAST_MATH__\n#define WF_HDR_FASTM 1\n#endif\n"
                 "#ifdef __NO_MATH_ERRNO__\n#define WF_HDR_NOERR 1\n#endif\n"
                 "#ifdef __PIC__\n#define WF_HDR_PIC __PIC__\n#endif\n"
                 "#ifdef __PIE__\n#define WF_HDR_PIE __PIE__\n#endif\n"
                 "#ifdef __k8\n#define WF_HDR_K8 1\n#endif\n"
                 "#ifdef __AVX2__\n#define WF_HDR_AVX2 1\n#endif\n"
                 "%s#endif\n",
                 wf_opt_reuse_probe_body);
        static const char via_hdr_src[] =
            "#include \"probe.h\"\n"
            "enum {\n"
            "  V_USE = (R_OPT ^ R_OSZ ^ R_NOINL ^ R_FASTM ^ R_FINITE ^ R_NOERR ^\n"
            "           R_PIC ^ R_pic ^ R_PIE ^ R_pie ^ R_K8 ^ R_K8U ^\n"
            "           R_ZNVER5 ^ R_ZNVER5U ^ R_TUNE_ZNVER5 ^ R_SSE3 ^ R_SSSE3 ^\n"
            "           R_SSE41 ^ R_SSE42 ^ R_POPCNT ^ R_CX16 ^ R_LAHF_SAHF ^ R_CRC32 ^\n"
            "           R_AVX ^ R_AVX2 ^ R_BMI ^ R_BMI2 ^ R_FMA ^ R_F16C ^ R_LZCNT ^\n"
            "           R_MOVBE ^ R_XSAVE ^ R_AVX512F ^ R_AVX512BW ^ R_AVX512CD ^\n"
            "           R_AVX512DQ ^ R_AVX512VL ^ R_PCLMUL ^ R_VPCLMULQDQ ^\n"
            "           R_AVX512VBMI ^ R_AVX512VBMI2 ^ R_AVX512VNNI ^ R_AVX512BITALG ^\n"
            "           R_AVX512VPOPCNTDQ ^ R_AVX512IFMA ^ R_AVX512BF16 ^ R_AES ^\n"
            "           R_VAES ^ R_GFNI ^ R_ADX ^ R_SHA ^ R_SSE2 ^ R_STRICT)\n"
            "};\n";
        static const char fail_direct_src[] =
            "#define WF_7193_FAIL_LEAK 1\n"
            "_Static_assert(0, \"wf_7193_intentional_fail\");\n";
        static const char fail_hdr_src[] =
            "#include \"probe.h\"\n"
            "#define WF_7193_FAIL_LEAK 1\n"
            "_Static_assert(0, \"wf_7193_intentional_fail\");\n";

        FILE* const f0 = fopen(direct_path, "wb");
        FILE* const f1 = fopen(hdr_path, "wb");
        FILE* const f2 = fopen(via_hdr_path, "wb");
        FILE* const f3 = fopen(fail_direct_path, "wb");
        FILE* const f4 = fopen(fail_hdr_path, "wb");
        const bool wrote = f0 != NULL && f1 != NULL && f2 != NULL && f3 != NULL && f4 != NULL &&
                           fwrite(wf_opt_reuse_probe_body, 1u, sizeof(wf_opt_reuse_probe_body) - 1u, f0) == sizeof(wf_opt_reuse_probe_body) - 1u &&
                           fwrite(hdr_src, 1u, strlen(hdr_src), f1) == strlen(hdr_src) &&
                           fwrite(via_hdr_src, 1u, sizeof(via_hdr_src) - 1u, f2) == sizeof(via_hdr_src) - 1u &&
                           fwrite(fail_direct_src, 1u, sizeof(fail_direct_src) - 1u, f3) == sizeof(fail_direct_src) - 1u &&
                           fwrite(fail_hdr_src, 1u, sizeof(fail_hdr_src) - 1u, f4) == sizeof(fail_hdr_src) - 1u;
        if (f0 != NULL)
        {
            fclose(f0);
        }
        if (f1 != NULL)
        {
            fclose(f1);
        }
        if (f2 != NULL)
        {
            fclose(f2);
        }
        if (f3 != NULL)
        {
            fclose(f3);
        }
        if (f4 != NULL)
        {
            fclose(f4);
        }

        WfOptCfg cfgs[32];
        WfOptMacroSnap* const ref_direct = (WfOptMacroSnap*)calloc(n, sizeof(*ref_direct));
        WfOptMacroSnap* const ref_header = (WfOptMacroSnap*)calloc(n, sizeof(*ref_header));
        int (*const ref_direct_enums)[BUSTER_WF_REUSE_ENUM_COUNT] =
            (int (*)[BUSTER_WF_REUSE_ENUM_COUNT])calloc(n, sizeof(*ref_direct_enums));
        int (*const ref_header_enums)[BUSTER_WF_REUSE_ENUM_COUNT] =
            (int (*)[BUSTER_WF_REUSE_ENUM_COUNT])calloc(n, sizeof(*ref_header_enums));
        uint32_t tour[1024];
        const uint32_t tour_len = wf_opt_reuse_euler_tour(n, tour, 1024u);
        ok = wrote && ref_direct != NULL && ref_header != NULL && ref_direct_enums != NULL && ref_header_enums != NULL &&
             tour_len == total_pairs + 1u;

        // Verify the Eulerian tour covers every ordered unequal pair (from, to) exactly once.
        if (ok)
        {
            uint8_t seen[32][32];
            memset(seen, 0, sizeof(seen));
            for (uint32_t e = 0u; e < total_pairs; e += 1u)
            {
                const uint32_t u = tour[e];
                const uint32_t v = tour[e + 1u];
                if (u >= n || v >= n || u == v)
                {
                    ok = false;
                }
                else
                {
                    seen[u][v] += 1u;
                }
            }
            for (uint32_t u = 0u; ok && u < n; u += 1u)
            {
                for (uint32_t v = 0u; ok && v < n; v += 1u)
                {
                    const uint8_t want_seen = u == v ? 0u : 1u;
                    if (seen[u][v] != want_seen)
                    {
                        fprintf(stderr, "FAIL [predef_reuse_tour]: pair (%u,%u) seen %u times\n", u, v, (unsigned)seen[u][v]);
                        ok = false;
                    }
                }
            }
        }

        // Build all N configs and capture fresh-engine macro snapshots and evaluated enums (direct + header),
        // verifying each fresh engine against independent ground-truth expected values.
        for (uint32_t i = 0u; ok && i < n; i += 1u)
        {
            ok = wf_opt_reuse_build_cfg(&specs[i], &cfgs[i]);
            int want_enums[BUSTER_WF_REUSE_ENUM_COUNT];
            if (ok)
            {
                wf_opt_reuse_expected_enums(&cfgs[i], want_enums);
            }
            for (uint32_t hm = 0u; ok && hm < 2u; hm += 1u)
            {
                const char* const path = hm == 0u ? direct_path : via_hdr_path;
                const char* const inc = hm == 0u ? NULL : dir;
                WfOptMacroSnap* const dst_snap = hm == 0u ? &ref_direct[i] : &ref_header[i];
                int* const dst_enums = hm == 0u ? ref_direct_enums[i] : ref_header_enums[i];
                char ctx[192];
                snprintf(ctx, sizeof(ctx), "fresh %s %s", hm == 0u ? "direct" : "header", specs[i].label);
                if (!wf_opt_reuse_init_engine(&t_eng, &t_opt, &cfgs[i], inc, false) ||
                    !wf_compile_unit(&t_eng, path, false))
                {
                    fprintf(stderr, "FAIL [%s]: compile failed: %s\n", ctx,
                            t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                    ok = false;
                }
                else
                {
                    ok = wf_opt_reuse_read_enums(&t_eng, dst_enums, ctx) &&
                         wf_opt_reuse_compare_enums(want_enums, dst_enums, ctx) &&
                         wf_opt_macro_snap_capture(&t_eng, dst_snap);
                }
            }
        }

        // Verify -fpic/-fpie fresh level-2 values and exact aliasing with -fPIC/-fPIE (direct + header, untouched per #7193).
        if (ok)
        {
            static const uint32_t alias_pairs[2][2] = { { 10u, 26u }, { 11u, 27u } };
            for (uint32_t ci = 0u; ok && ci < 2u; ci += 1u)
            {
                const uint32_t upper = alias_pairs[ci][0];
                const uint32_t lower = alias_pairs[ci][1];
                const int want_pie = ci == 1u ? 2 : 0;
                const int* const de = ref_direct_enums[lower];
                const int* const he = ref_header_enums[lower];
                if (cfgs[lower].pic != cfgs[upper].pic || cfgs[lower].pie != cfgs[upper].pie ||
                    de[6] != 2 || de[7] != 2 || de[8] != want_pie || de[9] != want_pie ||
                    he[6] != 2 || he[7] != 2 || he[8] != want_pie || he[9] != want_pie)
                {
                    fprintf(stderr, "FAIL [%s]: PIC/PIE level-2 alias check failed (direct PIC=%d PIE=%d header PIC=%d PIE=%d want_PIE=%d)\n",
                            specs[lower].label, de[6], de[8], he[6], he[8], want_pie);
                    ok = false;
                }
                else
                {
                    ok = wf_opt_reuse_compare_enums(ref_direct_enums[upper], de, specs[lower].label) &&
                         wf_opt_reuse_compare_enums(ref_header_enums[upper], he, specs[lower].label) &&
                         wf_opt_macro_snap_equal(&ref_direct[upper], &ref_direct[lower], specs[lower].label) &&
                         wf_opt_macro_snap_equal(&ref_header[upper], &ref_header[lower], specs[lower].label);
                }
            }
        }

        // Run all 4 full-matrix variants in a single reused engine each:
        //   0: direct
        //   1: header (#include "probe.h")
        //   2: direct with intentionally failed unit between every pair
        //   3: header with intentionally failed unit (also including "probe.h") between every pair
        static const char* const variant_names[4] = {
            "direct",
            "header",
            "direct+fail",
            "header+fail",
        };
        uint32_t variant_counts[4] = { 0u, 0u, 0u, 0u };
        uint32_t fail_confirmed[4] = { 0u, 0u, 0u, 0u };
        uint32_t hdr_pool_vars = 0u;
        for (uint32_t var = 0u; ok && var < 4u; var += 1u)
        {
            const bool use_hdr = (var == 1u || var == 3u);
            const bool with_fail = (var == 2u || var == 3u);
            const char* const path = use_hdr ? via_hdr_path : direct_path;
            const char* const fail_path = use_hdr ? fail_hdr_path : fail_direct_path;
            const char* const inc = use_hdr ? dir : NULL;
            const WfOptMacroSnap* const refs = use_hdr ? ref_header : ref_direct;
            int (*const ref_enums)[BUSTER_WF_REUSE_ENUM_COUNT] = use_hdr ? ref_header_enums : ref_direct_enums;
            const uint32_t start_idx = tour[0];

            if (!wf_opt_reuse_init_engine(&t_eng, &t_opt, &cfgs[start_idx], inc, true) ||
                !wf_compile_unit(&t_eng, path, false))
            {
                fprintf(stderr, "FAIL [predef_reuse %s]: initial compile failed: %s\n", variant_names[var],
                        t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                ok = false;
            }
            for (uint32_t e = 0u; ok && e < total_pairs; e += 1u)
            {
                const uint32_t from = tour[e];
                const uint32_t to = tour[e + 1u];
                char ctx[256];
                snprintf(ctx, sizeof(ctx), "%s: %s -> %s", variant_names[var], specs[from].label, specs[to].label);
                if (t_eng.predef_snap == NULL || !t_eng.predef_snap->valid)
                {
                    fprintf(stderr, "FAIL [%s]: predef_snap not valid before transition\n", ctx);
                    ok = false;
                }
                if (ok && use_hdr && t_eng.hdr_pool != NULL && t_eng.hdr_pool->var_count > hdr_pool_vars)
                {
                    hdr_pool_vars = t_eng.hdr_pool->var_count;
                }
                if (ok && with_fail)
                {
                    wf_engine_reset_warm(&t_eng);
                    const bool fail_ok = wf_compile_unit(&t_eng, fail_path, false);
                    if (fail_ok || !t_eng.failed || t_eng.fail_reason == NULL ||
                        strstr(t_eng.fail_reason, "wf_7193_intentional_fail") == NULL)
                    {
                        fprintf(stderr, "FAIL [%s]: intentional failure did not fail as expected (ok=%d failed=%d reason='%s')\n",
                                ctx, fail_ok ? 1 : 0, t_eng.failed ? 1 : 0,
                                t_eng.fail_reason != NULL ? t_eng.fail_reason : "(null)");
                        ok = false;
                    }
                    else
                    {
                        fail_confirmed[var] += 1u;
                    }
                }
                if (ok)
                {
                    wf_opt_reuse_switch_cfg(&t_eng, &t_opt, &cfgs[to]);
                    wf_engine_reset_warm(&t_eng);
                    if (!wf_compile_unit(&t_eng, path, false))
                    {
                        fprintf(stderr, "FAIL [%s]: compile failed: %s\n", ctx,
                                t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                        ok = false;
                    }
                    else
                    {
                        int got_enums[BUSTER_WF_REUSE_ENUM_COUNT];
                        WfOptMacroSnap got_snap;
                        ok = wf_opt_reuse_read_enums(&t_eng, got_enums, ctx) &&
                             wf_opt_reuse_compare_enums(ref_enums[to], got_enums, ctx) &&
                             wf_opt_macro_snap_capture(&t_eng, &got_snap);
                        if (ok)
                        {
                            ok = wf_opt_macro_snap_equal(&refs[to], &got_snap, ctx);
                            wf_opt_macro_snap_free(&got_snap);
                        }
                        if (ok)
                        {
                            variant_counts[var] += 1u;
                        }
                    }
                }
            }
        }
        if (ok && hdr_pool_vars == 0u)
        {
            fprintf(stderr, "FAIL [predef_reuse]: header pool recorded 0 variants (header replay path not exercised)\n");
            ok = false;
        }

        // Exercise reset-before-mutate order (triggers wf_prepare_unit_cold's cfg_hash mismatch check) across all
        // eight single-field axes in both directions, direct and via header.
        static const uint32_t single_field_pairs[][2] = {
            { 0u, 2u },   // opt_level: -O0 <-> -O2
            { 2u, 4u },   // opt_level: -O2 <-> -Os
            { 2u, 7u },   // no_inline: -O2 <-> -O2 -fno-inline
            { 9u, 8u },   // fast_math: -O2 -fno-math-errno <-> -O2 -ffast-math
            { 2u, 9u },   // no_math_errno: -O2 <-> -O2 -fno-math-errno
            { 2u, 10u },  // pic: -O2 <-> -O2 -fPIC
            { 2u, 26u },  // pic spelling: -O2 <-> -O2 -fpic
            { 2u, 11u },  // pie: -O2 <-> -O2 -fPIE
            { 2u, 27u },  // pie spelling: -O2 <-> -O2 -fpie
            { 12u, 0u },  // pie at -O0: -O0 -fPIE <-> -O0
            { 10u, 11u }, // pic vs pie: -O2 -fPIC <-> -O2 -fPIE
            { 26u, 27u }, // pic vs pie spellings: -O2 -fpic <-> -O2 -fpie
            { 2u, 24u },  // arch only (equal isa_mask=x86-64): -O2 <-> internal(arch=v2)
            { 13u, 25u }, // arch only (equal isa_mask=v2): -O2 -march=x86-64-v2 <-> internal(arch=x86-64)
            { 2u, 19u },  // isa_mask only (equal arch=x86-64, cx16=0): -O2 <-> -O2 -march=x86-64 -mavx2
            { 16u, 20u }, // isa_mask only (equal arch=v4, cx16=1): -O2 -march=x86-64-v4 <-> +vbmi+vpclmul
        };
        const uint32_t n_rbm = (uint32_t)(sizeof(single_field_pairs) / sizeof(single_field_pairs[0]));
        uint32_t rbm_transitions = 0u;
        for (uint32_t hm = 0u; ok && hm < 2u; hm += 1u)
        {
            const char* const path = hm == 0u ? direct_path : via_hdr_path;
            const char* const inc = hm == 0u ? NULL : dir;
            const WfOptMacroSnap* const refs = hm == 0u ? ref_direct : ref_header;
            int (*const ref_enums)[BUSTER_WF_REUSE_ENUM_COUNT] = hm == 0u ? ref_direct_enums : ref_header_enums;
            ok = wf_opt_reuse_init_engine(&t_eng, &t_opt, &cfgs[0], inc, true) &&
                 wf_compile_unit(&t_eng, path, false);
            for (uint32_t pi = 0u; ok && pi < n_rbm; pi += 1u)
            {
                for (uint32_t rev = 0u; ok && rev < 2u; rev += 1u)
                {
                    const uint32_t from = rev == 0u ? single_field_pairs[pi][0] : single_field_pairs[pi][1];
                    const uint32_t to = rev == 0u ? single_field_pairs[pi][1] : single_field_pairs[pi][0];
                    char ctx[256];
                    snprintf(ctx, sizeof(ctx), "reset-before-mutate %s: %s -> %s",
                             hm == 0u ? "direct" : "header", specs[from].label, specs[to].label);
                    wf_opt_reuse_switch_cfg(&t_eng, &t_opt, &cfgs[from]);
                    wf_engine_reset_warm(&t_eng);
                    if (!wf_compile_unit(&t_eng, path, false))
                    {
                        fprintf(stderr, "FAIL [%s]: setup compile failed\n", ctx);
                        ok = false;
                    }
                    else
                    {
                        wf_engine_reset_warm(&t_eng);
                        if (!t_eng.pp_predefs_seeded || t_eng.predef_snap == NULL || !t_eng.predef_snap->valid)
                        {
                            fprintf(stderr, "FAIL [%s]: expected restored predef_snap before mutate\n", ctx);
                            ok = false;
                        }
                        else
                        {
                            wf_opt_reuse_switch_cfg(&t_eng, &t_opt, &cfgs[to]);
                            if (!wf_compile_unit(&t_eng, path, false))
                            {
                                fprintf(stderr, "FAIL [%s]: compile failed: %s\n", ctx,
                                        t_eng.fail_reason != NULL ? t_eng.fail_reason : "(none)");
                                ok = false;
                            }
                            else
                            {
                                int got_enums[BUSTER_WF_REUSE_ENUM_COUNT];
                                WfOptMacroSnap got_snap;
                                ok = wf_opt_reuse_read_enums(&t_eng, got_enums, ctx) &&
                                     wf_opt_reuse_compare_enums(ref_enums[to], got_enums, ctx) &&
                                     wf_opt_macro_snap_capture(&t_eng, &got_snap);
                                if (ok)
                                {
                                    ok = wf_opt_macro_snap_equal(&refs[to], &got_snap, ctx);
                                    wf_opt_macro_snap_free(&got_snap);
                                }
                                if (ok)
                                {
                                    rbm_transitions += 1u;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (ok)
        {
            printf("  [opt1_predef_key_reuse] PASS (N=%u configs, %u ordered pairs/variant: direct=%u header=%u direct+fail=%u/%u header+fail=%u/%u reset-before-mutate=%u, %u fresh macros baseline, hdr_pool_vars=%u)\n",
                   n, total_pairs, variant_counts[0], variant_counts[1],
                   variant_counts[2], fail_confirmed[2], variant_counts[3], fail_confirmed[3],
                   rbm_transitions, ref_direct[0].count, hdr_pool_vars);
        }

        if (ref_direct != NULL)
        {
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                wf_opt_macro_snap_free(&ref_direct[i]);
            }
            free(ref_direct);
        }
        if (ref_header != NULL)
        {
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                wf_opt_macro_snap_free(&ref_header[i]);
            }
            free(ref_header);
        }
        free(ref_direct_enums);
        free(ref_header_enums);
        (void)unlink(direct_path);
        (void)unlink(hdr_path);
        (void)unlink(via_hdr_path);
        (void)unlink(fail_direct_path);
        (void)unlink(fail_hdr_path);
        (void)rmdir(dir);
    }
    return ok;
}

static bool wf_opt_test_type_work(const char* text, size_t length, const WfEngine** used)
{
    const WfOptCfg cfg = wf_opt_test_default_cfg();
    *used = &t_eng;
    return strlen(text) == length && wf_opt_test_compile_mem(text, &cfg, 0u);
}

static bool wf_opt1_test_run(void)
{
    printf("=== Wavefront Opt-1 (#5522) Unit & Negative Tests ===\n");
    bool ok = true;
    ok = test_opt1_capture_store() && ok;
    ok = test_opt1_fn_section() && ok;
    ok = test_opt1_fn_declared() && ok;
    ok = test_opt1_addr_taken_5278() && ok;
    ok = test_opt1_cli_predefs_and_fallback() && ok;
    ok = test_opt1_pragma_and_batch_reset() && ok;
    ok = test_opt1_body_pragmas() && ok;
    ok = test_opt1_store_tokens() && ok;
    ok = test_opt1_prologue_check() && ok;
    ok = test_opt1_c_std_isolation() && ok;
    ok = test_opt1_predef_reuse_same_ptr() && ok;
    ok = test_opt1_predef_key_reuse() && ok;
    ok = wf_test_type_work(wf_opt_test_type_work) && ok;
    wf_engine_destroy(&t_eng);
    if (ok)
    {
        printf("=== Wavefront Opt-1 (#5522): ALL 13 TEST GROUPS PASS ===\n");
    }
    else
    {
        fprintf(stderr, "=== Wavefront Opt-1 (#5522): FAILED ===\n");
    }
    return ok;
}

static WfEngine* wf_opt_specs_start(void)
{
    return wf_ct_start() ? &ct_eng : NULL;
}

int main(int argc, char** argv)
{
    int rc = wf_const_test_main(argc, argv);
    rc = rc >= 0 ? rc : wf_specs_main(argc, argv, wf_opt_specs_start);
    const bool opt1 = argc == 1 || (argc == 2 && strcmp(argv[1], "--opt1") == 0);
    const bool ir = argc == 1 || (argc == 2 && strcmp(argv[1], "--ir") == 0);
    if (rc >= 0)
    {
    }
    else if (!opt1 && !ir)
    {
        fprintf(stderr, "usage: wf_opt_test [--opt1 | --ir | --const DIR | --const-random CLANG COUNT SEED | --const-refresh CLANG DIR | --const-row CLANG OP LEFT RIGHT | --specs FILE | --specs-refresh CLANG FILE | --specs-unit PLACE LETTERS]\n");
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
