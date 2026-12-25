// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path: a captured function to code in the engine's object (#5829, #5520 M2).
//
// wf_opt_codegen_fn takes one function through B1 (IR), B2 (selection and allocation), K-Emit and K-Enc, and appends the
// result to the engine's .text with its relocations and symbol, where -O0's functions of the same unit are too. A refused
// function leaves a reason and nothing else: only the last step writes to the object, and one that fails there, at a full
// section, has what it wrote taken back (wf_opt_codegen_append).
//
// B1 reads each function once, and checks it while it builds the IR (#6089). -O0's copy of the reader reads one again where B1 found
// an error, to word it as buster-wf-cc does or to find none (wf_opt_codegen_word_error), where B1 stepped over tokens, and where
// --opt-strict refuses the function. What it wrote is taken back (wf_opt_codegen_check).
//
// The IR module numbers symbols on its own. One that the engine knows resolves to its entry in the object's symbol table;
// strings, static locals and compound literals, which B1 keeps in the module, are placed in .rodata, .data or .bss when a
// function that is kept first refers to them, and a thread-local one in .tdata or .tbss, with a symbol of its own: a linker
// takes a relocation against such a section's symbol for an error.
//
// Compiled only with BUSTER_WF_IR_SINK and BUSTER_WF_OPT_CODEGEN, after c_wavefront.c (tools/wavefront/wf_opt_cc.c).
#pragma once

#include <buster/compiler/c_wavefront_opt_b1_sink.c>
#include <buster/compiler/c_wavefront_opt_b2_soa.c>
#include <buster/compiler/c_wavefront_opt_enc.c>
#include <buster/compiler/c_wavefront_opt_emit.c>
#include <buster/compiler/c_wavefront_opt_verify.c>
#include <buster/compiler/c_wavefront_opt_b2_verify.c>

#define BUSTER_WF_OPT_CG_OPS (UINT32_C(1) << 20)

// Where an IR symbol is: an object symbol or, with bit 31, a section, as WfObjReloc.sym_idx has them, and an offset.
typedef struct WfOptHome WfOptHome;
struct WfOptHome
{
    uint32_t sym;
    uint32_t off;
};

#define BUSTER_WF_OPT_HOME_NONE UINT32_C(0)

struct WfOptCodegen
{
    WfB1ModuleCtx mc;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptB2Work b2;
    WfOptIrArena verify;    // the verifiers' own, with --opt-verify only
    WfOptIrArena inl_arena; // stashed between units for wf_inl_begin
    size_t b2_huge_end;     // bytes from b2.arena.base already advised MADV_HUGEPAGE
    WfOptHome* homes;       // by IR symbol
    uint32_t* placing;      // globals whose relocations are still to be written
    uint32_t* homed;        // the symbols that got a home for the function being appended
    uint32_t homed_count;
    uint32_t home_cap;
    uint32_t helpers[WF_EMIT_FN_COUNT];
    uint8_t* referred;      // by identifier: enum WfOptReferred
    uint32_t referred_cap;
    uint32_t isa;
    uint32_t emitted;
    uint32_t refused;
    const char* why;
    char msg[128];
    uint8_t* own_kind;      // the tile's own tokens, which the checks of a stored parameter list use
    uint32_t* own_data;
    bool ready;
    bool no_memory;         // the unit's state couldn't be made, and isn't tried again for each function (#6396)
    bool lacks_memory;      // why the last function was refused
};

// What -O0's code of the functions that were optimized says of a name, which their own code may not say.
enum WfOptReferred
{
    WF_OPT_REFERRED_NOT = 0,
    WF_OPT_REFERRED_TO = 1,
    WF_OPT_REFERRED_CHECKED = 2,
};

// Promotes untouched 2 MiB slabs of b2.arena to THP when a unit or function will fill them (>= 1 MiB).
static void wf_opt_codegen_advise_b2_huge(WfOptCodegen* cg, size_t est_bytes)
{
#ifdef MADV_HUGEPAGE
    const size_t huge = (size_t)(UINT64_C(2) << 20);
    const size_t half = huge >> 1;
    const size_t want = est_bytes >= half ? ((est_bytes + half) & ~(huge - 1u)) : 0u;
    const size_t safe_lo = (cg->b2.arena.high_water + huge - 1u) & ~(huge - 1u);
    const size_t lo = cg->b2_huge_end > safe_lo ? cg->b2_huge_end : safe_lo;
    if (want > lo && want <= cg->b2.arena.cap)
    {
        (void)madvise(cg->b2.arena.base + lo, want - lo, MADV_HUGEPAGE);
        cg->b2_huge_end = want;
    }
#else
    (void)cg;
    (void)est_bytes;
#endif
}

// End-of-unit reset: keeps the mapped arenas (mod, b2, verify, inl_arena) alive across units in a process (#6142).
static void wf_opt_codegen_end(WfOptCodegen* cg)
{
    if (cg->mc.inl.arena.owned)
    {
        wf_opt_ir_arena_destroy(&cg->inl_arena);
        cg->inl_arena = cg->mc.inl.arena;
        memset(&cg->mc.inl.arena, 0, sizeof(cg->mc.inl.arena));
    }
    wf_b1_mod_ctx_destroy(&cg->mc);
    if (cg->ssa.scratch.owned)
    {
        wf_opt_ssa_destroy(&cg->ssa);
    }
    else
    {
        memset(&cg->ssa, 0, sizeof(cg->ssa));
    }
    cg->homes = NULL;
    cg->placing = NULL;
    cg->homed = NULL;
    cg->homed_count = 0u;
    cg->home_cap = 0u;
    memset(cg->helpers, 0, sizeof(cg->helpers));
    cg->referred = NULL;
    cg->referred_cap = 0u;
    cg->isa = 0u;
    cg->emitted = 0u;
    cg->refused = 0u;
    cg->why = NULL;
    cg->msg[0] = '\0';
    cg->own_kind = NULL;
    cg->own_data = NULL;
    cg->ready = false;
    cg->no_memory = false;
    cg->lacks_memory = false;
}

static void wf_opt_codegen_destroy(WfOptCodegen* cg)
{
    wf_opt_codegen_end(cg);
    wf_opt_mod_destroy(&cg->mod);
    wf_b2_work_destroy(&cg->b2);
    wf_opt_ir_arena_destroy(&cg->verify);
    wf_opt_ir_arena_destroy(&cg->inl_arena);
    memset(cg, 0, sizeof(*cg));
}

static bool wf_opt_codegen_begin(WfOptCodegen* cg, WfEngine* eng)
{
    const uint64_t isa = eng->opt->cfg.isa_mask;
    const uint32_t tok_tot = eng->opt != NULL ? eng->opt->store.tok_kind_used : 0u;
    const size_t mod_arena_sz = tok_tot > 800000u ? (UINT64_C(1) << 31) : (UINT64_C(256) << 20);
    const size_t ssa_sz = tok_tot > 800000u ? (UINT64_C(128) << 20) : (UINT64_C(64) << 20);
    const uint32_t names = wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END); // the unit's symbols are those of its end
    wf_opt_codegen_end(cg);
#if BUSTER_WF_OPT_SMALL_TABLES
    wf_opt_growth_unit += 1u;
    wf_opt_growth_count = 0u;
#endif
    cg->isa = ((isa & BUSTER_WF_ISA_BMI) != 0u ? BUSTER_WF_B2_ISA_BMI1 : 0u) | ((isa & BUSTER_WF_ISA_BMI2) != 0u ? BUSTER_WF_B2_ISA_BMI2 : 0u);
    bool ok = wf_opt_mod_reuse_for_engine(&cg->mod, eng, mod_arena_sz, false) &&
              wf_opt_ssa_init_sub_top(&cg->ssa, &cg->mod, ssa_sz) &&
              (cg->b2.arena.owned || wf_b2_work_init_ex(&cg->b2, (size_t)1u << 31, false)) &&
              wf_b1_mod_ctx_init(&cg->mc, eng, &cg->mod, &cg->ssa) && wf_b1_import_unit_globals(&cg->mc);
    if (ok)
    {
        cg->mc.inl.arena = cg->inl_arena;
        memset(&cg->inl_arena, 0, sizeof(cg->inl_arena));
        ok = wf_inl_begin(&cg->mc) &&
             (!eng->opt->cfg.opt_verify || cg->verify.owned || wf_opt_ir_arena_init_ex(&cg->verify, (size_t)1u << 31, false));
    }
    if (ok)
    {
        wf_opt_codegen_advise_b2_huge(cg, (size_t)eng->opt->store.tok_longest * 320u);
        cg->b2.isa = cg->isa;
        cg->home_cap = cg->mod.sym_cap;
        cg->homes = (WfOptHome*)wf_opt_ir_arena_zalloc(&cg->mod.arena, (size_t)cg->home_cap * sizeof(WfOptHome), 64u);
        cg->referred_cap = eng->ident_count + 1u;
        cg->referred = (uint8_t*)wf_opt_ir_arena_zalloc(&cg->mod.arena, cg->referred_cap, 64u);
        cg->placing = (uint32_t*)wf_opt_ir_arena_alloc(&cg->mod.arena, (size_t)cg->home_cap * sizeof(uint32_t), 64u);
        cg->homed = (uint32_t*)wf_opt_ir_arena_alloc(&cg->mod.arena, (size_t)cg->home_cap * sizeof(uint32_t), 64u);
        ok = cg->homes != NULL && cg->placing != NULL && cg->homed != NULL && cg->referred != NULL;
        cg->mc.referred = cg->referred;
        cg->mc.referred_cap = cg->referred_cap;
    }
    if (ok)
    {
        const uint32_t count = eng->sym_count < cg->mc.objsym_cap ? eng->sym_count : cg->mc.objsym_cap;
        for (uint32_t si = 1u; si < count; si += 1u)
        {
            const uint32_t ir_raw = cg->mc.objsym_to_sym[si];
            if (ir_raw != 0u && ir_raw - 1u < cg->home_cap)
            {
                cg->homes[ir_raw - 1u] = (WfOptHome){ .sym = si };
            }
        }
        const uint32_t whole[3][2] = {
            { cg->mc.sym_rodata, BUSTER_WF_SH_RODATA },
            { cg->mc.sym_data_anon, BUSTER_WF_SH_DATA },
            { cg->mc.sym_bss_anon, BUSTER_WF_SH_BSS },
        };
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            if (whole[k][0] < cg->home_cap)
            {
                cg->homes[whole[k][0]] = (WfOptHome){ .sym = UINT32_C(0x80000000) | whole[k][1] };
            }
        }
        cg->ready = true;
    }
    (void)wf_opt_names_for(eng, names);
    return ok;
}

// ---------------------------------------------------------------------------
// -O0's checks
// ---------------------------------------------------------------------------

// How far the object goes: its sections, their alignments, its symbols and its relocations.
typedef struct WfOptMark WfOptMark;
struct WfOptMark
{
    uint32_t text_used;
    uint32_t rodata_used;
    uint32_t data_used;
    uint32_t bss_used;
    uint32_t tdata_used;
    uint32_t tbss_used;
    uint32_t text_align;
    uint32_t rodata_align;
    uint32_t data_align;
    uint32_t bss_align;
    uint32_t tdata_align;
    uint32_t tbss_align;
    uint32_t reloc_count;
    uint32_t data_reloc_count;
    uint32_t data_reloc_max_off;
    uint32_t other_used;
    uint32_t other_reloc_count;
    uint32_t other_reloc_max_off;
    uint32_t sym_count;
    uint32_t local_sym_count;
    uint32_t tls_reloc_count;
    uint32_t sec_obj_count;
    uint32_t realign_fn_count;
    uint16_t raw_reloc_count;
    uint32_t own;  // the function's symbol, or 0
    WfObjSym was;  // and what it says
};

static WfOptMark wf_opt_codegen_mark(const WfEngine* eng, uint32_t name_id)
{
    const uint32_t own = eng->ident_sym_idx[name_id];
    return (WfOptMark){
        .text_used = eng->text_used,
        .rodata_used = eng->rodata_used,
        .data_used = eng->data_used,
        .bss_used = eng->bss_used,
        .tdata_used = eng->tdata_used,
        .tbss_used = eng->tbss_used,
        .text_align = eng->text_align,
        .rodata_align = eng->rodata_align,
        .data_align = eng->data_align,
        .bss_align = eng->bss_align,
        .tdata_align = eng->tdata_align,
        .tbss_align = eng->tbss_align,
        .reloc_count = eng->reloc_count,
        .data_reloc_count = eng->data_reloc_count,
        .data_reloc_max_off = eng->data_reloc_max_off,
        .other_used = eng->init_other.used,
        .other_reloc_count = eng->init_other.reloc_count,
        .other_reloc_max_off = eng->init_other.reloc_max_off,
        .sym_count = eng->sym_count,
        .local_sym_count = eng->local_sym_count,
        .tls_reloc_count = eng->tls_reloc_count,
        .sec_obj_count = eng->sec_obj_count,
        .realign_fn_count = eng->realign_fn_count,
        .raw_reloc_count = eng->raw_reloc_count,
        .own = own,
        .was = eng->syms[own],
    };
}

// Takes the object back to M. Whoever writes a section next finds zeros there, as it did.
static void wf_opt_codegen_rewind(WfOptCodegen* cg, WfEngine* eng, const WfOptMark* m)
{
    memset(eng->rodata + m->rodata_used, 0, eng->rodata_used - m->rodata_used);
    memset(eng->data_sec + m->data_used, 0, eng->data_used - m->data_used);
    memset(eng->tdata + m->tdata_used, 0, eng->tdata_used - m->tdata_used);
    bool renamed = false; // a symbol with a name of its own: an asm label's, or a static local's
    for (uint32_t si = m->sym_count; si < eng->sym_count; si += 1u)
    {
        const WfObjSym* const s = &eng->syms[si];
        const uint32_t id = (s->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u ? s->name_off & ~BUSTER_WF_IDENT_SRC_BIT : 0u;
        if (id != 0u && eng->ident_sym_idx[id] == si)
        {
            wf_set_ident_sym_idx(eng, id, 0u);
        }
        if (id < cg->referred_cap && s->shndx == SHN_UNDEF && cg->referred[id] == WF_OPT_REFERRED_NOT)
        {
            cg->referred[id] = WF_OPT_REFERRED_TO;
        }
        renamed = renamed || id == 0u;
    }
    if (renamed)
    {
        // Nothing leads from it to its identifier.
        const __m512i gone = _mm512_set1_epi32((int)m->sym_count);
        for (uint32_t id = 0u; id <= eng->ident_count; id += 16u)
        {
            const uint32_t left = eng->ident_count + 1u - id;
            const __mmask16 in = left >= 16u ? (__mmask16)0xFFFFu : (__mmask16)_bzhi_u32(0xFFFFu, left);
            const __mmask16 stale = _mm512_mask_cmpge_epu32_mask(in, _mm512_maskz_loadu_epi32(in, eng->ident_sym_idx + id), gone);
            _mm512_mask_storeu_epi32(eng->ident_sym_idx + id, stale, _mm512_setzero_si512());
        }
    }
    eng->syms[m->own] = m->was;
    eng->text_used = m->text_used;
    eng->rodata_used = m->rodata_used;
    eng->data_used = m->data_used;
    eng->bss_used = m->bss_used;
    eng->tdata_used = m->tdata_used;
    eng->tbss_used = m->tbss_used;
    eng->text_align = m->text_align;
    eng->rodata_align = m->rodata_align;
    eng->data_align = m->data_align;
    eng->bss_align = m->bss_align;
    eng->tdata_align = m->tdata_align;
    eng->tbss_align = m->tbss_align;
    eng->reloc_count = m->reloc_count;
    eng->data_reloc_count = m->data_reloc_count;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_max_off = m->data_reloc_max_off;
    eng->init_other.used = m->other_used;
    eng->init_other.reloc_count = m->other_reloc_count;
    eng->init_other.reloc_max_off = m->other_reloc_max_off;
    eng->sym_count = m->sym_count;
    eng->local_sym_count = m->local_sym_count;
    eng->tls_reloc_count = m->tls_reloc_count;
    eng->sec_obj_count = m->sec_obj_count;
    eng->realign_fn_count = m->realign_fn_count;
    eng->raw_reloc_count = m->raw_reloc_count;
}

// Lowers FN as -O0 does, for the checks alone. The engine has failed, with a message, when the function is not valid.
static void wf_opt_codegen_check(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data)
{
    const WfOptMark mark = wf_opt_codegen_mark(eng, fn->name_id);
    const WfBind always = eng->binds[fn->name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT;
    if (fn->tok_count > BUSTER_WF_TILE_MAX - 64u)
    {
        wf_fail_cold(eng, "captured function exceeds tile capacity");
    }
    else
    {
        eng->opt->checking = true;
        wf_opt_lower_base_cold(eng, fn, own_kind, own_data);
        eng->opt->checking = false;
        eng->opt->b1_lacks = 0u;
    }
    if (!eng->failed)
    {
        wf_opt_codegen_rewind(cg, eng, &mark);
        if (always != 0u)
        {
            // Finishing a function binds its name without it.
            wf_set_bind(eng, fn->name_id, eng->binds[fn->name_id] | always);
        }
    }
}

// Checks FN, a static or inline function that no code in the object refers to, where -O0's code of another one did and so
// would have had it lowered. False when it did not, or FN has been checked.
static bool wf_opt_codegen_is_left(const WfOptCodegen* cg, const WfOptFnDesc* fn)
{
    return cg->ready && fn->name_id < cg->referred_cap && cg->referred[fn->name_id] == WF_OPT_REFERRED_TO;
}

static void wf_opt_codegen_check_left(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data)
{
    cg->referred[fn->name_id] = WF_OPT_REFERRED_CHECKED;
    wf_opt_codegen_check(cg, eng, fn, own_kind, own_data);
}

// The meaning of function ID's name changes, which the optimizer's front end keeps with what a call needs.
BUSTER_WF_COLD
static void wf_opt_forget_function_cold(uint32_t id)
{
    if (wf_opt_cg.ready && id < wf_opt_cg.mc.ident_cap)
    {
        wf_opt_cg.mc.ident_fn_cache[id] = 0u;
    }
}

// ---------------------------------------------------------------------------
// Symbols and data
// ---------------------------------------------------------------------------

static uint32_t wf_opt_codegen_named(WfEngine* eng, const char* name, uint32_t len)
{
    const uint32_t id = wf_pp_intern_raw(eng, (const uint8_t*)name, len);
    const uint32_t known = eng->ident_sym_idx[id];
    return known != 0u ? known : wf_intern_undef_sym_cold(eng, id);
}

// A section of the object that globals go to: its bytes, or NULL where it has only a size, and how far it goes.
typedef struct WfOptSection WfOptSection;
struct WfOptSection
{
    uint8_t* bytes;
    uint32_t* used;
    uint32_t* align;
    uint32_t cap;
};

static WfOptSection wf_opt_codegen_section(WfEngine* eng, uint32_t section)
{
    WfOptSection s = { eng->rodata, &eng->rodata_used, &eng->rodata_align, eng->rodata_cap };
    if (section == BUSTER_WF_SH_DATA)
    {
        s = (WfOptSection){ eng->data_sec, &eng->data_used, &eng->data_align, eng->data_cap };
    }
    else if (section == BUSTER_WF_SH_BSS)
    {
        s = (WfOptSection){ NULL, &eng->bss_used, &eng->bss_align, UINT32_MAX - 16u };
    }
    else if (section == BUSTER_WF_SH_TDATA)
    {
        s = (WfOptSection){ eng->tdata, &eng->tdata_used, &eng->tdata_align, eng->tdata_cap };
    }
    else if (section == BUSTER_WF_SH_TBSS)
    {
        s = (WfOptSection){ NULL, &eng->tbss_used, &eng->tbss_align, UINT32_MAX - 16u };
    }
    return s;
}

// COUNT bytes at a multiple of ALIGN in SECTION, their offset in *OFF; BYTES, or zeros without them.
static bool wf_opt_codegen_place(WfEngine* eng, uint32_t section, const uint8_t* bytes, uint32_t count, uint32_t align, uint32_t* off)
{
    const WfOptSection s = wf_opt_codegen_section(eng, section);
    const uint64_t at = ((uint64_t)*s.used + align - 1u) & ~(uint64_t)(align - 1u);
    const bool ok = at + count + 64u <= s.cap;
    if (ok && s.bytes != NULL)
    {
        memset(s.bytes + *s.used, 0, at - *s.used);
        if (bytes != NULL)
        {
            memcpy(s.bytes + at, bytes, count);
        }
        else
        {
            memset(s.bytes + at, 0, count);
        }
    }
    if (ok)
    {
        *off = (uint32_t)at;
        *s.used = (uint32_t)at + count;
        *s.align = align > *s.align ? align : *s.align;
    }
    return ok;
}

// An address constant in the global that the module has as OWNER, which has its home: at BYTE_OFF, OFF bytes past symbol SYM.
static void wf_opt_codegen_data_reloc(WfOptCodegen* cg, WfEngine* eng, uint32_t owner, uint32_t byte_off, uint32_t sym, int32_t off)
{
    const WfOptHome home = cg->homes[owner];
    if ((cg->mod.syms[owner].flags & BUSTER_WF_IR_SYM_TLS) != 0u)
    {
        wf_tls_init_swap_cold(eng); // to .tdata's relocations
        (void)wf_add_data_reloc_cold(eng, eng->syms[home.sym].value + byte_off, sym, off, R_X86_64_64);
        wf_tls_init_swap_cold(eng);
    }
    else
    {
        (void)wf_add_data_reloc_cold(eng, home.off + byte_off, sym, off, R_X86_64_64);
    }
}

// The IR symbol's home, which it gets here when it has none: an object symbol of its name, or a place in a section, for
// it and for every global of the module that its relocations lead to.
static WfOptHome wf_opt_codegen_home(WfOptCodegen* cg, WfEngine* eng, uint32_t ir_sym)
{
    WfOptModule* const mod = &cg->mod;
    uint32_t top = 0u;
    uint32_t next = ir_sym;
    uint32_t reloc = 0u;
    bool done = false;
    while (!done && cg->why == NULL)
    {
        if (next < cg->home_cap && cg->homes[next].sym == BUSTER_WF_OPT_HOME_NONE)
        {
            const WfOptSymbol* const s = &mod->syms[next];
            const char* const name = mod->str_pool + s->name_off;
            const bool by_thread = (s->flags & BUSTER_WF_IR_SYM_TLS) != 0u;
            WfOptHome home = { 0 };
            if (s->kind == WF_IR_SYM_FUNC_DEF || s->kind == WF_IR_SYM_FUNC_EXTERN || s->kind == WF_IR_SYM_GLOBAL_EXTERN)
            {
                home.sym = wf_opt_codegen_named(eng, name, s->name_len);
                if (by_thread)
                {
                    wf_sym_set_type(&eng->syms[home.sym], STT_TLS);
                }
            }
            else
            {
                const bool bss = s->kind == WF_IR_SYM_GLOBAL_BSS;
                const uint32_t section = by_thread ? (bss ? BUSTER_WF_SH_TBSS : BUSTER_WF_SH_TDATA)
                                         : bss     ? BUSTER_WF_SH_BSS
                                         : s->kind == WF_IR_SYM_GLOBAL_RODATA && s->reloc_count == 0u ? BUSTER_WF_SH_RODATA
                                                                                                          : BUSTER_WF_SH_DATA;
                const uint8_t* const bytes = bss ? NULL : mod->data_pool + s->data_off;
                home.sym = UINT32_C(0x80000000) | section;
                if (!wf_opt_codegen_place(eng, section, bytes, s->data_size, s->align != 0u ? s->align : 1u, &home.off))
                {
                    cg->why = "no room for a constant";
                }
                else if (by_thread)
                {
                    const uint32_t id = wf_pp_intern_raw(eng, (const uint8_t*)name, s->name_len);
                    home = (WfOptHome){ .sym = wf_add_sym_id(eng, id, (uint16_t)section, home.off, s->data_size, STB_LOCAL, STT_TLS) };
                }
                cg->placing[top] = next;
                top += s->reloc_count != 0u ? 1u : 0u;
            }
            cg->homes[next] = home;
            cg->homed[cg->homed_count] = next;
            cg->homed_count += 1u;
        }
        // Then the next relocation of the last global placed: its target first, when that has no home yet.
        bool descends = false;
        while (top != 0u && !descends && cg->why == NULL)
        {
            const uint32_t owner = cg->placing[top - 1u];
            const WfOptSymbol* const s = &mod->syms[owner];
            if (reloc == s->reloc_count)
            {
                top -= 1u;
                reloc = 0u;
                // The ones under it on the stack start over; what they did already stays as it is.
            }
            else
            {
                const WfOptGlobalReloc* const r = &mod->relocs[s->reloc_off + reloc];
                const WfOptHome to = r->target_sym < cg->home_cap ? cg->homes[r->target_sym] : (WfOptHome){ 0 };
                if (to.sym == BUSTER_WF_OPT_HOME_NONE)
                {
                    next = r->target_sym;
                    reloc = 0u;
                    descends = true;
                }
                else if ((mod->syms[r->target_sym].flags & BUSTER_WF_IR_SYM_TLS) != 0u)
                {
                    cg->why = "the address of a thread-local object in static data";
                }
                else
                {
                    wf_opt_codegen_data_reloc(cg, eng, owner, r->byte_off, to.sym, (int32_t)(r->addend + to.off));
                    reloc += 1u;
                }
            }
        }
        done = !descends;
    }
    return ir_sym < cg->home_cap ? cg->homes[ir_sym] : (WfOptHome){ 0 };
}

// ---------------------------------------------------------------------------
// One function
// ---------------------------------------------------------------------------

static WfOptHome wf_opt_codegen_operand(WfOptCodegen* cg, WfEngine* eng, uint32_t sym, uint32_t consts)
{
    WfOptHome home = { 0 };
    if (sym == BUSTER_WF_EMIT_SYM_CONSTS)
    {
        home = (WfOptHome){ .sym = UINT32_C(0x80000000) | BUSTER_WF_SH_RODATA, .off = consts };
    }
    else if (sym >= BUSTER_WF_EMIT_SYM_HELPER)
    {
        static const char* const names[WF_EMIT_FN_COUNT] = {
            "memcpy",       "memmove",      "memset",    "__divti3",  "__udivti3", "__modti3",     "__umodti3",
            "__floattisf",  "__floattidf",  "__floattixf",  "__floatuntisf", "__floatuntidf", "__floatuntixf",
            "__fixsfti",    "__fixdfti",    "__fixxfti", "__fixunssfti", "__fixunsdfti", "__fixunsxfti",
        };
        const uint32_t k = sym - BUSTER_WF_EMIT_SYM_HELPER;
        if (cg->helpers[k] == 0u)
        {
            cg->helpers[k] = wf_opt_codegen_named(eng, names[k], (uint32_t)strlen(names[k]));
        }
        home.sym = cg->helpers[k];
    }
    else
    {
        home = wf_opt_codegen_home(cg, eng, sym);
    }
    return home;
}

// The object's relocation for R, one of the encoder's. An access by thread and a symbol that isn't thread-local, or the other
// way round, would read some other object: that a declaration of the symbol was missed is refused here.
static WfObjReloc wf_opt_codegen_reloc(WfOptCodegen* cg, WfEngine* eng, const WfOptEncReloc* r, uint32_t consts)
{
    const bool got = r->sym_idx < BUSTER_WF_EMIT_SYM_CONSTS && (r->sym_idx & BUSTER_WF_EMIT_SYM_GOTTPOFF) != 0u;
    const WfOptHome home = wf_opt_codegen_operand(cg, eng, got ? r->sym_idx & ~BUSTER_WF_EMIT_SYM_GOTTPOFF : r->sym_idx, consts);
    const bool in_section = (home.sym & UINT32_C(0x80000000)) != 0u;
    const bool by_thread = got || r->type == R_X86_64_TPOFF32;
    if (cg->why == NULL && by_thread != (!in_section && wf_sym_type(&eng->syms[home.sym]) == STT_TLS))
    {
        cg->why = "a symbol that is thread-local in one declaration only";
    }
    return (WfObjReloc){
        .offset = r->offset,
        .sym_idx = home.sym,
        .addend = r->addend + (int32_t)home.off,
        // A section symbol needs no procedure linkage.
        .type = got ? R_X86_64_GOTTPOFF : in_section ? R_X86_64_PC32 : r->type,
    };
}

// The module's symbols have grown past the tables that have a place for each: makes these as large. False without room.
BUSTER_WF_COLD
static bool wf_opt_codegen_grow_homes_cold(WfOptCodegen* cg)
{
    const uint32_t before = cg->home_cap;
    uint8_t* const room = wf_opt_mod_carve_cold(&cg->mod, &cg->home_cap, cg->mod.sym_cap, sizeof(WfOptHome) + 2u * sizeof(uint32_t));
    if (room != NULL)
    {
        WfOptHome* const homes = (WfOptHome*)(void*)room;
        memcpy(homes, cg->homes, (size_t)before * sizeof(WfOptHome));
        memset(homes + before, 0, (size_t)(cg->home_cap - before) * sizeof(WfOptHome));
        cg->homes = homes;
        // Between two functions the others hold nothing.
        cg->placing = (uint32_t*)(void*)(homes + cg->home_cap);
        cg->homed = cg->placing + cg->home_cap;
    }
    return room != NULL;
}

// Appends the encoded function, whose code already lies past .text's end, with its constants, relocations and symbol. All of
// it or nothing: a refusal takes back the data placed, its relocations, the symbols added, and what is known of their homes.
static void wf_opt_codegen_append(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, const WfOptEmitOut* emit,
                                  const WfOptEncReloc* relocs, uint32_t reloc_count, uint32_t start, uint32_t bytes)
{
    const WfOptMark mark = wf_opt_codegen_mark(eng, fn->name_id);
    uint32_t helpers[WF_EMIT_FN_COUNT];
    memcpy(helpers, cg->helpers, sizeof(helpers));
    cg->homed_count = 0u;
    uint32_t consts = 0u;
    if (BUSTER_UNLIKELY(cg->home_cap < cg->mod.sym_cap) && !wf_opt_codegen_grow_homes_cold(cg))
    {
        cg->why = "no memory for the places of the module's symbols";
        cg->lacks_memory = true;
    }
    else if (emit->const_count != 0u &&
        !wf_opt_codegen_place(eng, BUSTER_WF_SH_RODATA, (const uint8_t*)emit->consts, emit->const_count * 16u, 16u, &consts))
    {
        cg->why = "no room for its constants";
    }
    for (uint32_t i = 0u; i < reloc_count && cg->why == NULL; i += 1u)
    {
        const WfObjReloc r = wf_opt_codegen_reloc(cg, eng, &relocs[i], consts);
        if (eng->reloc_count >= eng->reloc_cap)
        {
            (void)wf_grow_relocs_cold(eng);
        }
        if (eng->reloc_count >= eng->reloc_cap)
        {
            cg->why = "no room for its relocations";
        }
        else
        {
            eng->relocs[eng->reloc_count] = r;
            eng->reloc_count += 1u;
        }
    }
    if (cg->why != NULL)
    {
        wf_opt_codegen_rewind(cg, eng, &mark);
        memcpy(cg->helpers, helpers, sizeof(helpers));
        for (uint32_t i = 0u; i < cg->homed_count; i += 1u)
        {
            cg->homes[cg->homed[i]] = (WfOptHome){ 0 };
        }
    }
    else
    {
        const bool lazy = (fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u;
        const bool is_static = lazy ? (fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) == 0u : (fn->wf_fn_flags & 1u) != 0u;
        eng->text_used = start + bytes;
        eng->undo_count = 0u;
        eng->decl_is_weak = (fn->flags & BUSTER_WF_OPT_FN_WEAK) != 0u;
        wf_finish_func_sym_cold(eng, fn->name_id, fn->wf_ret_ty, is_static, 0u, 0u);
        eng->decl_is_weak = false;
        // The labels it was given are -O0's; the function's place is known here.
        eng->fn_fixup_count -= 1u;
        WfObjSym* const s = &eng->syms[eng->fn_fixups[eng->fn_fixup_count].sym_idx];
        s->value = start;
        s->size = bytes;
#if BUSTER_WF_CHECK_LABELS
        wf_eh_note_optimized(start);
#endif
    }
}

// The version of --opt-verify's rules, which its records have (#6014): c_wavefront_opt_verify.c's and
// c_wavefront_opt_b2_verify.c's. Raise it when either accepts or rejects something else than before.
#define BUSTER_WF_OPT_VERIFY_RULES "2"

// --opt-verify: a verifier found the step STAGE wrong in FN. That is a fault of this compiler and not of the function, so the
// unit fails and nothing takes -O0's code instead.
BUSTER_WF_COLD
static void wf_opt_codegen_rejected(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, const char* stage, const char* what, uint32_t at)
{
    const uint32_t length = eng->ident_str_len[fn->name_id];
    snprintf(eng->opt->fallback_diag, sizeof(eng->opt->fallback_diag), "--opt-verify: '%.*s': %.24s at %u: %.80s", (int)(length < 48u ? length : 48u),
             (const char*)wf_ident_ptr(eng, fn->name_id), stage, at, what);
    wf_fail_cold(eng, eng->opt->fallback_diag);
    cg->why = "a verifier rejected it";
}

// --opt-verify: what B1 built is well-formed IR.
BUSTER_WF_COLD
static void wf_opt_codegen_verify_ir(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, uint32_t fi)
{
    const WfOptVerifyResult r = wf_opt_verify_func(&cg->verify, &cg->mod, fi);
    if (!r.ok)
    {
        wf_opt_codegen_rejected(cg, eng, fn, "the IR", r.msg, r.inst_idx);
    }
}

// --opt-verify: B2's live rows, its selection and its allocation are right for the IR (c_wavefront_opt_b2_verify.c).
BUSTER_WF_COLD
static void wf_opt_codegen_verify_b2(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint32_t fi, const WfOptB2FuncOut* b2)
{
    const WfOptFunc* const ir = &cg->mod.funcs[fi];
    WfOptB2VerifyErr err;
    memset(&err, 0, sizeof(err));
    err.ok = true;
    if (wf_b2_verify_live_dce(&cg->verify, ir, fi, b2, &err) && wf_b2_verify_match(&cg->verify, ir, fi, b2, &err) &&
        wf_b2_verify_ra(&cg->verify, ir, fi, b2, &err))
    {
        fn->flags |= BUSTER_WF_OPT_FN_VERIFIED;
    }
    else
    {
        wf_opt_codegen_rejected(cg, eng, fn, err.stage, err.msg, err.item_idx);
    }
}

// What the reading of functions needs (wf_inl_prepare calls it, too).
typedef struct WfOptReader WfOptReader;
struct WfOptReader
{
    WfOptCodegen* cg;
    WfEngine* eng;
    uint8_t* own_kind;
    uint32_t* own_data;
};

// B1 found an error in function FNS[AT], which goes into its caller FNS[AT - 1] and so on. -O0's copy of the reader reads it again and words
// it, so that both drivers say the same. An error in a caller comes first, as in buster-wf-cc, which reads callers before
// callees. If that copy finds none, the function is refused like one that B1 can't do.
BUSTER_WF_COLD
static void wf_opt_codegen_word_error(const WfOptReader* c, const uint32_t* fns, uint32_t at)
{
    WfOptCodegen* const cg = c->cg;
    WfEngine* const eng = c->eng;
    const WfOptFnDesc* const store = eng->opt->store.fns;
    const uint8_t who = eng->b1_error;
    const char* const reason = eng->fail_reason;
    const bool in_text = reason == eng->fail_text;
    char text[sizeof(eng->fail_text)];
    memcpy(text, eng->fail_text, sizeof(text));
    eng->failed = false;
    for (uint32_t k = 0u; k <= at && !eng->failed; k += 1u)
    {
        if (k < at || who != WF_B1_ERROR_STANDS)
        {
            (void)wf_opt_names_for(eng, fns[k]);
            wf_opt_codegen_check(cg, eng, &store[fns[k]], c->own_kind, c->own_data);
        }
    }
    if (!eng->failed && who != WF_B1_ERROR_ASKS)
    {
        memcpy(eng->fail_text, text, sizeof(text));
        wf_fail_cold(eng, in_text ? eng->fail_text : reason);
    }
    else if (!eng->failed)
    {
        snprintf(cg->msg, sizeof(cg->msg), "B1 alone finds an error: %.90s", in_text ? text : reason);
        cg->mc.last_refusal = cg->msg;
    }
}

// Reads function FNS[AT] of the store, whose callers are the ones before it: with the names of its definition, into rows that are the next in
// the module. This is the one reading of its tokens, except where B1 can't lower it or has stepped over some.
static void wf_opt_codegen_read(void* data, const uint32_t* fns, uint32_t at)
{
    const WfOptReader* const c = (const WfOptReader*)data;
    WfOptCodegen* const cg = c->cg;
    WfEngine* const eng = c->eng;
    WfB1ModuleCtx* const mc = &cg->mc;
    const uint32_t fi = fns[at];
    const WfOptFnDesc* const fn = &eng->opt->store.fns[fi];
    (void)wf_opt_names_for(eng, fi);
    // B1 writes parameters into the tile, which may still be a body in the store.
    eng->tile->kind = c->own_kind;
    eng->tile->data = c->own_data;
    const WfOptMark mark = wf_opt_codegen_mark(eng, fn->name_id);
    const uint32_t funcs = cg->mod.func_count;
    if (mc->inl.fns != NULL && mc->inl.fns[fi].state == WF_INL_OPEN)
    {
        wf_inl_lower(mc, fi);
    }
    else
    {
        // B1 reserves room by the token, and few functions need more than that.
        const bool ok = wf_b1_sink_lower_fn(mc, fi);
        if (!ok && mc->last_refused == WF_B1_REFUSE_CAP_EXCEEDED && !eng->failed)
        {
            wf_b1_drop_rows(mc);
            mc->roomy = true;
            (void)wf_b1_sink_lower_fn(mc, fi);
            mc->roomy = false;
        }
    }
    const bool built = !eng->failed && cg->mod.func_count == funcs + 1u;
    if (BUSTER_UNLIKELY(!built))
    {
        // The initializer of a static local leaves the symbols that it names. A name with one would pass for declared.
        wf_opt_codegen_rewind(cg, eng, &mark);
    }
    bool invalid = eng->failed && mc->last_refused == BUSTER_WF_B1_INVALID;
    if (BUSTER_UNLIKELY(!eng->failed && (!built || mc->last_unread)))
    {
        // B1 stopped where it can't go on, or stepped over tokens. Compiling the function with -O0's copy isn't enough: that expands calls of
        // always_inline functions, whose arguments it doesn't check, and leaves out a function that has no code but in its callers.
        wf_opt_codegen_check(cg, eng, fn, c->own_kind, c->own_data);
        invalid = eng->failed;
        eng->b1_error = WF_B1_ERROR_STANDS; // that copy has found it, and only the callers are left to ask
    }
    if (BUSTER_UNLIKELY(invalid))
    {
        wf_opt_codegen_word_error(c, fns, at);
    }
    eng->tile->kind = c->own_kind;
    eng->tile->data = c->own_data;
    if (built && fn->name_id < cg->referred_cap)
    {
        // Not again because a caller's -O0 code refers to it.
        cg->referred[fn->name_id] = WF_OPT_REFERRED_CHECKED;
    }
}

// Compiles function FI of the capture store into the object. False when the scalar path can't: cg->why says why, and the
// object is as if it had not been tried.
static bool wf_opt_codegen_fn(WfOptCodegen* cg, WfEngine* eng, uint32_t fi)
{
    WfOptFnDesc* const fn = &eng->opt->store.fns[fi];
    const uint32_t funcs = cg->mod.func_count;
    cg->why = NULL;
    cg->lacks_memory = false;
    if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
    {
        wf_flush_and_patch_tile(eng);
    }
    // With the inliner it has been lowered (wf_inl_prepare). One that B1 refused before another function is lowered again for
    // the reason.
    const bool lowered = cg->mc.inl.fns != NULL && (cg->mc.inl.fns[fi].func != UINT32_MAX || cg->mc.inl.last == fi);
    uint32_t built = lowered ? cg->mc.inl.fns[fi].func : UINT32_MAX;
    if (!lowered)
    {
        WfOptReader reader = { cg, eng, cg->own_kind, cg->own_data };
        wf_opt_codegen_read(&reader, &fi, 0u);
        built = !eng->failed && cg->mod.func_count == funcs + 1u ? funcs : UINT32_MAX;
    }
    if (built == UINT32_MAX)
    {
        cg->why = cg->mc.last_refusal != NULL ? cg->mc.last_refusal : "B1 can't lower it";
        cg->lacks_memory = cg->mc.last_refused == WF_B1_REFUSE_OOM;
    }
    const bool verify = eng->opt->cfg.opt_verify;
    if (verify && cg->why == NULL && !eng->failed)
    {
        wf_opt_codegen_verify_ir(cg, eng, fn, built);
    }
    WfOptB2FuncOut b2;
    WfOptEmitOut emit;
    WfOptSoAFunc soa;
    memset(&b2, 0, sizeof(b2));
    memset(&emit, 0, sizeof(emit));
    if (cg->why == NULL && !eng->failed)
    {
        const WfOptFunc* const ir = &cg->mod.funcs[built];
        const size_t mark = cg->mod.arena.used;
        cg->b2.unshared_slots = wf_inl_returns_twice(&cg->mc, ir);
        cg->b2.syms = cg->mod.syms;
        wf_opt_codegen_advise_b2_huge(cg, (size_t)ir->inst_count * 640u);
        if (!wf_b2_soa_build_func(&cg->mod.arena, ir, &soa) ||
            !wf_b2_soa_run_func(&cg->b2, &soa, built, WF_B2_K_ALL, verify, &b2))
        {
            cg->why = "B2 ran out of memory";
            cg->lacks_memory = true;
        }
        else if (!wf_opt_emit_func(&cg->b2.arena, &cg->mod, ir, &b2, cg->isa, cg->mc.has_thread_locals, &emit))
        {
            cg->why = emit.refused;
        }
        else if (verify)
        {
            // Not before K-Emit: a function that it refuses takes -O0's code, whatever B2 made of it.
            wf_opt_codegen_verify_b2(cg, eng, fn, built, &b2);
        }
        cg->mod.arena.used = mark;
    }
    if (cg->why == NULL && !eng->failed)
    {
        if (eng->fn_align_count != 0u)
        {
            wf_place_aligned_fn_cold(eng, fn->name_id);
        }
        const uint32_t start = (eng->text_used + 15u) & ~15u;
        const uint64_t need = (uint64_t)start + (uint64_t)emit.op_count * 15u + 128u;
        WfOptEncReloc* const relocs =
            (WfOptEncReloc*)wf_opt_ir_arena_alloc(&cg->b2.arena, ((size_t)emit.op_count + 1u) * sizeof(WfOptEncReloc), 64u);
        uint32_t* const label_off = (uint32_t*)wf_opt_ir_arena_alloc(&cg->b2.arena, ((size_t)emit.label_count + 1u) * sizeof(uint32_t), 64u);
        WfOptEncWork enc;
        const bool enc_ok = emit.op_count <= BUSTER_WF_OPT_CG_OPS && wf_opt_enc_work_init(&enc, &cg->b2.arena, emit.op_count);
        if (need > eng->text_cap)
        {
            (void)wf_elf_map_grow_text_cold(eng, need);
        }
        if (relocs == NULL || label_off == NULL || !enc_ok || need > eng->text_cap)
        {
            cg->why = "no room to encode it";
        }
        else
        {
            memset(eng->text + eng->text_used, 0xCC, start - eng->text_used);
            const WfOptEncJob job = {
                .ops = emit.ops,
                .op_count = emit.op_count,
                .label_count = emit.label_count,
                .label_op = emit.label_op,
                .label_off = label_off,
                .out = eng->text + start,
                .out_cap = eng->text_cap - start,
                .text_base = start,
                .relocs = relocs,
                .reloc_cap = emit.op_count + 1u,
                .isa = eng->opt->cfg.isa_mask,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, &enc);
            if (r.status != WF_ENC_OK)
            {
                const WfOptPhysMop m = r.fail_op < emit.op_count ? emit.ops[r.fail_op] : (WfOptPhysMop){ 0 };
                snprintf(cg->msg, sizeof(cg->msg), "machine op %u (%u, width %u) has no encoding", r.fail_op, m.op, m.width);
                cg->why = cg->msg;
            }
            else
            {
                wf_opt_emit_tables(&emit, label_off, eng->text + start);
                wf_opt_codegen_append(cg, eng, fn, &emit, relocs, r.reloc_count, start, r.bytes);
            }
        }
    }
    // The next function takes the place of this one's rows, unless they go into its callers. A function that was lowered early, for one
    // that it didn't go into after all, lies below others and stays.
    if (!lowered || (cg->mc.inl.last == fi && cg->mc.inl.fns[fi].state != WF_INL_TAKEN))
    {
        wf_b1_drop_rows(&cg->mc);
    }
    const bool ok = cg->why == NULL && !eng->failed;
    cg->emitted += ok ? 1u : 0u;
    cg->refused += ok ? 0u : 1u;
    return ok;
}

// Checks FN, which the capture store holds, and with the inliner lowers it, behind the functions that may go into it. The unit's state is made
// on first use. *WHY is the reason of a refusal, and stays NULL for -O0 itself.
static bool wf_opt_codegen_prepare(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data, const char** why)
{
    bool ok = eng->opt->cfg.opt_level != WF_OPT_O0;
    if (ok && !cg->ready && !cg->no_memory && !wf_opt_codegen_begin(cg, eng))
    {
        wf_opt_codegen_destroy(cg);
        cg->no_memory = true;
    }
    if (ok && cg->no_memory)
    {
        *why = "the optimizing path has no memory for the unit";
        cg->lacks_memory = true;
        ok = false;
    }
    if (ok)
    {
        const uint32_t fi = (uint32_t)(fn - eng->opt->store.fns);
        cg->own_kind = own_kind;
        cg->own_data = own_data;
        if (cg->mc.inl.fns != NULL)
        {
            WfOptReader reader = { cg, eng, own_kind, own_data };
            wf_inl_prepare(&cg->mc, fi, wf_opt_codegen_read, &reader);
        }
        ok = !eng->failed;
    }
    return ok;
}

// Compiles FN. *WHY as above.
static bool wf_opt_codegen_try(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data, const char** why)
{
    bool ok = wf_opt_codegen_prepare(cg, eng, fn, own_kind, own_data, why);
    if (ok)
    {
        ok = wf_opt_codegen_fn(cg, eng, (uint32_t)(fn - eng->opt->store.fns));
        if (BUSTER_UNLIKELY(!ok && !eng->failed && eng->opt->cfg.opt_strict))
        {
            // -O0's copy has an error for some limits that stop the code generation, such as a frame's size.
            wf_opt_codegen_check(cg, eng, fn, own_kind, own_data);
        }
        *why = eng->failed ? NULL : cg->why;
    }
    return ok;
}

// Whether the function that was refused last was so for want of memory.
static bool wf_opt_codegen_lacked_memory(const WfOptCodegen* cg)
{
    return cg->lacks_memory;
}

// Whether the code of FN, a static function that nothing in the object refers to yet, can wait until something does, because its calls take its
// body. It has been checked by then, here in its place in the file.
static bool wf_opt_codegen_waits(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data)
{
    const WfOptCfg* const cfg = &eng->opt->cfg;
    const char* why = NULL;
    bool waits = (!cfg->no_inline || eng->opt->store.always_inline) && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u && wf_opt_check_fallback_compat(cfg, &why) &&
                 wf_opt_codegen_prepare(cg, eng, fn, own_kind, own_data, &why) && cg->mc.inl.fns != NULL;
    return waits && cg->mc.inl.fns[fn - eng->opt->store.fns].state == WF_INL_TAKEN;
}
