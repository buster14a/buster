// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine top-level driver: Stage 0 Slab + Tile-Locked Stages 1-5 Pipeline.
#pragma once

#include <sys/uio.h>
#include <time.h>
#include <buster/compiler/engine.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BUSTER_WF_HAS_ASAN 1
#else
#define BUSTER_WF_HAS_ASAN 0
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define BUSTER_WF_HAS_ASAN 1
#else
#define BUSTER_WF_HAS_ASAN 0
#endif
#if BUSTER_WF_HAS_ASAN
#include <sanitizer/asan_interface.h>
#endif
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
#include <buster/compiler/predefs.h>
#endif
// Defined below; the lexer and preprocessor units included next call it. Declared here, not in
// compiler/engine.h, so that a tool including only the header sees no unused static declaration.
BUSTER_WF_PRESERVE_FE_COLD static void wf_materialize_baked_pp_cold(WfEngine* eng);

#if BUSTER_WF_ENABLE_TRACE
// Test hook: wf_driver's --short-write N makes the direct writev span path write only N bytes first.
static uint32_t wf_test_short_write;
// Test hook: --short-read N has no read of an input give more than N bytes.
static uint32_t wf_test_short_read;
#endif

BUSTER_WF_COLD
static void* wf_grow_alloc_cold(WfEngine* eng, uint64_t bytes)
{
    void* result = NULL;
    if (eng->use_dense_huge)
    {
        if (eng->grow_slab.base == NULL)
        {
            (void)wf_slab_init_ex(&eng->grow_slab, UINT64_C(16) << 20, true);
        }
        if (eng->grow_slab.base != NULL)
        {
            result = wf_slab_alloc(&eng->grow_slab, bytes, 64u);
        }
    }
    if (result == NULL)
    {
        result = wf_slab_alloc(&eng->slab, bytes, 64u);
    }
    return result;
}

BUSTER_WF_COLD
static bool wf_grow_ident_tables_cold(WfEngine* eng)
{
    bool ok = false;
    const uint32_t old_cap = eng->ident_cap;
    if (old_cap < BUSTER_WF_MAX_IDENTS)
    {
        uint32_t ncap = old_cap * 2u;
        if (ncap > BUSTER_WF_MAX_IDENTS || ncap < old_cap)
        {
            ncap = BUSTER_WF_MAX_IDENTS;
        }
        WfBind* const n_binds = (WfBind*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfBind));
        WfMacFast* const n_mfid = (WfMacFast*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfMacFast));
        uint32_t* const n_soff = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_sym = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_tag = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_mver = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_asm = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint16_t* const n_slen = (uint16_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint16_t));
        uint16_t* const n_moi = (uint16_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint16_t));
        uint16_t* const n_fpi = (uint16_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint16_t));
        uint16_t* const n_tyex = (uint16_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint16_t));
        if (n_binds != NULL && n_mfid != NULL && n_soff != NULL && n_sym != NULL && n_tag != NULL &&
            n_mver != NULL && n_asm != NULL && n_slen != NULL && n_moi != NULL && n_fpi != NULL && n_tyex != NULL)
        {
            const uint32_t live = eng->ident_count + 1u;
            memcpy(n_binds, eng->binds, (size_t)live * sizeof(WfBind));
            memcpy(n_mfid, eng->mac_fast_id, (size_t)live * sizeof(WfMacFast));
            memcpy(n_soff, eng->ident_str_off, (size_t)live * sizeof(uint32_t));
            memcpy(n_sym, eng->ident_sym_idx, (size_t)live * sizeof(uint32_t));
            memcpy(n_tag, eng->tag_struct_id, (size_t)live * sizeof(uint32_t));
            memcpy(n_mver, eng->ident_mac_ver, (size_t)live * sizeof(uint32_t));
            memcpy(n_asm, eng->ident_asm_off, (size_t)live * sizeof(uint32_t));
            memcpy(n_slen, eng->ident_str_len, (size_t)live * sizeof(uint16_t));
            memcpy(n_moi, eng->macro_of_ident, (size_t)live * sizeof(uint16_t));
            memcpy(n_fpi, eng->fn_proto_idx, (size_t)live * sizeof(uint16_t));
            memcpy(n_tyex, eng->ident_ty_extra, (size_t)live * sizeof(uint16_t));
            eng->binds = n_binds;
            eng->mac_fast_id = n_mfid;
            eng->ident_str_off = n_soff;
            eng->ident_sym_idx = n_sym;
            eng->tag_struct_id = n_tag;
            eng->ident_mac_ver = n_mver;
            eng->ident_asm_off = n_asm;
            eng->ident_str_len = n_slen;
            eng->macro_of_ident = n_moi;
            eng->fn_proto_idx = n_fpi;
            eng->ident_ty_extra = n_tyex;
            eng->ident_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_str_pool_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t max_cap = 7u << 20;
    if (!eng->pipe_active && eng->str_pool_cap < max_cap && min_need <= max_cap)
    {
        uint32_t ncap = eng->str_pool_cap * 2u;
        if (ncap < (512u << 10))
        {
            ncap = 512u << 10;
        }
        while (ncap < min_need && ncap < max_cap)
        {
            ncap *= 2u;
        }
        if (ncap > max_cap)
        {
            ncap = max_cap;
        }
        const uint64_t abytes = (ncap == max_cap) ? (UINT64_C(8) << 20) : (uint64_t)ncap;
        uint8_t* const np = (uint8_t*)wf_grow_alloc_cold(eng, abytes);
        if (np != NULL)
        {
            if (eng->str_pool_used > 0u)
            {
                memcpy(np, eng->str_pool, eng->str_pool_used);
            }
            eng->str_pool = np;
            eng->str_pool_cap = ncap;
            if (abytes == (UINT64_C(8) << 20))
            {
                eng->asm_str_top = (8u << 20) - 64u;
            }
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_macro_tables_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t old_cap = eng->macro_cap;
    if (old_cap < BUSTER_WF_MAX_MACROS && min_need <= BUSTER_WF_MAX_MACROS)
    {
        uint32_t ncap = old_cap * 2u;
        if (ncap < 16384u)
        {
            ncap = 16384u;
        }
        while (ncap < min_need && ncap < BUSTER_WF_MAX_MACROS)
        {
            ncap *= 2u;
        }
        if (ncap > BUSTER_WF_MAX_MACROS || ncap < old_cap)
        {
            ncap = BUSTER_WF_MAX_MACROS;
        }
        WfMacro* const n_macs = (WfMacro*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfMacro));
        WfMacFast* const n_mf = (WfMacFast*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfMacFast));
        uint64_t* const n_dh = (uint64_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint64_t));
        uint32_t* const n_fd = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_mid = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        uint32_t* const n_pd = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        if (n_macs != NULL && n_mf != NULL && n_dh != NULL && n_fd != NULL && n_mid != NULL && n_pd != NULL)
        {
            const uint32_t live = eng->macro_count + 1u;
            memcpy(n_macs, eng->macros, (size_t)live * sizeof(WfMacro));
            memcpy(n_mf, eng->mac_fast, (size_t)live * sizeof(WfMacFast));
            memcpy(n_dh, eng->macro_def_hash, (size_t)live * sizeof(uint64_t));
            memcpy(n_fd, eng->macro_flat_dep, (size_t)live * sizeof(uint32_t));
            memcpy(n_mid, eng->macro_ident_id, (size_t)live * sizeof(uint32_t));
            memcpy(n_pd, eng->macro_pdep, (size_t)live * sizeof(uint32_t));
            eng->macros = n_macs;
            eng->mac_fast = n_mf;
            eng->macro_def_hash = n_dh;
            eng->macro_flat_dep = n_fd;
            eng->macro_ident_id = n_mid;
            eng->macro_pdep = n_pd;
            eng->macro_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_relocs_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->reloc_cap < BUSTER_WF_MAX_RELOCS)
    {
        uint32_t ncap = eng->reloc_cap * 2u;
        if (ncap > BUSTER_WF_MAX_RELOCS || ncap < eng->reloc_cap)
        {
            ncap = BUSTER_WF_MAX_RELOCS;
        }
        WfObjReloc* const nr = (WfObjReloc*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 16u) * sizeof(WfObjReloc));
        if (nr != NULL)
        {
            if (eng->reloc_count > 0u)
            {
                memcpy(nr, eng->relocs, (size_t)eng->reloc_count * sizeof(WfObjReloc));
            }
            eng->relocs = nr;
            eng->reloc_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_data_relocs_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->data_reloc_cap < BUSTER_WF_MAX_DATA_RELOCS)
    {
        // .tdata's table starts empty (#5850).
        uint32_t ncap = eng->data_reloc_cap != 0u ? eng->data_reloc_cap * 2u : 256u;
        if (ncap > BUSTER_WF_MAX_DATA_RELOCS || ncap < eng->data_reloc_cap)
        {
            ncap = BUSTER_WF_MAX_DATA_RELOCS;
        }
        WfObjReloc* const nr = (WfObjReloc*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfObjReloc));
        if (nr != NULL)
        {
            if (eng->data_reloc_count > 0u)
            {
                memcpy(nr, eng->data_relocs, (size_t)eng->data_reloc_count * sizeof(WfObjReloc));
            }
            eng->data_relocs = nr;
            eng->data_reloc_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_patches_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->patch_cap < BUSTER_WF_MAX_PATCHES)
    {
        const uint32_t ncap = eng->patch_cap < 32768u ? 32768u : BUSTER_WF_MAX_PATCHES;
        WfBranchPatch* const np = (WfBranchPatch*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 16u) * sizeof(WfBranchPatch));
        if (np != NULL)
        {
            if (eng->patch_count > 0u)
            {
                memcpy(np, eng->patches, (size_t)eng->patch_count * sizeof(WfBranchPatch));
            }
            eng->patches = np;
            eng->patch_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_syms_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->sym_cap < BUSTER_WF_MAX_SYMS)
    {
        const uint32_t ncap = eng->sym_cap < 16384u ? 16384u : BUSTER_WF_MAX_SYMS;
        WfObjSym* const ns = (WfObjSym*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfObjSym));
        uint32_t* const nrm = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        if (ns != NULL && nrm != NULL)
        {
            if (eng->sym_count > 0u)
            {
                memcpy(ns, eng->syms, (size_t)eng->sym_count * sizeof(WfObjSym));
            }
            eng->syms = ns;
            eng->sym_remap = nrm;
            eng->sym_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_fn_sigs_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->fn_sig_cap < BUSTER_WF_MAX_FN_SIGS)
    {
        uint32_t ncap = eng->fn_sig_cap * 2u;
        if (ncap > BUSTER_WF_MAX_FN_SIGS || ncap < eng->fn_sig_cap)
        {
            ncap = BUSTER_WF_MAX_FN_SIGS;
        }
        WfFnSig* const nf = (WfFnSig*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfFnSig));
        if (nf != NULL)
        {
            memcpy(nf, eng->fn_sigs, (size_t)(eng->fn_sig_count + 1u) * sizeof(WfFnSig));
            eng->fn_sigs = nf;
            eng->fn_sig_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_lazy_protos_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->lazy_proto_cap < BUSTER_WF_MAX_FN_SIGS)
    {
        const uint32_t ncap = BUSTER_WF_MAX_FN_SIGS;
        WfLazyProto* const nlp = (WfLazyProto*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfLazyProto));
        if (nlp != NULL)
        {
            memcpy(nlp, eng->lazy_protos, (size_t)(eng->lazy_proto_count + 1u) * sizeof(WfLazyProto));
            eng->lazy_protos = nlp;
            eng->lazy_proto_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_structs_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->struct_cap < BUSTER_WF_MAX_STRUCTS)
    {
        uint32_t ncap = eng->struct_cap * 2u;
        if (ncap > BUSTER_WF_MAX_STRUCTS || ncap < eng->struct_cap)
        {
            ncap = BUSTER_WF_MAX_STRUCTS;
        }
        WfStructInfo* const ns = (WfStructInfo*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfStructInfo));
        WfLazyStruct* const nls = (WfLazyStruct*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfLazyStruct));
        if (ns != NULL && nls != NULL)
        {
            const uint32_t live = eng->struct_count + 1u;
            memcpy(ns, eng->structs, (size_t)live * sizeof(WfStructInfo));
            memcpy(nls, eng->lazy_structs, (size_t)live * sizeof(WfLazyStruct));
            eng->structs = ns;
            eng->lazy_structs = nls;
            eng->struct_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_struct_fields_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->struct_field_cap < 65536u)
    {
        uint32_t ncap = eng->struct_field_cap * 2u;
        if (ncap > 65536u || ncap < eng->struct_field_cap)
        {
            ncap = 65536u;
        }
        WfStructField* const nf = (WfStructField*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfStructField));
        if (nf != NULL)
        {
            memcpy(nf, eng->struct_fields, (size_t)(eng->struct_field_count + 1u) * sizeof(WfStructField));
            eng->struct_fields = nf;
            eng->struct_field_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_pp_toks_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t max_cap = 1048576u;
    if (eng->pp_tok_cap < max_cap && min_need <= max_cap)
    {
        uint32_t ncap = eng->pp_tok_cap * 2u;
        while (ncap < min_need && ncap < max_cap)
        {
            ncap *= 2u;
        }
        if (ncap > max_cap)
        {
            ncap = max_cap;
        }
        uint8_t* const nk = (uint8_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint8_t));
        uint8_t* const nl = (uint8_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint8_t));
        uint8_t* const nf = (uint8_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint8_t));
        uint32_t* const nd = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint32_t));
        if (nk != NULL && nl != NULL && nf != NULL && nd != NULL)
        {
            const uint32_t live = eng->pp_tok_used;
            if (live > 0u)
            {
                memcpy(nk, eng->pp_tok_kind, live);
                memcpy(nl, eng->pp_tok_len, live);
                memcpy(nf, eng->pp_tok_flags, live);
                memcpy(nd, eng->pp_tok_data, (size_t)live * sizeof(uint32_t));
            }
            eng->pp_tok_kind = nk;
            eng->pp_tok_len = nl;
            eng->pp_tok_flags = nf;
            eng->pp_tok_data = nd;
            eng->pp_tok_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_lazy_toks_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t max_cap = 524288u;
    if (eng->lazy_tok_cap < max_cap && min_need <= max_cap)
    {
        uint32_t ncap = eng->lazy_tok_cap * 2u;
        while (ncap < min_need && ncap < max_cap)
        {
            ncap *= 2u;
        }
        if (ncap > max_cap)
        {
            ncap = max_cap;
        }
        uint8_t* const nk = (uint8_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint8_t));
        uint32_t* const nd = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint32_t));
#if BUSTER_WF_DBG
        uint32_t* const np = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 64u) * sizeof(uint32_t));
        if (nk != NULL && nd != NULL && np != NULL)
#else
        if (nk != NULL && nd != NULL)
#endif
        {
            const uint32_t live = eng->lazy_tok_used;
            if (live > 0u)
            {
                memcpy(nk, eng->lazy_tok_k, live);
                memcpy(nd, eng->lazy_tok_d, (size_t)live * sizeof(uint32_t));
#if BUSTER_WF_DBG
                memcpy(np, eng->lazy_tok_p, (size_t)live * sizeof(uint32_t));
#endif
            }
            eng->lazy_tok_k = nk;
            eng->lazy_tok_d = nd;
#if BUSTER_WF_DBG
            eng->lazy_tok_p = np;
#endif
            eng->lazy_tok_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_pp_tmpls_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->pp_tmpl_cap < 16384u)
    {
        const uint32_t ncap = eng->pp_tmpl_cap < 4096u ? 4096u : 16384u;
        WfPpTmpl* const nt = (WfPpTmpl*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfPpTmpl));
        if (nt != NULL)
        {
            if (eng->pp_tmpl_used > 0u)
            {
                memcpy(nt, eng->pp_tmpls, (size_t)eng->pp_tmpl_used * sizeof(WfPpTmpl));
            }
            eng->pp_tmpls = nt;
            eng->pp_tmpl_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_pp_bc_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t max_cap = 131072u;
    if (eng->pp_bc_cap < max_cap && min_need <= max_cap)
    {
        uint32_t ncap = eng->pp_bc_cap * 4u;
        if (ncap < 16384u)
        {
            ncap = 16384u;
        }
        while (ncap < min_need && ncap < max_cap)
        {
            ncap *= 2u;
        }
        if (ncap > max_cap)
        {
            ncap = max_cap;
        }
        uint32_t* const nb = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(uint32_t));
        if (nb != NULL)
        {
            if (eng->pp_bc_used > 0u)
            {
                memcpy(nb, eng->pp_bc, (size_t)eng->pp_bc_used * sizeof(uint32_t));
            }
            eng->pp_bc = nb;
            eng->pp_bc_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_pp_plan_deps_cold(WfEngine* eng, uint32_t min_need)
{
    bool ok = false;
    const uint32_t max_cap = 131072u;
    if (eng->pp_plan_dep_cap < max_cap && min_need <= max_cap)
    {
        uint32_t ncap = eng->pp_plan_dep_cap * 4u;
        if (ncap < 16384u)
        {
            ncap = 16384u;
        }
        while (ncap < min_need && ncap < max_cap)
        {
            ncap *= 2u;
        }
        if (ncap > max_cap)
        {
            ncap = max_cap;
        }
        WfPlanDep* const np = (WfPlanDep*)wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfPlanDep));
        if (np != NULL)
        {
            if (eng->pp_plan_dep_used > 0u)
            {
                memcpy(np, eng->pp_plan_deps, (size_t)eng->pp_plan_dep_used * sizeof(WfPlanDep));
            }
            eng->pp_plan_deps = np;
            eng->pp_plan_dep_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_inl_cold(WfEngine* eng, uint32_t min_defs, uint32_t min_toks)
{
    bool ok = true;
    if (min_defs > eng->inl_def_cap)
    {
        ok = false;
        if (min_defs <= 65536u)
        {
            uint32_t ncap = eng->inl_def_cap < 16384u ? 16384u : 65536u;
            if (ncap < min_defs)
            {
                ncap = 65536u;
            }
            void* const nd = wf_grow_alloc_cold(eng, (uint64_t)ncap * sizeof(WfDeferredInline));
            if (nd != NULL)
            {
                if (eng->inl_def_count > 0u)
                {
                    memcpy(nd, eng->inl_defs, (size_t)eng->inl_def_count * sizeof(WfDeferredInline));
                }
                eng->inl_defs = nd;
                eng->inl_def_cap = ncap;
                ok = true;
            }
        }
    }
    if (ok && min_toks > eng->inl_tok_cap)
    {
        ok = false;
        if (min_toks <= 4194304u)
        {
            uint32_t ncap = eng->inl_tok_cap < 524288u
                                ? 524288u
                                : (eng->inl_tok_cap < 1048576u
                                       ? 1048576u
                                       : (eng->inl_tok_cap < 2097152u ? 2097152u : 4194304u));
            while (ncap < min_toks && ncap < 4194304u)
            {
                ncap *= 2u;
            }
            if (ncap < min_toks || ncap > 4194304u)
            {
                ncap = 4194304u;
            }
            uint32_t* const nd = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)ncap * 5u);
            if (nd != NULL)
            {
                uint8_t* const nk = (uint8_t*)nd + (size_t)ncap * 4u;
                if (eng->inl_data_used > 0u)
                {
                    memcpy(nd, eng->inl_data, (size_t)eng->inl_data_used * sizeof(uint32_t));
                }
                if (eng->inl_data_used + 16u <= ncap)
                {
                    memset(nd + eng->inl_data_used, 0, 16u * sizeof(uint32_t));
                }
                if (eng->inl_tok_used > 0u)
                {
                    memcpy(nk, eng->inl_kind, eng->inl_tok_used);
                }
                eng->inl_data = nd;
                eng->inl_kind = nk;
                eng->inl_tok_cap = ncap;
                ok = true;
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_grow_label_off_cold(WfEngine* eng)
{
    bool ok = false;
    if (eng->label_off_cap < BUSTER_WF_LABEL_OFF_CAP)
    {
        const uint32_t old_cap = eng->label_off_cap;
        const uint32_t ncap = BUSTER_WF_LABEL_OFF_CAP;
        uint32_t* const nl = (uint32_t*)wf_grow_alloc_cold(eng, (uint64_t)(ncap + 1u) * sizeof(uint32_t));
        if (nl != NULL)
        {
            if (old_cap > 0u && eng->label_off != NULL)
            {
                memcpy(nl, eng->label_off, (size_t)old_cap * sizeof(uint32_t));
            }
#if BUSTER_WF_CHECK_LABELS
            memset(nl + old_cap, 0xff, (size_t)(ncap + 1u - old_cap) * sizeof(uint32_t));
#endif
            eng->label_off = nl;
            eng->label_off_cap = ncap;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD static bool wf_l2_grow_cold(WfEngine* eng);
BUSTER_WF_COLD static bool wf_member_grow_cold(WfEngine* eng);

BUSTER_WF_COLD
static bool wf_promote_all_for_pipe_cold(WfEngine* eng)
{
    bool ok = true;
    while (ok && eng->l2_mask < BUSTER_WF_L2_SETS - 1u && wf_l2_grow_cold(eng))
    {
    }
    ok = ok && eng->l2_mask >= BUSTER_WF_L2_SETS - 1u;
    if (ok && eng->memb_mask < BUSTER_WF_MEMB_MASK)
    {
        ok = wf_member_grow_cold(eng) && eng->memb_mask >= BUSTER_WF_MEMB_MASK;
    }
    if (ok && eng->label_off_cap < BUSTER_WF_LABEL_OFF_CAP)
    {
        ok = wf_grow_label_off_cold(eng) && eng->label_off_cap >= BUSTER_WF_LABEL_OFF_CAP;
    }
    if (ok && eng->str_pool_cap < (7u << 20))
    {
        // The pipe path writes asm labels down from the top of the 8 MiB pool; a medium unit's compact 32 KiB pool
        // must not enter pipe mode unless this promotion succeeds.
        ok = wf_grow_str_pool_cold(eng, 7u << 20) && eng->str_pool_cap >= (7u << 20);
    }
    while (ok && eng->ident_cap < BUSTER_WF_MAX_IDENTS && wf_grow_ident_tables_cold(eng))
    {
    }
    ok = ok && eng->ident_cap >= BUSTER_WF_MAX_IDENTS;
    while (ok && eng->macro_cap < BUSTER_WF_MAX_MACROS && wf_grow_macro_tables_cold(eng, BUSTER_WF_MAX_MACROS))
    {
    }
    ok = ok && eng->macro_cap >= BUSTER_WF_MAX_MACROS;
    while (ok && eng->reloc_cap < BUSTER_WF_MAX_RELOCS && wf_grow_relocs_cold(eng))
    {
    }
    ok = ok && eng->reloc_cap >= BUSTER_WF_MAX_RELOCS;
    while (ok && eng->data_reloc_cap < BUSTER_WF_MAX_DATA_RELOCS && wf_grow_data_relocs_cold(eng))
    {
    }
    ok = ok && eng->data_reloc_cap >= BUSTER_WF_MAX_DATA_RELOCS;
    while (ok && eng->patch_cap < BUSTER_WF_MAX_PATCHES && wf_grow_patches_cold(eng))
    {
    }
    ok = ok && eng->patch_cap >= BUSTER_WF_MAX_PATCHES;
    while (ok && eng->sym_cap < BUSTER_WF_MAX_SYMS && wf_grow_syms_cold(eng))
    {
    }
    ok = ok && eng->sym_cap >= BUSTER_WF_MAX_SYMS;
    while (ok && eng->fn_sig_cap < BUSTER_WF_MAX_FN_SIGS && wf_grow_fn_sigs_cold(eng))
    {
    }
    ok = ok && eng->fn_sig_cap >= BUSTER_WF_MAX_FN_SIGS;
    if (ok && eng->lazy_proto_cap < BUSTER_WF_MAX_FN_SIGS)
    {
        ok = wf_grow_lazy_protos_cold(eng) && eng->lazy_proto_cap >= BUSTER_WF_MAX_FN_SIGS;
    }
    while (ok && eng->struct_cap < BUSTER_WF_MAX_STRUCTS && wf_grow_structs_cold(eng))
    {
    }
    ok = ok && eng->struct_cap >= BUSTER_WF_MAX_STRUCTS;
    while (ok && eng->struct_field_cap < 65536u && wf_grow_struct_fields_cold(eng))
    {
    }
    ok = ok && eng->struct_field_cap >= 65536u;
    if (ok && eng->pp_tok_cap < 1048576u)
    {
        ok = wf_grow_pp_toks_cold(eng, 1048576u) && eng->pp_tok_cap >= 1048576u;
    }
    if (ok && eng->lazy_tok_cap < 524288u)
    {
        ok = wf_grow_lazy_toks_cold(eng, 524288u) && eng->lazy_tok_cap >= 524288u;
    }
    while (ok && eng->pp_tmpl_cap < 16384u && wf_grow_pp_tmpls_cold(eng))
    {
    }
    ok = ok && eng->pp_tmpl_cap >= 16384u;
    if (ok && eng->pp_bc_cap < 131072u)
    {
        ok = wf_grow_pp_bc_cold(eng, 131072u) && eng->pp_bc_cap >= 131072u;
    }
    if (ok && eng->pp_plan_dep_cap < 131072u)
    {
        ok = wf_grow_pp_plan_deps_cold(eng, 131072u) && eng->pp_plan_dep_cap >= 131072u;
    }
    if (ok && (eng->inl_def_cap < 65536u || eng->inl_tok_cap < 4194304u))
    {
        ok = wf_grow_inl_cold(eng, 65536u, 4194304u) && eng->inl_def_cap >= 65536u && eng->inl_tok_cap >= 4194304u;
    }
    return ok;
}

static inline bool wf_ensure_struct_cap(WfEngine* eng)
{
    return BUSTER_LIKELY(eng->struct_count + 1u < eng->struct_cap) || wf_grow_structs_cold(eng);
}
// Defined in compiler/intern.c below: the lexer and interner give every WF_TOK_PP_NUMBER token an interned spelling
// identifier, so preprocessing and lowering never guess whether its data is an identifier or a source offset (#5562).
static inline uint32_t wf_intern_one(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t* out_hash);
#include <buster/compiler/number.c>
#include <buster/compiler/integer.c>
#if BUSTER_WF_DBG
#include <buster/compiler/debug.c>
#endif
#include <buster/compiler/lex.c>
#include <buster/compiler/intern.c>
#include <buster/compiler/pp.c>
#if BUSTER_WF_CXX
#include <buster/compiler/cxx/text.c>
#include <buster/compiler/cxx/text_macros.c>
#endif
#include <buster/compiler/encode.c>
#include <buster/compiler/type.c>
#include <buster/compiler/constant.c>
#include <buster/compiler/lower.c>
#if BUSTER_WF_CXX
#include <buster/compiler/cxx/tape.c>
#include <buster/compiler/cxx/names.c>
#include <buster/compiler/cxx/index.c>
#endif
#if BUSTER_WF_OPT
#include <buster/compiler/opt/capture.c>
#endif

static inline uint64_t wf_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
BUSTER_WF_COLD
static void wf_restore_baked_scalars(WfEngine* eng)
{
    eng->ident_count = BUSTER_WF_BAKED_IDENT_COUNT;
    eng->str_pool_used = BUSTER_WF_BAKED_STR_USED;
    eng->macro_count = BUSTER_WF_BAKED_MACRO_COUNT;
    eng->pp_tok_used = BUSTER_WF_BAKED_PP_TOK_USED;
    eng->pp_param_used = BUSTER_WF_BAKED_PP_PARAM_USED;
    eng->i64_count = BUSTER_WF_BAKED_I64_COUNT;
    eng->f64_count = BUSTER_WF_BAKED_F64_COUNT;
    eng->pp_macro_gen = BUSTER_WF_BAKED_PP_MACRO_GEN;
    eng->va_list_type = BUSTER_WF_BAKED_VA_LIST_TYPE;
    eng->va_args_ident_id = BUSTER_WF_BAKED_VA_ARGS_ID;
    eng->defined_ident_id = BUSTER_WF_BAKED_DEFINED_ID;
    eng->has_builtin_id = BUSTER_WF_BAKED_HAS_BUILTIN_ID;
    eng->has_attribute_id = BUSTER_WF_BAKED_HAS_ATTRIBUTE_ID;
    eng->has_feature_id = BUSTER_WF_BAKED_HAS_FEATURE_ID;
    eng->has_extension_id = BUSTER_WF_BAKED_HAS_EXTENSION_ID;
    eng->has_include_id = BUSTER_WF_BAKED_HAS_INCLUDE_ID;
    eng->has_include_next_id = BUSTER_WF_BAKED_HAS_INCLUDE_NEXT_ID;
    eng->line_ident_id = BUSTER_WF_BAKED_LINE_ID;
    eng->file_ident_id = BUSTER_WF_BAKED_FILE_ID;
    eng->counter_ident_id = BUSTER_WF_BAKED_COUNTER_ID;
    eng->date_ident_id = BUSTER_WF_BAKED_DATE_ID;
    eng->time_ident_id = BUSTER_WF_BAKED_TIME_ID;
    eng->base_file_ident_id = BUSTER_WF_BAKED_BASE_FILE_ID;
    eng->has_macros = true;
    eng->has_defines = true;
    eng->struct_count = 1u;
    eng->arr_count = 1u;
    eng->pp_base_seeded = true;
    eng->pp_predefs_seeded = false;
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_materialize_baked_pp_cold(WfEngine* eng)
{
    if (eng->pp_baked_lazy)
    {
        eng->pp_baked_lazy = false;
        for (uint32_t i = 0u; i < BUSTER_WF_BAKED_BLOOM_COUNT; i += 1u)
        {
            eng->defined_bloom[wf_baked_bloom_idx[i]] = wf_baked_bloom_val[i];
        }
        memcpy(eng->macros, wf_baked_macros_raw, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(WfMacro));
        for (uint32_t i = 1u; i <= BUSTER_WF_BAKED_MACRO_COUNT; i += 1u)
        {
            eng->macro_ident_id[i] = eng->macros[i].ident_id;
            wf_pp_sync_mac_fast(eng, i, &eng->macros[i]);
        }
        memcpy(eng->macro_def_hash, wf_baked_macro_def_hash, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(uint64_t));
        for (uint32_t i = 0u; i <= BUSTER_WF_BAKED_IDENT_COUNT; i += 1u)
        {
            eng->macro_of_ident[i] = (uint16_t)wf_baked_macro_of_ident[i];
        }
        memcpy(eng->is_defined_bits, wf_baked_is_defined_bits, sizeof(wf_baked_is_defined_bits));
        if (BUSTER_WF_BAKED_PP_TOK_USED > 0u)
        {
            memcpy(eng->pp_tok_kind, wf_baked_pp_tok_kind, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_len, wf_baked_pp_tok_len, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_flags, wf_baked_pp_tok_flags, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_data, wf_baked_pp_tok_data, (size_t)BUSTER_WF_BAKED_PP_TOK_USED * sizeof(uint32_t));
        }
        if (BUSTER_WF_BAKED_PP_PARAM_USED > 0u)
        {
            memcpy(eng->pp_param_ids, wf_baked_pp_param_ids, (size_t)BUSTER_WF_BAKED_PP_PARAM_USED * sizeof(uint32_t));
        }
        if (BUSTER_WF_BAKED_I64_COUNT > 0u)
        {
            memcpy(eng->i64_pool, wf_baked_i64_pool, (size_t)BUSTER_WF_BAKED_I64_COUNT * sizeof(uint64_t));
            memcpy(eng->i64_type, wf_baked_i64_type, (size_t)BUSTER_WF_BAKED_I64_COUNT * sizeof(uint32_t));
            memcpy(eng->i64_is_ll, wf_baked_i64_is_ll, BUSTER_WF_BAKED_I64_COUNT);
        }
        if (BUSTER_WF_BAKED_F64_COUNT > 0u)
        {
            memcpy(eng->f64_pool, wf_baked_f64_pool, (size_t)BUSTER_WF_BAKED_F64_COUNT * sizeof(uint64_t));
            memcpy(eng->f64_kind, wf_baked_f64_kind, BUSTER_WF_BAKED_F64_COUNT);
            memcpy(eng->f64_ld_hi, wf_baked_f64_ld_hi, (size_t)BUSTER_WF_BAKED_F64_COUNT * sizeof(uint16_t));
        }
    }
}

BUSTER_WF_COLD
static void wf_restore_baked_small_cold(WfEngine* eng)
{
    // Small-unit zero-scatter restore: touches only ~7 4 KB pages; T1/L2 & PP tables resolve lazily via wf_baked_id_ht!
    memcpy(eng->str_pool, wf_baked_str_pool, BUSTER_WF_BAKED_STR_USED);
    memcpy(eng->ident_str_off, wf_baked_ident_str_off, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->ident_str_len, wf_baked_ident_str_len, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint16_t));
    memcpy(eng->binds, wf_baked_binds, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(WfBind));
    memcpy(eng->is_macro_bits, wf_baked_is_macro_bits, sizeof(wf_baked_is_macro_bits));
    memcpy(&eng->structs[1], wf_baked_struct1_raw, sizeof(WfStructInfo));
    memcpy(&eng->arr_info[1], wf_baked_arr1_raw, sizeof(WfArrayInfo));
    wf_restore_baked_scalars(eng);
    eng->id_lazy_mode = 1u;
    eng->pp_baked_lazy = true;
}

BUSTER_WF_COLD
static void wf_restore_baked_base_cold(WfEngine* eng)
{
    memcpy(eng->str_pool, wf_baked_str_pool, BUSTER_WF_BAKED_STR_USED);
    memcpy(eng->ident_str_off, wf_baked_ident_str_off, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->ident_str_len, wf_baked_ident_str_len, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint16_t));
    memcpy(eng->binds, wf_baked_binds, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(WfBind));
    memcpy(eng->is_macro_bits, wf_baked_is_macro_bits, sizeof(wf_baked_is_macro_bits));
    memcpy(&eng->structs[1], wf_baked_struct1_raw, sizeof(WfStructInfo));
    memcpy(&eng->arr_info[1], wf_baked_arr1_raw, sizeof(WfArrayInfo));
    wf_restore_baked_scalars(eng);
    eng->pp_baked_lazy = true;
    wf_materialize_baked_pp_cold(eng);
    wf_populate_t1_l2_from_pool_cold(eng, BUSTER_WF_BAKED_IDENT_COUNT);
}
#else
BUSTER_WF_PRESERVE_FE_COLD
static void wf_materialize_baked_pp_cold(WfEngine* eng)
{
    eng->pp_baked_lazy = false;
}
#endif

#ifndef BUSTER_WF_M21_MODE
#define BUSTER_WF_M21_MODE 2
#endif

BUSTER_WF_COLD
// MADV_POPULATE_WRITE over many ranges in one system call. process_madvise takes any advice for the caller's own
// process since Linux 6.13 and names that process without a descriptor since 6.14; an older kernel gets one madvise
// a range, and one without the advice stops at the first. On the 9700X 60 scattered pages cost 0.126 M cycles by
// faults, 0.118 M by 60 madvise calls and 0.105 M by one process_madvise (#4961).
#define BUSTER_WF_PIDFD_SELF_THREAD_GROUP (-10001)
BUSTER_WF_COLD
static void wf_map_ranges_cold(const struct iovec* ranges, uint32_t count)
{
    if (syscall(SYS_process_madvise, BUSTER_WF_PIDFD_SELF_THREAD_GROUP, ranges, count, BUSTER_WF_MADV_POPULATE_WRITE, 0) < 0)
    {
        bool mapped = true;
        for (uint32_t i = 0u; mapped && i < count; i += 1u)
        {
            mapped = madvise(ranges[i].iov_base, ranges[i].iov_len, BUSTER_WF_MADV_POPULATE_WRITE) == 0;
        }
    }
}

static bool wf_engine_init_ex(WfEngine* eng, uint64_t slab_bytes, uint32_t init_flags)
{
    const bool want_static_front = ((init_flags & BUSTER_WF_INIT_STATIC_FRONT) != 0u) &&
                                   ((init_flags & (BUSTER_WF_INIT_MEDIUM_UNIT | BUSTER_WF_INIT_SMALL_UNIT)) != 0u);
    if (want_static_front && (init_flags & BUSTER_WF_INIT_MEDIUM_UNIT) != 0u)
    {
        (void)madvise((void*)eng, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
    }
    if ((init_flags & BUSTER_WF_INIT_ALREADY_ZERO) == 0u)
    {
        memset(eng, 0, sizeof(*eng));
    }
    eng->walk_base = 1u;
    eng->stack_base = (uintptr_t)__builtin_frame_address(0);
    eng->stack_room = BUSTER_WF_STACK_ROOM;
    // Header replay is compositional by default: a recording keeps its header's includes as include points (#4961).
    eng->hdr_compose = true;
    const bool is_small = (init_flags & BUSTER_WF_INIT_SMALL_UNIT) != 0u;
    const bool is_medium = (init_flags & BUSTER_WF_INIT_MEDIUM_UNIT) != 0u;
    const bool is_large_single = (init_flags & BUSTER_WF_INIT_LARGE_SINGLE) != 0u;
    const bool is_unity = (init_flags & BUSTER_WF_INIT_UNITY) != 0u;
    const bool is_batch = (init_flags & BUSTER_WF_INIT_BATCH) != 0u;
    const bool is_med_dense = is_medium && ((init_flags & BUSTER_WF_INIT_DENSE_TILE) != 0u);
    eng->small_unit = is_small;
    eng->is_unity = is_unity;
    const uint32_t t1s_shift = is_small ? 10u : (is_medium ? 11u : (is_unity ? BUSTER_WF_T1S_UNITY_SHIFT : BUSTER_WF_T1S_DEFAULT_SHIFT));
    const uint32_t t1s_nsets = 1u << t1s_shift;
    const uint64_t t1s_bytes = (uint64_t)t1s_nsets * sizeof(WfT1Set8);
    const uint32_t t1_shift = is_small ? 9u : (is_medium ? 11u : (is_unity ? BUSTER_WF_T1_UNITY_SHIFT : BUSTER_WF_T1_DEFAULT_SHIFT));
    const uint32_t t1_nsets = 1u << t1_shift;
    const uint64_t t1_bytes = (uint64_t)t1_nsets * sizeof(WfT1Set);
    const uint64_t t1_total_bytes = t1s_bytes + t1_bytes;
    const bool compact_aux = is_medium || is_small;
    const uint32_t t1l_size = is_unity ? BUSTER_WF_T1L_UNITY_SIZE : (compact_aux ? 512u : BUSTER_WF_T1L_SIZE);
    const uint32_t l2_sets = compact_aux ? 512u : BUSTER_WF_L2_SETS;
    const uint32_t memb_shift = compact_aux ? 10u : BUSTER_WF_MEMB_SHIFT;
    const uint32_t memb_sets = 1u << memb_shift;
    const uint32_t label_cap = compact_aux ? 4096u : BUSTER_WF_LABEL_OFF_CAP;
    const uint64_t t1l_bytes = (uint64_t)t1l_size * sizeof(WfT1LongEntry);
    // Keep hot_slab at EXACTLY 1 single 2 MB THP (default) or 2 x 2 MB = 4 MB THP (unity):
    // Aux + L2 = member_l1 (64K) + l2 (256K) + members (512K) + vfs_ht (32K) + label_off (128K) = 992 KB.
    const bool aux_in_hot = (t1_total_bytes <= (UINT64_C(1310720))) || is_unity;
    const uint64_t unity_aux_bytes = (uint64_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache) +
                                     (uint64_t)l2_sets * sizeof(WfL2Set) +
                                     (uint64_t)memb_sets * sizeof(WfMemberSet) +
                                     (uint64_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t) +
                                     (uint64_t)(label_cap + 1u) * sizeof(uint32_t) + 4096u;
    const uint64_t unity_need_bytes = t1_total_bytes + t1l_bytes + unity_aux_bytes;
    const uint64_t unity_hot_bytes = (unity_need_bytes + BUSTER_WF_HUGE_PAGE - 1u) & ~(BUSTER_WF_HUGE_PAGE - 1u);
    const uint64_t hot_slab_bytes = is_unity ? unity_hot_bytes : (t1_total_bytes > BUSTER_WF_HUGE_PAGE ? t1_total_bytes : BUSTER_WF_HUGE_PAGE);
    const bool use_work_huge = (!is_small && !is_medium) || (init_flags & BUSTER_WF_INIT_DENSE_TILE) != 0u;
    const bool is_large_4m = (init_flags & BUSTER_WF_INIT_LARGE_4M) != 0u;
    const bool use_dense_huge = (!is_small && !is_medium);
    const uint64_t dense_slab_bytes = is_unity ? (BUSTER_WF_HUGE_PAGE * 5u) : (is_large_4m ? (BUSTER_WF_HUGE_PAGE * 2u) : BUSTER_WF_HUGE_PAGE);
    eng->use_dense_huge = use_dense_huge;
    // Keep the 192 MiB source capacity when borrowing part of the header area.
    // The main file still grows only up to the 96 MiB header boundary.
    eng->elf_out_cap = 64u << 20;
    const uint64_t shared_bytes = (is_medium || is_batch) ? BUSTER_WF_HUGE_PAGE : 0u;
    eng->vfs_base = BUSTER_WF_VFS_ARENA_BASE;
    bool used_static_front = false;
    if (want_static_front)
    {
        uint8_t* const front_base = (uint8_t*)eng - BUSTER_WF_HUGE_PAGE;
        if (is_small)
        {
            eng->src_arena_raw = NULL;
            eng->src_arena_map_sz = 0u;
            eng->src_arena = front_base;
            eng->src = front_base;
            eng->src_arena_cap = BUSTER_WF_HUGE_PAGE * 2u;
            eng->src_map_limit = (uint32_t)(BUSTER_WF_HUGE_PAGE * 2u);
            eng->vfs_base = (uint32_t)BUSTER_WF_HUGE_PAGE;
            eng->vfs_populate = false;
            eng->static_front = true;
            used_static_front = true;
        }
        else if (wf_static_front_map_spill_cold(eng))
        {
            if ((init_flags & BUSTER_WF_INIT_ALREADY_ZERO) == 0u)
            {
                memset((uint8_t*)eng + sizeof(WfEngine), 0, BUSTER_WF_HUGE_PAGE - sizeof(WfEngine));
            }
            eng->src_arena = front_base;
            eng->src = front_base;
            eng->vfs_base = (uint32_t)BUSTER_WF_HUGE_PAGE;
            eng->static_front = true;
            used_static_front = true;
        }
    }
    if (!used_static_front)
    {
        eng->src_arena_cap = BUSTER_WF_SRC_ARENA_BYTES + shared_bytes + (is_batch ? eng->elf_out_cap : 0u);
        eng->src_arena_map_sz = eng->src_arena_cap + BUSTER_WF_HUGE_PAGE;
        void* const sa = mmap(NULL, eng->src_arena_map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (sa != MAP_FAILED)
        {
            const uintptr_t aligned = ((uintptr_t)sa + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
            eng->src_arena_raw = (uint8_t*)sa;
            eng->src_arena = (uint8_t*)aligned;
            eng->src_map_limit = (uint32_t)eng->src_arena_cap;
            (void)madvise(eng->src_arena, eng->src_arena_cap, MADV_NOHUGEPAGE);
            // A unity or large unit's header text lies in huge pages; any other's is mapped ahead of its reads where it
            // lies in 4 KiB pages (wf_vfs_arena_alloc_cold).
            eng->vfs_populate = !is_unity && !is_large_single;
            if (is_unity)
            {
                (void)madvise(eng->src_arena + BUSTER_WF_VFS_BASE(eng), UINT64_C(24) << 20, MADV_HUGEPAGE);
            }
        }
        else
        {
            eng->src_arena_raw = NULL;
            eng->src_arena = NULL;
        }
        eng->src = eng->src_arena;
    }

    // A medium unit shares the first header page with its hot tables. In a batch
    // the same page holds L2, predefined macros, header text and the first 256 KiB
    // of ELF scratch. Most objects then need no additional output pages. Bound
    // the borrowed slab below the scratch and make header allocations skip it.
    // The source arena owns the mapping, including when huge pages are unavailable.
    WfSlab vfs_slab = { 0 };
    if (shared_bytes != 0u && eng->src_arena != NULL)
    {
        vfs_slab.base = eng->src_arena + BUSTER_WF_VFS_BASE(eng);
        vfs_slab.size = shared_bytes - (is_batch ? (256u << 10) : 0u);
        if (eng->static_front)
        {
            vfs_slab.used = ((uint64_t)sizeof(WfEngine) + 63u) & ~UINT64_C(63);
        }
        if (!used_static_front)
        {
            (void)madvise(vfs_slab.base, is_batch ? eng->elf_out_cap : shared_bytes, MADV_HUGEPAGE);
        }
    }
    if (is_batch && slab_bytes >= BUSTER_WF_SLAB_BYTES)
    {
        slab_bytes -= eng->elf_out_cap;
    }
    const bool skip_hot_slab = is_medium || is_small;
    bool ok = eng->src_arena != NULL &&
              (skip_hot_slab || wf_slab_init_ex(&eng->hot_slab, hot_slab_bytes, !is_small)) &&
              wf_slab_init_ex(&eng->slab, slab_bytes, false) &&
              (!use_work_huge || wf_slab_init_ex(&eng->work_slab, BUSTER_WF_HUGE_PAGE * 4u, false)) &&
              (!use_dense_huge || wf_slab_init_ex(&eng->dense_slab, dense_slab_bytes, true));
    if (ok)
    {
        if (use_work_huge)
        {
            const uintptr_t wraw = (uintptr_t)eng->work_slab.base;
            const uintptr_t wal = (wraw + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
            eng->work_slab.used = (uint64_t)(wal - wraw);
            (void)madvise((void*)wal, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
        }
        WfSlab small_s = { 0 };
        if (is_small)
        {
            small_s.base = eng->slab.base;
            small_s.size = 256u << 10;
            eng->slab.used = 256u << 10;
        }
        WfSlab* const hs = is_medium ? &vfs_slab : (is_small ? &eng->slab : &eng->hot_slab);
        WfSlab* const s = &eng->slab;
        WfSlab* const ws = use_work_huge ? &eng->work_slab : s;
        WfSlab* const ds = use_dense_huge ? &eng->dense_slab : s;
        WfSlab* const aux_s = aux_in_hot ? hs : s;
        WfSlab* const med_s = is_medium ? hs : ds;
        WfSlab* const med_ws = use_work_huge ? ws : (is_medium ? hs : s);
        // The compact medium tables share the already-zeroed 2 MiB vfs_slab THP; every other tier keeps its
        // dense_slab/slab placement.
        WfSlab* const tab_s = is_medium ? hs : (is_small ? &small_s : ds);
        const bool is_shell_tier = use_dense_huge && is_large_single && !is_large_4m && !is_unity;
        const bool is_batch_tier = use_dense_huge && !is_large_single && !is_unity;
        if (is_medium)
        {
            // Freed sparse table space inside the shared 2 MiB THP fits higher medium/dense caps with room for headers (#5349).
            eng->ident_cap = is_med_dense ? 4608u : 4096u;
            eng->macro_cap = is_med_dense ? 2560u : 2048u;
            eng->reloc_cap = 1024u;
            eng->data_reloc_cap = BUSTER_WF_MAX_DATA_RELOCS;
            eng->patch_cap = 1024u;
            eng->sym_cap = 512u;
            eng->fn_sig_cap = 256u;
            eng->lazy_proto_cap = 512u;
            eng->struct_cap = 256u;
            eng->struct_field_cap = 512u;
            eng->pp_tok_cap = is_med_dense ? 16384u : 4096u;
            eng->lazy_tok_cap = is_med_dense ? 8192u : 4096u;
            eng->inl_def_cap = 65536u;
            eng->inl_tok_cap = 4194304u;
            eng->pp_tmpl_cap = is_med_dense ? 1024u : 512u;
            eng->pp_bc_cap = is_med_dense ? 8192u : 4096u;
            eng->pp_plan_dep_cap = is_med_dense ? 4096u : 2048u;
            eng->str_pool_cap = is_med_dense ? (48u << 10) : (32u << 10);
        }
        else if (is_small)
        {
            eng->ident_cap = 1024u;
            eng->macro_cap = 512u;
            eng->reloc_cap = 512u;
            eng->data_reloc_cap = BUSTER_WF_MAX_DATA_RELOCS;
            eng->patch_cap = 512u;
            eng->sym_cap = 256u;
            eng->fn_sig_cap = 128u;
            eng->lazy_proto_cap = 256u;
            eng->struct_cap = 128u;
            eng->struct_field_cap = 256u;
            eng->pp_tok_cap = 2048u;
            eng->lazy_tok_cap = 2048u;
            eng->inl_def_cap = 65536u;
            eng->inl_tok_cap = 4194304u;
            eng->pp_tmpl_cap = 256u;
            eng->pp_bc_cap = 1024u;
            eng->pp_plan_dep_cap = 1024u;
            eng->str_pool_cap = 16u << 10;
        }
        else
        {
            eng->ident_cap = use_dense_huge ? (is_unity ? 36864u : (is_large_4m ? 20480u : (is_shell_tier ? 10240u : 16384u))) : BUSTER_WF_MAX_IDENTS;
            eng->macro_cap = use_dense_huge ? (is_unity ? 10240u : (is_large_4m ? 6144u : (is_batch_tier ? 5632u : 4608u))) : BUSTER_WF_MAX_MACROS;
            eng->reloc_cap = use_dense_huge ? (is_unity ? 24576u : (is_large_4m ? 16384u : (is_batch_tier ? 3072u : 8192u))) : BUSTER_WF_MAX_RELOCS;
            eng->data_reloc_cap = use_dense_huge ? (is_unity ? 10240u : (is_large_4m ? 2048u : (is_batch_tier ? 512u : 1024u))) : BUSTER_WF_MAX_DATA_RELOCS;
            eng->patch_cap = use_dense_huge ? (is_unity ? 12288u : (is_large_4m ? 12288u : 4096u)) : BUSTER_WF_MAX_PATCHES;
            eng->sym_cap = use_dense_huge ? (is_unity ? 4096u : (is_large_4m ? 4096u : (is_batch_tier ? 1024u : 2048u))) : BUSTER_WF_MAX_SYMS;
            eng->fn_sig_cap = use_dense_huge ? (is_unity ? 3584u : (is_large_4m ? 1024u : 512u)) : BUSTER_WF_MAX_FN_SIGS;
            eng->lazy_proto_cap = use_dense_huge ? (is_unity ? 12288u : (is_large_4m ? 4096u : 2048u)) : BUSTER_WF_MAX_FN_SIGS;
            eng->struct_cap = use_dense_huge ? (is_unity ? 3072u : 512u) : BUSTER_WF_MAX_STRUCTS;
            eng->struct_field_cap = use_dense_huge ? (is_unity ? 9216u : (is_large_4m ? 4096u : 1024u)) : 65536u;
            eng->pp_tok_cap = use_dense_huge ? (is_unity ? 90112u : (is_large_4m ? 16384u : (is_batch_tier ? 16384u : 8192u))) : 1048576u;
            eng->lazy_tok_cap = use_dense_huge ? (is_unity ? 118784u : (is_large_4m ? 40960u : (is_batch_tier ? 8192u : 16384u))) : 524288u;
            eng->inl_def_cap = use_dense_huge ? (is_unity ? 8192u : 256u) : 65536u;
            eng->inl_tok_cap = use_dense_huge ? (is_unity ? 4194304u : 4096u) : 4194304u;
            eng->pp_tmpl_cap = use_dense_huge ? (is_unity ? 1024u : (is_large_4m ? 512u : 256u)) : 16384u;
            eng->pp_bc_cap = use_dense_huge ? (is_unity ? 8192u : (is_large_4m ? 4096u : 2048u)) : 131072u;
            eng->pp_plan_dep_cap = use_dense_huge ? (is_unity ? 8192u : (is_large_4m ? 4096u : 2048u)) : 131072u;
            eng->str_pool_cap = use_dense_huge ? (is_unity ? (512u << 10) : (is_large_4m ? (128u << 10) : (is_shell_tier ? (96u << 10) : (196u << 10)))) : (7u << 20);
        }
        eng->t1s_sets = (WfT1Set8*)wf_slab_alloc(hs, t1s_bytes, 64u);
        eng->t1s_shift = t1s_shift;
        eng->t1s_mask = t1s_nsets - 1u;
        eng->t1s_used = 0u;
        eng->t1s_grow_limit = (uint32_t)(((uint64_t)t1s_nsets * 4u * 3u) / 4u);
        eng->t1s_heap = false;
        eng->t1s_heap_bytes = 0u;
        eng->t1s_dirty_count = 0u;
        eng->t1_sets = (WfT1Set*)wf_slab_alloc(hs, t1_bytes, 64u);
        eng->t1_shift = t1_shift;
        eng->t1_mask = t1_nsets - 1u;
        eng->t1_used = 0u;
        eng->t1_grow_limit = (uint32_t)(((uint64_t)t1_nsets * 2u * BUSTER_WF_T1_GROW_PCT) / 100u);
        eng->t1_heap = false;
        eng->t1_heap_bytes = 0u;
        eng->id_lazy_mode = 0u;
        eng->member_l1 = (WfMemberCache*)wf_slab_alloc(aux_s, (uint64_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache), 64u);
        WfSlab* const l2_s = is_batch ? &vfs_slab : ((is_unity || is_medium) ? hs : s);
        eng->l2_idents = (WfL2Set*)wf_slab_alloc(l2_s, (uint64_t)l2_sets * sizeof(WfL2Set), 64u);
        eng->l2_mask = l2_sets - 1u;
        eng->l2_used = 0u;
        eng->memb_rshift = 32u - memb_shift;
        eng->memb_mask = memb_sets - 1u;
        eng->memb_used = 0u;
        eng->memb_grow_limit = compact_aux ? (memb_sets * 3u) : UINT32_MAX;
        eng->label_off_cap = label_cap;
        eng->memb_heap_raw = NULL;
        eng->memb_heap_sz = 0u;
        eng->members = (WfMemberSet*)wf_slab_alloc(aux_s, (uint64_t)memb_sets * sizeof(WfMemberSet), 64u);
        eng->vfs_ht = (uint16_t*)wf_slab_alloc(aux_s, (uint64_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t), 64u);
        eng->label_off = (uint32_t*)wf_slab_alloc(aux_s, (uint64_t)(label_cap + 1u) * sizeof(uint32_t), 64u);
#if BUSTER_WF_CHECK_LABELS
        if (eng->label_off != NULL)
        {
            memset(eng->label_off, 0xff, (size_t)(label_cap + 1u) * sizeof(uint32_t));
        }
#endif
        eng->t1l_mask = t1l_size - 1u;
#if BUSTER_WF_HAS_ASAN
        eng->t1_long = (WfT1LongEntry*)wf_slab_alloc(s, t1l_bytes * 2u, 64u);
        if (eng->t1_long != NULL)
        {
            ASAN_POISON_MEMORY_REGION((uint8_t*)eng->t1_long + t1l_bytes, t1l_bytes);
        }
#else
        eng->t1_long = (WfT1LongEntry*)wf_slab_alloc(is_unity ? hs : med_ws, t1l_bytes, 64u);
#endif
        eng->hdr_cache = (WfHdrCacheEntry*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_MAX_HDR_CACHE * sizeof(WfHdrCacheEntry), 64u);
        eng->hdr_ino_ht = (uint16_t*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_HDR_HT_SIZE * sizeof(uint16_t), 64u);
        eng->hdr_ino_slots = (uint16_t*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_MAX_HDR_CACHE * sizeof(uint16_t), 64u);
        eng->hdr_ang_ht = (uint16_t*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_HDR_HT_SIZE * sizeof(uint16_t), 64u);
        eng->hdr_ang_slots = (uint16_t*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_MAX_HDR_CACHE * sizeof(uint16_t), 64u);
        eng->vfs_ino_ht = (uint16_t*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t), 64u);
        eng->cur_dir_blooms = (WfCurDirBloom*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_CUR_DIR_SLOTS * sizeof(WfCurDirBloom), 64u);
        eng->cur_dir_paths = (char*)wf_slab_alloc(med_ws, (uint64_t)BUSTER_WF_CUR_DIR_SLOTS * BUSTER_WF_CUR_DIR_PATH_MAX, 64u);
        eng->switch_cases = (WfSwitchCase*)wf_slab_alloc(med_ws, 2048u * sizeof(WfSwitchCase), 64u);
        WfSlab* const md_aux_s = is_med_dense ? med_ws : med_s;
        eng->arr_info = (WfArrayInfo*)wf_slab_alloc(md_aux_s, (uint64_t)BUSTER_WF_MAX_ARRAYS * sizeof(WfArrayInfo), 64u);
        eng->arr_ht = (uint16_t*)wf_slab_alloc(md_aux_s, BUSTER_WF_ARRAY_SLOTS * sizeof(uint16_t), 64u);
        eng->arr_ht_slots = (uint16_t*)wf_slab_alloc(md_aux_s, (uint64_t)BUSTER_WF_MAX_ARRAYS * sizeof(uint16_t), 64u);
        eng->pp_plan_dep_bits = (uint64_t*)wf_slab_alloc(md_aux_s, (uint64_t)(BUSTER_WF_MAX_IDENTS / 64u) * sizeof(uint64_t), 64u);
        eng->pp_tmpl_buf = (WfFlatSoA*)wf_slab_alloc(md_aux_s, 2u * (uint64_t)sizeof(WfFlatSoA), 64u);
        eng->tile = (WfTile*)wf_slab_alloc(ws, sizeof(WfTile), 64u);
        if (use_work_huge)
        {
            eng->work_slab.persistent_end = eng->work_slab.used;
        }
        WfSlab* const dirty_unused_s = is_batch ? med_s : s;
        WfSlab* const dirty_fs_s = (is_batch || (is_medium && !is_med_dense)) ? med_s : s;
        WfSlab* const med_extra_s = is_medium ? hs : ds;
        eng->fn_sigs = (WfFnSig*)wf_slab_alloc(tab_s, (uint64_t)eng->fn_sig_cap * sizeof(WfFnSig), 64u);
        eng->qfn = (WfFnJob*)wf_slab_alloc(med_extra_s, (uint64_t)BUSTER_WF_MAX_QFN * sizeof(WfFnJob), 64u);
        eng->qfn_pids = (uint32_t*)wf_slab_alloc(med_extra_s, (uint64_t)BUSTER_WF_MAX_QFN_PARAMS * sizeof(uint32_t), 64u);
        eng->qfn_ptys = (uint32_t*)wf_slab_alloc(med_extra_s, (uint64_t)BUSTER_WF_MAX_QFN_PARAMS * sizeof(uint32_t), 64u);

        eng->structs = (WfStructInfo*)wf_slab_alloc(tab_s, (uint64_t)eng->struct_cap * sizeof(WfStructInfo), 64u);
        eng->f64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * 2u * sizeof(uint64_t), 64u);
        eng->f64_src = eng->f64_pool + BUSTER_WF_MAX_F64_POOL;
        eng->f64_kind = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint8_t), 64u);
        eng->patches = (WfBranchPatch*)wf_slab_alloc(tab_s, (uint64_t)(eng->patch_cap + 16u) * sizeof(WfBranchPatch), 64u);
        eng->syms = (WfObjSym*)wf_slab_alloc(tab_s, (uint64_t)eng->sym_cap * sizeof(WfObjSym), 64u);
        eng->sym_remap = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->sym_cap * sizeof(uint32_t), 64u);
        eng->struct_fields = (WfStructField*)wf_slab_alloc(tab_s, (uint64_t)eng->struct_field_cap * sizeof(WfStructField), 64u);
        // Each pool's second half holds its entries' spellings (eng->i64_src, eng->f64_src, #5448).
        eng->i64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * 2u * sizeof(uint64_t), 64u);
        eng->i64_src = eng->i64_pool + BUSTER_WF_MAX_I64_POOL;
        eng->i64_type = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint32_t), 64u);
        eng->i64_is_ll = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint8_t), 64u);
        eng->asm_str_top = (8u << 20) - 64u;
        eng->str_pool = (uint8_t*)wf_slab_alloc(tab_s, (use_dense_huge || is_medium || is_small) ? (uint64_t)eng->str_pool_cap : (UINT64_C(8) << 20), 64u);

        eng->pp_tok_kind = (uint8_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->pp_tok_cap + 64u) * sizeof(uint8_t), 64u);
        eng->pp_tok_len = (uint8_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->pp_tok_cap + 64u) * sizeof(uint8_t), 64u);
        eng->pp_tok_flags = (uint8_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->pp_tok_cap + 64u) * sizeof(uint8_t), 64u);
        eng->pp_tok_data = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->pp_tok_cap + 64u) * sizeof(uint32_t), 64u);
        eng->pp_param_cap = 131072u;
        eng->pp_param_ids = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_param_cap * sizeof(uint32_t), 64u);
        eng->pp_hs_cap = BUSTER_WF_PP_HS_CAP;
        eng->pp_hs_pool = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_hs_cap * sizeof(uint32_t), 64u);
        eng->pp_flat_dep_cap = 65536u;
        eng->pp_flat_deps = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_flat_dep_cap * sizeof(uint32_t), 64u);
        eng->pp_plan_deps = (WfPlanDep*)wf_slab_alloc(med_extra_s, (uint64_t)eng->pp_plan_dep_cap * sizeof(WfPlanDep), 64u);
        eng->pp_tmpls = (WfPpTmpl*)wf_slab_alloc(med_extra_s, (uint64_t)eng->pp_tmpl_cap * sizeof(WfPpTmpl), 64u);
        eng->pp_tmpl_used = 1u;
        eng->pp_bc = (uint32_t*)wf_slab_alloc(med_extra_s, (uint64_t)eng->pp_bc_cap * sizeof(uint32_t), 64u);
        eng->pp_bc_used = 0u;
        eng->pp_work_cap = BUSTER_WF_PP_WORK_CAP;
        eng->pp_work_in = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_work_cap * sizeof(WfPpTok), 64u);
        eng->pp_work_out = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_work_cap * sizeof(WfPpTok), 64u);
        eng->pp_spill_cap = 262144u;
        eng->pp_spill = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_spill_cap * sizeof(WfPpTok), 64u);
        if (eng->tile != NULL)
        {
            const uint64_t tsz = (uint64_t)(BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD);
            uint8_t* const b1d = (uint8_t*)wf_slab_alloc(s, tsz * 4u + 704u, 64u);
            WfSlab* const b1k_s = (use_dense_huge && !is_batch_tier && !is_unity) ? ds : s;
            uint8_t* const b1k = (uint8_t*)wf_slab_alloc(b1k_s, tsz + 704u, 64u);
            eng->tile->buf1_data = b1d != NULL ? (uint32_t*)(b1d + 192u) : NULL;
            eng->tile->buf1_kind = b1k != NULL ? (b1k + 704u) : NULL;
            eng->tile->kind = eng->tile->kind_buf0;
            eng->tile->tok_len = eng->tile->tok_len_buf0;
            eng->tile->data = eng->tile->data_buf0;
            eng->tile->alt_kind = eng->tile->buf1_kind;
            eng->tile->alt_data = eng->tile->buf1_data;
            eng->main_tile = eng->tile;
        }

        eng->data_cap = BUSTER_WF_DATA_CAP;
        eng->data_sec = (uint8_t*)wf_slab_alloc(s, eng->data_cap, BUSTER_WF_HUGE_PAGE);
        eng->raw_bytes_cap = 4096u;
        eng->raw_bytes = (WfRawBytes*)wf_slab_alloc(is_unity ? s : ds, (uint64_t)eng->raw_bytes_cap * sizeof(WfRawBytes), 64u);
        eng->raw_byte_buf_cap = 8u << 20;
        eng->raw_byte_buf = (uint8_t*)wf_slab_alloc(s, eng->raw_byte_buf_cap, BUSTER_WF_HUGE_PAGE);
        eng->lazy_structs = (WfLazyStruct*)wf_slab_alloc(tab_s, (uint64_t)eng->struct_cap * sizeof(WfLazyStruct), 64u);
        eng->lazy_protos = (WfLazyProto*)wf_slab_alloc(tab_s, (uint64_t)eng->lazy_proto_cap * sizeof(WfLazyProto), 64u);
        eng->lazy_tok_k = (uint8_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->lazy_tok_cap + 64u) * sizeof(uint8_t), 64u);
        eng->lazy_tok_d = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)(eng->lazy_tok_cap + 64u) * sizeof(uint32_t), 64u);
        eng->lazy_tile = (WfTile*)wf_slab_alloc(s, sizeof(WfTile), 64u);
        eng->lazy_saved_locals = (WfBind*)wf_slab_alloc(s, (uint64_t)(BUSTER_WF_MAX_UNDO + BUSTER_WF_MAX_TAG_UNDO) * sizeof(WfBind), 64u);
        eng->sym_dirty_ids = (uint32_t*)wf_slab_alloc(dirty_unused_s, 2048u * sizeof(uint32_t), 64u);
        eng->tag_dirty_ids = (uint32_t*)wf_slab_alloc(dirty_unused_s, 1024u * sizeof(uint32_t), 64u);
        // wf_fs_note_dirty writes the slot of a full list's count too, 4,096 or 4,097.
        eng->bind_dirty_ids = (uint32_t*)wf_slab_alloc(dirty_fs_s, 4098u * sizeof(uint32_t), 64u);
        eng->ty_extra_dirty_ids = (uint32_t*)wf_slab_alloc(dirty_fs_s, 4098u * sizeof(uint32_t), 64u);
        eng->asm_dirty_ids = (uint32_t*)wf_slab_alloc(dirty_unused_s, 1024u * sizeof(uint32_t), 64u);
        if (eng->lazy_tile != NULL)
        {
            eng->lazy_tile->kind = eng->lazy_tile->kind_buf0;
            eng->lazy_tile->tok_len = eng->lazy_tile->tok_len_buf0;
            eng->lazy_tile->data = eng->lazy_tile->data_buf0;
        }
        eng->tdata_cap = 256u << 10;
        eng->tdata = (uint8_t*)wf_slab_alloc(s, eng->tdata_cap, 64u);
        eng->init_other = (WfInitSection){
            .sec = eng->tdata,
            .cap = eng->tdata_cap,
        };
        eng->data_relocs = (WfObjReloc*)wf_slab_alloc(ds, (uint64_t)eng->data_reloc_cap * sizeof(WfObjReloc), 64u);
        eng->vfs_entries = (WfVfsEntry*)wf_slab_alloc((use_dense_huge && is_large_4m) ? ds : s, (uint64_t)BUSTER_WF_MAX_VFS_HDRS * sizeof(WfVfsEntry), 64u);
        eng->predef_snap = (WfPredefSnap*)wf_slab_alloc(is_batch ? &vfs_slab : ((use_dense_huge && !is_large_single && !is_unity) ? ds : s), sizeof(WfPredefSnap), 64u);
        eng->rodata_cap = 8u << 20;
        eng->rodata = (uint8_t*)wf_slab_alloc(s, eng->rodata_cap, 64u);
        const bool direct_elf = (init_flags & BUSTER_WF_INIT_DIRECT_ELF) != 0u;
        const bool elf_huge = !is_small && !is_medium;
        if (is_batch)
        {
            eng->vfs_hole_start = (uint32_t)vfs_slab.size;
            eng->vfs_hole_end = eng->vfs_hole_start + eng->elf_out_cap;
            eng->elf_out = vfs_slab.base + eng->vfs_hole_start;
        }
        else
        {
            eng->elf_out = (uint8_t*)wf_slab_alloc(s, eng->elf_out_cap, elf_huge ? BUSTER_WF_HUGE_PAGE : 4096u);
        }
        // The shared huge page needs no mapping ahead: a medium unit's 4 KiB pages start after it, a batch's after
        // the ELF scratch.
        eng->vfs_populated = (is_batch || eng->vfs_hole_end != 0u) ? eng->vfs_hole_end : (uint32_t)shared_bytes;
        eng->elf_slab_out = eng->elf_out;
        eng->elf_map_fd = -1;
        if (eng->elf_out != NULL && elf_huge && !direct_elf && !is_batch)
        {
            (void)madvise(eng->elf_out, is_large_single ? BUSTER_WF_HUGE_PAGE : (is_unity ? (UINT64_C(24) << 20) : eng->elf_out_cap), MADV_HUGEPAGE);
        }
        eng->text = eng->elf_out != NULL ? (eng->elf_out + 64u) : NULL;
        eng->text_cap = 24u << 20;
        eng->inl_defs = wf_slab_alloc(ds, (uint64_t)eng->inl_def_cap * sizeof(WfDeferredInline), 64u);
        eng->inl_param_cap = 262144u;
        eng->inl_param_ids = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->inl_param_cap * 2u * sizeof(uint32_t), 64u);
        eng->inl_param_types = eng->inl_param_ids != NULL ? (eng->inl_param_ids + eng->inl_param_cap) : NULL;
        eng->inl_data = (uint32_t*)wf_slab_alloc(is_unity ? s : ds, (uint64_t)eng->inl_tok_cap * 5u, is_unity ? BUSTER_WF_HUGE_PAGE : 64u);

        // Block 2 (tail of dense_slab): ident, macro, and text-reloc tables placed last so heavy unity units can
        // promote in place inside dense_slab's reserved THPs without abandoning pages or copying live data (#5279).
        eng->ident_ty_extra = (uint16_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint16_t), 64u);
        eng->ident_str_len = (uint16_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint16_t), 64u);
        eng->ident_str_off = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint32_t), 64u);
        eng->ident_sym_idx = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint32_t), 64u);
        eng->tag_struct_id = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint32_t), 64u);
        eng->macro_of_ident = (uint16_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint16_t), 64u);
        eng->ident_mac_ver = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint32_t), 64u);
        eng->binds = (WfBind*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(WfBind), 64u);
        eng->mac_fast_id = (WfMacFast*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(WfMacFast), 64u);
        eng->ident_asm_off = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint32_t), 64u);
        eng->fn_proto_idx = (uint16_t*)wf_slab_alloc(tab_s, (uint64_t)eng->ident_cap * sizeof(uint16_t), 64u);
        eng->macro_def_hash = (uint64_t*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(uint64_t), 64u);
        eng->macros = (WfMacro*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(WfMacro), 64u);
        eng->mac_fast = (WfMacFast*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(WfMacFast), 64u);
        eng->macro_flat_dep = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(uint32_t), 64u);
        eng->macro_ident_id = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(uint32_t), 64u);
        eng->macro_pdep = (uint32_t*)wf_slab_alloc(tab_s, (uint64_t)eng->macro_cap * sizeof(uint32_t), 64u);
        eng->relocs = (WfObjReloc*)wf_slab_alloc(tab_s, (uint64_t)(eng->reloc_cap + 16u) * sizeof(WfObjReloc), 64u);
        eng->inl_kind = eng->inl_data != NULL ? ((uint8_t*)eng->inl_data + (size_t)eng->inl_tok_cap * 4u) : NULL;
        // All shared/medium tables are placed: header VFS bytes start after them at vfs_floor.
        hs->persistent_end = hs->used;
        if (eng->static_front && vfs_slab.used == 0u)
        {
            vfs_slab.used = ((uint64_t)sizeof(WfEngine) + 63u) & ~UINT64_C(63);
        }
        eng->vfs_floor = (uint32_t)vfs_slab.used;
        eng->vfs_used = eng->vfs_floor;
        // Appended after the hot tables so their addresses and cache placement are unchanged.
        eng->enum_const_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_ENUM_POOL * sizeof(uint64_t), 64u);
        eng->f64_ld_hi = (uint16_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint16_t), 64u);
        eng->types = (WfTypeTables*)wf_slab_alloc(s, sizeof(WfTypeTables), 4096u);
        eng->constants = (WfConstTables*)wf_slab_alloc(s, sizeof(WfConstTables), 4096u);
        eng->ro_str.slab_ctrl = (uint8_t*)wf_slab_alloc(s, BUSTER_WF_RO_STR_SLAB_BYTES, 4096u);
        eng->macro_raw_span = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_MACROS * sizeof(uint64_t), 64u);
        if (use_dense_huge)
        {
            eng->dense_slab.persistent_end = eng->dense_slab.used;
        }
        eng->slab.persistent_end = eng->slab.used;
        if (is_unity)
        {
            if (eng->inl_data != NULL)
            {
                (void)madvise(eng->inl_data, (uint64_t)eng->inl_tok_cap * 5u, MADV_HUGEPAGE);
            }
            if (eng->raw_byte_buf != NULL)
            {
                (void)madvise(eng->raw_byte_buf, eng->raw_byte_buf_cap, MADV_HUGEPAGE);
            }
            if (eng->data_sec != NULL && eng->data_cap > BUSTER_WF_HUGE_PAGE)
            {
                (void)madvise(eng->data_sec + BUSTER_WF_HUGE_PAGE, eng->data_cap - BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
            }
        }

        ok = eng->t1s_sets != NULL &&
             eng->t1_sets != NULL && eng->t1_long != NULL && eng->l2_idents != NULL &&
             eng->member_l1 != NULL && eng->members != NULL && eng->binds != NULL && eng->tile != NULL &&
             eng->tile->buf1_kind != NULL && eng->tile->buf1_data != NULL &&
             eng->label_off != NULL && eng->patches != NULL && eng->switch_cases != NULL && eng->hdr_cache != NULL &&
             eng->ident_asm_off != NULL && eng->struct_fields != NULL && eng->arr_info != NULL && eng->fn_sigs != NULL &&
             eng->qfn != NULL && eng->qfn_pids != NULL && eng->qfn_ptys != NULL &&
             eng->i64_pool != NULL && eng->i64_type != NULL && eng->i64_is_ll != NULL && eng->enum_const_pool != NULL &&
             eng->f64_pool != NULL && eng->f64_kind != NULL && eng->f64_ld_hi != NULL && eng->ident_ty_extra != NULL &&
             eng->types != NULL && eng->constants != NULL &&
             eng->macros != NULL && eng->mac_fast != NULL && eng->mac_fast_id != NULL && eng->pp_tmpl_buf != NULL && eng->macro_def_hash != NULL && eng->macro_raw_span != NULL && eng->macro_of_ident != NULL &&
             eng->ident_mac_ver != NULL && eng->pp_plan_dep_bits != NULL && eng->pp_plan_deps != NULL && eng->macro_pdep != NULL &&
             eng->pp_tmpls != NULL && eng->pp_bc != NULL &&
             eng->pp_tok_kind != NULL && eng->pp_tok_len != NULL && eng->pp_tok_flags != NULL && eng->pp_tok_data != NULL &&
             eng->pp_param_ids != NULL && eng->pp_hs_pool != NULL && eng->pp_flat_deps != NULL && eng->macro_flat_dep != NULL &&
             eng->macro_ident_id != NULL &&
             eng->pp_work_in != NULL && eng->pp_work_out != NULL &&
             eng->pp_spill != NULL &&
             eng->text != NULL && eng->rodata != NULL && eng->data_sec != NULL && eng->tdata != NULL &&
             eng->raw_bytes != NULL && eng->raw_byte_buf != NULL &&
             eng->lazy_structs != NULL && eng->lazy_protos != NULL && eng->fn_proto_idx != NULL &&
             eng->lazy_tok_k != NULL && eng->lazy_tok_d != NULL && eng->lazy_tile != NULL &&
             eng->lazy_saved_locals != NULL && eng->arr_ht != NULL && eng->arr_ht_slots != NULL &&
             eng->sym_dirty_ids != NULL && eng->tag_dirty_ids != NULL &&
             eng->bind_dirty_ids != NULL && eng->ty_extra_dirty_ids != NULL && eng->asm_dirty_ids != NULL &&
             eng->syms != NULL && eng->sym_remap != NULL && eng->relocs != NULL && eng->data_relocs != NULL &&
             eng->vfs_entries != NULL && eng->vfs_ht != NULL && eng->hdr_ino_ht != NULL && eng->hdr_ino_slots != NULL &&
             eng->hdr_ang_ht != NULL && eng->hdr_ang_slots != NULL && eng->vfs_ino_ht != NULL &&
             eng->cur_dir_blooms != NULL && eng->cur_dir_paths != NULL && eng->predef_snap != NULL &&
             eng->inl_defs != NULL && eng->inl_param_ids != NULL && eng->inl_data != NULL &&
             eng->elf_out != NULL && eng->src_arena != NULL;
#if BUSTER_WF_DBG
        ok = ok && wf_dbg_init_cold(eng, is_large_single, is_unity, eng->lazy_tok_cap, BUSTER_WF_MAX_LABELS);
#endif
        if (ok)
        {
#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
            if ((is_large_single || (is_batch_tier && !is_batch)) && !is_unity)
            {
                if (is_large_single)
                {
                    const uintptr_t pgm = ~(uintptr_t)4095u;
                    // All dense active tables live contiguously in dense_slab's 2 MB THPs; populate only sparse slab slices.
                    if (is_large_4m)
                    {
                        (void)madvise((void*)((uintptr_t)eng->rodata & pgm), 32768u, BUSTER_WF_MADV_POPULATE_WRITE);
                        (void)madvise((void*)((uintptr_t)eng->data_sec & pgm), 45056u, BUSTER_WF_MADV_POPULATE_WRITE);
                    }
                    else
                    {
                        (void)madvise((void*)((uintptr_t)eng->rodata & pgm), 65536u, BUSTER_WF_MADV_POPULATE_WRITE);
                        (void)madvise((void*)((uintptr_t)eng->data_sec & pgm), 16384u, BUSTER_WF_MADV_POPULATE_WRITE);
                    }
                }
                (void)madvise(eng->src_arena + BUSTER_WF_VFS_ARENA_BASE, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
                // Header text fills 824 KB of that huge page on sqlite3.c and 1.43 MB on shell.c, so the identifier
                // hash table and the tile's second data buffer share it: the table below the header text, and the
                // data buffer at the top, with a 49,152-token tile's part of it inside the huge page and its unused end
                // past it; header text skips it. They took 116 populated 4 KB pages, and a huge page of their own costs
                // more than that (#4961, 9700X).
                uint8_t* const hp = eng->src_arena + BUSTER_WF_VFS_ARENA_BASE;
                const uint32_t tsz = BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD;
                const uint32_t text_off = BUSTER_WF_L2_SETS * (uint32_t)sizeof(WfL2Set);
                const uint32_t data_off = ((uint32_t)BUSTER_WF_HUGE_PAGE - 212992u - 192u) & ~4095u;
                eng->l2_idents = (WfL2Set*)hp;
                eng->tile->buf1_data = (uint32_t*)(hp + data_off + 192u);
                eng->tile->alt_data = eng->tile->buf1_data;
                eng->vfs_floor = text_off;
                eng->vfs_used = text_off;
                eng->vfs_hole_start = data_off;
                eng->vfs_hole_end = data_off + tsz * 4u + 704u;
            }
            if (is_medium)
            {
                // What every unit with an include still touches in 4 KiB slab pages, mapped in one call: the first
                // page of each tile array and of the tables the first declaration, preprocessor work and the object
                // are written to (#4961). The compact identifier, macro, str_pool, pp_tok, symbol, relocation, patch,
                // struct, field, fn_sig, lazy_proto and lazy_tok tables live in the already-mapped shared huge page
                // and are not in this list (#5349). Each mapped page was a fault of its own, about 2,100 cycles on
                // the 9700X: a unit with <stdio.h> alone took 108 and took 59. The same list for a unit without an
                // include (65 faults to 31) saved nothing.
                WfTile* const t = eng->tile;
#define BUSTER_WF_FIRST(pointer, bytes) { (void*)((uintptr_t)(pointer) & ~(uintptr_t)4095u), (bytes) }
                const struct iovec first[] = {
                    BUSTER_WF_FIRST(t, 4096u),
                    BUSTER_WF_FIRST(t->intern_id8_idxs, 4096u),
                    BUSTER_WF_FIRST(t->intern_id24_idxs, 4096u),
                    BUSTER_WF_FIRST(t->intern_int1_idxs, 4096u),
                    BUSTER_WF_FIRST(t->semi_mask, 4096u),
                    BUSTER_WF_FIRST(t->rbrace_b0_mask, 4096u),
                    BUSTER_WF_FIRST(t->top_end_mask, 4096u),
                    BUSTER_WF_FIRST(t->amp_mask, 4096u),
                    BUSTER_WF_FIRST(t->comma_mask, 4096u),
                    BUSTER_WF_FIRST(t->rparen_mask, 4096u),
                    BUSTER_WF_FIRST(t->rparen_p0_mask, 4096u),
                    BUSTER_WF_FIRST(t->brace_depth, 4096u),
                    BUSTER_WF_FIRST(t->paren_depth, 4096u),
                    BUSTER_WF_FIRST(t->kind, 4096u),
                    BUSTER_WF_FIRST(t->tok_len, 4096u),
                    BUSTER_WF_FIRST(t->data, 4096u),
                    BUSTER_WF_FIRST(t->alt_kind, 4096u),
                    BUSTER_WF_FIRST(t->alt_data, 4096u),
                    BUSTER_WF_FIRST(eng->f64_pool, 4096u),
                    BUSTER_WF_FIRST(eng->f64_kind, 4096u),
                    BUSTER_WF_FIRST(eng->i64_pool, 4096u),
                    BUSTER_WF_FIRST(eng->i64_type, 4096u),
                    BUSTER_WF_FIRST(eng->i64_is_ll, 4096u),
                    BUSTER_WF_FIRST(eng->pp_param_ids, 4096u),
                    BUSTER_WF_FIRST(eng->pp_hs_pool, 4096u),
                    BUSTER_WF_FIRST(eng->lazy_tile, 4096u),
                    BUSTER_WF_FIRST(eng->vfs_entries, 4096u),
                    BUSTER_WF_FIRST(eng->elf_out, 4096u),
                };
#undef BUSTER_WF_FIRST
                wf_map_ranges_cold(first, (uint32_t)(sizeof(first) / sizeof(first[0])));
            }
            else if (is_unity)
            {
                // All dense unity tables live in dense_slab's THPs; populate the sparse rodata and tile detach buffers in one call.
                const uintptr_t pgm = ~(uintptr_t)4095u;
                const struct iovec uf[3] = {
                    {
                        .iov_base = (void*)((uintptr_t)eng->rodata & pgm),
                        .iov_len = 53248u,
                    },
                    {
                        .iov_base = (void*)((uintptr_t)eng->tile->buf1_data & pgm),
                        .iov_len = 212992u,
                    },
                    {
                        .iov_base = (void*)((uintptr_t)eng->tile->buf1_kind & pgm),
                        .iov_len = 53248u,
                    },
                };
                wf_map_ranges_cold(uf, 3u);
                eng->unity_pop_stage = 3u;
            }
#endif
            eng->t1_gen = 1u;
            eng->str_pool[0] = 0;
            eng->str_pool_used = 1u;
            eng->sym_count = 1u;
            eng->pp_macro_gen = 1u;
            eng->cond_active_cidx = 255u;
            eng->ptr_assign_cold = BUSTER_WF_TY_ARRAY;
            if (!is_batch)
            {
                // Non-batch single-TU compiles skip dirty-ID tracking; any later wf_engine_reset_warm sees the overflow sentinel, falls back to memset, and resets to 0.
                eng->sym_dirty_count = 2049u;
                eng->tag_dirty_count = 1025u;
                eng->bind_dirty_count = 4097u;
                eng->ty_extra_dirty_count = 4097u;
                eng->asm_dirty_count = 1025u;
            }
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
            if (is_small || is_medium)
            {
                wf_restore_baked_small_cold(eng);
            }
            else
            {
                wf_restore_baked_base_cold(eng);
            }
#else
            wf_seed_keywords(eng);
#endif
        }
    }
    if (!ok && eng->src_arena_raw != NULL)
    {
        (void)munmap(eng->src_arena_raw, eng->src_arena_map_sz);
        eng->src_arena_raw = NULL;
        eng->src_arena = NULL;
        eng->src = NULL;
    }
    return ok;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_engine_init(WfEngine* eng, uint64_t slab_bytes)
{
    return wf_engine_init_ex(eng, slab_bytes, 0u);
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static void wf_engine_destroy(WfEngine* eng)
{
#if BUSTER_WF_DBG
    wf_dbg_destroy_cold(eng);
#endif
#if BUSTER_WF_OPT
    wf_opt_destroy_cold(eng);
#endif
    if (eng->elf_map != NULL || eng->elf_map_fd >= 0)
    {
        wf_elf_map_abort_cold(eng, false);
    }
    if (eng->pre_pool != NULL)
    {
        if (eng->pre_pool->scratch != NULL)
        {
            (void)munmap(eng->pre_pool->scratch, (size_t)BUSTER_WF_MAX_IDENTS * 40u);
        }
        (void)munmap(eng->pre_pool->map_raw, (size_t)eng->pre_pool->map_sz);
        eng->pre_pool = NULL;
    }
    free(eng->f128_lit_pool);
    eng->f128_lit_pool = NULL;
    eng->f128_lit_cap = 0u;
    if (eng->pp_sys_dirs_inited)
    {
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            if (eng->inc_dir_fds[d] >= 0)
            {
                (void)close(eng->inc_dir_fds[d]);
                eng->inc_dir_fds[d] = -1;
            }
        }
        eng->pp_sys_dirs_inited = false;
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        if (eng->src_dir_fd[i] > 0)
        {
            (void)close(eng->src_dir_fd[i]);
            eng->src_dir_fd[i] = 0;
        }
        if (eng->out_dir_fd[i] > 0)
        {
            (void)close(eng->out_dir_fd[i]);
            eng->out_dir_fd[i] = 0;
        }
    }
    if (eng->cur_dir_blooms != NULL)
    {
        for (uint32_t i = 0u; i < BUSTER_WF_CUR_DIR_SLOTS; i += 1u)
        {
            if (eng->cur_dir_blooms[i].state != 0u && eng->cur_dir_blooms[i].dfd >= 0)
            {
                (void)close(eng->cur_dir_blooms[i].dfd);
                eng->cur_dir_blooms[i].dfd = -1;
            }
        }
    }
    if (eng->in_ids != NULL)
    {
        (void)munmap(eng->in_ids, ((size_t)eng->in_file_count + 7u) / 8u * sizeof(__m512i));
        eng->in_ids = NULL;
    }
    if (eng->src_arena_raw != NULL)
    {
        (void)munmap(eng->src_arena_raw, eng->src_arena_map_sz);
        eng->src_arena_raw = NULL;
        eng->src_arena = NULL;
        eng->src = NULL;
        eng->src_mapped_len = 0u;
    }
    if (eng->t1s_heap && eng->t1s_sets != NULL)
    {
        (void)munmap(eng->t1s_sets, eng->t1s_heap_bytes);
        eng->t1s_sets = NULL;
        eng->t1s_heap = false;
        eng->t1s_heap_bytes = 0u;
    }
    if (eng->t1_heap && eng->t1_sets != NULL)
    {
        (void)munmap(eng->t1_sets, eng->t1_heap_bytes);
        eng->t1_sets = NULL;
        eng->t1_heap = false;
        eng->t1_heap_bytes = 0u;
    }
    if (eng->memb_heap_raw != NULL)
    {
        (void)munmap(eng->memb_heap_raw, eng->memb_heap_sz);
        eng->memb_heap_raw = NULL;
        eng->memb_heap_sz = 0u;
    }
    if (eng->list_names != NULL)
    {
        (void)munmap(eng->list_names, BUSTER_WF_MAX_LIST_NAMES * sizeof(WfListName));
        eng->list_names = NULL;
    }
    if (eng->init_notes != NULL)
    {
        (void)munmap(eng->init_notes, sizeof(*eng->init_notes));
        eng->init_notes = NULL;
    }
    if (eng->data_reloc_index != NULL)
    {
        (void)munmap(eng->data_reloc_index, BUSTER_WF_DATA_RELOC_WORDS * sizeof(uint32_t));
        eng->data_reloc_index = NULL;
    }
    if (eng->ro_str.ht_mapped && eng->ro_str.ht_ctrl != NULL)
    {
        (void)munmap(eng->ro_str.ht_ctrl, eng->ro_str.map_bytes);
    }
    eng->ro_str.ht_ctrl = NULL;
    eng->ro_str.ht_slot16 = NULL;
    eng->ro_str.ht_slot32 = NULL;
    eng->ro_str.entries = NULL;
    eng->ro_str.slab_ctrl = NULL;
    eng->ro_str.ht_cap = 0u;
    eng->ro_str.ent_cap = 0u;
    eng->ro_str.map_bytes = 0u;
    eng->ro_str.ht_mapped = false;
    eng->ro_str.use_ht = false;
    if (eng->ginit != NULL)
    {
        (void)munmap(eng->ginit, (size_t)BUSTER_WF_GINIT_MAX_LEVELS * sizeof(WfGInitLevel));
        eng->ginit = NULL;
        eng->ginit_top = 0u;
    }
    if (eng->always_inline != NULL)
    {
        (void)munmap(eng->always_inline, sizeof(WfAlwaysInline));
        eng->always_inline = NULL;
    }
    eng->inl_defs = NULL;
    eng->inl_param_ids = NULL;
    eng->inl_param_types = NULL;
    eng->inl_data = NULL;
    eng->inl_kind = NULL;
    if (eng->hdr_pool != NULL)
    {
        (void)munmap(eng->hdr_pool->map_raw, eng->hdr_pool->map_sz);
        eng->hdr_pool = NULL;
    }
    if (eng->pp_exp_frames != NULL)
    {
        (void)munmap(eng->pp_exp_frames, (size_t)BUSTER_WF_PP_EXP_FRAMES_CAP * sizeof(struct WfPpExpFrame));
        eng->pp_exp_frames = NULL;
    }
    if (eng->fn_sig_ext_words != NULL)
    {
        (void)munmap(eng->fn_sig_ext_words, BUSTER_WF_FN_SIG_EXT_CAP * sizeof(uint32_t));
        eng->fn_sig_ext_words = NULL;
        eng->fn_sig_ext_used = 0u;
        eng->fn_sig_ext_cap = 0u;
    }
    free(eng->eh_events);
    eng->eh_events = NULL;
    eng->eh_event_count = 0u;
    eng->eh_event_cap = 0u;
    free(eng->eh_pending);
    eng->eh_pending = NULL;
    eng->eh_pending_count = 0u;
    eng->eh_pending_cap = 0u;
#if BUSTER_WF_HAS_ASAN
    if (eng->t1_long != NULL)
    {
        const uint64_t t1l_bytes = (uint64_t)(eng->t1l_mask + 1u) * sizeof(WfT1LongEntry);
        ASAN_UNPOISON_MEMORY_REGION((uint8_t*)eng->t1_long + t1l_bytes, t1l_bytes);
    }
#endif
    wf_slab_destroy(&eng->grow_slab);
    wf_slab_destroy(&eng->dense_slab);
    wf_slab_destroy(&eng->work_slab);
    wf_slab_destroy(&eng->slab);
    wf_slab_destroy(&eng->hot_slab);
}

BUSTER_WF_COLD
static uint64_t wf_predef_cfg_hash_cold(const WfEngine* eng)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ (eng->pp_strict_ansi ? UINT64_C(1) : UINT64_C(0));
#if BUSTER_WF_OPT
    if (eng->opt != NULL && eng->opt->cfg.opt_active)
    {
        h = (h ^ (uint64_t)eng->opt->cfg.opt_level ^ ((uint64_t)eng->opt->cfg.fast_math << 8) ^
             ((uint64_t)eng->opt->cfg.no_math_errno << 9)) *
            UINT64_C(0x100000001b3);
        h = (h ^ eng->opt->cfg.isa_mask) * UINT64_C(0x100000001b3);
    }
#endif
    h = (h ^ (uint64_t)eng->cli_define_count) * UINT64_C(0x100000001b3);
    for (uint32_t i = 0u; i < eng->cli_define_count; i += 1u)
    {
        const char* const s = eng->cli_defines[i];
        if (s != NULL)
        {
            for (const uint8_t* p = (const uint8_t*)s; *p != 0u; p += 1u)
            {
                h = (h ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
            }
        }
        h = (h ^ UINT64_C(0xfe)) * UINT64_C(0x100000001b3);
    }
    h = (h ^ (uint64_t)eng->cli_undef_count) * UINT64_C(0x100000001b3);
    for (uint32_t i = 0u; i < eng->cli_undef_count; i += 1u)
    {
        const char* const s = eng->cli_undefs[i];
        if (s != NULL)
        {
            for (const uint8_t* p = (const uint8_t*)s; *p != 0u; p += 1u)
            {
                h = (h ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
            }
        }
        h = (h ^ UINT64_C(0xfd)) * UINT64_C(0x100000001b3);
    }
    return h;
}

BUSTER_WF_COLD
static void wf_predef_snap_capture_cold(WfEngine* eng, uint64_t cfg_hash)
{
    bool done = false;
    WfPredefSnap* const snap = eng->predef_snap;
    if (snap != NULL)
    {
        if (eng->pp_baked_lazy)
        {
            wf_materialize_baked_pp_cold(eng);
        }
        if (!(eng->ident_count + 1u >= BUSTER_WF_PSNAP_MAX_IDENTS || eng->macro_count + 1u >= BUSTER_WF_PSNAP_MAX_MACROS || eng->str_pool_used > BUSTER_WF_PSNAP_MAX_STR || eng->pp_tok_used > BUSTER_WF_PSNAP_MAX_TOKS || eng->pp_param_used > BUSTER_WF_PSNAP_MAX_PARAMS || eng->i64_count > BUSTER_WF_PSNAP_MAX_LITS || eng->f64_count > BUSTER_WF_PSNAP_MAX_LITS || eng->struct_count != 1u || eng->arr_count != 1u))
        {
            for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
            {
                if (eng->macros[m].mac_kind == WF_MAC_LAZY && eng->macros[m].tok_start < BUSTER_WF_VFS_BASE(eng))
                {
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                snap->cfg_hash = cfg_hash;
                snap->ident_count = eng->ident_count;
                snap->str_pool_used = eng->str_pool_used;
                snap->macro_count = eng->macro_count;
                snap->pp_tok_used = eng->pp_tok_used;
                snap->pp_param_used = eng->pp_param_used;
                snap->i64_count = eng->i64_count;
                snap->f64_count = eng->f64_count;
                snap->pp_macro_gen = eng->pp_macro_gen;
                snap->main_ident_id = eng->main_ident_id;
                snap->va_list_type = eng->va_list_type;
                snap->va_args_ident_id = eng->va_args_ident_id;
                snap->defined_ident_id = eng->defined_ident_id;
                snap->has_builtin_id = eng->has_builtin_id;
                snap->has_attribute_id = eng->has_attribute_id;
                snap->has_feature_id = eng->has_feature_id;
                snap->has_extension_id = eng->has_extension_id;
                snap->has_include_id = eng->has_include_id;
                snap->has_include_next_id = eng->has_include_next_id;
                snap->line_ident_id = eng->line_ident_id;
                snap->file_ident_id = eng->file_ident_id;
                snap->counter_ident_id = eng->counter_ident_id;
                snap->date_ident_id = eng->date_ident_id;
                snap->time_ident_id = eng->time_ident_id;
                snap->base_file_ident_id = eng->base_file_ident_id;
                snap->has_macros = eng->has_macros;
                snap->has_defines = eng->has_defines;

                memset(snap->id_ht, 0, sizeof(snap->id_ht));
                for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
                {
                    const uint8_t* const p = wf_ident_ptr(eng, id);
                    const uint32_t len = (uint32_t)eng->ident_str_len[id];
                    const uint32_t hlo = len <= 24u ? wf_hash_24_u32(p, len) : wf_hash_long(p, len);
                    uint32_t slot = hlo & 2047u;
                    while (snap->id_ht[slot] != 0u)
                    {
                        slot = (slot + 1u) & 2047u;
                    }
                    snap->id_ht[slot] = (uint16_t)id;
                }

                memcpy(snap->str_pool, eng->str_pool, eng->str_pool_used);
                const uint32_t nid = eng->ident_count + 1u;
                memcpy(snap->ident_str_off, eng->ident_str_off, (size_t)nid * sizeof(uint32_t));
                memcpy(snap->ident_str_len, eng->ident_str_len, (size_t)nid * sizeof(uint16_t));
                memcpy(snap->binds, eng->binds, (size_t)nid * sizeof(WfBind));
                memcpy(snap->macros, eng->macros, (size_t)(eng->macro_count + 1u) * sizeof(WfMacro));
                memcpy(snap->mac_fast, eng->mac_fast, (size_t)(eng->macro_count + 1u) * sizeof(WfMacFast));
                memcpy(snap->macro_def_hash, eng->macro_def_hash, (size_t)(eng->macro_count + 1u) * sizeof(uint64_t));
                memcpy(snap->macro_ident_id, eng->macro_ident_id, (size_t)(eng->macro_count + 1u) * sizeof(uint32_t));
                memcpy(snap->macro_of_ident, eng->macro_of_ident, (size_t)nid * sizeof(uint16_t));
                memcpy(snap->mac_fast_id, eng->mac_fast_id, (size_t)nid * sizeof(WfMacFast));
                const size_t bw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
                memcpy(snap->is_macro_bits, eng->is_macro_bits, bw);
                memcpy(snap->is_defined_bits, eng->is_defined_bits, bw);
                memcpy(snap->defined_bloom, eng->defined_bloom, sizeof(snap->defined_bloom));
                if (eng->pp_tok_used > 0u)
                {
                    memcpy(snap->pp_tok_kind, eng->pp_tok_kind, eng->pp_tok_used);
                    memcpy(snap->pp_tok_len, eng->pp_tok_len, eng->pp_tok_used);
                    memcpy(snap->pp_tok_flags, eng->pp_tok_flags, eng->pp_tok_used);
                    memcpy(snap->pp_tok_data, eng->pp_tok_data, (size_t)eng->pp_tok_used * sizeof(uint32_t));
                }
                if (eng->pp_param_used > 0u)
                {
                    memcpy(snap->pp_param_ids, eng->pp_param_ids, (size_t)eng->pp_param_used * sizeof(uint32_t));
                }
                if (eng->i64_count > 0u)
                {
                    memcpy(snap->i64_pool, eng->i64_pool, (size_t)eng->i64_count * sizeof(uint64_t));
                    memcpy(snap->i64_type, eng->i64_type, (size_t)eng->i64_count * sizeof(uint32_t));
                    memcpy(snap->i64_is_ll, eng->i64_is_ll, eng->i64_count);
                }
                if (eng->f64_count > 0u)
                {
                    memcpy(snap->f64_pool, eng->f64_pool, (size_t)eng->f64_count * sizeof(uint64_t));
                    memcpy(snap->f64_kind, eng->f64_kind, eng->f64_count);
                    memcpy(snap->f64_ld_hi, eng->f64_ld_hi, (size_t)eng->f64_count * sizeof(uint16_t));
                }
                snap->struct1 = eng->structs[1];
                snap->arr1 = eng->arr_info[1];
                uint32_t nz = 0u;
                for (uint32_t bi = 0u; bi < nid; bi += 1u)
                {
                    if (eng->binds[bi] != 0u)
                    {
                        if (nz < 64u)
                        {
                            snap->nz_bind_ids[nz] = bi;
                            snap->nz_bind_vals[nz] = eng->binds[bi];
                            nz += 1u;
                        }
                        else
                        {
                            nz = 65u;
                            break;
                        }
                    }
                }
                snap->nz_bind_cnt = nz;
                eng->snap_mac_hwm = eng->macro_count;
                eng->snap_id_hwm = eng->ident_count;
                eng->snap_mac_dirty = false;
                eng->snap_dirty_id_cnt = 0u;
                eng->snap_dirty_mid_cnt = 0u;
                snap->valid = true;
            }
        }
    }
}

// Fast warm reset between compilations (zero mmap/munmap, zero page faults!).
BUSTER_WF_COLD
static void wf_engine_reset_warm(WfEngine* eng)
{
#if BUSTER_WF_OPT
    wf_opt_reset_unit_cold(eng);
#endif
    eng->warm_reset_count += 1u;
    eng->deferred_warm_reset = false;
    eng->pre_sticky_tainted = false;
    eng->pre_mat_active_sid = 0u;
    if (eng->pre_pool != NULL)
    {
        WfPreSticky* const st = &eng->pre_pool->sticky;
        if (st->undo_struct_cnt != 0u)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
        }
        if (st->undo_fn_sig_cnt != 0u)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_FN_SIGS;
        }
        if (st->undo_undef_cnt != 0u)
        {
            eng->pre_mac_dirty = true;
        }
        st->sticky_bloom_adds = 0u;
        st->undo_bind_cnt = 0u;
        st->undo_proto_cnt = 0u;
        st->undo_sym_cnt = 0u;
        st->undo_tag_cnt = 0u;
        st->undo_ty_extra_cnt = 0u;
        st->undo_asm_cnt = 0u;
        st->undo_struct_cnt = 0u;
        st->undo_fn_sig_cnt = 0u;
        st->undo_undef_cnt = 0u;
        st->post_memb_cnt = 0u;
    }
#if BUSTER_WF_CHECK_LABELS
    memset(eng->label_off, 0xff, (size_t)(eng->label_off_cap + 1u) * sizeof(uint32_t));
#endif
    eng->id_lazy_mode = 0u;
    eng->pp_baked_lazy = false;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    eng->hdr_replay_dir_idx = UINT32_MAX;
    if (eng->hdr_pool != NULL)
    {
        while (eng->hdr_pool->rec_depth > 0u)
        {
            eng->hdr_pool->rec_depth -= 1u;
            wf_hdr_rec_clear_tables_cold(&eng->hdr_pool->rec_stack[eng->hdr_pool->rec_depth]);
        }
    }
    const WfPredefSnap* const snap = eng->predef_snap;
    const bool use_snap = snap != NULL && snap->valid && snap->cfg_hash == wf_predef_cfg_hash_cold(eng);
    const bool persist_idents = eng->batch_mode && eng->batch_ident_persist && use_snap &&
                                eng->ident_count < 196608u && eng->str_pool_used < (5u << 20) &&
                                eng->t1_gen < 0x7ff0u;
    if (!persist_idents)
    {
        eng->attr_memo_gen[0] += 1u;
    }
    if (!persist_idents || eng->failed || eng->snap_arenas_ptr != snap)
    {
        eng->last_pre_ent = NULL;
        eng->pre_hwm_macro = 0u;
        eng->pre_hwm_struct = 0u;
        eng->pre_hwm_sf = 0u;
        eng->pre_hwm_fn_sig = 0u;
        eng->pre_hwm_inl = 0u;
        eng->pre_hwm_hdr = 0u;
        eng->pre_hwm_lazy_proto = 0u;
        eng->pre_mut_mask = 0u;
        eng->pre_mac_dirty = true;
        eng->pre_mac_cache_dirty = true;
        eng->pre_inl_emitted_dirty = false;
    }
    const bool snap_mac_clean = persist_idents && use_snap && eng->snap_arenas_ptr == snap &&
                                !eng->failed && !eng->snap_mac_dirty;

    const uint32_t nclear = eng->ident_count + 1u;
    const size_t bit_words = (size_t)((nclear + 63u) >> 6) * sizeof(uint64_t);

    if (persist_idents)
    {
        // M2.6a: Keep T1S/T1M/T1L/L2/str_pool persistent & read-only for macros across batch TUs!
        // Only touch T1 caches on the rare (<0.5%) unit that defined a __LINE__-using macro.
        const uint32_t old_mac_cnt = eng->macro_count;
        const bool had_dyn_override = eng->batch_has_dyn_line_override;
        eng->pp_has_line_macros = false;
        eng->batch_has_dyn_line_override = false;
        if (eng->has_macros && old_mac_cnt > 0u)
        {
            if (BUSTER_UNLIKELY(had_dyn_override))
            {
                for (uint32_t m = 1u; m <= old_mac_cnt; m += 1u)
                {
                    const uint32_t mid_id = eng->macros[m].ident_id;
                    if (mid_id == 0u || mid_id >= BUSTER_WF_MAX_IDENTS || mid_id == eng->line_ident_id)
                    {
                        continue;
                    }
                    if ((eng->macros[m].flags & BUSTER_WF_MAC_HAS_LINE) != 0u)
                    {
                        const uint8_t rk = wf_kw_kind_for_eng(eng, mid_id);
                        wf_caches_install_baked(eng, wf_ident_ptr(eng, mid_id), (uint32_t)eng->ident_str_len[mid_id], mid_id, rk);
                    }
                }
            }
            const uint32_t snap_mc = use_snap ? snap->macro_count : 0u;
            const uint32_t m_start = snap_mc + 1u;
            const bool need_imv = (eng->pp_plan_dep_used != 0u || eng->hdr_pool == NULL);
            const uint32_t keep_mac = (eng->last_pre_ent != NULL && !eng->pre_mac_dirty && !eng->pre_mac_cache_dirty &&
                                       eng->pre_hwm_macro >= snap_mc)
                                          ? eng->pre_hwm_macro
                                          : snap_mc;
            if (use_snap && need_imv)
            {
                memset(eng->ident_mac_ver, 0, (size_t)(snap->ident_count + 1u) * sizeof(uint32_t));
            }
            const uint32_t* const restrict mac_ids = eng->macro_ident_id;
            uint16_t* const restrict moi = eng->macro_of_ident;
            uint32_t* const restrict imv = eng->ident_mac_ver;
            uint64_t* const restrict imb = eng->is_macro_bits;
            uint64_t* const restrict idb = eng->is_defined_bits;
            if (old_mac_cnt >= m_start)
            {
                // Each macro has an identifier. No identifier is 0, whose entries stay 0.
                _Static_assert((BUSTER_WF_MAX_IDENTS & (BUSTER_WF_MAX_IDENTS - 1u)) == 0u, "a mask keeps an identifier in range");
                WfMacFast* const restrict mfid = eng->mac_fast_id;
                if (BUSTER_UNLIKELY(need_imv))
                {
                    for (uint32_t m = m_start; m <= old_mac_cnt; m += 1u)
                    {
                        const uint32_t mid_id = mac_ids[m] & (BUSTER_WF_MAX_IDENTS - 1u);
                        moi[mid_id] = 0u;
                        imv[mid_id] = 0u;
                        memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                    }
                }
                else
                {
                    for (uint32_t m = m_start; m <= old_mac_cnt; m += 1u)
                    {
                        const uint32_t mid_id = mac_ids[m] & (BUSTER_WF_MAX_IDENTS - 1u);
                        moi[mid_id] = 0u;
                        memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                    }
                }
            }
            memset(imb, 0, bit_words);
            if (eng->has_defines)
            {
                memset(idb, 0, bit_words);
            }
            const uint32_t mf_from = keep_mac + 1u;
            if (old_mac_cnt >= mf_from)
            {
                memset(eng->mac_fast + mf_from, 0, (size_t)(old_mac_cnt - mf_from + 1u) * sizeof(WfMacFast));
            }
            else if (!use_snap)
            {
                memset(eng->mac_fast, 0, (size_t)(old_mac_cnt + 1u) * sizeof(WfMacFast));
            }
            if (eng->pp_plan_dep_used != 0u)
            {
                const uint32_t pd_from = keep_mac > snap_mc ? (keep_mac + 1u) : 0u;
                if (old_mac_cnt >= pd_from)
                {
                    memset(eng->macro_pdep + pd_from, 0, (size_t)(old_mac_cnt - pd_from + 1u) * sizeof(uint32_t));
                }
                memset(eng->pp_plan_dep_bits, 0, bit_words);
            }
            if (eng->macro_raw_span_max != 0u)
            {
                const uint32_t rclear = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
                memset(eng->macro_raw_span, 0, (size_t)(rclear + 1u) * sizeof(uint64_t));
                eng->macro_raw_span_max = 0u;
            }
        }
        else if (eng->has_defines)
        {
            memset(eng->is_defined_bits, 0, bit_words);
        }
    }
    else
    {
        if (eng->batch_ident_epoch != 0u)
        {
            eng->batch_ident_epoch += 1u;
        }
        eng->batch_ident_persist = false;
        if (eng->t1s_dirty_count <= 2048u)
        {
            WfT1Set8* const t1s = eng->t1s_sets;
            const uint32_t nd = eng->t1s_dirty_count;
            for (uint32_t i = 0u; i < nd; i += 1u)
            {
                memset(t1s + eng->t1s_dirty_sets[i], 0, sizeof(WfT1Set8));
            }
        }
        else
        {
            memset(eng->t1s_sets, 0, ((size_t)1u << eng->t1s_shift) * sizeof(WfT1Set8));
        }
        eng->t1s_dirty_count = 0u;
        eng->t1s_used = 0u;


        eng->t1_gen += 1u;
        eng->t1_used = 0u;
        if (BUSTER_UNLIKELY(eng->t1_gen >= 0x8000u))
        {
            memset(eng->t1_sets, 0, ((size_t)1u << eng->t1_shift) * sizeof(WfT1Set));
            memset(eng->t1_long, 0, (size_t)(eng->t1l_mask + 1u) * sizeof(WfT1LongEntry));
            eng->t1_gen = 1u;
        }
        if (eng->l2_dirty_count <= 4096u)
        {
            WfL2Set* const l2 = eng->l2_idents;
            const uint32_t nd = eng->l2_dirty_count;
            for (uint32_t i = 0u; i < nd; i += 1u)
            {
                memset(l2 + eng->l2_dirty_sets[i], 0, sizeof(WfL2Set));
            }
        }
        else
        {
            memset(eng->l2_idents, 0, (size_t)(eng->l2_mask + 1u) * sizeof(WfL2Set));
        }
        eng->l2_dirty_count = 0u;
        eng->l2_used = 0u;
        if (eng->has_macros)
        {
            memset(eng->is_macro_bits, 0, bit_words);
            memset(eng->macro_of_ident, 0, (size_t)nclear * sizeof(uint16_t));
            if (eng->pp_plan_dep_used != 0u || eng->hdr_pool == NULL)
            {
                memset(eng->ident_mac_ver, 0, (size_t)nclear * sizeof(uint32_t));
            }
            memset(eng->mac_fast, 0, (size_t)(eng->macro_count + 1u) * sizeof(WfMacFast));
            memset(eng->mac_fast_id, 0, (size_t)nclear * sizeof(WfMacFast));
            memset(eng->macro_pdep, 0, (size_t)(eng->macro_count + 1u) * sizeof(uint32_t));
            if (eng->macro_raw_span_max != 0u)
            {
                const uint32_t rclear = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
                memset(eng->macro_raw_span, 0, (size_t)(rclear + 1u) * sizeof(uint64_t));
                eng->macro_raw_span_max = 0u;
            }
            if (eng->pp_plan_dep_used != 0u)
            {
                memset(eng->pp_plan_dep_bits, 0, bit_words);
            }
        }
        if (eng->has_defines)
        {
            memset(eng->is_defined_bits, 0, bit_words);
            if (!use_snap)
            {
                memset(eng->defined_bloom, 0, sizeof(eng->defined_bloom));
            }
        }
    }
    if (eng->struct_field_count != 0u || eng->memb_dirty_count != 0u)
    {
        WfMemberCache* const ml1 = eng->member_l1;
        uint64_t* const md = eng->member_l1_dirty;
        const __m512i vz = _mm512_setzero_si512();
        for (uint32_t w = 0u; w < (BUSTER_WF_MEMB_L1_SIZE / 64u); w += 8u)
        {
            const __m512i vw = _mm512_loadu_si512((const void*)(md + w));
            uint32_t nz = (uint32_t)_mm512_test_epi64_mask(vw, vw);
            if (BUSTER_UNLIKELY(nz != 0u))
            {
                uint64_t tmp[8] __attribute__((aligned(64)));
                _mm512_store_si512((void*)tmp, vw);
                _mm512_storeu_si512((void*)(md + w), vz);
                while (nz != 0u)
                {
                    const uint32_t j = (uint32_t)__builtin_ctz(nz);
                    nz &= nz - 1u;
                    uint64_t bits = tmp[j];
                    const uint32_t base = (w + j) << 6;
                    while (bits != 0u)
                    {
                        ml1[base + (uint32_t)__builtin_ctzll(bits)].full_key = 0u;
                        bits &= bits - 1u;
                    }
                }
            }
        }
        if (eng->memb_dirty_count <= 2048u)
        {
            WfMemberSet* const ms = eng->members;
            const uint32_t nm = eng->memb_dirty_count;
            for (uint32_t i = 0u; i < nm; i += 1u)
            {
                memset(ms + eng->memb_dirty_sets[i], 0, sizeof(WfMemberSet));
            }
        }
        else
        {
            memset(eng->members, 0, (size_t)(eng->memb_mask + 1u) * sizeof(WfMemberSet));
        }
        eng->memb_dirty_count = 0u;
        eng->memb_used = 0u;
    }
    if (!eng->failed && eng->bind_dirty_count <= 4096u)
    {
        WfBind* const restrict bs = eng->binds;
        const uint32_t nb = eng->bind_dirty_count;
        const uint32_t* const restrict bids = eng->bind_dirty_ids;
        for (uint32_t i = 0u; i < nb; i += 1u)
        {
            bs[bids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->binds, 0, (size_t)nclear * sizeof(WfBind));
    }
    eng->bind_dirty_count = 0u;
    if (eng->sym_dirty_count <= 2048u)
    {
        uint32_t* const restrict isi = eng->ident_sym_idx;
        const uint32_t* const restrict sids = eng->sym_dirty_ids;
        const uint32_t ns = eng->sym_dirty_count;
        for (uint32_t i = 0u; i < ns; i += 1u)
        {
            isi[sids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->ident_sym_idx, 0, (size_t)nclear * sizeof(uint32_t));
    }
    eng->sym_dirty_count = 0u;
    if (eng->has_asm_renames)
    {
        if (!eng->failed && eng->asm_dirty_count <= 1024u)
        {
            uint32_t* const restrict iao = eng->ident_asm_off;
            const uint32_t na = eng->asm_dirty_count;
            const uint32_t* const restrict aids = eng->asm_dirty_ids;
            for (uint32_t i = 0u; i < na; i += 1u)
            {
                iao[aids[i]] = 0u;
            }
        }
        else
        {
            memset(eng->ident_asm_off, 0, (size_t)nclear * sizeof(uint32_t));
        }
        eng->has_asm_renames = false;
        eng->asm_str_top = (8u << 20) - 64u;
    }
    eng->asm_dirty_count = 0u;
    if (!eng->failed && eng->ty_extra_dirty_count <= 4096u)
    {
        uint16_t* const restrict te = eng->ident_ty_extra;
        const uint32_t nte = eng->ty_extra_dirty_count;
        const uint32_t* const restrict tids = eng->ty_extra_dirty_ids;
        for (uint32_t i = 0u; i < nte; i += 1u)
        {
            te[tids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->ident_ty_extra, 0, (size_t)nclear * sizeof(uint16_t));
    }
    eng->ty_extra_dirty_count = 0u;
    if (eng->tag_dirty_count <= 1024u)
    {
        uint32_t* const restrict tsi = eng->tag_struct_id;
        const uint32_t* const restrict tids = eng->tag_dirty_ids;
        const uint32_t nt = eng->tag_dirty_count;
        for (uint32_t i = 0u; i < nt; i += 1u)
        {
            tsi[tids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->tag_struct_id, 0, (size_t)nclear * sizeof(uint32_t));
    }
    eng->tag_dirty_count = 0u;

    wf_type_rows_drop(eng, 0u);
    eng->stand_in_count = 0u;
    eng->ptr_assign_cold = BUSTER_WF_TY_ARRAY;
    eng->late_clock = 0u;
    eng->tags_known = 0u;
    eng->late_proto = 0u;
    eng->link_log_count = 0u;
    eng->redeclared_count = 0u;
    eng->const_lit_count = 0u;
    eng->const_object_count = 0u;
    eng->const_not_null_count = 0u;
    eng->const_leaf_count = 0u;
    eng->init_keeps_notes = false;
    eng->const_image_open = false;
    eng->const_resolving = false;
    wf_const_locals_drop(eng);
    eng->struct_field_count = 0u;
    eng->fn_sig_count = 0u;
    eng->fn_sig_ext_used = 0u;
    eng->pp_if_depth = 0u;
    eng->mop_count = 0u;
    eng->flush_gen = 0u;
    eng->expr_stk_top = 0u;
    eng->expr_waits = 0u;
    eng->expr_cast_top = 0u;
    eng->expr_outer_live = 0u;
    eng->expr_ol_top = 0u;
    eng->call_leaf_top = 0u;
    eng->expr_cond_false_lbl = 0u;
    eng->qfn_count = 0u;
    eng->qfn_pused = 0u;
    eng->label_count = 0u;
    eng->patch_count = 0u;
    eng->fn_fixup_count = 0u;
    eng->label_data_fixup_count = 0u;
    eng->sym_alias_count = 0u;
    eng->decl_is_weak = false;
    eng->decl_is_inline = false;
    eng->decl_is_gnu_inline = false;
    eng->decl_keep_fn = false;
    eng->keep_fn_count = 0u;
    eng->emitting_deferred = false;
    wf_reset_dead_code(eng);
    eng->decl_vec_size = 0u;
    eng->decl_attr_align = 0u;
    eng->decl_req_align = 0u;
    eng->decl_alias_target_id = 0u;
    eng->inl_def_count = 0u;
    wf_reset_decl_link_attrs(eng);
    eng->attr_weak_count = 0u;
    eng->init_fn_count = 0u;
    eng->sec_obj_count = 0u;
    eng->fn_align_count = 0u;
    eng->cleanup_count = 0u;
    eng->push_bytes = 0u;
    eng->stmt_expr = NULL;
    eng->cleanup_save_slot = 0;
    eng->cleanup_fn_active = false;
    eng->cleanup_base = 0u;
    eng->vm_eval = false;
    eng->vm_effects = false;
    eng->vm_params = false;
    eng->inl_param_used = 0u;
    eng->inl_tok_used = 0u;
    eng->inl_data_used = 0u;
    eng->in_tile_lazy = false;
    eng->has_in_tile_lazy = false;
    eng->multi_tile = false;
    eng->inl_has_nonstatic = false;
    eng->inl_has_c99 = false;
    eng->fn_defined_again = false;
    eng->has_half_float_typedef = false;
    eng->vec_type_count = 0u;
    eng->pragma_pack = 0u;
    eng->pragma_pack_sp = 0u;
    eng->pragma_visibility = STV_DEFAULT;
    eng->pragma_visibility_sp = 0u;
    eng->pragma_fenv_access = 0u;
    eng->undo_count = 0u;
    eng->tag_undo_count = 0u;
    eng->list_names_kept = 0u;
    eng->list_scope = 0u;
    eng->list_name_count = 0u;
    eng->local_scope_depth = 0u;
    eng->cur_fn_name_id = 0u;
    eng->cur_fn_name_sym = 0u;
    eng->cur_fn_name_ty = 0u;
    eng->enum_const_count = 0u;
    if (eng->rodata_used != 0u)
    {
        memset(eng->rodata, 0, eng->rodata_used);
    }
    if (eng->data_used != 0u)
    {
        memset(eng->data_sec, 0, eng->data_used);
    }
    if (eng->tdata_used != 0u)
    {
        memset(eng->tdata, 0, eng->tdata_used);
    }
    eng->text_used = 0u;
    eng->rodata_used = 0u;
    wf_ro_str_reset(eng);
    eng->data_used = 0u;
    eng->bss_used = 0u;
    eng->tdata_used = 0u;
    eng->tbss_used = 0u;
    eng->text_align = 0u;
    eng->rodata_align = 0u;
    eng->data_align = 0u;
    eng->bss_align = 0u;
    eng->tdata_align = 0u;
    eng->tbss_align = 0u;
    eng->realign_fn_count = 0u;
    eng->eh_event_count = 0u;
    eng->eh_pending_count = 0u;
    eng->fn_local_align = 0u;
    eng->decl_is_tls = false;
    eng->stream_init.active = false;
    eng->sym_count = 1u;
    eng->local_sym_count = 0u;
    eng->reloc_count = 0u;
    eng->outside_fns = 0u;
    eng->outside_fns_seen = 0u;
    eng->null_tests = 0u;
    eng->raw_reloc_count = 0u;
    eng->late_object_count = 0u;
    eng->bss_has_gaps = false;
    eng->tls_reloc_count = 0u;
    eng->data_reloc_count = 0u;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_looks = 0u;
    eng->data_reloc_max_off = 0u;
    eng->data_reloc_from = 0u;
    eng->init_other.reloc_count = 0u;
    eng->init_other.reloc_max_off = 0u;
    wf_init_note_rewind(eng, 0u);
    eng->init_rep_count = 0u;
    eng->init_note_from = 0u;
    eng->elf_out_size = 0u;
    if (eng->elf_map != NULL || eng->elf_map_fd >= 0)
    {
        wf_elf_map_abort_cold(eng, false);
    }
    eng->lex_pos = 0u;
    eng->raw_bytes_count = 0u;
    eng->raw_byte_buf_used = 0u;
    eng->lex_in_raw_init = false;
    eng->lex_raw_need_comma = false;
    if (eng->lazy_proto_count != 0u)
    {
        uint16_t* const restrict fpi = eng->fn_proto_idx;
        const WfLazyProto* const restrict lps = eng->lazy_protos;
        const uint32_t lpc = eng->lazy_proto_count;
        for (uint32_t i = 1u; i <= lpc; i += 1u)
        {
            fpi[lps[i].name_id] = 0u;
        }
        eng->lazy_proto_count = 0u;
    }
    if (eng->arr_count > 1u)
    {
        uint16_t* const restrict aht = eng->arr_ht;
        const uint16_t* const restrict aslots = eng->arr_ht_slots;
        const uint32_t ac = eng->arr_count;
        for (uint32_t i = 2u; i <= ac; i += 1u)
        {
            aht[aslots[i] % BUSTER_WF_ARRAY_SLOTS] = 0u;
        }
    }
    eng->lazy_tok_used = 0u;
    eng->lazy_tile_used = 0u;
    eng->always_inline_unit += 1u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->failed = false;
    eng->fail_stays = false;
    eng->fail_reason = NULL;
    eng->saw_stray = false;
    eng->lex_hash_pos = 0u;
    memset(&eng->stats, 0, sizeof(eng->stats));

    eng->pp_hs_used = 0u;
    eng->pp_macro_sp = 0u;
    eng->pp_counter = 0u;
    eng->inc_depth = 0u;
    wf_hdr_ht_clear(eng);
    eng->hdr_cache_count = 0u;
    eng->dep_extra_count = 0u;
    eng->dep_seen_epoch += 1u;
    {
        const uint32_t vc = eng->vfs_count < 1024u ? eng->vfs_count : 1024u;
        const size_t vfs_bw = (size_t)((vc + 63u) >> 6) * sizeof(uint64_t);
        if (vfs_bw != 0u)
        {
            memset(eng->hdr_vfs_seen, 0, vfs_bw);
            memset(eng->hdr_vfs_po, 0, vfs_bw);
        }
    }
    eng->cond_ran_mask = 0u;
    eng->cond_active_cidx = 255u;
    eng->cond_active_inc_depth = 0u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->pp_has_line_macros = false;
    eng->tile->dyn_line_count = 0u;
    eng->lex_stopped_at_dir = false;
    eng->pp_if_counter_stop = false;
    eng->pp_elif_resume = false;
    const uint32_t src_start = wf_source_bom_len(eng->src_arena, eng->src_len);
    eng->cur_src_start = src_start;
    eng->cur_src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].src_start = src_start;
    eng->inc_stack[0].src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].saved_pos = src_start;
    eng->inc_stack[0].line_off = src_start;
    eng->inc_stack[0].line_num = 1;
    eng->inc_stack[0].virt_file_off = eng->inc_stack[0].file_path_off;
    eng->inc_stack[0].virt_file_len = eng->inc_stack[0].file_path_len;
    eng->inc_stack[0].quoted_file_len = 0u;
    {
        const uint32_t base_keep = eng->src_mapped_len != 0u ? (uint32_t)(eng->src_mapped_len + 4096u) : 4096u;
        const uint32_t path_keep = eng->inc_stack[0].file_path_off + eng->inc_stack[0].file_path_len + 16u;
        eng->src_arena_used = path_keep > base_keep ? path_keep : base_keep;
    }
    eng->src = eng->src_arena;

    if (use_snap)
    {
        const uint32_t nid = snap->ident_count + 1u;
        const size_t sbw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
        if (!persist_idents)
        {
            eng->id_lazy_mode = 2u;
            memcpy(eng->str_pool, snap->str_pool, snap->str_pool_used);
            memcpy(eng->ident_str_off, snap->ident_str_off, (size_t)nid * sizeof(uint32_t));
            memcpy(eng->ident_str_len, snap->ident_str_len, (size_t)nid * sizeof(uint16_t));
            eng->ident_count = snap->ident_count;
            eng->str_pool_used = snap->str_pool_used;
        }
        if (persist_idents && snap->nz_bind_cnt <= 64u)
        {
            WfBind* const restrict bs = eng->binds;
            const uint32_t nz = snap->nz_bind_cnt;
            for (uint32_t i = 0u; i < nz; i += 1u)
            {
                bs[snap->nz_bind_ids[i]] = snap->nz_bind_vals[i];
            }
        }
        else
        {
            memcpy(eng->binds, snap->binds, (size_t)nid * sizeof(WfBind));
        }
        if (!snap_mac_clean)
        {
            memcpy(eng->macros, snap->macros, (size_t)(snap->macro_count + 1u) * sizeof(WfMacro));
            memcpy(eng->mac_fast, snap->mac_fast, (size_t)(snap->macro_count + 1u) * sizeof(WfMacFast));
            memcpy(eng->macro_def_hash, snap->macro_def_hash, (size_t)(snap->macro_count + 1u) * sizeof(uint64_t));
            memcpy(eng->macro_of_ident, snap->macro_of_ident, (size_t)nid * sizeof(uint16_t));
            memcpy(eng->mac_fast_id, snap->mac_fast_id, (size_t)nid * sizeof(WfMacFast));
            memcpy(eng->is_macro_bits, snap->is_macro_bits, sbw);
            memcpy(eng->is_defined_bits, snap->is_defined_bits, sbw);
        }
        else
        {
            const uint32_t ndm = eng->snap_dirty_mid_cnt;
            for (uint32_t i = 0u; i < ndm; i += 1u)
            {
                const uint32_t m = eng->snap_dirty_mids[i];
                eng->macros[m] = snap->macros[m];
                eng->mac_fast[m] = snap->mac_fast[m];
                eng->macro_def_hash[m] = snap->macro_def_hash[m];
                const uint32_t mid_id = snap->macro_ident_id[m];
                if (mid_id != 0u && mid_id < nid)
                {
                    eng->mac_fast_id[mid_id] = snap->mac_fast_id[mid_id];
                }
            }
            const uint32_t ndi = eng->snap_dirty_id_cnt;
            for (uint32_t i = 0u; i < ndi; i += 1u)
            {
                const uint32_t id = eng->snap_dirty_ids[i];
                eng->macro_of_ident[id] = snap->macro_of_ident[id];
                eng->mac_fast_id[id] = snap->mac_fast_id[id];
            }
            memcpy(eng->is_macro_bits, snap->is_macro_bits, sbw);
            memcpy(eng->is_defined_bits, snap->is_defined_bits, sbw);
        }
        memcpy(eng->defined_bloom, snap->defined_bloom, sizeof(snap->defined_bloom));
        if (eng->snap_arenas_ptr != snap)
        {
            memcpy(eng->macro_ident_id, snap->macro_ident_id, (size_t)(snap->macro_count + 1u) * sizeof(uint32_t));
            if (snap->pp_tok_used > 0u)
            {
                memcpy(eng->pp_tok_kind, snap->pp_tok_kind, snap->pp_tok_used);
                memcpy(eng->pp_tok_len, snap->pp_tok_len, snap->pp_tok_used);
                memcpy(eng->pp_tok_flags, snap->pp_tok_flags, snap->pp_tok_used);
                memcpy(eng->pp_tok_data, snap->pp_tok_data, (size_t)snap->pp_tok_used * sizeof(uint32_t));
            }
            if (snap->pp_param_used > 0u)
            {
                memcpy(eng->pp_param_ids, snap->pp_param_ids, (size_t)snap->pp_param_used * sizeof(uint32_t));
            }
            if (snap->i64_count > 0u)
            {
                memcpy(eng->i64_pool, snap->i64_pool, (size_t)snap->i64_count * sizeof(uint64_t));
                memcpy(eng->i64_type, snap->i64_type, (size_t)snap->i64_count * sizeof(uint32_t));
                memcpy(eng->i64_is_ll, snap->i64_is_ll, snap->i64_count);
            }
            if (snap->f64_count > 0u)
            {
                memcpy(eng->f64_pool, snap->f64_pool, (size_t)snap->f64_count * sizeof(uint64_t));
                memcpy(eng->f64_kind, snap->f64_kind, snap->f64_count);
                memcpy(eng->f64_ld_hi, snap->f64_ld_hi, (size_t)snap->f64_count * sizeof(uint16_t));
            }
            eng->snap_arenas_ptr = snap;
        }
        eng->snap_mac_hwm = snap->macro_count;
        eng->snap_id_hwm = snap->ident_count;
        eng->snap_mac_dirty = false;
        eng->snap_dirty_id_cnt = 0u;
        eng->snap_dirty_mid_cnt = 0u;
        eng->macro_count = snap->macro_count;
        eng->pp_tok_used = snap->pp_tok_used;
        eng->pp_param_used = snap->pp_param_used;
        eng->i64_count = snap->i64_count;
        eng->f64_count = snap->f64_count;
        eng->pp_macro_gen = snap->pp_macro_gen;
        if (!persist_idents)
        {
            eng->main_ident_id = snap->main_ident_id;
        }
        eng->va_list_type = snap->va_list_type;
        eng->va_args_ident_id = snap->va_args_ident_id;
        eng->defined_ident_id = snap->defined_ident_id;
        eng->has_builtin_id = snap->has_builtin_id;
        eng->has_attribute_id = snap->has_attribute_id;
        eng->has_feature_id = snap->has_feature_id;
        eng->has_extension_id = snap->has_extension_id;
        eng->has_include_id = snap->has_include_id;
        eng->has_include_next_id = snap->has_include_next_id;
        eng->line_ident_id = snap->line_ident_id;
        eng->file_ident_id = snap->file_ident_id;
        eng->counter_ident_id = snap->counter_ident_id;
        eng->date_ident_id = snap->date_ident_id;
        eng->time_ident_id = snap->time_ident_id;
        eng->base_file_ident_id = snap->base_file_ident_id;
        eng->has_macros = snap->has_macros;
        eng->has_defines = snap->has_defines;
        eng->struct_count = 1u;
        eng->arr_count = 1u;
        eng->structs[1] = snap->struct1;
        eng->arr_info[1] = snap->arr1;
        eng->pp_base_seeded = true;
        eng->pp_predefs_seeded = true;
    }
    else
    {
        eng->snap_arenas_ptr = NULL;
        eng->snap_mac_hwm = 0u;
        eng->snap_id_hwm = 0u;
        eng->snap_mac_dirty = true;
        eng->snap_dirty_id_cnt = 0u;
        eng->snap_dirty_mid_cnt = 0u;
        eng->ident_count = 0u;
        eng->struct_count = 0u;
        eng->arr_count = 0u;
        eng->i64_count = 0u;
        eng->f64_count = 0u;
        eng->macro_count = 0u;
        eng->has_macros = false;
        eng->has_defines = false;
        eng->str_pool[0] = 0;
        eng->str_pool_used = 1u;
        eng->main_ident_id = 0u;
        eng->pp_tok_used = 0u;
        eng->pp_param_used = 0u;
        eng->pp_macro_gen = 1u;
        eng->pp_base_seeded = false;
        eng->pp_predefs_seeded = false;
        eng->line_ident_id = 0u;
        eng->file_ident_id = 0u;
        eng->counter_ident_id = 0u;
        eng->date_ident_id = 0u;
        eng->time_ident_id = 0u;
        eng->base_file_ident_id = 0u;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
        wf_restore_baked_base_cold(eng);
#else
        wf_seed_keywords(eng);
#endif
    }
    eng->pp_flat_dep_used = 0u;
    eng->pp_plan_dep_used = 0u;
    eng->pp_tmpl_used = 1u;
    eng->pp_bc_used = 0u;
    eng->pp_dep_capture_cnt = 0u;
    eng->pp_dep_capture_on = 0u;
    eng->tile->kind = eng->tile->kind_buf0;
    eng->tile->tok_len = eng->tile->tok_len_buf0;
    eng->tile->data = eng->tile->data_buf0;
    eng->tile->alt_kind = eng->tile->buf1_kind;
    eng->tile->alt_data = eng->tile->buf1_data;
#if BUSTER_WF_DBG
    eng->tile->pos = eng->tile->buf0_pos;
    eng->tile->alt_pos = eng->tile->buf1_pos;
#endif
}

static void wf_unmap_source(WfEngine* eng)
{
    if (eng->src_mapped_len != 0u && eng->src_arena != NULL)
    {
        (void)mmap(eng->src_arena, eng->src_mapped_len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
        // A new mapping does not keep the arena's MADV_NOHUGEPAGE: without it the next unit's first 64 KiB read
        // faults a 2 MiB page, cleared by the kernel, which a mapped source replaces at once (#5709).
        (void)madvise(eng->src_arena, eng->src_mapped_len, MADV_NOHUGEPAGE);
        eng->src_mapped_len = 0u;
    }
    eng->src = eng->src_arena;
}

#ifndef BUSTER_WF_USE_MMAP
#define BUSTER_WF_USE_MMAP 3
#endif
#ifndef BUSTER_WF_SRC_TOUCH_STRIDE
#define BUSTER_WF_SRC_TOUCH_STRIDE 65536u
#endif

static inline bool wf_path_is_special_input(const char* path)
{
    bool special = (path == NULL) || (path[0] == '-' && path[1] == '\0');
    if (!special && path[0] == '/')
    {
        const char c1 = path[1];
        if (c1 == 'd')
        {
            special = (path[2] == 'e' && path[3] == 'v' && path[4] == '/' &&
                       !(path[5] == 's' && path[6] == 'h' && path[7] == 'm' && path[8] == '/'));
        }
        else if (c1 == 'p')
        {
            special = (path[2] == 'r' && path[3] == 'o' && path[4] == 'c' && path[5] == '/');
        }
        else if (c1 == 's')
        {
            special = (path[2] == 'y' && path[3] == 's' && path[4] == '/');
        }
    }
    return special;
}

BUSTER_WF_COLD
static void wf_init_src_frame_0(WfEngine* eng, const char* path, uint64_t sz)
{
#if BUSTER_WF_CXX
    uint32_t start = wf_source_bom_len(eng->src_arena, sz);
    uint32_t length = (uint32_t)sz - start;
    cxx_normalise(eng, &start, &length);
    sz = (uint64_t)start + length;
#else
    const uint32_t start = wf_source_bom_len(eng->src_arena, sz);
    if (BUSTER_UNLIKELY(eng->pp_strict_ansi && !eng->in_text_done))
    {
        const uint64_t length = (uint64_t)start + wf_replace_trigraphs_cold(eng, eng->src_arena + start, (uint32_t)sz - start);
        if (length != sz)
        {
            // The file's own size no longer tells it from an output (wf_may_write_over).
            eng->in_doubt |= BUSTER_WF_IN_DOUBT;
            eng->src_len = length;
            sz = length;
        }
    }
#endif
    eng->cur_src_start = start;
    eng->cur_src_end = (uint32_t)sz;
    eng->inc_depth = 0u;
    const uint32_t plen = (uint32_t)strlen(path);
    const uint32_t poff = wf_src_arena_copy_str_cold(eng, (const uint8_t*)path, plen);
    WfIncFrame* const f0 = &eng->inc_stack[0];
    memset(f0, 0, sizeof(*f0));
    f0->src_start = start;
    f0->src_end = (uint32_t)sz;
    f0->saved_pos = start;
    f0->line_off = start;
    f0->line_num = 1;
    f0->dir_idx = UINT32_MAX;
    f0->file_path_off = poff;
    f0->file_path_len = plen;
    f0->virt_file_off = poff;
    f0->virt_file_len = plen;
    f0->if_depth_base = 0u;
    f0->hdr_idx = -1;
    eng->in_file = path;
}

// The bytes of the input FD from OFFSET on, up to CAP: how many there are, or an error. Fewer than CAP mean that it ends there,
// which a read that gives nothing has said: a short one alone doesn't, in a file system that answers in pieces. A pipe, a socket
// or a terminal has no offsets. It gives -ESPIPE and keeps what is in it, for wf_read_fd_until_eof_cold (#6517).
static inline long wf_read_input_at(int fd, uint8_t* dst, uint64_t cap, uint64_t offset)
{
    uint64_t got = 0u;
    long r = 1;
    while (r != 0 && got < cap)
    {
        uint64_t want = cap - got;
#if BUSTER_WF_ENABLE_TRACE
        want = wf_test_short_read != 0u && want > wf_test_short_read ? wf_test_short_read : want;
#endif
        r = wf_sys_pread_raw(fd, dst + got, (size_t)want, (off_t)(offset + got));
        if (r > 0)
        {
            got += (uint64_t)r;
        }
        else if (r != 0 && r != -EINTR)
        {
            break;
        }
    }
    return r < 0 ? r : (long)got;
}

// Reads the input FD, which has no size to go by, to its end.
BUSTER_WF_COLD
static bool wf_read_stream_into_slab_cold(WfEngine* eng, const char* path, int fd)
{
    uint64_t got = 0u;
    const uint64_t cap = (uint64_t)BUSTER_WF_VFS_BASE(eng) - 8192u;
    const bool ok = wf_read_fd_until_eof_cold(fd, eng->src_arena, cap, &got);
    if (ok)
    {
        const uint64_t map_len = (got + 4095u) & ~UINT64_C(4095);
        memset(eng->src_arena + got, 0, BUSTER_WF_SRC_PAD);
        eng->src = eng->src_arena;
        eng->src_len = got;
        eng->src_mapped_len = 0u;
        eng->src_arena_used = (uint32_t)(map_len + 4096u);
        eng->in_stream = true;
        wf_init_src_frame_0(eng, path, got);
    }
    return ok;
}

// SZ is UINT64_MAX for an input that isn't a regular file. PRE_BUF has a regular one's first PRE_GOT bytes.
BUSTER_WF_COLD
static bool wf_read_source_fd_into_slab_ex(
    WfEngine* eng, const char* path, int fd, uint64_t sz, const uint8_t* pre_buf, uint64_t pre_got)
{
    bool result;
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
    bool ok = false;
    if (eng->src_arena == NULL)
    {
        if (fd >= 0)
        {
            (void)close(fd);
        }
        wf_perf_pop(eng, prev_stg);
        result = false;
    }
    else
    {
        if (pre_got == 0u || pre_buf != eng->src_arena)
        {
            wf_unmap_source(eng);
        }
        if (fd >= 0)
        {
            if (sz == UINT64_MAX)
            {
                ok = wf_read_stream_into_slab_cold(eng, path, fd);
            }
            else
            {
                const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
                if (map_len + 8192u <= (uint64_t)BUSTER_WF_VFS_BASE(eng))
                {
#if BUSTER_WF_USE_MMAP != 0
                    if (sz >= 65536u && (pre_got < sz || pre_buf != eng->src_arena))
                    {
                        const int mflags = MAP_PRIVATE | MAP_FIXED
#if BUSTER_WF_USE_MMAP == 2
                                           | MAP_POPULATE
#endif
                            ;
                        void* const m = mmap(eng->src_arena, sz, PROT_READ, mflags, fd, 0);
                        if (m != MAP_FAILED)
                        {
#if BUSTER_WF_USE_MMAP == 3
                            // Map the cached file before lexing with one touch a fault-around window (64 KB by default): the
                            // fault maps the window's 16 pages under one page-table lock, where MAP_POPULATE locks once a page.
                            const volatile uint8_t* const touch = (const volatile uint8_t*)m;
                            for (uint64_t off = 0u; off < sz; off += BUSTER_WF_SRC_TOUCH_STRIDE)
                            {
                                (void)touch[off];
                            }
#endif
                            // Ensure 256 zero pad bytes past sz (kernel zeroes [sz, map_len); zero start of next page too!).
                            memset(eng->src_arena + map_len, 0, BUSTER_WF_SRC_PAD);
                            eng->src = eng->src_arena;
                            eng->src_len = sz;
                            eng->src_mapped_len = map_len;
                            eng->src_arena_used = (uint32_t)(map_len + 4096u);
                            ok = true;
                        }
                    }
                    else if (sz == 0u)
                    {
                        memset(eng->src_arena, 0, BUSTER_WF_SRC_PAD);
                        eng->src = eng->src_arena;
                        eng->src_len = 0u;
                        eng->src_mapped_len = 0u;
                        eng->src_arena_used = 4096u;
                        ok = true;
                    }
#endif
                    if (!ok)
                    {
                        uint8_t* const arena = eng->src_arena; // wf_unmap_source keeps it
                        const uint64_t got = pre_got < sz ? pre_got : sz;
                        if (pre_buf != NULL && pre_buf != arena && got > 0u)
                        {
                            memcpy(arena, pre_buf, (size_t)got);
                        }
                        ok = arena != NULL && wf_read_input_at(fd, arena + got, sz - got, got) == (long)(sz - got);
                        if (ok)
                        {
                            memset(arena + sz, 0, BUSTER_WF_SRC_PAD);
                            eng->src = arena;
                            eng->src_len = sz;
                            eng->src_mapped_len = 0u;
                            eng->src_arena_used = (uint32_t)(map_len + 4096u);
                        }
                    }
                    if (ok)
                    {
                        wf_init_src_frame_0(eng, path, sz);
                    }
                }
            }
            (void)close(fd);
        }
        if (!ok && eng->fail_reason == NULL)
        {
            eng->fail_reason = "cannot open or read source file";
        }
        wf_perf_pop(eng, prev_stg);
        result = ok;
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_read_source_fd_into_slab(WfEngine* eng, const char* path, int fd, uint64_t sz)
{
    return wf_read_source_fd_into_slab_ex(eng, path, fd, sz, NULL, 0u);
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_load_source_buf_into_slab(WfEngine* eng, const char* path, const uint8_t* buf, uint64_t sz)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
    bool ok = false;
    if (eng->src_arena != NULL)
    {
        wf_unmap_source(eng);
        const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
        if (map_len + 8192u <= (uint64_t)BUSTER_WF_VFS_BASE(eng))
        {
            // On 4 KiB pages the copy faults on each: two pages or more are mapped in one call first, as the header
            // arena is (wf_vfs_arena_alloc_cold).
            if (eng->vfs_populate && sz >= 8192u)
            {
                (void)madvise(eng->src_arena, (size_t)map_len, BUSTER_WF_MADV_POPULATE_WRITE);
            }
            if (sz > 0u)
            {
                memcpy(eng->src_arena, buf, (size_t)sz);
            }
            memset(eng->src_arena + sz, 0, BUSTER_WF_SRC_PAD);
            eng->src = eng->src_arena;
            eng->src_len = sz;
            eng->src_mapped_len = 0u;
            eng->src_arena_used = (uint32_t)(map_len + 4096u);
            wf_init_src_frame_0(eng, path, sz);
            ok = true;
        }
    }
    wf_perf_pop(eng, prev_stg);
    return ok;
}

BUSTER_WF_COLD_END BUSTER_MAYBE_UNUSED
static bool wf_batch_load_source_cold(WfEngine* eng, const char* path, const uint8_t* buf, uint64_t sz, bool populate)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
    bool ok = false;
    if (eng->src_arena != NULL)
    {
        wf_unmap_source(eng);
        const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
        if (map_len + 8192u <= (uint64_t)BUSTER_WF_VFS_BASE(eng))
        {
            if (populate && eng->vfs_populate && sz >= 8192u)
            {
                (void)madvise(eng->src_arena, (size_t)map_len, BUSTER_WF_MADV_POPULATE_WRITE);
            }
            if (sz > 0u)
            {
                memcpy(eng->src_arena, buf, (size_t)sz);
            }
            memset(eng->src_arena + sz, 0, BUSTER_WF_SRC_PAD);
            eng->src = eng->src_arena;
            eng->src_len = sz;
            eng->src_mapped_len = 0u;
            eng->src_arena_used = (uint32_t)(map_len + 4096u);
            eng->in_text_done = true; // wf_batch_read_one_cold has replaced its trigraphs
            wf_init_src_frame_0(eng, path, sz);
            eng->in_text_done = false;
            ok = true;
        }
    }
    wf_perf_pop(eng, prev_stg);
    return ok;
}

// NAME is a symbolic link: opens what it leads to.
BUSTER_WF_COLD_END
static long wf_open_link_cold(int dir_fd, const char* name, int flags, int mode, uint8_t* link)
{
    *link |= BUSTER_WF_IN_DOUBT;
    return wf_sys_openat_raw(dir_fd, name, flags, mode);
}

// Opens NAME with FLAGS. *LINK gets BUSTER_WF_IN_DOUBT if NAME is a symbolic link, which is followed. It takes no other call to
// learn that it isn't.
static inline __attribute__((always_inline)) int wf_open_noting_link(int dir_fd, const char* name, int flags, int mode, uint8_t* link)
{
    long raw = wf_sys_openat_raw(dir_fd, name, flags | O_NOFOLLOW, mode);
    if (BUSTER_UNLIKELY(raw == -ELOOP))
    {
        raw = wf_open_link_cold(dir_fd, name, flags, mode, link);
    }
    return raw >= 0 ? (int)raw : -1;
}

// A batch's sources come directory by directory: each opens through a cached descriptor of its directory, so the
// kernel walks one path component instead of the whole path. On musl's 1,336-unit batch this is 0.5% faster and on
// c-testsuite's 1.2% (#4961). Returns that descriptor and has *NAME at the name in it, or AT_FDCWD and leaves *NAME.
static inline __attribute__((always_inline)) int wf_source_dir(WfEngine* eng, const char* path, const char** name)
{
    int dfd = -1;
    const char* const slash = strrchr(path, '/');
    if (eng->batch_mode && slash != NULL && slash != path && slash[1] != '\0' && (size_t)(slash - path) < sizeof(eng->src_dir_path[0]))
    {
        const uint32_t dlen = (uint32_t)(slash - path);
        for (uint32_t i = 0u; i < 8u && dfd < 0; i += 1u)
        {
            if (eng->src_dir_fd[i] > 0 && eng->src_dir_len[i] == dlen && memcmp(eng->src_dir_path[i], path, dlen) == 0)
            {
                dfd = eng->src_dir_fd[i];
            }
        }
        if (dfd < 0)
        {
            char dir[sizeof(eng->src_dir_path[0]) + 1u];
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd == 0)
            {
                // Descriptor 0 marks an empty slot: give it back and open the source by its path.
                (void)close(dfd);
                dfd = -1;
            }
            if (dfd > 0)
            {
                const uint32_t slot = eng->src_dir_next & 7u;
                eng->src_dir_next += 1u;
                if (eng->src_dir_fd[slot] > 0)
                {
                    (void)close(eng->src_dir_fd[slot]);
                }
                eng->src_dir_fd[slot] = dfd;
                eng->src_dir_len[slot] = (uint16_t)dlen;
                memcpy(eng->src_dir_path[slot], path, dlen);
            }
        }
        *name = dfd > 0 ? slash + 1 : *name;
    }
    return dfd > 0 ? dfd : AT_FDCWD;
}

// Opens a unit's source, and notes whether its name may be another file's.
BUSTER_WF_COLD
static int wf_open_source_cold(WfEngine* eng, const char* path)
{
    int fd = -1;
    eng->in_stream = false;
    if (BUSTER_UNLIKELY(eng->in_stream_path == path))
    {
        fd = eng->in_stream_fd;
        eng->in_stream_path = NULL;
    }
    else
    {
        const char* name = path;
        const int dfd = wf_source_dir(eng, path, &name);
        fd = wf_open_noting_link(dfd, name, O_RDONLY, 0, &eng->in_doubt);
        if (fd < 0 && dfd != AT_FDCWD)
        {
            fd = wf_open_noting_link(AT_FDCWD, path, O_RDONLY, 0, &eng->in_doubt);
        }
    }
    // One that didn't open has not shown that it is no link.
    eng->in_doubt |= fd < 0 ? BUSTER_WF_IN_DOUBT : 0u;
    return fd;
}

BUSTER_WF_COLD
static bool wf_read_source_into_slab(WfEngine* eng, const char* path)
{
    bool result = false;
    bool done = false;
    if (eng->src_arena != NULL)
    {
        const int fd = wf_open_source_cold(eng, path);
        if (fd >= 0)
        {
            if (!wf_path_is_special_input(path))
            {
                const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
                wf_unmap_source(eng);
                // #5247 Part 1: read up to 64 KiB directly without fstat; >99% of musl/Lua TUs finish in one call.
                const long raw = wf_read_input_at(fd, eng->src_arena, 65536u, 0u);
                if (raw >= 0 && raw < 65536)
                {
                    const uint64_t sz = (uint64_t)raw;
                    const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
                    memset(eng->src_arena + sz, 0, BUSTER_WF_SRC_PAD);
                    eng->src = eng->src_arena;
                    eng->src_len = sz;
                    eng->src_mapped_len = 0u;
                    eng->src_arena_used = (uint32_t)(map_len + 4096u);
                    wf_init_src_frame_0(eng, path, sz);
                    (void)close(fd);
                    wf_perf_pop(eng, prev_stg);
                    result = true;
                    done = true;
                }
                else if (raw == 65536)
                {
                    struct stat st;
                    const bool st_ok = (fstat(fd, &st) == 0);
                    wf_perf_pop(eng, prev_stg);
                    if (st_ok && S_ISREG(st.st_mode) && st.st_size >= 65536)
                    {
                        result = wf_read_source_fd_into_slab_ex(eng, path, fd, (uint64_t)st.st_size, eng->src_arena, 65536u);
                        done = true;
                    }
                    else if (st_ok)
                    {
                        const uint32_t stg2 = wf_perf_push(eng, WF_STG_READ);
                        result = wf_read_stream_into_slab_cold(eng, path, fd);
                        (void)close(fd);
                        wf_perf_pop(eng, stg2);
                        done = true;
                    }
                    else
                    {
                        (void)close(fd);
                    }
                }
                else
                {
                    result = raw == -ESPIPE && wf_read_stream_into_slab_cold(eng, path, fd);
                    done = result;
                    (void)close(fd);
                    wf_perf_pop(eng, prev_stg);
                }
            }
            else
            {
                struct stat st;
                if (fstat(fd, &st) == 0)
                {
                    if (S_ISREG(st.st_mode) && st.st_size > 0) // a file of /proc has none, whatever is in it
                    {
                        result = wf_read_source_fd_into_slab_ex(eng, path, fd, (uint64_t)st.st_size, NULL, 0u);
                        done = true;
                    }
                    else
                    {
                        const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
                        wf_unmap_source(eng);
                        result = wf_read_stream_into_slab_cold(eng, path, fd);
                        (void)close(fd);
                        wf_perf_pop(eng, prev_stg);
                        done = true;
                    }
                }
                else
                {
                    (void)close(fd);
                }
            }
        }
    }
    if (!done || !result)
    {
        if (eng->fail_reason == NULL)
        {
            eng->fail_reason = "cannot open or read source file";
        }
        result = false;
    }
    return result;
}

// Whether a name of N characters ends as those that outputs get in a run over several files, *.o and *.d: in any case, since
// a directory may not tell them apart.
static inline bool wf_is_like_output(const char* name, size_t n)
{
    const char last = n > 2u && name[n - 2u] == '.' ? (char)(name[n - 1u] | 0x20) : '\0';
    return last == 'o' || last == 'd';
}

// Notes who every input is, by a stat relative to its directory. None is opened for this before its turn: it may be a pipe
// whose writer waits for an earlier unit's object. One that can't be had, like all without memory, is asked again later.
BUSTER_WF_COLD_END
static void wf_note_inputs_cold(WfEngine* eng)
{
    const uint32_t count = eng->in_file_count;
    void* const map = mmap(NULL, ((size_t)count + 7u) / 8u * sizeof(__m512i), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    eng->in_ids = map != MAP_FAILED ? (uint64_t*)map : NULL;
    for (uint32_t i = 0u; i < count && eng->in_ids != NULL; i += 1u)
    {
        struct stat st;
        const char* name = eng->in_files[i];
        const int dfd = wf_source_dir(eng, name, &name);
        const bool known = wf_sys_call6(SYS_newfstatat, dfd, (long)name, (long)&st, 0, 0, 0) == 0;
        eng->in_ids[i] = known ? wf_file_id(&st) : 0u;
    }
}

// Reads the inputs' names: whether one is called like an output or is no ordinary path, so that it can't be told from one. A
// batch that reads its inputs ahead does this then.
BUSTER_WF_COLD_END
static void wf_read_input_names_cold(WfEngine* eng)
{
    eng->in_doubt = eng->in_doubt & (uint8_t)~BUSTER_WF_IN_NAMES_UNREAD;
    for (uint32_t i = 0u; i < eng->in_file_count; i += 1u)
    {
        const char* const path = eng->in_files[i];
        eng->in_doubt |= wf_is_like_output(path, strlen(path)) || wf_path_is_special_input(path) ? BUSTER_WF_IN_DOUBT : 0u;
    }
}

// Whether the file ST, which is at PATH, is an ELF file: an object of an earlier run then, and no source, which can't begin with
// those bytes. It is opened again, since outputs are opened to write. A depfile's bytes are text and prove nothing.
BUSTER_WF_COLD_END
static bool wf_is_elf_file_cold(const char* path, const struct stat* st)
{
    static const uint8_t elf[8] = { 0x7f, 'E', 'L', 'F', 2u, 1u, 1u, 0u };
    uint8_t old[8];
    const long fd = wf_sys_openat_raw(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
    bool result = false;
    if (fd >= 0)
    {
        struct stat other;
        const bool same = fstat((int)fd, &other) == 0 && other.st_dev == st->st_dev && other.st_ino == st->st_ino;
        result = same && wf_read_input_at((int)fd, old, sizeof(old), 0u) == (long)sizeof(old) && memcmp(old, elf, sizeof(old)) == 0;
        (void)close((int)fd);
    }
    return result;
}

// wf_may_write_over's answer when it isn't plain. ST is NULL if fstat failed.
BUSTER_WF_COLD_END
static bool wf_ask_inputs_cold(WfEngine* eng, const struct stat* st, bool link, const WfOutput* output, const char* is_input, const char* may_be_input)
{
    WfSameFile result = WF_FILE_UNKNOWN;
    if (st != NULL)
    {
        result = WF_FILE_OTHER;
        if (S_ISREG(st->st_mode))
        {
            if ((eng->in_doubt & BUSTER_WF_IN_NAMES_UNREAD) != 0u)
            {
                wf_read_input_names_cold(eng);
            }
            const bool doubt = (eng->in_doubt & BUSTER_WF_IN_DOUBT) != 0u;
            bool later = (eng->in_doubt & BUSTER_WF_IN_LINKS_UNKNOWN) != 0u && (uint64_t)st->st_size != output->size;
            if (later && eng->in_ids == NULL && eng->in_looks < BUSTER_WF_IN_LOOKS)
            {
                // To look at one file is cheaper than to ask all inputs, unless many files have another length now.
                eng->in_looks += 1u;
                later = !wf_is_elf_file_cold(output->path, st);
            }
            const bool others = eng->in_file_count > 1u && (doubt || later || link || st->st_nlink > 1u);
            const bool own = eng->in_file != NULL && (doubt || (uint64_t)st->st_size == eng->src_len);
            result = own ? wf_is_file_cold(eng->in_file, st) : result;
            if (others && result == WF_FILE_OTHER)
            {
                if (eng->in_ids == NULL)
                {
                    wf_note_inputs_cold(eng);
                }
                result = wf_is_input_cold(eng, st);
            }
        }
    }
    if (result != WF_FILE_OTHER)
    {
        eng->fail_reason = result == WF_FILE_SAME ? is_input : may_be_input;
    }
    return result == WF_FILE_OTHER;
}

// Whether an output may be written over the existing file FD, which then doesn't take the place of a file to compile. LINK says
// that the output's own name is a symbolic link. Gives the file's status in ST, and the reason if it may not.
//
// What is known already rules nearly all out. The unit's own source has the size that was read. Another unit's source has this
// file's one name only if it is called like an output, or its name or the output's is a link; in_doubt has the first two, for
// the inputs opened so far. Those are all if the batch has read them ahead (wf_batch_preread_cold). Else a later input can be a
// link to this output (#6541), and a pipe must not be opened early to find out. To ask them all takes 0.27 us each on the 9700X,
// 2.4% of c-testsuite's 220 files. So that waits for a file that isn't as long as OUTPUT, what will be written, and is no
// ELF file. The output of the same source and options is as long. A source that is exactly as long as the output that
// replaces it is still lost.
static inline __attribute__((always_inline)) bool wf_may_write_over(
    WfEngine* eng, int fd, bool link, struct stat* st, const WfOutput* output, const char* is_input, const char* may_be_input)
{
    const bool known = fstat(fd, st) == 0;
    const bool plain = known && (eng->in_doubt == 0u || (eng->in_doubt == BUSTER_WF_IN_LINKS_UNKNOWN && (uint64_t)st->st_size == output->size)) && !link && st->st_nlink == 1u && (uint64_t)st->st_size != eng->src_len;
    return BUSTER_LIKELY(plain) || wf_ask_inputs_cold(eng, known ? st : NULL, link, output, is_input, may_be_input);
}

// #5247 Part 2: open .o output via cached out_dir_fd and O_CREAT|O_EXCL fast path, switching to direct O_CREAT
// after two consecutive EEXIST hits in a directory so overwrite builds pay no wasted EEXIST probes.
BUSTER_WF_COLD
static int wf_open_elf_out_cold(WfEngine* eng, const char* out_path, bool* out_is_fresh, uint8_t* out_is_link)
{
    int dir_fd = AT_FDCWD;
    const char* rel_name = out_path;
    uint8_t* eexist_cnt = &eng->out_cwd_eexist;
    const char* const slash = strrchr(out_path, '/');
    if (eng->batch_mode && slash != NULL && slash != out_path && slash[1] != '\0' && (size_t)(slash - out_path) < sizeof(eng->out_dir_path[0]))
    {
        const uint32_t dlen = (uint32_t)(slash - out_path);
        int32_t slot = -1;
        for (uint32_t i = 0u; i < 8u && slot < 0; i += 1u)
        {
            if (eng->out_dir_fd[i] > 0 && eng->out_dir_len[i] == dlen && memcmp(eng->out_dir_path[i], out_path, dlen) == 0)
            {
                slot = (int32_t)i;
            }
        }
        if (slot < 0)
        {
            char dir[sizeof(eng->out_dir_path[0]) + 1u];
            memcpy(dir, out_path, dlen);
            dir[dlen] = '\0';
            int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd == 0)
            {
                (void)close(dfd);
                dfd = -1;
            }
            if (dfd > 0)
            {
                const uint32_t s = eng->out_dir_next & 7u;
                eng->out_dir_next += 1u;
                if (eng->out_dir_fd[s] > 0)
                {
                    (void)close(eng->out_dir_fd[s]);
                }
                eng->out_dir_fd[s] = dfd;
                eng->out_dir_len[s] = (uint16_t)dlen;
                eng->out_dir_eexist[s] = 0u;
                memcpy(eng->out_dir_path[s], out_path, dlen);
                slot = (int32_t)s;
            }
        }
        if (slot >= 0)
        {
            dir_fd = eng->out_dir_fd[slot];
            rel_name = slash + 1;
            eexist_cnt = &eng->out_dir_eexist[slot];
        }
        else
        {
            eexist_cnt = NULL;
        }
    }
    const bool skip_excl = (eexist_cnt != NULL && *eexist_cnt >= 2u);
    int fd = -1;
    bool is_fresh = false;
    *out_is_link = 0u;
    if (!skip_excl)
    {
        const long raw = wf_sys_openat_raw(dir_fd, rel_name, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (raw >= 0)
        {
            fd = (int)raw;
            is_fresh = true;
            if (eexist_cnt != NULL)
            {
                *eexist_cnt = 0u;
            }
        }
        else if (raw == -EEXIST)
        {
            if (eexist_cnt != NULL && *eexist_cnt < 2u)
            {
                *eexist_cnt += 1u;
            }
            fd = wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT, 0644, out_is_link);
        }
    }
    else
    {
        fd = wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT, 0644, out_is_link);
    }
    *out_is_fresh = is_fresh;
    return fd;
}

#if BUSTER_WF_ENABLE_TRACE && !BUSTER_WF_DBG
// Test hook: write exactly LIMIT bytes across the direct spans so short-write recovery runs deterministically.
static long wf_test_short_writev_cold(int fd, const struct iovec* vec, uint32_t nvec, uint32_t limit)
{
    uint32_t left = limit;
    long total = 0;
    for (uint32_t vi = 0u; vi < nvec && left != 0u; vi += 1u)
    {
        const uint32_t len = vec[vi].iov_len < (size_t)left ? (uint32_t)vec[vi].iov_len : left;
        long w = 0;
        do
        {
            w = wf_sys_write_raw(fd, vec[vi].iov_base, (size_t)len);
        }
        while (w == -EINTR);
        if (w <= 0)
        {
            break;
        }
        total += w;
        left -= (uint32_t)w;
        if ((uint32_t)w < len)
        {
            break;
        }
    }
    return total;
}
#endif

BUSTER_WF_COLD
static bool wf_write_elf_file(WfEngine* eng, const char* out_path)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_ELF_WRITE);
    bool ok = false;
    bool done = eng->failed;
    if (!done && eng->elf_map != NULL && eng->elf_map_built && eng->elf_map_path != NULL && out_path != NULL &&
        strcmp(eng->elf_map_path, out_path) == 0)
    {
        ok = true;
        done = true;
        if (eng->elf_map_keep_alive)
        {
            if (eng->elf_map_fd >= 0)
            {
                if (close(eng->elf_map_fd) != 0)
                {
                    ok = false;
                }
                eng->elf_map_fd = -1;
            }
        }
        else
        {
            if (munmap(eng->elf_map, (size_t)eng->elf_map_cap) != 0)
            {
                ok = false;
            }
            eng->elf_map = NULL;
            if (eng->elf_map_fd >= 0)
            {
                if (close(eng->elf_map_fd) != 0)
                {
                    ok = false;
                }
                eng->elf_map_fd = -1;
            }
            eng->elf_map_path = NULL;
            eng->elf_map_cap = 0u;
            eng->elf_map_mapped_end = 0u;
            eng->elf_map_file_size = 0u;
            eng->elf_map_pop_end = 0u;
            eng->elf_map_built = false;
            eng->elf_map_keep_alive = false;
            eng->elf_map_oversized = false;
            if (eng->elf_slab_out != NULL)
            {
                eng->elf_out = eng->elf_slab_out;
                eng->text = eng->elf_slab_out + 64u;
                eng->text_cap = 24u << 20;
            }
        }
    }
    const bool is_stdout = (out_path != NULL && strcmp(out_path, "-") == 0);
    if (!done && out_path != NULL)
    {
        bool is_fresh = false;
        uint8_t is_link = 0u;
        const int fd = is_stdout ? STDOUT_FILENO : wf_open_elf_out_cold(eng, out_path, &is_fresh, &is_link);
        if (fd >= 0)
        {
            // Fresh O_EXCL files start at size 0 (zero fstat, zero ftruncate). Existing files are written over in
            // place and cut only if longer: ftruncate to a regular file's own size still walks its pages (#4961).
            bool cut = false;
            ok = true;
            if (!is_stdout && !is_fresh)
            {
                struct stat before;
                const WfOutput output = { .path = out_path, .size = eng->elf_out_size };
                ok = wf_may_write_over(eng, fd, is_link != 0u, &before, &output, "the output file is an input file", "cannot tell whether the output file is an input file");
                cut = ok && S_ISREG(before.st_mode) && (uint64_t)before.st_size > eng->elf_out_size;
            }
            const bool mapped = eng->elf_map != NULL;
            const bool direct_rodata = wf_elf_section_direct(eng, mapped, eng->rodata_used);
            const bool direct_tdata = wf_elf_section_direct(eng, mapped, eng->tdata_used);
#if BUSTER_WF_DBG
            if (ok)
            {
                const uint32_t sec_off[3] = {
                    wf_elf_rodata_offset(eng),
                    eng->elf_data_off != 0u ? eng->elf_data_off : wf_elf_data_offset(eng),
                    wf_elf_tdata_offset(eng),
                };
                const uint32_t sec_len[3] = {
                    direct_rodata ? eng->rodata_used : 0u,
                    eng->elf_data_off != 0u ? eng->data_used : 0u,
                    direct_tdata ? eng->tdata_used : 0u,
                };
                uint8_t* const sec_src[3] = { eng->rodata, eng->data_sec, eng->tdata };
#if BUSTER_WF_ENABLE_TRACE
                const uint32_t sw_lim = wf_test_short_write;
#else
                const uint32_t sw_lim = 0u;
#endif
                ok = wf_dbg_writev_all_cold(fd, eng, eng->elf_out, sec_off, sec_len, sec_src, sw_lim);
            }
#else
            uint32_t sent = 0u;
            if (ok && (eng->elf_data_off != 0u || direct_rodata || direct_tdata))
            {
                // Up to three section slabs replace spans of elf_out; each can add a prefix and the slab, plus the
                // final suffix: 2 * 3 + 1 spans. Large sections stay in their slabs until the writev (#5238).
                const uint32_t sec_off[3] = {
                    wf_elf_rodata_offset(eng),
                    eng->elf_data_off != 0u ? eng->elf_data_off : wf_elf_data_offset(eng),
                    wf_elf_tdata_offset(eng),
                };
                const uint32_t sec_len[3] = {
                    direct_rodata ? eng->rodata_used : 0u,
                    eng->elf_data_off != 0u ? eng->data_used : 0u,
                    direct_tdata ? eng->tdata_used : 0u,
                };
                uint8_t* const sec_src[3] = { eng->rodata, eng->data_sec, eng->tdata };
                struct iovec vec[7];
                uint32_t nvec = 0u;
                uint32_t cursor = 0u;
                for (uint32_t si = 0u; si < 3u; si += 1u)
                {
                    const uint32_t len = sec_len[si];
                    if (len != 0u)
                    {
                        const uint32_t off = sec_off[si];
                        if (off > cursor)
                        {
                            vec[nvec].iov_base = eng->elf_out + cursor;
                            vec[nvec].iov_len = off - cursor;
                            nvec += 1u;
                        }
                        vec[nvec].iov_base = sec_src[si];
                        vec[nvec].iov_len = len;
                        nvec += 1u;
                        cursor = off + len;
                    }
                }
                if (cursor < eng->elf_out_size)
                {
                    vec[nvec].iov_base = eng->elf_out + cursor;
                    vec[nvec].iov_len = eng->elf_out_size - cursor;
                    nvec += 1u;
                }
                long w = 0;
#if BUSTER_WF_ENABLE_TRACE
                if (wf_test_short_write != 0u)
                {
                    w = wf_test_short_writev_cold(fd, vec, nvec, wf_test_short_write);
                }
                else
#endif
                {
                    do
                    {
                        w = wf_sys_writev_raw(fd, vec, (int)nvec);
                    }
                    while (w == -EINTR);
                }
                ok = w > 0;
                if (ok)
                {
                    sent = (uint32_t)w;
                    // A short write can end in any span: materialize every direct slab in elf_out and write the rest
                    // from the contiguous image.
                    if (sent < cursor)
                    {
                        for (uint32_t si = 0u; si < 3u; si += 1u)
                        {
                            if (sec_len[si] != 0u)
                            {
                                memcpy(eng->elf_out + sec_off[si], sec_src[si], sec_len[si]);
                            }
                        }
                    }
                }
            }
            while (ok && sent < eng->elf_out_size)
            {
                const long w = wf_sys_write_raw(fd, eng->elf_out + sent, (size_t)(eng->elf_out_size - sent));
                if (w == -EINTR)
                {
                    continue;
                }
                if (w <= 0)
                {
                    ok = false;
                    break;
                }
                sent += (uint32_t)w;
            }
#endif
            if (cut && ok && ftruncate(fd, (off_t)eng->elf_out_size) != 0)
            {
                struct stat st;
                if (fstat(fd, &st) != 0 || S_ISREG(st.st_mode))
                {
                    ok = false;
                }
            }
            if (!is_stdout && close(fd) != 0)
            {
                ok = false;
            }
        }
    }
    wf_perf_pop(eng, prev_stg);
    return ok;
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
BUSTER_WF_COLD
static void wf_promote_heavy_unity_cold(WfEngine* eng)
{
    if (eng->is_unity && eng->use_dense_huge && eng->warm_reset_count == 0u && !eng->pp_predefs_seeded &&
        eng->ident_cap < 73728u && eng->ident_count == BUSTER_WF_BAKED_IDENT_COUNT &&
        eng->macro_count == BUSTER_WF_BAKED_MACRO_COUNT && eng->reloc_count == 0u &&
        eng->dense_slab.base != NULL && eng->ident_ty_extra != NULL &&
        eng->src != NULL && eng->cur_src_end > eng->cur_src_start)
    {
        const uint8_t* const text = eng->src + eng->cur_src_start;
        const uint64_t unit_len = (uint64_t)eng->cur_src_end - (uint64_t)eng->cur_src_start;
        const uint64_t scan_len = unit_len < 65536u ? unit_len : 65536u;
        const __m512i vc = _mm512_set1_epi8('c');
        const __m512i vq = _mm512_set1_epi8('"');
        uint32_t c_incs = 0u;
        for (uint64_t at = 0u; c_incs < 56u && at < scan_len; at += 63u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(text + at));
            uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(v, vc) & ((uint64_t)_mm512_cmpeq_epi8_mask(v, vq) >> 1);
            while (m != 0u && c_incs < 56u)
            {
                const uint64_t pos = at + (uint32_t)__builtin_ctzll(m);
                m &= m - 1u;
                if (pos != 0u && pos < scan_len && text[pos - 1u] == '.')
                {
                    uint64_t ls = pos;
                    while (ls > 0u && text[ls - 1u] != '\n' && pos - ls < 96u)
                    {
                        ls -= 1u;
                    }
                    while (ls < pos && (text[ls] == ' ' || text[ls] == '\t'))
                    {
                        ls += 1u;
                    }
                    if (ls < pos && (text[ls] == '#' || (text[ls] == '%' && ls + 1u < pos && text[ls + 1u] == ':')))
                    {
                        ls += text[ls] == '#' ? 1u : 2u;
                        while (ls < pos && (text[ls] == ' ' || text[ls] == '\t'))
                        {
                            ls += 1u;
                        }
                        if (ls + 7u < pos && memcmp(text + ls, "include", 7u) == 0)
                        {
                            c_incs += 1u;
                        }
                    }
                }
            }
        }
        const uintptr_t ds_lo = (uintptr_t)eng->dense_slab.base;
        const uintptr_t b2_ptr = (uintptr_t)eng->ident_ty_extra;
        const uint32_t new_ic = 73728u;
        const uint32_t new_mc = 24576u;
        const uint32_t new_rc = 98304u;
        const uint64_t id_row = sizeof(uint16_t) * 4u + sizeof(uint32_t) * 5u + sizeof(WfBind) + sizeof(WfMacFast);
        const uint64_t mac_row = sizeof(uint64_t) + sizeof(WfMacro) + sizeof(WfMacFast) + sizeof(uint32_t) * 3u;
        const uint64_t need = (uint64_t)new_ic * id_row + (uint64_t)new_mc * mac_row + (uint64_t)(new_rc + 16u) * sizeof(WfObjReloc) + 2048u;
        if (c_incs >= 56u && b2_ptr >= ds_lo && b2_ptr < ds_lo + eng->dense_slab.size)
        {
            const uint64_t b2_off = (uint64_t)(b2_ptr - ds_lo);
            if (b2_off + need <= eng->dense_slab.size)
            {
                const size_t nid = (size_t)BUSTER_WF_BAKED_IDENT_COUNT + 1u;
                const size_t nmac = (size_t)BUSTER_WF_BAKED_MACRO_COUNT + 1u;
                memset(eng->ident_str_len, 0, nid * sizeof(uint16_t));
                memset(eng->ident_str_off, 0, nid * sizeof(uint32_t));
                memset(eng->macro_of_ident, 0, nid * sizeof(uint16_t));
                memset(eng->binds, 0, nid * sizeof(WfBind));
                memset(eng->mac_fast_id, 0, nid * sizeof(WfMacFast));
                memset(eng->macro_def_hash, 0, nmac * sizeof(uint64_t));
                memset(eng->macros, 0, nmac * sizeof(WfMacro));
                memset(eng->mac_fast, 0, nmac * sizeof(WfMacFast));
                memset(eng->macro_ident_id, 0, nmac * sizeof(uint32_t));
                eng->dense_slab.used = b2_off;
                WfSlab* const ds = &eng->dense_slab;
                eng->ident_ty_extra = (uint16_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint16_t), 64u);
                eng->ident_str_len = (uint16_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint16_t), 64u);
                eng->ident_str_off = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint32_t), 64u);
                eng->ident_sym_idx = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint32_t), 64u);
                eng->tag_struct_id = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint32_t), 64u);
                eng->macro_of_ident = (uint16_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint16_t), 64u);
                eng->ident_mac_ver = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint32_t), 64u);
                eng->binds = (WfBind*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(WfBind), 64u);
                eng->mac_fast_id = (WfMacFast*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(WfMacFast), 64u);
                eng->ident_asm_off = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint32_t), 64u);
                eng->fn_proto_idx = (uint16_t*)wf_slab_alloc(ds, (uint64_t)new_ic * sizeof(uint16_t), 64u);
                eng->macro_def_hash = (uint64_t*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(uint64_t), 64u);
                eng->macros = (WfMacro*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(WfMacro), 64u);
                eng->mac_fast = (WfMacFast*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(WfMacFast), 64u);
                eng->macro_flat_dep = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(uint32_t), 64u);
                eng->macro_ident_id = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(uint32_t), 64u);
                eng->macro_pdep = (uint32_t*)wf_slab_alloc(ds, (uint64_t)new_mc * sizeof(uint32_t), 64u);
                eng->relocs = (WfObjReloc*)wf_slab_alloc(ds, (uint64_t)(new_rc + 16u) * sizeof(WfObjReloc), 64u);
                eng->ident_cap = new_ic;
                eng->macro_cap = new_mc;
                eng->reloc_cap = new_rc;
                eng->dense_slab.persistent_end = eng->dense_slab.used;
                memcpy(eng->ident_str_off, wf_baked_ident_str_off, nid * sizeof(uint32_t));
                memcpy(eng->ident_str_len, wf_baked_ident_str_len, nid * sizeof(uint16_t));
                memcpy(eng->binds, wf_baked_binds, nid * sizeof(WfBind));
                memcpy(eng->macros, wf_baked_macros_raw, nmac * sizeof(WfMacro));
                memcpy(eng->macro_def_hash, wf_baked_macro_def_hash, nmac * sizeof(uint64_t));
                for (uint32_t i = 0u; i <= BUSTER_WF_BAKED_IDENT_COUNT; i += 1u)
                {
                    eng->macro_of_ident[i] = (uint16_t)wf_baked_macro_of_ident[i];
                }
                for (uint32_t i = 1u; i <= BUSTER_WF_BAKED_MACRO_COUNT; i += 1u)
                {
                    eng->macro_ident_id[i] = eng->macros[i].ident_id;
                    wf_pp_sync_mac_fast(eng, i, &eng->macros[i]);
                }
            }
        }
    }
}
#endif

// Pushes a `-include` file. As clang and gcc, a relative name is looked for in the working directory and then in the
// include directories, not beside the unit, and a file that can't be found or opened fails the unit (#6303).
BUSTER_WF_COLD
static void wf_push_cli_include_cold(WfEngine* eng, const char* name)
{
    char resolved[4096]; // the longest path that opens: a cut one could name another file
    uint32_t dir_idx = UINT32_MAX;
    const char* path = name;
    bool found = access(name, R_OK) == 0 && !wf_pp_is_directory_cold(name);
    if (!found && name[0] != '/')
    {
        // Without a current file's path, the search starts at the include directories.
        WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
        const uint32_t path_len = cur->file_path_len;
        cur->file_path_len = 0u;
        found = wf_pp_resolve_include_cold(eng, name, false, false, resolved, (uint32_t)sizeof(resolved), &dir_idx);
        cur->file_path_len = path_len;
        path = resolved;
    }
    if (found)
    {
        eng->lex_pos = wf_pp_push_file_by_path_cold(eng, path, dir_idx, eng->lex_pos);
    }
    else
    {
        wf_fail_named_cold(eng, name, " file not found");
    }
}

BUSTER_WF_COLD
static void wf_prepare_unit_cold(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->dep_track))
    {
        (void)wf_dep_ensure_cold(eng);
    }
#if BUSTER_WF_DBG
    wf_dbg_reset_unit_cold(eng);
    wf_dbg_on_unit_start_cold(eng, eng->inc_stack[0].src_start, eng->inc_stack[0].src_end,
        (const char*)(eng->src + eng->inc_stack[0].file_path_off), eng->inc_stack[0].file_path_len);
#endif
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
    if (eng->is_unity && eng->warm_reset_count == 0u)
    {
        wf_promote_heavy_unity_cold(eng);
    }
#endif
    {
        // wf_unit_resolve_unity_cold reads the unit's own text at its first lowered tile, after lexing has.
        const uint64_t unit_len = (uint64_t)eng->cur_src_end - (uint64_t)eng->cur_src_start;
        eng->unit_text_start = eng->cur_src_start;
        eng->unit_text_len = (uint32_t)(unit_len < 65536u ? unit_len : 65536u);
        eng->unity_checked = false;
        eng->lazy_static_fns = false;
    }
    // No continuation frame survives a unit, even one that failed part way through a compositional replay.
    memset(eng->inc_cont, 0, sizeof(eng->inc_cont));
    if (eng->batch_mode)
    {
        wf_pp_init_sys_dirs_cold(eng);
    }
    {
        // The directory kinds change which directory serves a name, so they key the VFS too (#5301).
        const uint64_t dir_kinds = (uint64_t)eng->inc_quote_count | ((uint64_t)eng->inc_isystem_count << 16) | ((uint64_t)eng->inc_after_count << 32);
        uint64_t vprint = (((uint64_t)eng->inc_dir_count << 1) | UINT64_C(1)) ^ (dir_kinds * UINT64_C(0x9e3779b97f4a7c15));
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            vprint = (vprint ^ (uint64_t)(uintptr_t)eng->inc_dirs[d]) * UINT64_C(0x9e3779b97f4a7c15);
        }
        vprint |= UINT64_C(1);
        if (BUSTER_UNLIKELY(vprint != eng->vfs_inc_print || eng->vfs_inc_hash == 0u))
        {
            uint64_t vh = (UINT64_C(0xcbf29ce484222325) ^ (uint64_t)eng->inc_dir_count) ^ (dir_kinds * UINT64_C(0x100000001b3));
            for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
            {
                const char* const ds = eng->inc_dirs[d];
                if (ds != NULL)
                {
                    for (const uint8_t* p = (const uint8_t*)ds; *p != 0u; p += 1u)
                    {
                        vh = (vh ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
                    }
                }
                vh = (vh ^ UINT64_C(0xff)) * UINT64_C(0x100000001b3);
            }
            eng->vfs_inc_print = vprint;
            if (vh != eng->vfs_inc_hash)
            {
                if (eng->vfs_count != 0u)
                {
                    eng->vfs_count = 0u;
                    eng->vfs_used = eng->vfs_floor;
                    memset(eng->vfs_ht, 0, (size_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t));
                    memset(eng->vfs_ino_ht, 0, (size_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t));
                }
                if (eng->src_arena != NULL && eng->src_map_limit < (uint32_t)eng->src_arena_cap)
                {
                    (void)mmap(eng->src_arena + eng->src_map_limit, (size_t)(eng->src_arena_cap - eng->src_map_limit),
                               PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
                    eng->src_map_limit = (uint32_t)eng->src_arena_cap;
                }
                eng->vfs_inc_hash = vh;
                wf_hdr_pool_reset_cold(eng);
                if (eng->predef_snap != NULL && eng->predef_snap->valid)
                {
                    eng->predef_snap->valid = false;
                    if (eng->pp_predefs_seeded)
                    {
                        wf_engine_reset_warm(eng);
                    }
                }
            }
        }
    }
    if (!eng->pp_predefs_seeded)
    {
        wf_pp_seed_predefines_cold(eng);
        eng->pp_predefs_seeded = true;
        if ((eng->batch_mode || eng->warm_reset_count >= 1u) && eng->predef_snap != NULL && !eng->predef_snap->valid)
        {
            wf_predef_snap_capture_cold(eng, wf_predef_cfg_hash_cold(eng));
        }
    }
    if (eng->batch_mode && !eng->batch_ident_persist && eng->predef_snap != NULL && eng->predef_snap->valid)
    {
        eng->batch_ident_persist = true;
        eng->batch_ident_epoch += 1u;
        if (eng->id_lazy_mode == 0u)
        {
            for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
            {
                const uint32_t mid_id = eng->macro_ident_id[m];
                if (mid_id >= 1u && mid_id < BUSTER_WF_MAX_IDENTS)
                {
                    wf_caches_install_baked(eng, wf_ident_ptr(eng, mid_id), (uint32_t)eng->ident_str_len[mid_id],
                                            mid_id, WF_TOK_MACRO_IDENT);
                }
            }
        }
    }
    if (eng->id_lazy_mode != 0u && (eng->batch_mode || eng->is_unity || eng->src_len >= 16384u))
    {
        if (eng->pp_baked_lazy)
        {
            wf_materialize_baked_pp_cold(eng);
        }
        wf_populate_t1_l2_from_pool_cold(eng, eng->ident_count);
    }
    eng->lex_pos = (uint64_t)eng->cur_src_start + eng->pre_skip;
    eng->pre_skip = 0u;
    eng->eof_unconsumed = 0u;
    eng->pp_dyn_unit_bound = false;
    eng->pp_has_unit_time = false;
    eng->pp_pragma_pending = false;
    eng->saw_stray = false;
    eng->lex_hash_pos = 0u;
    eng->pragma_weak_count = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->pp_if_depth = 0u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->pp_spill_head = 0u;
    eng->pp_spill_tail = 0u;
    eng->pp_spill_defer_off = UINT32_MAX;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    eng->hdr_replay_dir_idx = UINT32_MAX;
    eng->tile->dyn_line_count = 0u;
#if BUSTER_WF_ENABLE_TRACE
    eng->trace_on = (eng->census != NULL || eng->rec != NULL) ? 1u : 0u;
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->units += 1u;
        eng->census->src_bytes += eng->src_len;
    }
    if (BUSTER_UNLIKELY(eng->rec != NULL))
    {
        eng->rec->cur_i64_base = eng->rec->i64_count;
        eng->rec->cur_f64_base = eng->rec->f64_count;
    }
#endif
    if (eng->cli_include_count != 0u && eng->pp_baked_lazy)
    {
        wf_materialize_baked_pp_cold(eng);
    }
    for (int32_t ci = (int32_t)eng->cli_include_count - 1; ci >= 0; ci -= 1)
    {
        wf_push_cli_include_cold(eng, eng->cli_includes[ci]);
    }
#if BUSTER_WF_CXX
    cxx_push_command_text(eng);
#endif
}

static inline uint32_t wf_drain_pp_spill(WfEngine* eng, uint32_t fill, uint32_t max_fill, uint32_t* pending_exp_io)
{
    WfTile* const tile = eng->tile;
    while (eng->pp_spill_head < eng->pp_spill_tail && fill < max_fill)
    {
        if (eng->pp_spill_head == eng->pp_spill_defer_off)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = fill;
            *pending_exp_io = fill;
            eng->pp_spill_defer_off = UINT32_MAX;
        }
        const WfPpTok t = eng->pp_spill[eng->pp_spill_head++];
#if BUSTER_WF_DBG
        if (BUSTER_UNLIKELY(eng->pp_deferred_macro && t.src_off != 0u && wf_id_needs_dyn_line(eng, t.data, t.kind)))
        {
            wf_tile_record_dyn_line_cold(eng, fill, t.src_off);
        }
#else
        if (BUSTER_UNLIKELY(eng->pp_deferred_macro && t.src_off != 0u))
        {
            wf_tile_record_dyn_line_cold(eng, fill, t.src_off);
        }
#endif
        tile->kind[fill] = t.kind;
        tile->data[fill] = t.data;
#if BUSTER_WF_DBG
        tile->pos[fill] = t.src_off;
#endif
        if (t.kind == WF_TOK_FLOAT)
        {
            tile->saw_float = true;
        }
        fill += 1u;
    }
    if (eng->pp_spill_head == eng->pp_spill_tail)
    {
        eng->pp_spill_head = 0u;
        eng->pp_spill_tail = 0u;
        eng->pp_spill_defer_off = UINT32_MAX;
    }
    if (!eng->pp_deferred_macro)
    {
        *pending_exp_io = fill;
    }
    tile->count = fill;
    return fill;
}

// Run Stages 1-3 (Front-end: Lex + Intern + PP + Structure) only — useful for measuring real sqlite3.c front-end ceiling!
BUSTER_MAYBE_UNUSED
static bool wf_run_frontend_only(WfEngine* eng, bool timed)
{
    wf_prepare_unit_cold(eng);
    uint32_t fill = 0u;
    uint32_t pending_exp = 0u;
    while (!eng->failed)
    {
        if (eng->pp_spill_head < eng->pp_spill_tail)
        {
            fill = wf_drain_pp_spill(eng, fill, 22528u, &pending_exp);
            if (!eng->pp_deferred_macro && fill > 0u)
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                fill = 0u;
                pending_exp = 0u;
            }
            continue;
        }
        while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u)
        {
            (void)wf_pp_pop_include_cold(eng);
        }
        if (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u)
        {
            wf_cond_check_eof(eng);
            break;
        }

        const uint32_t prev_fill = fill;
        const uint64_t t0 = timed ? wf_now_ns() : 0u;
        const uint32_t n = wf_lex_tile(eng, fill, 22528u);
        const uint64_t t1 = timed ? wf_now_ns() : 0u;
        if (timed)
        {
            eng->stats.lex_ns += t1 - t0;
        }
        if (BUSTER_UNLIKELY(eng->hdr_replay_var != NULL))
        {
            const WfHdrVariant* const rv = eng->hdr_replay_var;
            eng->hdr_replay_var = NULL;
            const uint64_t tr0 = timed ? wf_now_ns() : 0u;
            fill = wf_hdr_apply_replay_cold(eng, rv, fill);
            const uint64_t tr1 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.pp_ns += tr1 - tr0;
            }
            if (fill > 0u)
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                if (timed)
                {
                    eng->stats.struct_ns += wf_now_ns() - tr1;
                }
                fill = 0u;
            }
            pending_exp = 0u;
            eng->tile->dyn_line_count = 0u;
            continue;
        }
        if (n > fill)
        {
            wf_intern_tile(eng, fill);
            const uint64_t t2 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.intern_ns += t2 - t1;
            }
            const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
            const uint64_t t2b = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.pp_ns += t2b - t2;
            }
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                if (eng->pp_deferred_macro || eng->pp_spill_head < eng->pp_spill_tail)
                {
                    wf_hdr_rec_abort_cold(eng);
                }
                else
                {
                    wf_hdr_rec_capture_tokens_cold(eng, prev_fill, fill);
                }
            }
            if (eng->pp_deferred_macro)
            {
                pending_exp = eng->pp_deferred_pos;
            }
            else
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                const uint64_t t3 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    eng->stats.struct_ns += t3 - t2b;
                }
                fill = 0u;
                pending_exp = 0u;
                eng->tile->dyn_line_count = 0u;
            }
        }
    }
    return !eng->failed;
}

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_COLD static void wf_rec_unit_finalize_cold(WfEngine* eng);
#endif

// ---------------------------------------------------------------------------
// Optional 2-thread tile pipeline (--wf-pipe, #5066):
// Tile 0 runs on the main thread (single-tile TUs never spawn a thread).
// For multi-tile TUs on >= 2 CPUs, a dedicated frontend thread runs
// LEX + INTERN + PP ahead of the main backend thread through a 4-slot ring.
// ---------------------------------------------------------------------------

#define BUSTER_WF_PIPE_SLOTS 4u
#define BUSTER_WF_PIPE_SPINS 128u

typedef struct WfPipeSlot WfPipeSlot;
struct WfPipeSlot
{
    uint8_t* kind;
    uint32_t* data;
    uint32_t count;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t main_ident_id;
    uint32_t ident_count;
    bool saw_float;
    bool has_amp;
    bool failed;
    bool last;
    const char* fail_reason;
};

typedef struct WfPipe WfPipe;
struct WfPipe
{
    _Alignas(128) uint32_t published;
    _Alignas(128) uint32_t consumed;
    _Alignas(128) uint32_t be_abort;
    uint32_t chunk_target;
    uint32_t init_defer_n;
    bool timed;
    WfPipeSlot slots[BUSTER_WF_PIPE_SLOTS];
    uint8_t* fe_alt_kind;
    uint32_t* fe_alt_data;
    WfEngine fe_eng;
    WfTile fe_tile;
    uint8_t slot_kind[BUSTER_WF_PIPE_SLOTS][BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint32_t slot_data[BUSTER_WF_PIPE_SLOTS][BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
};

static inline void wf_pipe_wait_for(uint32_t* word, uint32_t need)
{
    bool done = false;
    for (uint32_t spin = 0u; spin < BUSTER_WF_PIPE_SPINS; spin += 1u)
    {
        const uint32_t v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        if ((v >> 1) >= need)
        {
            done = true;
            break;
        }
        _mm_pause();
    }
    if (!done)
    {
        for (;;)
        {
            uint32_t v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
            if ((v >> 1) >= need)
            {
                break;
            }
            if ((v & 1u) == 0u)
            {
                if (!__atomic_compare_exchange_n(word, &v, v | 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                {
                    continue;
                }
                v |= 1u;
            }
            (void)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
        }
    }
}

static inline void wf_pipe_advance(uint32_t* word, uint32_t next_count)
{
    const uint32_t old = __atomic_exchange_n(word, next_count << 1, __ATOMIC_RELEASE);
    if (BUSTER_UNLIKELY((old & 1u) != 0u))
    {
        (void)syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
    }
}

static inline void wf_pipe_pad_arenas(WfEngine* fe)
{
    // >=64B gap + 64B cache-line alignment between consecutive published tiles (zero false sharing & TSan-safe 64B SIMD reads).
    const uint32_t sa = (fe->src_arena_used + 127u) & ~63u;
    if (sa <= fe->src_map_limit)
    {
        fe->src_arena_used = sa;
    }
    const uint32_t rb = (fe->raw_byte_buf_used + 127u) & ~63u;
    if (rb <= fe->raw_byte_buf_cap)
    {
        fe->raw_byte_buf_used = rb;
    }
}

static bool wf_pipe_has_two_cpus(void)
{
    bool result;
    uint64_t bits[16];
    memset(bits, 0, sizeof(bits));
    const long n = syscall(SYS_sched_getaffinity, 0, (size_t)sizeof(bits), bits);
    if (n <= 0)
    {
        result = false;
    }
    else
    {
        uint32_t cnt = 0u;
        const uint32_t words = (uint32_t)((size_t)n / sizeof(uint64_t));
        for (uint32_t i = 0u; i < words && i < 16u; i += 1u)
        {
            cnt += (uint32_t)__builtin_popcountll(bits[i]);
        }
        result = cnt >= 2u;
    }
    return result;
}

BUSTER_WF_COLD
static void* wf_pipe_fe_thread(void* arg)
{
    WfPipe* const pipe = (WfPipe*)arg;
    WfEngine* const fe = &pipe->fe_eng;
    WfTile* const tile = &pipe->fe_tile;
    const uint32_t cur_target = pipe->chunk_target;
    const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
    const bool timed = pipe->timed;

    uint32_t seq = 0u;
    uint32_t carry_defer_n = pipe->init_defer_n;
    for (;;)
    {
        if (seq >= BUSTER_WF_PIPE_SLOTS)
        {
            wf_pipe_wait_for(&pipe->consumed, seq + 1u - BUSTER_WF_PIPE_SLOTS);
        }
        if (__atomic_load_n(&pipe->be_abort, __ATOMIC_ACQUIRE) != 0u)
        {
            break;
        }

        WfPipeSlot* const s = &pipe->slots[seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
        tile->kind = s->kind;
        tile->data = s->data;
        tile->alt_kind = pipe->fe_alt_kind;
        tile->alt_data = pipe->fe_alt_data;
        tile->saw_float = false;
        tile->has_amp = false;

        uint32_t fill = 0u;
        uint32_t pending_exp = 0u;
        if (carry_defer_n > 0u)
        {
            for (uint32_t di = 0u; di < carry_defer_n; di += 1u)
            {
                tile->kind[di] = fe->pp_work_out[di].kind;
                tile->data[di] = fe->pp_work_out[di].data;
            }
            fill = carry_defer_n;
            pending_exp = 0u;
            fe->pp_deferred_macro = true;
            fe->pp_deferred_pos = 0u;
            carry_defer_n = 0u;
        }
        else
        {
            fe->pp_deferred_macro = false;
            fe->pp_deferred_pos = 0u;
            tile->dyn_line_count = 0u;
        }

        while (!fe->failed)
        {
            if (fe->pp_spill_head < fe->pp_spill_tail)
            {
                const uint32_t cap = fe->pp_deferred_macro ? defer_cap : cur_target;
                if (fill >= cap)
                {
                    break;
                }
                fill = wf_drain_pp_spill(fe, fill, cap, &pending_exp);
                if (fe->pp_spill_head < fe->pp_spill_tail)
                {
                    break;
                }
            }
            while (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth > 0u && fe->inc_cont[fe->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(fe);
            }
            const bool at_eof = (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);
            if (at_eof)
            {
                wf_cond_check_eof(fe);
                break;
            }
            if (!fe->pp_deferred_macro && fill >= cur_target)
            {
                break;
            }
            if (fill >= defer_cap)
            {
                break;
            }

            const uint32_t lex_cap = fe->pp_deferred_macro ? defer_cap : cur_target;
#ifndef BUSTER_WF_PP_SUBTILE_CAP
#define BUSTER_WF_PP_SUBTILE_CAP 49152u
#endif
            const bool use_raw = (BUSTER_WF_PP_SUBTILE_CAP != 0u && fe->has_macros && !fe->pp_deferred_macro &&
                                  ((uint64_t)fe->cur_src_end - fe->lex_pos >= 4096u || fe->inc_depth != 0u));
            uint8_t* const out_k = tile->kind;
            uint32_t* const out_d = tile->data;
            uint32_t raw_end = 0u;
            uint32_t n = fill;
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            if (use_raw)
            {
                const uint32_t room = lex_cap - fill;
                const uint32_t raw_cap = room < BUSTER_WF_PP_SUBTILE_CAP ? room : BUSTER_WF_PP_SUBTILE_CAP;
                tile->kind = tile->alt_kind;
                tile->data = tile->alt_data;
                raw_end = wf_lex_tile(fe, 0u, raw_cap);
            }
            else
            {
                const uint32_t sub_cap = (BUSTER_WF_PP_SUBTILE_CAP != 0u && fe->has_macros && fill + BUSTER_WF_PP_SUBTILE_CAP < lex_cap)
                                             ? (fill + BUSTER_WF_PP_SUBTILE_CAP) : lex_cap;
                n = wf_lex_tile(fe, fill, sub_cap);
            }
            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                fe->stats.lex_ns += t1 - t0;
            }

            if (use_raw ? (raw_end > 0u) : (n > fill))
            {
                if (use_raw)
                {
                    wf_intern_tile(fe, 0u);
                    raw_end = tile->count;
                    tile->kind = out_k;
                    tile->data = out_d;
                }
                else
                {
                    wf_intern_tile(fe, fill);
                }
                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    fe->stats.intern_ns += t2 - t1;
                }

                const bool chunk_eof = (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);
                if (use_raw)
                {
                    fill = wf_pp_expand_raw_to_tile(fe, tile->alt_kind, tile->alt_data, raw_end, 0u, fill, fill, chunk_eof);
                }
                else
                {
                    fill = wf_pp_expand_tile(fe, pending_exp, chunk_eof);
                }
                const uint64_t t2b = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    fe->stats.pp_ns += t2b - t2;
                }

                if (fe->pp_deferred_macro)
                {
                    pending_exp = fe->pp_deferred_pos;
                }
                else
                {
                    pending_exp = fill;
                    tile->dyn_line_count = 0u;
                }
            }
            else
            {
                if (use_raw)
                {
                    tile->kind = out_k;
                    tile->data = out_d;
                    tile->count = fill;
                }
                if (fe->lex_stopped_at_dir)
                {
                    break;
                }
            }
        }

        // A spill can still hold the header's final macro name. Drain it before popping the header (#5717).
        if (!fe->failed && fe->pp_spill_head == fe->pp_spill_tail)
        {
            while (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth > 0u && fe->inc_cont[fe->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(fe);
            }
        }
        const bool true_eof = !fe->failed && (fe->pp_spill_head == fe->pp_spill_tail) &&
                              (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);

        if (true_eof && fe->pp_deferred_macro && pending_exp < fill)
        {
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            tile->count = fill;
            fill = wf_pp_expand_tile(fe, pending_exp, true);
            if (timed)
            {
                fe->stats.pp_ns += wf_now_ns() - t0;
            }
            pending_exp = fill;
            tile->dyn_line_count = 0u;
        }

        const bool has_defer = !fe->failed && fe->pp_deferred_macro && fe->pp_deferred_pos < fill;
        const uint32_t lower_end = has_defer ? fe->pp_deferred_pos : fill;
        const uint32_t defer_n = fill - lower_end;
        if (BUSTER_UNLIKELY(fe->saw_stray && lower_end > 0u))
        {
            wf_reject_stray_tile_cold(fe, tile, lower_end);
        }

        if (!fe->failed && fill > 0u && lower_end == 0u && !true_eof)
        {
            wf_fail_cold(fe, "deferred macro invocation exceeds tile capacity");
        }
        if (!fe->failed && defer_n > 0u)
        {
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                fe->pp_work_out[di].kind = tile->kind[lower_end + di];
                fe->pp_work_out[di].data = tile->data[lower_end + di];
            }
            if (tile->dyn_line_count > 0u)
            {
                uint32_t dw = 0u;
                for (uint32_t dk = 0u; dk < tile->dyn_line_count; dk += 1u)
                {
                    if (tile->dyn_line_idx[dk] >= lower_end)
                    {
                        tile->dyn_line_idx[dw] = tile->dyn_line_idx[dk] - lower_end;
                        tile->dyn_line_off[dw] = tile->dyn_line_off[dk];
                        dw += 1u;
                    }
                }
                tile->dyn_line_count = dw;
            }
            carry_defer_n = defer_n;
        }
        else if (!fe->failed)
        {
            tile->dyn_line_count = 0u;
        }

        // If Phase 2 swapped tile->kind <-> tile->alt_kind, swap pointers zero-copy!
        if (tile->kind != s->kind)
        {
            s->kind = tile->kind;
            s->data = tile->data;
            pipe->fe_alt_kind = tile->alt_kind;
            pipe->fe_alt_data = tile->alt_data;
        }
        if (!fe->failed)
        {
            memset(s->kind + lower_end, 0, BUSTER_WF_TILE_PAD);
        }
        wf_pipe_pad_arenas(fe);

        const bool is_last = fe->failed || (true_eof && !has_defer);
        s->count = fe->failed ? 0u : lower_end;
        s->saw_float = tile->saw_float;
        s->has_amp = tile->has_amp;
        s->i64_count = fe->i64_count;
        s->f64_count = fe->f64_count;
        s->main_ident_id = fe->main_ident_id;
        s->ident_count = fe->ident_count;
        s->failed = fe->failed;
        s->fail_reason = fe->fail_reason;
        s->last = is_last;

        seq += 1u;
        wf_pipe_advance(&pipe->published, seq);
        if (is_last)
        {
            break;
        }
    }
    return NULL;
}

BUSTER_WF_COLD
static void wf_pipe_sync_fe_back(WfEngine* eng, const WfEngine* fe)
{
    eng->t1s_sets = fe->t1s_sets;
    eng->t1s_shift = fe->t1s_shift;
    eng->t1s_mask = fe->t1s_mask;
    eng->t1s_used = fe->t1s_used;
    eng->t1s_grow_limit = fe->t1s_grow_limit;
    eng->t1s_heap = fe->t1s_heap;
    eng->t1s_heap_bytes = fe->t1s_heap_bytes;
    eng->t1s_dirty_count = 2049u;
    eng->t1_sets = fe->t1_sets;
    eng->t1_shift = fe->t1_shift;
    eng->t1_mask = fe->t1_mask;
    eng->t1_used = fe->t1_used;
    eng->t1_grow_limit = fe->t1_grow_limit;
    eng->t1_heap = fe->t1_heap;
    eng->t1_heap_bytes = fe->t1_heap_bytes;
    eng->t1_gen = fe->t1_gen;
    eng->l2_dirty_count = 4097u;
    eng->ident_count = fe->ident_count;
    eng->str_pool_used = fe->str_pool_used;
    eng->main_ident_id = fe->main_ident_id;
    eng->macro_count = fe->macro_count;
    eng->has_macros = fe->has_macros;
    eng->has_defines = fe->has_defines;
    eng->i64_count = fe->i64_count;
    eng->f64_count = fe->f64_count;
    eng->raw_bytes_count = fe->raw_bytes_count;
    eng->raw_byte_buf_used = fe->raw_byte_buf_used;
    eng->src_arena_used = fe->src_arena_used;
    eng->src_map_limit = fe->src_map_limit;
    eng->vfs_count = fe->vfs_count;
    eng->cur_dir_canon_next = fe->cur_dir_canon_next;
    eng->cur_dir_has_dotdot = fe->cur_dir_has_dotdot;
    eng->hdr_cache_count = fe->hdr_cache_count;
    eng->hdr_ang_count = fe->hdr_ang_count;
    eng->pp_tok_used = fe->pp_tok_used;
    eng->pp_param_used = fe->pp_param_used;
    eng->pp_hs_used = fe->pp_hs_used;
    eng->pp_flat_dep_used = fe->pp_flat_dep_used;
    eng->pp_plan_dep_used = fe->pp_plan_dep_used;
    eng->pp_tmpl_used = fe->pp_tmpl_used;
    eng->pp_bc_used = fe->pp_bc_used;
    eng->pp_macro_gen = fe->pp_macro_gen;
    eng->pp_counter = fe->pp_counter;
    eng->pp_exp_frames = fe->pp_exp_frames; // mapped by the front end's deep expansion (#5378), unmapped by eng
    eng->pp_has_line_macros = fe->pp_has_line_macros;
    eng->pp_has_split_parens = eng->pp_has_split_parens || fe->pp_has_split_parens;
    eng->pp_dyn_unit_bound = fe->pp_dyn_unit_bound;
    eng->pp_unit_time = fe->pp_unit_time;
    eng->pp_has_unit_time = fe->pp_has_unit_time;
    eng->pp_baked_lazy = fe->pp_baked_lazy;
    eng->inc_depth = fe->inc_depth;
    eng->lex_pos = fe->lex_pos;
    eng->cur_src_start = fe->cur_src_start;
    eng->cur_src_end = fe->cur_src_end;
    memcpy(eng->is_macro_bits, fe->is_macro_bits, sizeof(eng->is_macro_bits));
    memcpy(eng->is_defined_bits, fe->is_defined_bits, sizeof(eng->is_defined_bits));
    memcpy(eng->defined_bloom, fe->defined_bloom, sizeof(eng->defined_bloom));
    eng->stats.l1_hits = fe->stats.l1_hits;
    eng->stats.total_idents = fe->stats.total_idents;
    eng->stats.lex_ns = fe->stats.lex_ns;
    eng->stats.intern_ns = fe->stats.intern_ns;
    eng->stats.pp_ns = fe->stats.pp_ns;
    if (!eng->failed && fe->failed)
    {
        eng->failed = true;
        wf_fail_adopt_cold(eng, fe, fe->fail_reason);
    }
}

BUSTER_WF_COLD
static bool wf_compile_memory_pipe_cold(
    WfEngine* eng, uint32_t rem_lower, uint32_t lower_end, uint32_t defer_n, bool timed)
{
    bool result;
    const bool promoted = wf_promote_all_for_pipe_cold(eng);
    const size_t pipe_bytes = (sizeof(WfPipe) + 4095u) & ~(size_t)4095u;
    WfPipe* const pipe = promoted ? (WfPipe*)mmap(NULL, pipe_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    if (pipe == MAP_FAILED)
    {
        result = false;
    }
    else
    {
        pipe->published = 0u;
        pipe->consumed = 0u;
        pipe->be_abort = 0u;
        const uint32_t pipe_target = eng->tile_target != 0u ? eng->tile_target : 24576u;
        pipe->chunk_target = pipe_target;
        pipe->init_defer_n = defer_n;
        pipe->timed = timed;
        for (uint32_t i = 0u; i < BUSTER_WF_PIPE_SLOTS; i += 1u)
        {
            pipe->slots[i].kind = pipe->slot_kind[i];
            pipe->slots[i].data = pipe->slot_data[i];
        }
        pipe->fe_alt_kind = pipe->fe_tile.kind_buf0;
        pipe->fe_alt_data = pipe->fe_tile.data_buf0;
        pipe->fe_tile.tok_len = pipe->fe_tile.tok_len_buf0;

        pipe->fe_eng = *eng;
        pipe->fe_eng.tile = &pipe->fe_tile;
        if (defer_n > 0u && eng->tile->dyn_line_count > 0u)
        {
            uint32_t dw = 0u;
            for (uint32_t dk = 0u; dk < eng->tile->dyn_line_count; dk += 1u)
            {
                if (eng->tile->dyn_line_idx[dk] >= lower_end)
                {
                    pipe->fe_tile.dyn_line_idx[dw] = eng->tile->dyn_line_idx[dk] - lower_end;
                    pipe->fe_tile.dyn_line_off[dw] = eng->tile->dyn_line_off[dk];
                    dw += 1u;
                }
            }
            pipe->fe_tile.dyn_line_count = dw;
        }
        wf_pipe_pad_arenas(&pipe->fe_eng);

        pthread_t fe_tid;
        if (pthread_create(&fe_tid, NULL, wf_pipe_fe_thread, pipe) != 0)
        {
            (void)munmap(pipe, pipe_bytes);
            result = false;
        }
        else
        {
            eng->pipe_active = true;

            WfTile* const tile = eng->tile;
            uint8_t* const be_k = tile->kind;
            uint32_t* const be_d = tile->data;
            const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
            uint32_t be_fill = rem_lower;
            uint32_t cur_target = pipe_target;
            uint32_t be_seq = 0u;
            uint32_t slot_off = 0u;
            bool fe_done = false;

            while (!eng->failed)
            {
                // Zero-copy fast path: when Backend has no leftover tokens, lower published slot directly in-place!
                if (be_fill == 0u && !fe_done && slot_off == 0u)
                {
                    wf_pipe_wait_for(&pipe->published, be_seq + 1u);
                    WfPipeSlot* const s = &pipe->slots[be_seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
                    eng->i64_count = s->i64_count;
                    eng->f64_count = s->f64_count;
                    eng->main_ident_id = s->main_ident_id;
                    eng->ident_count = s->ident_count;
                    if (s->failed)
                    {
                        eng->failed = true;
                        wf_fail_adopt_cold(eng, &pipe->fe_eng, s->fail_reason);
                        fe_done = true;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        break;
                    }
                    if (s->count == 0u)
                    {
                        const bool was_last = s->last;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                        continue;
                    }
                    if (s->count >= pipe->chunk_target || s->last)
                    {
                        tile->kind = s->kind;
                        tile->data = s->data;
                        tile->count = s->count;
                        tile->saw_float = s->saw_float;
                        tile->has_amp = s->has_amp;
                        const uint64_t t2 = timed ? wf_now_ns() : 0u;
                        eng->carry_brace = 0u;
                        eng->carry_paren = 0u;
                        wf_structure_tile(eng);
                        const uint64_t t3 = timed ? wf_now_ns() : 0u;
                        const uint32_t consumed = wf_lower_tile(eng, s->last);
                        const uint64_t t4 = timed ? wf_now_ns() : 0u;
                        if (timed)
                        {
                            eng->stats.struct_ns += t3 - t2;
                            eng->stats.lower_ns += t4 - t3;
                        }

                        const uint32_t scnt = s->count;
                        const bool was_last = s->last;
                        const bool had_flt = s->saw_float;
                        const bool had_amp = s->has_amp;
                        if (consumed < scnt)
                        {
                            if (consumed == 0u && was_last)
                            {
                                eng->eof_unconsumed = scnt;
                            }
                            else
                            {
                                const uint32_t rem = scnt - consumed;
                                memcpy(be_k, s->kind + consumed, rem);
                                memcpy(be_d, s->data + consumed, (size_t)rem * sizeof(uint32_t));
                                be_fill = rem;
                                tile->saw_float = had_flt;
                                tile->has_amp = had_amp;
                                if (consumed == 0u)
                                {
                                    cur_target = (be_fill + 16384u < defer_cap) ? (be_fill + 16384u) : defer_cap;
                                }
                                else
                                {
                                    cur_target = pipe_target;
                                }
                            }
                        }
                        else
                        {
                            cur_target = pipe_target;
                        }
                        tile->kind = be_k;
                        tile->data = be_d;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                        continue;
                    }
                }

                // General path: append published tokens into Backend's own tile buffer until cur_target / EOF.
                tile->kind = be_k;
                tile->data = be_d;
                while (!fe_done && be_fill < cur_target && be_fill < defer_cap)
                {
                    wf_pipe_wait_for(&pipe->published, be_seq + 1u);
                    WfPipeSlot* const s = &pipe->slots[be_seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
                    eng->i64_count = s->i64_count;
                    eng->f64_count = s->f64_count;
                    eng->main_ident_id = s->main_ident_id;
                    eng->ident_count = s->ident_count;
                    if (s->failed)
                    {
                        eng->failed = true;
                        wf_fail_adopt_cold(eng, &pipe->fe_eng, s->fail_reason);
                        fe_done = true;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        break;
                    }
                    const uint32_t avail = s->count - slot_off;
                    const uint32_t room = defer_cap - be_fill;
                    const uint32_t take = avail < room ? avail : room;
                    if (take > 0u)
                    {
                        memcpy(be_k + be_fill, s->kind + slot_off, take);
                        memcpy(be_d + be_fill, s->data + slot_off, (size_t)take * sizeof(uint32_t));
                        be_fill += take;
                        slot_off += take;
                        tile->saw_float |= s->saw_float;
                        tile->has_amp |= s->has_amp;
                    }
                    if (slot_off == s->count)
                    {
                        const bool was_last = s->last;
                        slot_off = 0u;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                    }
                }
                if (eng->failed)
                {
                    break;
                }
                if (be_fill == 0u)
                {
                    if (fe_done)
                    {
                        break;
                    }
                    continue;
                }

                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                tile->count = be_fill;
                memset(be_k + be_fill, 0, BUSTER_WF_TILE_PAD);
                eng->carry_brace = 0u;
                eng->carry_paren = 0u;
                wf_structure_tile(eng);
                const uint64_t t3 = timed ? wf_now_ns() : 0u;
                const uint32_t consumed = wf_lower_tile(eng, fe_done && slot_off == 0u);
                const uint64_t t4 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    eng->stats.struct_ns += t3 - t2;
                    eng->stats.lower_ns += t4 - t3;
                }

                if (consumed < be_fill)
                {
                    if (consumed == 0u)
                    {
                        if (fe_done && slot_off == 0u)
                        {
                            eng->eof_unconsumed = be_fill;
                            break;
                        }
                        if (be_fill < defer_cap)
                        {
                            cur_target = (be_fill + 16384u < defer_cap) ? (be_fill + 16384u) : defer_cap;
                            continue;
                        }
                        wf_fail_cold(eng, "top-level item exceeds tile capacity");
                        break;
                    }
                    cur_target = pipe_target;
                    const uint32_t rem = be_fill - consumed;
                    memmove(be_k, be_k + consumed, rem);
                    memmove(be_d, be_d + consumed, (size_t)rem * sizeof(uint32_t));
                    be_fill = rem;
                }
                else
                {
                    cur_target = pipe_target;
                    be_fill = 0u;
                    tile->saw_float = false;
                    tile->has_amp = false;
                }
            }

            tile->kind = be_k;
            tile->data = be_d;
            if (!fe_done)
            {
                __atomic_store_n(&pipe->be_abort, 1u, __ATOMIC_RELEASE);
                wf_pipe_advance(&pipe->consumed, be_seq + BUSTER_WF_PIPE_SLOTS + 1u);
            }
            (void)pthread_join(fe_tid, NULL);
            eng->pipe_active = false;
            wf_pipe_sync_fe_back(eng, &pipe->fe_eng);
            (void)munmap(pipe, pipe_bytes);
            result = true;
        }
    }
    return result;
}

#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
BUSTER_WF_COLD
static void wf_pop_unity_wave2_cold(WfEngine* eng)
{
    const uintptr_t pgm = ~(uintptr_t)4095u;
    eng->unity_pop_stage &= (uint8_t)~1u;
    (void)madvise((void*)(((uintptr_t)eng->rodata + 53248u) & pgm), 286720u, BUSTER_WF_MADV_POPULATE_WRITE);
}

#ifndef BUSTER_WF_MADV_COLLAPSE
#define BUSTER_WF_MADV_COLLAPSE 25
#endif

BUSTER_WF_COLD
static void wf_pop_unity_data_cold(WfEngine* eng)
{
    eng->unity_pop_stage &= (uint8_t)~2u;
    (void)madvise(eng->data_sec, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
    if (madvise(eng->data_sec, BUSTER_WF_HUGE_PAGE, BUSTER_WF_MADV_COLLAPSE) != 0)
    {
        const uintptr_t pgm = ~(uintptr_t)4095u;
        (void)madvise((void*)(((uintptr_t)eng->data_sec + 65536u) & pgm), 1802240u, BUSTER_WF_MADV_POPULATE_WRITE);
    }
}
#endif

// Run Stages 1-5. With elf_direct_data the result is consumed by wf_write_elf_file.
static bool wf_compile_memory(WfEngine* eng, bool timed)
{
    wf_prepare_unit_cold(eng);
#if BUSTER_WF_OPT
    wf_opt_begin_unit_cold(eng);
#endif
    uint32_t fill = 0u;
    uint32_t pending_exp = 0u;
    // The default tile holds 49,152 expanded tokens. Each tile runs lexing, interning and preprocessing before the
    // lowering stages, and every switch costs the body stage its warm front-end state. Against 24,576, it compiles
    // sqlite3.c 1.2% faster cold (mean of three code placements), shell.c 0.8% and RAD's raddbg_main.c 0.5%. Lua's
    // one-process batch loses 0.3 to 0.6% (#4961, measured on the 9700X).
    const uint32_t base_target = eng->tile_target != 0u ? eng->tile_target : (eng->pipe_mode ? 16384u : 49152u);
    uint32_t cur_target = base_target;
    const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
    bool pipe_checked = false;

    while (!eng->failed)
    {
        if (fill == 0u)
        {
            eng->tile->saw_float = false;
        }
        // Phase A: Fill tile up to cur_target expanded tokens (draining pp_spill first and stepping cleanly across directives/#include!).
        while (!eng->failed)
        {
            if (eng->pp_spill_head < eng->pp_spill_tail)
            {
                const uint32_t cap = eng->pp_deferred_macro ? defer_cap : cur_target;
                if (fill >= cap)
                {
                    break;
                }
                fill = wf_drain_pp_spill(eng, fill, cap, &pending_exp);
                if (eng->pp_spill_head < eng->pp_spill_tail)
                {
                    break;
                }
            }
            while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(eng);
            }
            if (BUSTER_UNLIKELY(eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 != 0u &&
                                 eng->lex_pos >= (uint64_t)eng->cur_src_end))
            {
                // A compositional replay's continuation frame is back on top: its next segment and include point.
                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                fill = wf_hdr_cont_advance_cold(eng, fill);
                wf_perf_pop(eng, ps_pp);
                pending_exp = fill;
                eng->tile->dyn_line_count = 0u;
                continue;
            }
            const bool at_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            if (at_eof)
            {
                wf_cond_check_eof(eng);
                break;
            }
            if (!eng->pp_deferred_macro && fill >= cur_target)
            {
                break;
            }
            if (fill >= defer_cap)
            {
                break;
            }

            const uint32_t prev_fill = fill;
            const uint32_t lex_cap = eng->pp_deferred_macro ? defer_cap : cur_target;
            const bool use_raw = (BUSTER_WF_PP_SUBTILE_CAP != 0u && eng->has_macros && !eng->pp_deferred_macro && !eng->hdr_rec_active &&
                                  ((uint64_t)eng->cur_src_end - eng->lex_pos >= 4096u || eng->inc_depth != 0u));
            WfTile* const ltile = eng->tile;
            uint8_t* const out_k = ltile->kind;
            uint32_t* const out_d = ltile->data;
#if BUSTER_WF_DBG
            uint32_t* const out_p = ltile->pos;
#endif
            uint32_t raw_end = 0u;
            uint32_t n = fill;
            const uint32_t ps_lex = wf_perf_push(eng, WF_STG_LEX);
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            if (use_raw)
            {
                const uint32_t room = lex_cap - fill;
                const uint32_t raw_cap = room < BUSTER_WF_PP_SUBTILE_CAP ? room : BUSTER_WF_PP_SUBTILE_CAP;
                ltile->kind = ltile->alt_kind;
                ltile->data = ltile->alt_data;
#if BUSTER_WF_DBG
                ltile->pos = ltile->alt_pos;
#endif
                raw_end = wf_lex_tile(eng, 0u, raw_cap);
            }
            else
            {
                const uint32_t sub_cap = (BUSTER_WF_PP_SUBTILE_CAP != 0u && !eng->hdr_rec_active && eng->has_macros &&
                                          fill + BUSTER_WF_PP_SUBTILE_CAP < lex_cap)
                                             ? (fill + BUSTER_WF_PP_SUBTILE_CAP) : lex_cap;
                n = wf_lex_tile(eng, fill, sub_cap);
            }
            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            wf_perf_pop(eng, ps_lex);
            if (timed)
            {
                eng->stats.lex_ns += t1 - t0;
            }

            if (BUSTER_UNLIKELY(eng->hdr_replay_var != NULL))
            {
                if (use_raw)
                {
                    ltile->kind = out_k;
                    ltile->data = out_d;
#if BUSTER_WF_DBG
                    ltile->pos = out_p;
#endif
                    ltile->count = fill;
                }
                const WfHdrVariant* const rv = eng->hdr_replay_var;
                eng->hdr_replay_var = NULL;
                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                const uint64_t tr0 = timed ? wf_now_ns() : 0u;
                fill = wf_hdr_apply_replay_cold(eng, rv, fill);
                wf_hdr_rec_resume_check(eng);
                wf_perf_pop(eng, ps_pp);
                if (timed)
                {
                    eng->stats.pp_ns += wf_now_ns() - tr0;
                }
                wf_census_mac_stop(eng, WF_CMAC_HDR_REPLAY, fill > prev_fill ? (fill - prev_fill) : 0u);
                pending_exp = fill;
                eng->tile->dyn_line_count = 0u;
                continue;
            }

            if (use_raw ? (raw_end > 0u) : (n > fill))
            {
                const uint32_t ps_int = wf_perf_push(eng, WF_STG_INTERN);
                if (use_raw)
                {
                    wf_intern_tile(eng, 0u);
                    raw_end = ltile->count;
                    ltile->kind = out_k;
                    ltile->data = out_d;
#if BUSTER_WF_DBG
                    ltile->pos = out_p;
#endif
                }
                else
                {
                    wf_intern_tile(eng, fill);
                }
                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                wf_perf_pop(eng, ps_int);
                if (timed)
                {
                    eng->stats.intern_ns += t2 - t1;
                }

                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
                if (use_raw)
                {
                    fill = wf_pp_expand_raw_to_tile(eng, ltile->alt_kind, ltile->alt_data, raw_end, 0u, fill, fill, chunk_eof);
                }
                else
                {
                    fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
                }
                const uint64_t t2b = timed ? wf_now_ns() : 0u;
                wf_perf_pop(eng, ps_pp);
                if (timed)
                {
                    eng->stats.pp_ns += t2b - t2;
                }

                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    if (eng->pp_deferred_macro || eng->pp_spill_head < eng->pp_spill_tail)
                    {
                        wf_hdr_rec_abort_cold(eng);
                    }
                    else
                    {
                        wf_hdr_rec_capture_tokens_cold(eng, prev_fill, fill);
                    }
                }

                if (eng->pp_deferred_macro)
                {
                    pending_exp = eng->pp_deferred_pos;
                }
                else
                {
                    pending_exp = fill;
                    eng->tile->dyn_line_count = 0u;
                }
            }
            else
            {
                if (use_raw)
                {
                    ltile->kind = out_k;
                    ltile->data = out_d;
#if BUSTER_WF_DBG
                    ltile->pos = out_p;
#endif
                    ltile->count = fill;
                }
                if (eng->lex_stopped_at_dir)
                {
                    break;
                }
            }
        }

        if (eng->failed)
        {
            break;
        }

        // Only wf_drain_pp_spill turns a deferred spill tail back into a tile carry. Keep the header open
        // until its last name is visible to wf_pp_end_name_cold, as it is before a directive (#5717).
        while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 == 0u &&
               eng->pp_spill_head == eng->pp_spill_tail)
        {
            (void)wf_pp_pop_include_cold(eng);
        }
        const bool true_eof = (eng->pp_spill_head == eng->pp_spill_tail) &&
                              (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);

        if (true_eof && eng->pp_deferred_macro && pending_exp < fill)
        {
            const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            eng->tile->count = fill;
            fill = wf_pp_expand_tile(eng, pending_exp, true);
            wf_perf_pop(eng, ps_pp);
            if (timed)
            {
                eng->stats.pp_ns += wf_now_ns() - t0;
            }
            pending_exp = fill;
            eng->tile->dyn_line_count = 0u;
        }

        if (fill == 0u)
        {
            if (true_eof)
            {
                break;
            }
            continue;
        }

        WfTile* const tile = eng->tile;
        const bool has_defer = eng->pp_deferred_macro && eng->pp_deferred_pos < fill;
        const uint32_t lower_end = has_defer ? eng->pp_deferred_pos : fill;
        const uint32_t defer_n = fill - lower_end;
        if (lower_end == 0u)
        {
            if (true_eof)
            {
                eng->eof_unconsumed = fill;
                break;
            }
            wf_fail_cold(eng, "deferred macro invocation exceeds tile capacity");
            break;
        }

        // Preserve any deferred unclosed macro tail before zero-padding tile->kind[lower_end..]!
        if (BUSTER_UNLIKELY(defer_n > 0u))
        {
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                eng->pp_work_out[di].kind = tile->kind[lower_end + di];
                eng->pp_work_out[di].data = tile->data[lower_end + di];
#if BUSTER_WF_DBG
                eng->pp_work_out[di].src_off = tile->pos[lower_end + di];
#endif
            }
        }

        if (BUSTER_UNLIKELY(eng->pre_capturing && eng->pre_pool != NULL))
        {
            WfPrePool* const pp = eng->pre_pool;
            const uint8_t* const tk = tile->kind;
            const uint32_t* const td = tile->data;
            for (uint32_t ti = 0u; ti < lower_end; ti += 1u)
            {
                const uint8_t k = tk[ti];
                if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT)
                {
                    wf_pre_mark_cap_id(pp, td[ti]);
                }
            }
        }

        const uint32_t ps_st = wf_perf_push(eng, WF_STG_STRUCT);
        const uint64_t t2 = timed ? wf_now_ns() : 0u;
        tile->count = lower_end;
        memset(tile->kind + lower_end, 0, BUSTER_WF_TILE_PAD);
#if BUSTER_WF_CXX
        const uint64_t t3 = t2;
        const uint32_t consumed = cxx_take_tile(eng, true_eof && !has_defer);
        wf_perf_pop(eng, ps_st);
#else
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        const uint64_t t3 = timed ? wf_now_ns() : 0u;
        wf_perf_pop(eng, ps_st);
        const uint32_t consumed = wf_lower_tile(eng, true_eof && !has_defer);
#endif
        const uint64_t t4 = timed ? wf_now_ns() : 0u;
#if BUSTER_WF_DBG
        if (BUSTER_UNLIKELY(eng->dbg_dump_pos) && consumed > 0u)
        {
            wf_dbg_dump_positions_cold(eng, tile->kind, tile->pos, consumed);
        }
#endif
#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
        if (BUSTER_UNLIKELY(eng->unity_pop_stage != 0u))
        {
            if ((eng->unity_pop_stage & 1u) != 0u && eng->ident_count >= 34816u)
            {
                wf_pop_unity_wave2_cold(eng);
            }
            if ((eng->unity_pop_stage & 2u) != 0u && eng->data_used >= 65536u)
            {
                wf_pop_unity_data_cold(eng);
            }
        }
#endif

#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->census != NULL))
        {
            eng->census->toks_expanded += consumed;
        }
#endif

        if (timed)
        {
            eng->stats.struct_ns += t3 - t2;
            eng->stats.lower_ns += t4 - t3;
        }

        if (consumed < lower_end || (defer_n > 0u && !true_eof))
        {
            if (consumed == 0u)
            {
                if (true_eof)
                {
                    eng->eof_unconsumed = fill;
                    break;
                }
                if (fill < defer_cap)
                {
                    // Giant top-level item (e.g. sqlite3VdbeExec): restore deferred tail and grow cur_target!
                    for (uint32_t di = 0u; di < defer_n; di += 1u)
                    {
                        tile->kind[lower_end + di] = eng->pp_work_out[di].kind;
                        tile->data[lower_end + di] = eng->pp_work_out[di].data;
#if BUSTER_WF_DBG
                        tile->pos[lower_end + di] = eng->pp_work_out[di].src_off;
#endif
                    }
                    cur_target = (fill + 16384u < defer_cap) ? (fill + 16384u) : defer_cap;
                    continue;
                }
                wf_fail_cold(eng, "top-level item exceeds tile capacity");
                break;
            }
            cur_target = base_target;
            // Zero-rewind L1D carry-forward: every source byte is lexed & interned exactly once!
            const uint32_t rem_lower = lower_end - consumed;
            if (rem_lower > 0u)
            {
                memmove(tile->kind, tile->kind + consumed, rem_lower);
                memmove(tile->data, tile->data + consumed, (size_t)rem_lower * sizeof(uint32_t));
#if BUSTER_WF_DBG
                memmove(tile->pos, tile->pos + consumed, (size_t)rem_lower * sizeof(uint32_t));
#endif
            }
            if (!BUSTER_WF_CXX && !BUSTER_WF_DBG && BUSTER_UNLIKELY(eng->pipe_mode && !pipe_checked))
            {
                pipe_checked = true;
                if (!eng->failed && !true_eof && !eng->batch_mode && !eng->hdr_rec_active
#if BUSTER_WF_ENABLE_TRACE
                    && eng->census == NULL && eng->perf_stages == NULL && eng->trace_on == 0u
#endif
#if BUSTER_WF_OPT
                    && !wf_opt_should_capture(eng)
#endif
                    && wf_pipe_has_two_cpus() && wf_compile_memory_pipe_cold(eng, rem_lower, lower_end, defer_n, timed))
                {
                    break;
                }
            }
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                tile->kind[rem_lower + di] = eng->pp_work_out[di].kind;
                tile->data[rem_lower + di] = eng->pp_work_out[di].data;
#if BUSTER_WF_DBG
                tile->pos[rem_lower + di] = eng->pp_work_out[di].src_off;
#endif
            }
            if (BUSTER_UNLIKELY(defer_n > 0u && tile->dyn_line_count > 0u))
            {
                uint32_t dw = 0u;
                for (uint32_t dk = 0u; dk < tile->dyn_line_count; dk += 1u)
                {
                    if (tile->dyn_line_idx[dk] >= lower_end)
                    {
                        tile->dyn_line_idx[dw] = tile->dyn_line_idx[dk] - consumed;
                        tile->dyn_line_off[dw] = tile->dyn_line_off[dk];
                        dw += 1u;
                    }
                }
                tile->dyn_line_count = dw;
            }
            else if (defer_n == 0u)
            {
                tile->dyn_line_count = 0u;
            }
            fill = rem_lower + defer_n;
            pending_exp = rem_lower;
            eng->pp_deferred_macro = defer_n > 0u;
            eng->pp_deferred_pos = rem_lower;
        }
        else
        {
            cur_target = base_target;
            fill = 0u;
            pending_exp = 0u;
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = 0u;
            tile->dyn_line_count = 0u;
            if (!BUSTER_WF_CXX && !BUSTER_WF_DBG && BUSTER_UNLIKELY(eng->pipe_mode && !pipe_checked))
            {
                pipe_checked = true;
                if (!eng->failed && !true_eof && !eng->batch_mode && !eng->hdr_rec_active
#if BUSTER_WF_ENABLE_TRACE
                    && eng->census == NULL && eng->perf_stages == NULL && eng->trace_on == 0u
#endif
#if BUSTER_WF_OPT
                    && !wf_opt_should_capture(eng)
#endif
                    && wf_pipe_has_two_cpus() && wf_compile_memory_pipe_cold(eng, 0u, 0u, 0u, timed))
                {
                    break;
                }
            }
        }
    }

    if (BUSTER_UNLIKELY(eng->late_object_count != 0u) && !eng->failed)
    {
        wf_place_late_objects_cold(eng);
    }
    // Before the optimizer's code, which names constants by their place in .bss.
    if (BUSTER_UNLIKELY(eng->bss_has_gaps) && !eng->failed)
    {
        wf_close_bss_gaps_cold(eng, BUSTER_WF_SH_BSS);
        wf_close_bss_gaps_cold(eng, BUSTER_WF_SH_TBSS);
    }

#if BUSTER_WF_OPT
    if (!eng->failed && wf_opt_should_capture(eng))
    {
        const uint64_t to0 = timed ? wf_now_ns() : 0u;
        wf_opt_finish_unit_cold(eng);
        if (timed)
        {
            eng->stats.lower_ns += wf_now_ns() - to0;
        }
    }
#endif

    if (!BUSTER_WF_CXX && !eng->failed && eng->inl_def_count > 0u)
    {
        const uint64_t ti0 = timed ? wf_now_ns() : 0u;
        wf_emit_referenced_inlines_cold(eng);
        if (timed)
        {
            eng->stats.lower_ns += wf_now_ns() - ti0;
        }
    }

    const uint64_t te0 = timed ? wf_now_ns() : 0u;
#if BUSTER_WF_CXX
    const bool built = cxx_end_tape(eng); // no object yet (#6135)
#else
    const bool built = !eng->failed && wf_build_elf(eng);
#endif
    const uint64_t te1 = timed ? wf_now_ns() : 0u;
    if (timed)
    {
        eng->stats.elf_write_ns += te1 - te0;
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(built && eng->census != NULL))
    {
        WfCensus* const c = eng->census;
        c->fs_struct_def += eng->struct_count > 1u ? (eng->struct_count - 1u) : 0u;
        for (uint32_t si = 1u; si < eng->sym_count; si += 1u)
        {
            const uint8_t st = wf_sym_type(&eng->syms[si]);
            if (st == STT_FUNC)
            {
                c->fs_fn_used += 1u;
            }
            else if (st == STT_OBJECT || st == STT_TLS)
            {
                c->fs_var_used += 1u;
            }
        }
        for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
        {
            const uint32_t sk = wf_bind_sym_kind(eng->binds[id]);
            if (sk == WF_SYM_ENUM_CONST)
            {
                c->fs_enum_const += 1u;
            }
        }
        c->toks_file_scope = c->toks_expanded >= c->toks_func_body ? (c->toks_expanded - c->toks_func_body) : 0u;
    }
    if (BUSTER_UNLIKELY(built && eng->rec != NULL))
    {
        wf_rec_unit_finalize_cold(eng);
    }
#endif
    return built;
}

// ---------------------------------------------------------------------------
// #4961 M2.6c: batch preamble pool (see WfPrePool in compiler/engine.h).
// ---------------------------------------------------------------------------
enum
{
    WF_PRE_K_TABLE = 1,
    WF_PRE_K_FIELD = 2,
    WF_PRE_K_SPARSE = 3,
    WF_PRE_K_SET = 4,
    WF_PRE_K_SRC = 5,
    WF_PRE_K_ARR = 6,
    WF_PRE_K_SCALARS = 7,
};

enum
{
    WF_PT_MACROS = 0,
    WF_PT_MAC_FAST,
    WF_PT_MACRO_DEF_HASH,
    WF_PT_MACRO_FLAT_DEP,
    WF_PT_MACRO_IDENT_ID,
    WF_PT_MACRO_PDEP,
    WF_PT_MACRO_RAW_SPAN,
    WF_PT_PP_TOK_KIND,
    WF_PT_PP_TOK_LEN,
    WF_PT_PP_TOK_FLAGS,
    WF_PT_PP_TOK_DATA,
    WF_PT_PP_PARAM_IDS,
    WF_PT_PP_HS_POOL,
    WF_PT_PP_FLAT_DEPS,
    WF_PT_PP_PLAN_DEPS,
    WF_PT_PP_TMPLS,
    WF_PT_PP_BC,
    WF_PT_I64_POOL,
    WF_PT_I64_TYPE,
    WF_PT_I64_IS_LL,
    WF_PT_I64_SRC,
    WF_PT_ENUM_POOL,
    WF_PT_F64_POOL,
    WF_PT_F64_KIND,
    WF_PT_F64_LD_HI,
    WF_PT_F64_SRC,
    WF_PT_STRUCTS,
    WF_PT_LAZY_STRUCTS,
    WF_PT_STRUCT_FIELDS,
    WF_PT_ARR_INFO,
    WF_PT_ARR_HT_SLOTS,
    WF_PT_FN_SIGS,
    WF_PT_FN_SIG_EXT,
    WF_PT_LAZY_PROTOS,
    WF_PT_LAZY_TOK_K,
    WF_PT_LAZY_TOK_D,
    WF_PT_INL_DEFS,
    WF_PT_INL_PARAM_IDS,
    WF_PT_INL_PARAM_TYPES,
    WF_PT_INL_KIND,
    WF_PT_INL_DATA,
    WF_PT_HDR_CACHE,
    WF_PT_SYM_DIRTY,
    WF_PT_TAG_DIRTY,
    WF_PT_SYMS,
    WF_PT_DEFINED_BLOOM,
    // Identifier-indexed arrays and bit arrays, stored as sparse (index, value) lists.
    WF_PT_BINDS,
    WF_PT_TY_EXTRA,
    WF_PT_TAG_STRUCT,
    WF_PT_SYM_IDX,
    WF_PT_ASM_OFF,
    WF_PT_MAC_OF_IDENT,
    WF_PT_MAC_VER,
    WF_PT_FN_PROTO,
    WF_PT_IS_MACRO_BITS,
    WF_PT_IS_DEFINED_BITS,
    WF_PT_PLAN_DEP_BITS,
    WF_PT_TYPE_ROWS,
    WF_PT_LINK_LOG,
    WF_PT_REDECLARED,
    WF_PT_DEP_EXTRA,
    WF_PT_DEP_LOCAL,
    WF_PT_DEP_PARENT,
    WF_PT_COUNT,
};
_Static_assert(WF_PT_COUNT <= 64u, "WF_PT_* fits in uint64_t skip_mask");

// The table's current base: tables are resolved when a record is written back, never kept as pointers.
BUSTER_WF_COLD
static uint8_t* wf_pre_table_base(WfEngine* eng, uint32_t tab)
{
    uint8_t* base = NULL;
    switch (tab)
    {
        case WF_PT_MACROS: base = (uint8_t*)eng->macros; break;
        case WF_PT_MAC_FAST: base = (uint8_t*)eng->mac_fast; break;
        case WF_PT_MACRO_DEF_HASH: base = (uint8_t*)eng->macro_def_hash; break;
        case WF_PT_MACRO_FLAT_DEP: base = (uint8_t*)eng->macro_flat_dep; break;
        case WF_PT_MACRO_IDENT_ID: base = (uint8_t*)eng->macro_ident_id; break;
        case WF_PT_MACRO_PDEP: base = (uint8_t*)eng->macro_pdep; break;
        case WF_PT_MACRO_RAW_SPAN: base = (uint8_t*)eng->macro_raw_span; break;
        case WF_PT_PP_TOK_KIND: base = eng->pp_tok_kind; break;
        case WF_PT_PP_TOK_LEN: base = eng->pp_tok_len; break;
        case WF_PT_PP_TOK_FLAGS: base = eng->pp_tok_flags; break;
        case WF_PT_PP_TOK_DATA: base = (uint8_t*)eng->pp_tok_data; break;
        case WF_PT_PP_PARAM_IDS: base = (uint8_t*)eng->pp_param_ids; break;
        case WF_PT_PP_HS_POOL: base = (uint8_t*)eng->pp_hs_pool; break;
        case WF_PT_PP_FLAT_DEPS: base = (uint8_t*)eng->pp_flat_deps; break;
        case WF_PT_PP_PLAN_DEPS: base = (uint8_t*)eng->pp_plan_deps; break;
        case WF_PT_PP_TMPLS: base = (uint8_t*)eng->pp_tmpls; break;
        case WF_PT_PP_BC: base = (uint8_t*)eng->pp_bc; break;
        case WF_PT_I64_POOL: base = (uint8_t*)eng->i64_pool; break;
        case WF_PT_I64_TYPE: base = (uint8_t*)eng->i64_type; break;
        case WF_PT_I64_IS_LL: base = eng->i64_is_ll; break;
        case WF_PT_I64_SRC: base = (uint8_t*)eng->i64_src; break;
        case WF_PT_ENUM_POOL: base = (uint8_t*)eng->enum_const_pool; break;
        case WF_PT_F64_POOL: base = (uint8_t*)eng->f64_pool; break;
        case WF_PT_F64_KIND: base = eng->f64_kind; break;
        case WF_PT_F64_LD_HI: base = (uint8_t*)eng->f64_ld_hi; break;
        case WF_PT_F64_SRC: base = (uint8_t*)eng->f64_src; break;
        case WF_PT_STRUCTS: base = (uint8_t*)eng->structs; break;
        case WF_PT_LAZY_STRUCTS: base = (uint8_t*)eng->lazy_structs; break;
        case WF_PT_STRUCT_FIELDS: base = (uint8_t*)eng->struct_fields; break;
        case WF_PT_ARR_INFO: base = (uint8_t*)eng->arr_info; break;
        case WF_PT_ARR_HT_SLOTS: base = (uint8_t*)eng->arr_ht_slots; break;
        case WF_PT_FN_SIGS: base = (uint8_t*)eng->fn_sigs; break;
        case WF_PT_FN_SIG_EXT: base = (uint8_t*)eng->fn_sig_ext_words; break;
        case WF_PT_LAZY_PROTOS: base = (uint8_t*)eng->lazy_protos; break;
        case WF_PT_LAZY_TOK_K: base = eng->lazy_tok_k; break;
        case WF_PT_LAZY_TOK_D: base = (uint8_t*)eng->lazy_tok_d; break;
        case WF_PT_INL_DEFS: base = (uint8_t*)eng->inl_defs; break;
        case WF_PT_INL_PARAM_IDS: base = (uint8_t*)eng->inl_param_ids; break;
        case WF_PT_INL_PARAM_TYPES: base = (uint8_t*)eng->inl_param_types; break;
        case WF_PT_INL_KIND: base = eng->inl_kind; break;
        case WF_PT_INL_DATA: base = (uint8_t*)eng->inl_data; break;
        case WF_PT_HDR_CACHE: base = (uint8_t*)eng->hdr_cache; break;
        case WF_PT_SYM_DIRTY: base = (uint8_t*)eng->sym_dirty_ids; break;
        case WF_PT_TAG_DIRTY: base = (uint8_t*)eng->tag_dirty_ids; break;
        case WF_PT_SYMS: base = (uint8_t*)eng->syms; break;
        case WF_PT_DEFINED_BLOOM: base = (uint8_t*)eng->defined_bloom; break;
        case WF_PT_BINDS: base = (uint8_t*)eng->binds; break;
        case WF_PT_TY_EXTRA: base = (uint8_t*)eng->ident_ty_extra; break;
        case WF_PT_TAG_STRUCT: base = (uint8_t*)eng->tag_struct_id; break;
        case WF_PT_SYM_IDX: base = (uint8_t*)eng->ident_sym_idx; break;
        case WF_PT_ASM_OFF: base = (uint8_t*)eng->ident_asm_off; break;
        case WF_PT_MAC_OF_IDENT: base = (uint8_t*)eng->macro_of_ident; break;
        case WF_PT_MAC_VER: base = (uint8_t*)eng->ident_mac_ver; break;
        case WF_PT_FN_PROTO: base = (uint8_t*)eng->fn_proto_idx; break;
        case WF_PT_IS_MACRO_BITS: base = (uint8_t*)eng->is_macro_bits; break;
        case WF_PT_IS_DEFINED_BITS: base = (uint8_t*)eng->is_defined_bits; break;
        case WF_PT_PLAN_DEP_BITS: base = (uint8_t*)eng->pp_plan_dep_bits; break;
        case WF_PT_TYPE_ROWS: base = (uint8_t*)eng->types->slots; break;
        case WF_PT_LINK_LOG: base = (uint8_t*)eng->types->link_log; break;
        case WF_PT_REDECLARED: base = (uint8_t*)eng->types->redeclared; break;
        case WF_PT_DEP_EXTRA:
        {
            WfDepBuf* const d = wf_dep_ensure_cold(eng);
            base = d != NULL ? (uint8_t*)d->extra : NULL;
            break;
        }
        case WF_PT_DEP_LOCAL:
        {
            WfDepBuf* const d = wf_dep_ensure_cold(eng);
            base = d != NULL ? (uint8_t*)d->local : NULL;
            break;
        }
        case WF_PT_DEP_PARENT:
        {
            WfDepBuf* const d = wf_dep_ensure_cold(eng);
            base = d != NULL ? (uint8_t*)d->parent : NULL;
            break;
        }
        default: break;
    }
    return base;
}

// The shortest canonical directive is "#include <a>\n". Record its
// cumulative hash and physical end while scanning the source once.
typedef struct WfPreLine WfPreLine;
struct WfPreLine
{
    uint32_t hash;
    uint16_t len;
    uint16_t skip;
};

typedef struct WfPreBounds WfPreBounds;
struct WfPreBounds
{
    uint32_t first_quoted;
    uint32_t count;
    WfPreLine lines[BUSTER_WF_PRE_MAX_BLOCK / 13u];
};
_Static_assert(BUSTER_WF_PRE_SCAN_BYTES <= UINT16_MAX && BUSTER_WF_PRE_MAX_BLOCK <= UINT16_MAX, "preamble offsets");
_Static_assert((BUSTER_WF_PRE_MAX_ENTRIES & (BUSTER_WF_PRE_MAX_ENTRIES - 1u)) == 0u &&
               BUSTER_WF_PRE_MAX_ENTRIES <= UINT16_MAX, "preamble index capacity");

typedef struct WfPreHoist WfPreHoist;
struct WfPreHoist
{
    uint32_t off;
    uint32_t len;
    uint32_t hash;
};

static inline bool wf_pre_ident_start(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

// Skip optional trailing spaces and inline comments up to '\n'. Returns offset of '\n', or lim on failure.
BUSTER_WF_COLD
static uint32_t wf_pre_scan_line_tail(const uint8_t* s, uint32_t t, uint32_t lim)
{
    bool tail = true;
    while (tail && t < lim && s[t] != '\n')
    {
        if (s[t] == ' ' || s[t] == '\t' || s[t] == '\r')
        {
            t += 1u;
        }
        else if (s[t] == '/' && t + 1u < lim && s[t + 1u] == '/')
        {
            while (t < lim && s[t] != '\n')
            {
                t += 1u;
            }
            tail = t > 0u && !(t < lim && wf_newline_escaped(s, 0u, t + 1u));
        }
        else if (s[t] == '/' && t + 1u < lim && s[t + 1u] == '*')
        {
            uint32_t k = t + 2u;
            while (k + 1u < lim && s[k] != '\n' && !(s[k] == '*' && s[k + 1u] == '/'))
            {
                k += 1u;
            }
            tail = k + 1u < lim && s[k] == '*';
            t = k + 2u;
        }
        else
        {
            tail = false;
        }
    }
    return (tail && t < lim && s[t] == '\n') ? t : lim;
}

// The unit's leading block: whitespace, whole comments, simple object-like `#define` lines, and plain `#include` lines,
// up to the first other text. Empty `#define NAME` lines before the first `#include` that have never been tested by
// headers (and are not predefined) are hoisted out of `canon` and verified against the captured touched bloom on
// restore. Returns the physical end just past the last `#include` line; 0 when there is no `#include`.
BUSTER_WF_COLD
static uint32_t wf_pre_block_scan_ex(const WfEngine* eng, const WfPrePool* pool, const uint8_t* s, uint64_t n,
                                     uint8_t* canon, uint32_t* canon_len, bool* has_quoted, WfPreBounds* bounds,
                                     WfPreHoist* hoists, uint32_t* hoist_count)
{
    const uint32_t lim = n < (uint64_t)BUSTER_WF_PRE_SCAN_BYTES ? (uint32_t)n : BUSTER_WF_PRE_SCAN_BYTES;
    uint32_t pos = 0u;
    uint32_t end = 0u;
    uint32_t end_clen = 0u;
    uint32_t hash = 0u;
    uint32_t hcnt = 0u;
    if (bounds != NULL)
    {
        bounds->first_quoted = UINT32_MAX;
        bounds->count = 0u;
    }
    uint32_t clen = 0u;
    bool quoted = false;
    bool more = true;
    while (more && pos < lim)
    {
        const uint8_t c = s[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v')
        {
            pos += 1u;
        }
        else if (c == '/' && pos + 1u < lim && s[pos + 1u] == '/')
        {
            uint32_t eol = pos + 2u;
            while (eol < lim && s[eol] != '\n')
            {
                eol += 1u;
            }
            more = eol < lim && !wf_newline_escaped(s, 0u, eol + 1u);
            pos = eol + 1u;
        }
        else if (c == '/' && pos + 1u < lim && s[pos + 1u] == '*')
        {
            uint32_t q = pos + 2u;
            while (q + 1u < lim && !(s[q] == '*' && (s[q + 1u] == '/' || s[q + 1u] == '\\')))
            {
                q += 1u;
            }
            more = q + 1u < lim && s[q + 1u] == '/'; // a splice may cut the `*/` (#5969): the block ends there
            pos = q + 2u;
        }
        else if (c == '#')
        {
            uint32_t p = pos + 1u;
            while (p < lim && (s[p] == ' ' || s[p] == '\t'))
            {
                p += 1u;
            }
            if (p + 7u <= lim && memcmp(s + p, "include", 7u) == 0 &&
                (p + 7u == lim || !wf_ident_char_lut[s[p + 7u]]))
            {
                p += 7u;
                while (p < lim && (s[p] == ' ' || s[p] == '\t'))
                {
                    p += 1u;
                }
                const uint8_t open = p < lim ? s[p] : 0u;
                const uint8_t close = open == '"' ? (uint8_t)'"' : (open == '<' ? (uint8_t)'>' : 0u);
                bool okl = close != 0u;
                const uint32_t name = p + 1u;
                uint32_t q = name;
                while (okl && q < lim && s[q] != close && s[q] != '\n')
                {
                    q += 1u;
                }
                okl = okl && q < lim && s[q] == close && q > name;
                const uint32_t t = okl ? wf_pre_scan_line_tail(s, q + 1u, lim) : lim;
                const uint32_t nlen = q - name;
                okl = okl && t < lim && clen + nlen + 12u <= BUSTER_WF_PRE_MAX_BLOCK &&
                      (bounds == NULL || bounds->count < (uint32_t)(sizeof(bounds->lines) / sizeof(bounds->lines[0])));
                if (okl)
                {
                    memcpy(canon + clen, "#include ", 9u);
                    clen += 9u;
                    canon[clen] = open;
                    memcpy(canon + clen + 1u, s + name, nlen);
                    canon[clen + 1u + nlen] = close;
                    canon[clen + 2u + nlen] = '\n';
                    clen += nlen + 3u;
                    const uint32_t line_len = nlen + 12u;
                    hash = hash * UINT32_C(0x9e3779b9) + wf_hash_long(canon + clen - line_len, line_len);
                    if (bounds != NULL)
                    {
                        if (!quoted && open == '"')
                        {
                            bounds->first_quoted = clen;
                        }
                        WfPreLine* const line = &bounds->lines[bounds->count++];
                        line->hash = hash;
                        line->len = (uint16_t)clen;
                        line->skip = (uint16_t)(t + 1u);
                    }
                    quoted = quoted || open == '"';
                    pos = t + 1u;
                    end = pos;
                    end_clen = clen;
                }
                more = okl;
            }
            else if (eng != NULL && p + 6u <= lim && memcmp(s + p, "define", 6u) == 0 &&
                     p + 6u < lim && (s[p + 6u] == ' ' || s[p + 6u] == '\t'))
            {
                p += 6u;
                while (p < lim && (s[p] == ' ' || s[p] == '\t'))
                {
                    p += 1u;
                }
                const uint32_t name = p;
                bool okl = p < lim && wf_pre_ident_start(s[p]);
                while (okl && p < lim && wf_ident_char_lut[s[p]] != 0u)
                {
                    p += 1u;
                }
                const uint32_t nlen = p - name;
                okl = okl && nlen >= 1u && nlen <= 128u && p < lim &&
                      (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n' || s[p] == '/');
                uint32_t vs = p;
                while (okl && vs < lim && (s[vs] == ' ' || s[vs] == '\t'))
                {
                    vs += 1u;
                }
                uint32_t ve = vs;
                uint32_t t = lim;
                if (okl)
                {
                    // Scan simple object-like value until comment or newline; reject backslash, #, quotes, and __*.
                    while (ve < lim && s[ve] != '\n' && s[ve] != '\r')
                    {
                        const uint8_t vc = s[ve];
                        if (vc == '/' && ve + 1u < lim && (s[ve + 1u] == '/' || s[ve + 1u] == '*'))
                        {
                            break;
                        }
                        if (vc == '\\' || vc == '#' || vc == '"' || vc == '\'' ||
                            (vc == '%' && ve + 1u < lim && s[ve + 1u] == ':') ||
                            (vc == '_' && ve + 1u < lim && s[ve + 1u] == '_'))
                        {
                            okl = false;
                            break;
                        }
                        ve += 1u;
                    }
                    if (okl)
                    {
                        t = wf_pre_scan_line_tail(s, ve, lim);
                        okl = t < lim;
                    }
                    while (okl && ve > vs && (s[ve - 1u] == ' ' || s[ve - 1u] == '\t'))
                    {
                        ve -= 1u;
                    }
                }
                const uint32_t vlen = ve - vs;
                if (okl)
                {
                    bool hoisted = false;
                    if (end == 0u && vlen == 0u && hoists != NULL && hcnt < BUSTER_WF_PRE_MAX_HOIST)
                    {
                        const uint32_t nh = wf_pre_name_hash(s + name, nlen);
                        const bool tested = pool != NULL && wf_pre_bloom_has(pool->hdr_tested_bloom, nh, nlen);
                        const uint32_t eid = wf_lookup_ident_ro_len_hash(eng, s + name, nlen, nh);
                        const WfPredefSnap* const ps_scan = eng != NULL ? eng->predef_snap : NULL;
                        const uint64_t* const def_bits = (ps_scan != NULL && ps_scan->valid)
                                                             ? ps_scan->is_defined_bits
                                                             : (eng != NULL ? eng->is_defined_bits : NULL);
                        const uint32_t def_lim = (ps_scan != NULL && ps_scan->valid)
                                                     ? (ps_scan->ident_count + 1u)
                                                     : BUSTER_WF_MAX_IDENTS;
                        const bool is_predef = def_bits != NULL && eid != 0u && eid < def_lim &&
                                               (((def_bits[eid >> 6] >> (eid & 63u)) & 1u) != 0u);
                        if (!tested && !is_predef)
                        {
                            hoists[hcnt++] = (WfPreHoist){
                                .off = name,
                                .len = nlen,
                                .hash = nh,
                            };
                            hoisted = true;
                        }
                    }
                    if (!hoisted)
                    {
                        const uint32_t line_len = 8u + nlen + (vlen > 0u ? (1u + vlen) : 0u) + 1u;
                        okl = clen + line_len <= BUSTER_WF_PRE_MAX_BLOCK;
                        if (okl)
                        {
                            memcpy(canon + clen, "#define ", 8u);
                            uint32_t w = clen + 8u;
                            memcpy(canon + w, s + name, nlen);
                            w += nlen;
                            if (vlen > 0u)
                            {
                                canon[w++] = ' ';
                                memcpy(canon + w, s + vs, vlen);
                                w += vlen;
                            }
                            canon[w++] = '\n';
                            hash = hash * UINT32_C(0x9e3779b9) + wf_hash_long(canon + clen, line_len);
                            clen = w;
                        }
                    }
                    if (okl)
                    {
                        pos = t + 1u;
                    }
                }
                more = okl;
            }
            else
            {
                more = false;
            }
        }
        else
        {
            more = false;
        }
    }
    *canon_len = end != 0u ? end_clen : 0u;
    *has_quoted = quoted;
    if (hoist_count != NULL)
    {
        *hoist_count = end != 0u ? hcnt : 0u;
    }
    return end;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static uint32_t wf_pre_block_scan(const uint8_t* s, uint64_t n, uint8_t* canon, uint32_t* canon_len, bool* has_quoted, WfPreBounds* bounds)
{
    return wf_pre_block_scan_ex(NULL, NULL, s, n, canon, canon_len, has_quoted, bounds, NULL, NULL);
}

BUSTER_WF_COLD
static uint64_t wf_pre_config_hash(const WfEngine* eng)
{
    uint64_t h = wf_predef_cfg_hash_cold(eng) ^ (eng->pp_nostdinc ? UINT64_C(0x9e3779b97f4a7c15) : 0u);
    h = (h ^ ((uint64_t)eng->inc_quote_count | ((uint64_t)eng->inc_isystem_count << 16) | ((uint64_t)eng->inc_after_count << 32))) * UINT64_C(0x100000001b3);
    for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
    {
        const char* const ds = eng->inc_dirs[d];
        if (ds != NULL)
        {
            for (const uint8_t* p = (const uint8_t*)ds; *p != 0u; p += 1u)
            {
                h = (h ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
            }
        }
        h = (h ^ UINT64_C(0xff)) * UINT64_C(0x100000001b3);
    }
    return h;
}

// A cheap stand-in for the configuration: drivers set their option strings once, so the counts, flags and string
// addresses change exactly when wf_pre_config_hash would need recomputing.
BUSTER_WF_COLD
static uint64_t wf_pre_config_print(const WfEngine* eng)
{
    uint64_t h = (uint64_t)eng->inc_dir_count | ((uint64_t)eng->cli_define_count << 16) | ((uint64_t)eng->cli_undef_count << 32) |
                 ((uint64_t)eng->pp_strict_ansi << 48) | ((uint64_t)eng->pp_nostdinc << 49);
    h = (h ^ ((uint64_t)eng->inc_quote_count | ((uint64_t)eng->inc_isystem_count << 16) | ((uint64_t)eng->inc_after_count << 32))) * UINT64_C(0x9e3779b97f4a7c15);
    for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
    {
        h = (h ^ (uint64_t)(uintptr_t)eng->inc_dirs[d]) * UINT64_C(0x9e3779b97f4a7c15);
    }
    for (uint32_t d = 0u; d < eng->cli_define_count; d += 1u)
    {
        h = (h ^ (uint64_t)(uintptr_t)eng->cli_defines[d]) * UINT64_C(0x9e3779b97f4a7c15);
    }
    for (uint32_t d = 0u; d < eng->cli_undef_count; d += 1u)
    {
        h = (h ^ (uint64_t)(uintptr_t)eng->cli_undefs[d]) * UINT64_C(0x9e3779b97f4a7c15);
    }
    return h | 1u;
}

BUSTER_WF_COLD
static void wf_pre_note_refusal(WfPrePool* pool, const char* why)
{
    pool->refused += 1u;
    uint32_t i = 0u;
    while (i < pool->reason_count && pool->reasons[i] != why)
    {
        i += 1u;
    }
    if (i == pool->reason_count && i < BUSTER_WF_PRE_MAX_REASONS)
    {
        pool->reasons[i] = why;
        pool->reason_hits[i] = 0u;
        pool->reason_count += 1u;
    }
    if (i < pool->reason_count)
    {
        pool->reason_hits[i] += 1u;
    }
}

// Appends one record; false when the store is full. A table record's arg is the byte offset it is written back at.
BUSTER_WF_COLD
static bool wf_pre_put(WfPrePool* pool, uint8_t kind, uint8_t tab, uint32_t arg, const void* src, uint32_t len)
{
    const uint64_t need = (uint64_t)sizeof(WfPreRec) + (((uint64_t)len + 15u) & ~UINT64_C(15));
    const bool ok = len == 0u || pool->store_used + need <= BUSTER_WF_PRE_STORE_BYTES;
    if (ok && len != 0u)
    {
        WfPreRec* const r = (WfPreRec*)(pool->store + pool->store_used);
        *r = (WfPreRec){
            .kind = kind,
            .tab = tab,
            .elem = 0u,
            .len = len,
            .arg = arg,
            .pad = 0u,
        };
        memcpy(r + 1, src, len);
        pool->store_used += need;
    }
    return ok;
}

// One sparse record from n (index, value) pairs.
BUSTER_WF_COLD
static bool wf_pre_put_pairs(WfPrePool* pool, uint8_t tab, uint32_t elem, const uint32_t* ids, const uint8_t* vals, uint32_t n)
{
    bool ok = true;
    if (n != 0u)
    {
        const uint32_t ids_bytes = ((n * 4u) + 7u) & ~7u;
        const uint32_t len = ids_bytes + n * elem;
        const uint64_t need = (uint64_t)sizeof(WfPreRec) + (((uint64_t)len + 15u) & ~UINT64_C(15));
        ok = pool->store_used + need <= BUSTER_WF_PRE_STORE_BYTES;
        if (ok)
        {
            WfPreRec* const r = (WfPreRec*)(pool->store + pool->store_used);
            *r = (WfPreRec){
                .kind = WF_PRE_K_SPARSE,
                .tab = tab,
                .elem = (uint16_t)elem,
                .len = len,
                .arg = n,
                .pad = 0u,
            };
            memcpy(r + 1, ids, (size_t)n * 4u);
            memcpy((uint8_t*)(r + 1) + ids_bytes, vals, (size_t)n * elem);
            pool->store_used += need;
        }
    }
    return ok;
}

// Elements of `cur` (n of `elem` bytes) that differ from the state reset leaves, as one sparse record: n indices, then
// the values at the next 8-byte boundary. The reset state is `ref` below ref_n and zero above. One pass of masked
// 64-byte loads and AVX-512 compares; the few differing indices come out of the masks. When the pairs would not be
// smaller than the n elements, those are written as one dense record instead.
BUSTER_WF_COLD
static bool wf_pre_put_sparse(WfPrePool* pool, uint8_t tab, uint32_t elem, const uint8_t* restrict cur,
                              const uint8_t* restrict ref, uint32_t ref_n, uint32_t n)
{
    uint32_t* const restrict ids = (uint32_t*)pool->scratch;
    uint8_t* const restrict vals = pool->scratch + (size_t)BUSTER_WF_MAX_IDENTS * 4u;
    const uint32_t per = 64u / elem;
    const __m512i vzero = _mm512_setzero_si512();
    uint32_t w = 0u;
    uint32_t i = 0u;
    if (ref != NULL && ref_n > 0u)
    {
        const uint32_t rlim = ref_n < n ? ref_n : n;
        for (; i + per <= rlim; i += per)
        {
            const __m512i a = _mm512_loadu_si512((const void*)(cur + (size_t)i * elem));
            const __m512i b = _mm512_loadu_si512((const void*)(ref + (size_t)i * elem));
            uint64_t m = 0u;
            if (elem == 1u)
            {
                m = (uint64_t)_mm512_cmpneq_epi8_mask(a, b);
            }
            else if (elem == 2u)
            {
                m = (uint64_t)_mm512_cmpneq_epi16_mask(a, b);
            }
            else if (elem == 4u)
            {
                m = (uint64_t)_mm512_cmpneq_epi32_mask(a, b);
            }
            else
            {
                m = (uint64_t)_mm512_cmpneq_epi64_mask(a, b);
            }
            while (m != 0u)
            {
                const uint32_t k = (uint32_t)__builtin_ctzll(m);
                m &= m - 1u;
                ids[w] = i + k;
                memcpy(vals + (size_t)w * elem, cur + (size_t)(i + k) * elem, elem);
                w += 1u;
            }
        }
        if (i < rlim)
        {
            const uint32_t bytes = (n - i < per ? n - i : per) * elem;
            const __mmask64 lm = bytes >= 64u ? ~(__mmask64)0 : (((__mmask64)1 << bytes) - 1u);
            const uint32_t rbytes = (rlim - i) * elem;
            const __mmask64 rm = (((__mmask64)1 << rbytes) - 1u) & lm;
            const __m512i a = _mm512_maskz_loadu_epi8(lm, cur + (size_t)i * elem);
            const __m512i b = _mm512_maskz_loadu_epi8(rm, ref + (size_t)i * elem);
            uint64_t m = 0u;
            if (elem == 1u)
            {
                m = (uint64_t)_mm512_cmpneq_epi8_mask(a, b);
            }
            else if (elem == 2u)
            {
                m = (uint64_t)_mm512_cmpneq_epi16_mask(a, b);
            }
            else if (elem == 4u)
            {
                m = (uint64_t)_mm512_cmpneq_epi32_mask(a, b);
            }
            else
            {
                m = (uint64_t)_mm512_cmpneq_epi64_mask(a, b);
            }
            while (m != 0u)
            {
                const uint32_t k = (uint32_t)__builtin_ctzll(m);
                m &= m - 1u;
                ids[w] = i + k;
                memcpy(vals + (size_t)w * elem, cur + (size_t)(i + k) * elem, elem);
                w += 1u;
            }
            i += per;
        }
    }
    for (; i + per <= n; i += per)
    {
        const __m512i a = _mm512_loadu_si512((const void*)(cur + (size_t)i * elem));
        uint64_t m = 0u;
        if (elem == 1u)
        {
            m = (uint64_t)_mm512_test_epi8_mask(a, a);
        }
        else if (elem == 2u)
        {
            m = (uint64_t)_mm512_test_epi16_mask(a, a);
        }
        else if (elem == 4u)
        {
            m = (uint64_t)_mm512_test_epi32_mask(a, a);
        }
        else
        {
            m = (uint64_t)_mm512_cmpneq_epi64_mask(a, vzero);
        }
        while (m != 0u)
        {
            const uint32_t k = (uint32_t)__builtin_ctzll(m);
            m &= m - 1u;
            ids[w] = i + k;
            memcpy(vals + (size_t)w * elem, cur + (size_t)(i + k) * elem, elem);
            w += 1u;
        }
    }
    if (i < n)
    {
        const uint32_t bytes = (n - i) * elem;
        const __mmask64 lm = (((__mmask64)1 << bytes) - 1u);
        const __m512i a = _mm512_maskz_loadu_epi8(lm, cur + (size_t)i * elem);
        uint64_t m = 0u;
        if (elem == 1u)
        {
            m = (uint64_t)_mm512_test_epi8_mask(a, a);
        }
        else if (elem == 2u)
        {
            m = (uint64_t)_mm512_test_epi16_mask(a, a);
        }
        else if (elem == 4u)
        {
            m = (uint64_t)_mm512_test_epi32_mask(a, a);
        }
        else
        {
            m = (uint64_t)_mm512_cmpneq_epi64_mask(a, vzero);
        }
        while (m != 0u)
        {
            const uint32_t k = (uint32_t)__builtin_ctzll(m);
            m &= m - 1u;
            ids[w] = i + k;
            memcpy(vals + (size_t)w * elem, cur + (size_t)(i + k) * elem, elem);
            w += 1u;
        }
    }
    const uint64_t pair_bytes = (((uint64_t)w * 4u + 7u) & ~UINT64_C(7)) + (uint64_t)w * elem;
    const bool dense = w != 0u && pair_bytes >= (uint64_t)n * elem;
    return dense ? wf_pre_put(pool, WF_PRE_K_TABLE, tab, 0u, cur, n * elem) : wf_pre_put_pairs(pool, tab, elem, ids, vals, w);
}

static inline bool wf_pre_put_tail(WfPrePool* pool, uint8_t tab, const uint8_t* cur, uint32_t ref_bytes, uint32_t cur_bytes)
{
    bool result;
    if (cur_bytes <= ref_bytes)
    {
        result = true;
    }
    else
    {
        result = wf_pre_put(pool, WF_PRE_K_TABLE, tab, ref_bytes, cur + ref_bytes, cur_bytes - ref_bytes);
    }
    return result;
}

// A table whose first ref_bytes reset restores from the predefine snapshot (`ref`): those bytes as the 8-byte words
// that differ from the snapshot's, and the rest, up to cur_bytes, as one dense record. The dense part starts after the
// last whole word, or after the snapshot's part when its bytes past that word are unchanged.
BUSTER_WF_COLD
static bool wf_pre_put_over_snap(WfPrePool* pool, uint8_t tab, const uint8_t* cur, const uint8_t* ref, uint32_t ref_bytes, uint32_t cur_bytes)
{
    const uint32_t lim = ref_bytes < cur_bytes ? ref_bytes : cur_bytes;
    const uint32_t words = lim >> 3;
    const uint32_t split = words << 3;
    const uint32_t from = split < lim && memcmp(cur + split, ref + split, lim - split) == 0 ? lim : split;
    bool ok = wf_pre_put_sparse(pool, tab, 8u, cur, ref, words, words);
    if (cur_bytes > from)
    {
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, tab, from, cur + from, cur_bytes - from);
    }
    return ok;
}

#define BUSTER_WF_PRE_FIELD(pool, eng, f) wf_pre_put((pool), WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, f), &(eng)->f, (uint32_t)sizeof((eng)->f))

BUSTER_WF_COLD
static void wf_pre_pack_scalars_cold(const WfEngine* eng, WfPreScalars* out)
{
    memset(out, 0, sizeof(*out));
    out->macro_count = eng->macro_count;
    out->pp_tok_used = eng->pp_tok_used;
    out->pp_param_used = eng->pp_param_used;
    out->pp_hs_used = eng->pp_hs_used;
    out->pp_flat_dep_used = eng->pp_flat_dep_used;
    out->pp_plan_dep_used = eng->pp_plan_dep_used;
    out->pp_tmpl_used = eng->pp_tmpl_used;
    out->pp_bc_used = eng->pp_bc_used;
    out->i64_count = eng->i64_count;
    out->enum_const_count = eng->enum_const_count;
    out->f64_count = eng->f64_count;
    out->struct_count = eng->struct_count;
    out->struct_field_count = eng->struct_field_count;
    out->arr_count = eng->arr_count;
    out->fn_sig_count = eng->fn_sig_count;
    out->fn_sig_ext_used = eng->fn_sig_ext_used;
    out->vec_type_count = eng->vec_type_count;
    out->lazy_proto_count = eng->lazy_proto_count;
    out->lazy_tok_used = eng->lazy_tok_used;
    out->inl_def_count = eng->inl_def_count;
    out->inl_param_used = eng->inl_param_used;
    out->inl_tok_used = eng->inl_tok_used;
    out->inl_data_used = eng->inl_data_used;
    out->hdr_cache_count = eng->hdr_cache_count;
    out->memb_dirty_count = eng->memb_dirty_count;
    out->sym_dirty_count = eng->sym_dirty_count;
    out->tag_dirty_count = eng->tag_dirty_count;
    out->sym_count = eng->sym_count;
    out->local_sym_count = eng->local_sym_count;
    out->pp_macro_gen = eng->pp_macro_gen;
    out->pp_counter = eng->pp_counter;
    out->va_list_type = eng->va_list_type;
    out->decl_vec_size = eng->decl_vec_size;
    out->decl_attr_align = eng->decl_attr_align;
    out->decl_alias_target_id = eng->decl_alias_target_id;
    out->keep_fn_count = eng->keep_fn_count;
    out->attr_weak_count = eng->attr_weak_count;
    out->init_fn_count = eng->init_fn_count;
    out->sec_obj_count = eng->sec_obj_count;
    out->fn_align_count = eng->fn_align_count;
    out->type_row_count = eng->type_row_count;
    out->stand_in_count = eng->stand_in_count;
    out->ptr_assign_cold = eng->ptr_assign_cold;
    out->link_log_count = eng->link_log_count;
    out->redeclared_count = eng->redeclared_count;
    out->cond_ran_mask = eng->cond_ran_mask;
    out->pragma_pack = eng->pragma_pack;
    out->pragma_pack_sp = eng->pragma_pack_sp;
    memcpy(out->pragma_pack_stk, eng->pragma_pack_stk, sizeof(out->pragma_pack_stk));
    out->pragma_visibility = eng->pragma_visibility;
    out->pragma_visibility_sp = eng->pragma_visibility_sp;
    memcpy(out->pragma_visibility_stk, eng->pragma_visibility_stk, sizeof(out->pragma_visibility_stk));
    out->pragma_fenv_access = eng->pragma_fenv_access;
    out->last_type_code = eng->last_type_code;
    out->cond_active_cidx = eng->cond_active_cidx;
    out->cond_active_inc_depth = eng->cond_active_inc_depth;
    out->has_macros = eng->has_macros;
    out->has_defines = eng->has_defines;
    out->has_asm_renames = eng->has_asm_renames;
    out->decl_is_weak = eng->decl_is_weak;
    out->decl_is_inline = eng->decl_is_inline;
    out->decl_is_gnu_inline = eng->decl_is_gnu_inline;
    out->decl_is_tls = eng->decl_is_tls;
    out->decl_is_packed = eng->decl_is_packed;
    out->inl_has_nonstatic = eng->inl_has_nonstatic;
    out->inl_has_c99 = eng->inl_has_c99;
    out->fn_defined_again = eng->fn_defined_again;
    out->has_half_float_typedef = eng->has_half_float_typedef;
    const uint32_t hcc = eng->hdr_cache_count;
    const WfHdrCacheEntry* const hc = eng->hdr_cache;
    for (uint32_t ci = 0u; ci < hcc; ci += 1u)
    {
        const int16_t vi = hc[ci].vfs_idx;
        if (vi >= 0 && vi < 1024)
        {
            const uint32_t uvi = (uint32_t)vi;
            const uint64_t b = UINT64_C(1) << (uvi & 63u);
            out->hdr_vfs_seen[uvi >> 6] |= b;
            if (hc[ci].pragma_once)
            {
                out->hdr_vfs_po[uvi >> 6] |= b;
            }
        }
    }
}

BUSTER_WF_COLD
static void wf_pre_apply_scalars_cold(WfEngine* eng, const WfPreScalars* sc)
{
    eng->macro_count = sc->macro_count;
    eng->pp_tok_used = sc->pp_tok_used;
    eng->pp_param_used = sc->pp_param_used;
    eng->pp_hs_used = sc->pp_hs_used;
    eng->pp_flat_dep_used = sc->pp_flat_dep_used;
    eng->pp_plan_dep_used = sc->pp_plan_dep_used;
    eng->pp_tmpl_used = sc->pp_tmpl_used;
    eng->pp_bc_used = sc->pp_bc_used;
    eng->i64_count = sc->i64_count;
    eng->enum_const_count = sc->enum_const_count;
    eng->f64_count = sc->f64_count;
    eng->struct_count = sc->struct_count;
    eng->struct_field_count = sc->struct_field_count;
    eng->arr_count = sc->arr_count;
    eng->fn_sig_count = sc->fn_sig_count;
    eng->fn_sig_ext_used = sc->fn_sig_ext_used;
    eng->vec_type_count = sc->vec_type_count;
    eng->lazy_proto_count = sc->lazy_proto_count;
    eng->lazy_tok_used = sc->lazy_tok_used;
    eng->inl_def_count = sc->inl_def_count;
    eng->inl_param_used = sc->inl_param_used;
    eng->inl_tok_used = sc->inl_tok_used;
    eng->inl_data_used = sc->inl_data_used;
    eng->hdr_cache_count = sc->hdr_cache_count;
    eng->memb_dirty_count = sc->memb_dirty_count;
    eng->sym_dirty_count = sc->sym_dirty_count;
    eng->tag_dirty_count = sc->tag_dirty_count;
    eng->sym_count = sc->sym_count;
    eng->local_sym_count = sc->local_sym_count;
    eng->pp_macro_gen = sc->pp_macro_gen;
    eng->pp_counter = sc->pp_counter;
    eng->va_list_type = sc->va_list_type;
    eng->decl_vec_size = sc->decl_vec_size;
    eng->decl_attr_align = sc->decl_attr_align;
    eng->decl_alias_target_id = sc->decl_alias_target_id;
    eng->keep_fn_count = sc->keep_fn_count;
    eng->attr_weak_count = sc->attr_weak_count;
    eng->init_fn_count = sc->init_fn_count;
    eng->sec_obj_count = sc->sec_obj_count;
    eng->fn_align_count = sc->fn_align_count;
    eng->type_row_count = sc->type_row_count;
    eng->stand_in_count = sc->stand_in_count;
    eng->ptr_assign_cold = sc->ptr_assign_cold;
    eng->link_log_count = sc->link_log_count;
    eng->redeclared_count = sc->redeclared_count;
    eng->cond_ran_mask = sc->cond_ran_mask;
    eng->pragma_pack = sc->pragma_pack;
    eng->pragma_pack_sp = sc->pragma_pack_sp;
    if (sc->pragma_pack_sp != 0u)
    {
        memcpy(eng->pragma_pack_stk, sc->pragma_pack_stk, sizeof(eng->pragma_pack_stk));
    }
    eng->pragma_visibility = sc->pragma_visibility;
    eng->pragma_visibility_sp = sc->pragma_visibility_sp;
    if (sc->pragma_visibility_sp != 0u)
    {
        memcpy(eng->pragma_visibility_stk, sc->pragma_visibility_stk, sizeof(eng->pragma_visibility_stk));
    }
    eng->pragma_fenv_access = sc->pragma_fenv_access;
    eng->last_type_code = sc->last_type_code;
    eng->cond_active_cidx = sc->cond_active_cidx;
    eng->cond_active_inc_depth = sc->cond_active_inc_depth;
    eng->has_macros = sc->has_macros;
    eng->has_defines = sc->has_defines;
    eng->has_asm_renames = sc->has_asm_renames;
    eng->decl_is_weak = sc->decl_is_weak;
    eng->decl_is_inline = sc->decl_is_inline;
    eng->decl_is_gnu_inline = sc->decl_is_gnu_inline;
    eng->decl_is_tls = sc->decl_is_tls;
    eng->decl_is_packed = sc->decl_is_packed;
    eng->inl_has_nonstatic = sc->inl_has_nonstatic;
    eng->inl_has_c99 = sc->inl_has_c99;
    eng->fn_defined_again = sc->fn_defined_again;
    eng->has_half_float_typedef = sc->has_half_float_typedef;
    eng->in_tile_lazy = false;
    eng->has_in_tile_lazy = false;
    eng->multi_tile = false;
    const uint32_t vc = eng->vfs_count < 1024u ? eng->vfs_count : 1024u;
    const size_t vfs_bw = (size_t)((vc + 63u) >> 6) * sizeof(uint64_t);
    if (vfs_bw != 0u)
    {
        memcpy(eng->hdr_vfs_seen, sc->hdr_vfs_seen, vfs_bw);
        memcpy(eng->hdr_vfs_po, sc->hdr_vfs_po, vfs_bw);
    }
}

BUSTER_WF_COLD
static void wf_pre_snapshot_sticky_hwm_cold(WfEngine* eng, WfPrePool* pool, bool pack_scalars)
{
    WfPreSticky* const st = &pool->sticky;
    if (pack_scalars)
    {
        wf_pre_pack_scalars_cold(eng, &st->hwm);
    }
    st->hwm_bind_dirty = eng->bind_dirty_count;
    st->hwm_ty_extra_dirty = eng->ty_extra_dirty_count;
    st->hwm_asm_dirty = eng->asm_dirty_count;
    st->hwm_asm_str_top = eng->asm_str_top;
    st->hwm_hdr_ang = eng->hdr_ang_count;
    st->sticky_src_hwm = eng->last_pre_ent != NULL ? eng->last_pre_ent->src_hwm : 0u;
    st->sticky_i64_src_hwm = eng->i64_count;
    st->sticky_f64_src_hwm = eng->f64_count;
    st->sticky_bloom_adds = 0u;
    st->undo_bind_cnt = 0u;
    st->undo_proto_cnt = 0u;
    st->undo_sym_cnt = 0u;
    st->undo_tag_cnt = 0u;
    st->undo_ty_extra_cnt = 0u;
    st->undo_asm_cnt = 0u;
    st->undo_struct_cnt = 0u;
    st->undo_fn_sig_cnt = 0u;
    st->undo_undef_cnt = 0u;
    st->post_memb_cnt = 0u;
    eng->pre_hwm_lazy_proto = eng->lazy_proto_count;
    eng->pre_hwm_type_row = eng->type_row_count;
    eng->pre_sticky_tainted = false;
    eng->pre_mat_active_sid = 0u;
    if (eng->sym_count <= BUSTER_WF_PRE_SAVED_SYMS)
    {
        if (eng->sym_count > 1u)
        {
            memcpy(st->saved_syms, eng->syms, (size_t)eng->sym_count * sizeof(WfObjSym));
        }
    }
    else
    {
        eng->pre_sticky_tainted = true;
    }
}

// The capture of a compiled preamble pseudo-unit. Refuses (returns why) when the preamble left anything a restore cannot
// stand for. Ends with the engine reset, which the identifier diff needs.
BUSTER_WF_COLD
static const char* wf_pre_capture_cold(WfEngine* eng, WfPrePool* pool, WfPreEntry* ent)
{
    const char* why = NULL;
    if (eng->failed || eng->eof_unconsumed != 0u || eng->carry_brace != 0u || eng->carry_paren != 0u)
    {
        why = "the preamble failed or ended inside an item";
    }
    else if ((eng->text_used | eng->rodata_used | eng->data_used | eng->bss_used | eng->tdata_used | eng->tbss_used) != 0u)
    {
        why = "the preamble emitted section bytes";
    }
    else if (eng->reloc_count != 0u || eng->data_reloc_count != 0u || eng->sym_alias_count != 0u)
    {
        why = "the preamble made relocations or symbol aliases";
    }
    else if (eng->const_not_null_count != 0u)
    {
        why = "a constant of the preamble took an address for one that isn't null";
    }
    else if (eng->fn_fixup_count != 0u || eng->label_data_fixup_count != 0u || eng->label_count != 0u || eng->patch_count != 0u ||
             eng->undo_count != 0u || eng->list_names_kept != 0u || eng->stream_init.active)
    {
        why = "the preamble left function state";
    }
    else if (eng->raw_bytes_count != 0u || eng->pp_spill_head != eng->pp_spill_tail || eng->pp_deferred_macro || eng->inc_depth != 0u ||
             eng->pp_if_depth != 0u || eng->pp_macro_sp != 0u)
    {
        why = "the preamble left preprocessor work pending";
    }
    else if (eng->pp_has_line_macros || eng->batch_has_dyn_line_override)
    {
        why = "the preamble defined a macro that uses __LINE__";
    }
    else if (eng->pp_dyn_unit_bound)
    {
        why = "the preamble expanded __DATE__, __TIME__ or __BASE_FILE__";
    }
    else if (eng->saw_stray)
    {
        why = "the preamble materialized a stray byte token";
    }
    else if (!eng->batch_ident_persist || eng->has_in_tile_lazy || eng->memb_dirty_count > 2048u || eng->sym_dirty_count > 2048u || eng->tag_dirty_count > 1024u)
    {
        why = "the engine was not in a reusable batch state";
    }

    const WfPredefSnap* const ps = eng->predef_snap;
    if (why == NULL && (ps == NULL || !ps->valid))
    {
        why = "the engine had no predefine snapshot";
    }
    const uint64_t start = pool->store_used;
    bool ok = why == NULL;
    const uint32_t nid = eng->ident_count + 1u;
    const uint32_t nwords = (nid + 63u) >> 6;
    if (ok)
    {
        // Reset restores the predefined macros (entries 0 to the snapshot's count) and the snapshot's part of the token,
        // parameter and literal pools. Expanding a predefined macro caches its plan in its entry and redefining one
        // rewrites it, so those entries are diffed against the snapshot. The pools only grow within a unit (every write
        // is at the count or past it), so their diffs come out empty and only their new part is copied.
        const uint32_t nm = eng->macro_count + 1u;
        const uint32_t pm = ps->macro_count + 1u;
        ok = ok && wf_pre_put_over_snap(pool, WF_PT_MACROS, (const uint8_t*)eng->macros, (const uint8_t*)ps->macros, pm * (uint32_t)sizeof(WfMacro),
                                        nm * (uint32_t)sizeof(WfMacro));
        ok = ok && wf_pre_put_over_snap(pool, WF_PT_MAC_FAST, (const uint8_t*)eng->mac_fast, (const uint8_t*)ps->mac_fast,
                                        pm * (uint32_t)sizeof(WfMacFast), nm * (uint32_t)sizeof(WfMacFast));
        ok = ok && wf_pre_put_over_snap(pool, WF_PT_MACRO_DEF_HASH, (const uint8_t*)eng->macro_def_hash, (const uint8_t*)ps->macro_def_hash, pm * 8u,
                                        nm * 8u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_MACRO_FLAT_DEP, 0u, eng->macro_flat_dep, nm * 4u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_MACRO_IDENT_ID, (const uint8_t*)eng->macro_ident_id, pm * 4u, nm * 4u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_MACRO_PDEP, 0u, eng->macro_pdep, nm * 4u);
        if (BUSTER_UNLIKELY(eng->pp_strict_ansi && eng->macro_raw_span_max != 0u))
        {
            const uint32_t rnm = eng->macro_raw_span_max + 1u < nm ? (eng->macro_raw_span_max + 1u) : nm;
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_MACRO_RAW_SPAN, 0u, eng->macro_raw_span, rnm * 8u);
        }
        ok = ok && wf_pre_put_tail(pool, WF_PT_PP_TOK_KIND, eng->pp_tok_kind, ps->pp_tok_used, eng->pp_tok_used);
        ok = ok && wf_pre_put_tail(pool, WF_PT_PP_TOK_LEN, eng->pp_tok_len, ps->pp_tok_used, eng->pp_tok_used);
        ok = ok && wf_pre_put_tail(pool, WF_PT_PP_TOK_FLAGS, eng->pp_tok_flags, ps->pp_tok_used, eng->pp_tok_used);
        ok = ok && wf_pre_put_tail(pool, WF_PT_PP_TOK_DATA, (const uint8_t*)eng->pp_tok_data, ps->pp_tok_used * 4u, eng->pp_tok_used * 4u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_PP_PARAM_IDS, (const uint8_t*)eng->pp_param_ids, ps->pp_param_used * 4u, eng->pp_param_used * 4u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_PP_HS_POOL, 0u, eng->pp_hs_pool, eng->pp_hs_used * 4u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_PP_FLAT_DEPS, 0u, eng->pp_flat_deps, eng->pp_flat_dep_used * 4u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_PP_PLAN_DEPS, 0u, eng->pp_plan_deps, eng->pp_plan_dep_used * (uint32_t)sizeof(WfPlanDep));
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_PP_TMPLS, 0u, eng->pp_tmpls, eng->pp_tmpl_used * (uint32_t)sizeof(WfPpTmpl));
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_PP_BC, 0u, eng->pp_bc, eng->pp_bc_used * 4u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_I64_POOL, (const uint8_t*)eng->i64_pool, ps->i64_count * 8u, eng->i64_count * 8u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_I64_TYPE, (const uint8_t*)eng->i64_type, ps->i64_count * 4u, eng->i64_count * 4u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_I64_IS_LL, eng->i64_is_ll, ps->i64_count, eng->i64_count);
        ok = ok && wf_pre_put_tail(pool, WF_PT_I64_SRC, (const uint8_t*)eng->i64_src, ps->i64_count * 8u, eng->i64_count * 8u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_ENUM_POOL, (const uint8_t*)eng->enum_const_pool, 0u, eng->enum_const_count * 8u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_F64_POOL, (const uint8_t*)eng->f64_pool, ps->f64_count * 8u, eng->f64_count * 8u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_F64_KIND, eng->f64_kind, ps->f64_count, eng->f64_count);
        ok = ok && wf_pre_put_tail(pool, WF_PT_F64_LD_HI, (const uint8_t*)eng->f64_ld_hi, ps->f64_count * 2u, eng->f64_count * 2u);
        ok = ok && wf_pre_put_tail(pool, WF_PT_F64_SRC, (const uint8_t*)eng->f64_src, ps->f64_count * 8u, eng->f64_count * 8u);
        const uint32_t ns = eng->struct_count + 1u;
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_STRUCTS, 0u, eng->structs, ns * (uint32_t)sizeof(WfStructInfo));
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_LAZY_STRUCTS, 0u, eng->lazy_structs, ns * (uint32_t)sizeof(WfLazyStruct));
        // Fields and signatures are numbered from 1 (0 ends a field list, and means no signature).
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_STRUCT_FIELDS, 0u, eng->struct_fields, (eng->struct_field_count + 1u) * (uint32_t)sizeof(WfStructField));
        const uint32_t na = eng->arr_count + 1u;
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_ARR_INFO, 0u, eng->arr_info, na * (uint32_t)sizeof(WfArrayInfo));
        // The arrays' hash slots. Reset leaves only array 1 in the dedup table, so the restore puts arrays 2 and up back
        // at their slots rather than copying the whole table.
        ok = ok && wf_pre_put(pool, WF_PRE_K_ARR, WF_PT_ARR_HT_SLOTS, eng->arr_count, eng->arr_ht_slots, na * 2u);
        // Types with rows, whose hash the restore fills again, and the enums, numbered from 1 as they are.
        if (eng->type_row_count != 0u)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_TYPE_ROWS, 0u, eng->types->slots, (eng->type_row_count + 1u) * (uint32_t)sizeof(WfTypeSlot));
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_LINK_LOG, 0u, eng->types->link_log, eng->link_log_count * 4u);
        if (eng->redeclared_count != 0u)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_REDECLARED, 0u, eng->types->redeclared, eng->redeclared_count * (uint32_t)sizeof(WfRedeclared));
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_FN_SIGS, 0u, eng->fn_sigs, (eng->fn_sig_count + 1u) * (uint32_t)sizeof(WfFnSig));
        if (eng->fn_sig_ext_words != NULL)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_FN_SIG_EXT, 0u, eng->fn_sig_ext_words, eng->fn_sig_ext_used * 4u);
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_LAZY_PROTOS, 0u, eng->lazy_protos, (eng->lazy_proto_count + 1u) * (uint32_t)sizeof(WfLazyProto));
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_LAZY_TOK_K, 0u, eng->lazy_tok_k, eng->lazy_tok_used);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_LAZY_TOK_D, 0u, eng->lazy_tok_d, eng->lazy_tok_used * 4u);
        if (eng->inl_defs != NULL)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_INL_DEFS, 0u, eng->inl_defs, eng->inl_def_count * (uint32_t)sizeof(WfDeferredInline));
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_INL_PARAM_IDS, 0u, eng->inl_param_ids, eng->inl_param_used * 4u);
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_INL_PARAM_TYPES, 0u, eng->inl_param_types, eng->inl_param_used * 4u);
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_INL_KIND, 0u, eng->inl_kind, eng->inl_tok_used);
            ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_INL_DATA, 0u, eng->inl_data, eng->inl_data_used * 4u);
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_HDR_CACHE, 0u, eng->hdr_cache, eng->hdr_cache_count * (uint32_t)sizeof(WfHdrCacheEntry));
        if (eng->dep_track)
        {
            WfDepBuf* const dep = wf_dep_ensure_cold(eng);
            ok = ok && dep != NULL;
            if (ok)
            {
                ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_DEP_EXTRA, 0u, dep->extra, eng->dep_extra_count * (uint32_t)sizeof(WfDepExtra));
                ok = ok && BUSTER_WF_PRE_FIELD(pool, eng, dep_extra_count);
                ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_DEP_LOCAL, 0u, dep->local, eng->hdr_cache_count * (uint32_t)sizeof(bool));
                ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_DEP_PARENT, 0u, dep->parent, eng->hdr_cache_count * (uint32_t)sizeof(int16_t));
            }
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_SYM_DIRTY, 0u, eng->sym_dirty_ids, eng->sym_dirty_count * 4u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_TAG_DIRTY, 0u, eng->tag_dirty_ids, eng->tag_dirty_count * 4u);
        // Undefined symbols of extern declarations; their names live in the persistent string pool.
        ok = ok && wf_pre_put(pool, WF_PRE_K_TABLE, WF_PT_SYMS, 0u, eng->syms, eng->sym_count * (uint32_t)sizeof(WfObjSym));
        for (uint32_t i = 0u; ok && i < eng->memb_dirty_count; i += 1u)
        {
            const uint32_t set = eng->memb_dirty_sets[i];
            ok = wf_pre_put(pool, WF_PRE_K_SET, 0u, set, &eng->members[set], (uint32_t)sizeof(WfMemberSet));
        }
        ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, memb_dirty_sets), eng->memb_dirty_sets, eng->memb_dirty_count * 2u);
        ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, vec_type_cache), eng->vec_type_cache, eng->vec_type_count * 4u);
        {
            WfPreScalars sc;
            wf_pre_pack_scalars_cold(eng, &sc);
            ok = ok && wf_pre_put(pool, WF_PRE_K_SCALARS, 0u, 0u, &sc, (uint32_t)sizeof(sc));
        }
        if (eng->init_fn_count != 0u)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, init_fns), eng->init_fns,
                                  eng->init_fn_count * (uint32_t)sizeof(WfInitFn));
        }
        if (eng->sec_obj_count != 0u)
        {
            ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, sec_objs), eng->sec_objs,
                                  eng->sec_obj_count * (uint32_t)sizeof(WfSecObj));
        }
        if (eng->fn_align_count != 0u)
        {
            const uint32_t nb = eng->fn_align_count * 4u;
            ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, fn_align_ids), eng->fn_align_ids, nb);
            ok = ok && wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, fn_align_vals), eng->fn_align_vals, nb);
        }
        // A conditional header's #define/#undef state is read only under its bit of cond_ran_mask, and written in full
        // when the bit is set: only the rows of set bits matter.
        if (eng->cond_ran_mask != 0u)
        {
            ok = ok && BUSTER_WF_PRE_FIELD(pool, eng, cond_ran_du_def_mask);
            for (uint32_t m = eng->cond_ran_mask; ok && m != 0u; m &= m - 1u)
            {
                const uint32_t c = (uint32_t)__builtin_ctz(m);
                const uint32_t row = (uint32_t)sizeof(eng->cond_ran_du_hash[0]);
                ok = wf_pre_put(pool, WF_PRE_K_FIELD, 0u, (uint32_t)offsetof(WfEngine, cond_ran_du_hash) + c * row, eng->cond_ran_du_hash[c], row);
            }
        }
        if (ok && eng->src_arena_used > BUSTER_WF_PRE_SRC_BASE)
        {
            ok = wf_pre_put(pool, WF_PRE_K_SRC, 0u, BUSTER_WF_PRE_SRC_BASE, eng->src_arena + BUSTER_WF_PRE_SRC_BASE,
                            eng->src_arena_used - BUSTER_WF_PRE_SRC_BASE);
        }
        // At least BUSTER_WF_PRE_SRC_BASE, so that text a later unit's macros add starts past any unit's source and a sticky
        // reset can keep it.
        ent->src_hwm = eng->src_arena_used;
        ent->epoch = eng->batch_ident_epoch;
        // What the preamble changed against the state reset leaves every unit in: the predefine snapshot's entries
        // below its identifier count and zero above (reset clears what units set through its dirty lists, its
        // lazy prototypes and its macro list), and the snapshot's #define bloom. Macro versions reset leaves as they
        // were except for the previous unit's macros, so the preamble's macros keep theirs.
        const uint32_t pn = ps->ident_count + 1u < nid ? ps->ident_count + 1u : nid;
        const uint32_t pw = (pn + 63u) >> 6;
        const uint32_t bloom_words = (uint32_t)(sizeof(eng->defined_bloom) / 8u);
        uint32_t* const ids = (uint32_t*)pool->scratch;
        uint8_t* const vals = pool->scratch + (size_t)BUSTER_WF_MAX_IDENTS * 4u;
        ok = ok && wf_pre_put_sparse(pool, WF_PT_DEFINED_BLOOM, 8u, (const uint8_t*)eng->defined_bloom, (const uint8_t*)ps->defined_bloom, bloom_words,
                                     bloom_words);
        if (ok)
        {
            if (eng->bind_dirty_count <= 4096u)
            {
                uint32_t w = 0u;
                uint64_t* const v64 = (uint64_t*)vals;
                for (uint32_t i = 0u; i < pn; i += 1u)
                {
                    if (eng->binds[i] != ps->binds[i])
                    {
                        ids[w] = i;
                        v64[w] = eng->binds[i];
                        w += 1u;
                    }
                }
                const uint32_t nb = eng->bind_dirty_count;
                for (uint32_t i = 0u; i < nb; i += 1u)
                {
                    const uint32_t bid = eng->bind_dirty_ids[i];
                    if (bid >= pn && bid < nid && eng->binds[bid] != 0u)
                    {
                        ids[w] = bid;
                        v64[w] = eng->binds[bid];
                        w += 1u;
                    }
                }
                ok = wf_pre_put_pairs(pool, WF_PT_BINDS, 8u, ids, vals, w);
            }
            else
            {
                ok = wf_pre_put_sparse(pool, WF_PT_BINDS, 8u, (const uint8_t*)eng->binds, (const uint8_t*)ps->binds, pn, nid);
            }
        }
        if (ok)
        {
            if (eng->ty_extra_dirty_count <= 4096u)
            {
                uint32_t w = 0u;
                uint16_t* const v16 = (uint16_t*)vals;
                const uint32_t nte = eng->ty_extra_dirty_count;
                for (uint32_t i = 0u; i < nte; i += 1u)
                {
                    const uint32_t tid = eng->ty_extra_dirty_ids[i];
                    if (tid < nid && eng->ident_ty_extra[tid] != 0u)
                    {
                        ids[w] = tid;
                        v16[w] = eng->ident_ty_extra[tid];
                        w += 1u;
                    }
                }
                ok = wf_pre_put_pairs(pool, WF_PT_TY_EXTRA, 2u, ids, vals, w);
            }
            else
            {
                ok = wf_pre_put_sparse(pool, WF_PT_TY_EXTRA, 2u, (const uint8_t*)eng->ident_ty_extra, NULL, 0u, nid);
            }
        }
        if (ok)
        {
            uint32_t w = 0u;
            uint32_t* const v32 = (uint32_t*)vals;
            const uint32_t nt = eng->tag_dirty_count;
            for (uint32_t i = 0u; i < nt; i += 1u)
            {
                const uint32_t tid = eng->tag_dirty_ids[i];
                if (tid < nid && eng->tag_struct_id[tid] != 0u)
                {
                    ids[w] = tid;
                    v32[w] = eng->tag_struct_id[tid];
                    w += 1u;
                }
            }
            ok = wf_pre_put_pairs(pool, WF_PT_TAG_STRUCT, 4u, ids, vals, w);
        }
        if (ok)
        {
            uint32_t w = 0u;
            uint32_t* const v32 = (uint32_t*)vals;
            const uint32_t ns_d = eng->sym_dirty_count;
            for (uint32_t i = 0u; i < ns_d; i += 1u)
            {
                const uint32_t sid = eng->sym_dirty_ids[i];
                if (sid < nid && eng->ident_sym_idx[sid] != 0u)
                {
                    ids[w] = sid;
                    v32[w] = eng->ident_sym_idx[sid];
                    w += 1u;
                }
            }
            ok = wf_pre_put_pairs(pool, WF_PT_SYM_IDX, 4u, ids, vals, w);
        }
        if (eng->has_asm_renames)
        {
            ok = ok && wf_pre_put_sparse(pool, WF_PT_ASM_OFF, 4u, (const uint8_t*)eng->ident_asm_off, NULL, 0u, nid);
        }
        if (ok)
        {
            uint32_t w = 0u;
            uint16_t* const v16 = (uint16_t*)vals;
            for (uint32_t i = 0u; i < pn; i += 1u)
            {
                if (eng->macro_of_ident[i] != ps->macro_of_ident[i])
                {
                    ids[w] = i;
                    v16[w] = eng->macro_of_ident[i];
                    w += 1u;
                }
            }
            for (uint32_t m = ps->macro_count + 1u; m <= eng->macro_count; m += 1u)
            {
                const uint32_t mid_id = eng->macro_ident_id[m];
                if (mid_id >= pn && mid_id < nid && eng->macro_of_ident[mid_id] == (uint16_t)m)
                {
                    ids[w] = mid_id;
                    v16[w] = (uint16_t)m;
                    w += 1u;
                }
            }
            ok = wf_pre_put_pairs(pool, WF_PT_MAC_OF_IDENT, 2u, ids, vals, w);
        }
        if (ok)
        {
            uint32_t w = 0u;
            uint16_t* const v16 = (uint16_t*)vals;
            const uint32_t nlp = eng->lazy_proto_count;
            for (uint32_t lp = 1u; lp <= nlp; lp += 1u)
            {
                const uint32_t lid = eng->lazy_protos[lp].name_id;
                if (lid < nid && eng->fn_proto_idx[lid] == (uint16_t)lp)
                {
                    ids[w] = lid;
                    v16[w] = (uint16_t)lp;
                    w += 1u;
                }
            }
            ok = wf_pre_put_pairs(pool, WF_PT_FN_PROTO, 2u, ids, vals, w);
        }
        ok = ok && wf_pre_put_sparse(pool, WF_PT_IS_MACRO_BITS, 8u, (const uint8_t*)eng->is_macro_bits, (const uint8_t*)ps->is_macro_bits, pw, nwords);
        ok = ok && wf_pre_put_sparse(pool, WF_PT_IS_DEFINED_BITS, 8u, (const uint8_t*)eng->is_defined_bits, (const uint8_t*)ps->is_defined_bits, pw, nwords);
        if (eng->pp_plan_dep_used != 0u)
        {
            ok = ok && wf_pre_put_sparse(pool, WF_PT_PLAN_DEP_BITS, 8u, (const uint8_t*)eng->pp_plan_dep_bits, NULL, 0u, nwords);
        }
        if (ok && eng->pp_plan_dep_used != 0u)
        {
            uint32_t w = 0u;
            uint32_t* const v32 = (uint32_t*)vals;
            for (uint32_t m = 1u; m <= eng->macro_count && w < BUSTER_WF_MAX_IDENTS; m += 1u)
            {
                const uint32_t mid_id = eng->macro_ident_id[m];
                if (mid_id != 0u && mid_id < nid)
                {
                    ids[w] = mid_id;
                    v32[w] = eng->ident_mac_ver[mid_id];
                    w += 1u;
                }
            }
            ok = wf_pre_put_pairs(pool, WF_PT_MAC_VER, 4u, ids, vals, w);
        }
        if (ok && pool->any_hoisted)
        {
            for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
            {
                wf_pre_mark_cap_id(pool, eng->macro_ident_id[m]);
            }
            for (uint32_t ti = ps->pp_tok_used; ti < eng->pp_tok_used; ti += 1u)
            {
                const uint8_t tk = eng->pp_tok_kind[ti];
                if (tk == WF_TOK_IDENT || tk == WF_TOK_MACRO_IDENT)
                {
                    wf_pre_mark_cap_id(pool, eng->pp_tok_data[ti]);
                }
            }
            const uint32_t max_w = (nid + 63u) >> 6;
            const uint32_t nw = max_w < (BUSTER_WF_MAX_IDENTS / 64u) ? max_w : (BUSTER_WF_MAX_IDENTS / 64u);
            for (uint32_t wi = 0u; wi < nw; wi += 1u)
            {
                uint64_t bits = pool->cap_id_bits[wi];
                while (bits != 0u)
                {
                    const uint32_t b = (uint32_t)__builtin_ctzll(bits);
                    bits &= bits - 1u;
                    const uint32_t id = (wi << 6) | b;
                    if (id > 0u && id <= eng->ident_count)
                    {
                        const uint32_t ilen = (uint32_t)eng->ident_str_len[id];
                        if (ilen > 0u)
                        {
                            const uint8_t* const iname = wf_ident_ptr(eng, id);
                            wf_pre_bloom_add(pool->cap_touched_bloom, wf_pre_name_hash(iname, ilen), ilen);
                        }
                    }
                }
            }
        }
    }
    const uint64_t snap_end = pool->store_used;
    uint64_t touched_off = UINT64_MAX;
    if (ok && pool->any_hoisted)
    {
        const uint64_t bsz = (uint64_t)sizeof(pool->cap_touched_bloom);
        if (pool->store_used + bsz <= BUSTER_WF_PRE_STORE_BYTES)
        {
            touched_off = pool->store_used;
            memcpy(pool->store + touched_off, pool->cap_touched_bloom, (size_t)bsz);
            pool->store_used += bsz;
        }
        else
        {
            ok = false;
        }
    }
    if (!ok && why == NULL)
    {
        why = "the pool's store is full";
    }
    if (ok && (!eng->batch_ident_persist || eng->batch_ident_epoch != ent->epoch ||
               eng->ident_count >= 196608u || eng->str_pool_used >= (eng->str_pool_cap - (2u << 20)) ||
               eng->t1_gen >= 0x7ff0u))
    {
        ok = false;
        why = "the identifier table was renumbered";
    }
    if (ok)
    {
        ent->snap_off = start;
        ent->snap_len = (uint32_t)(snap_end - start);
        ent->touched_off = touched_off;
    }
    else
    {
        pool->store_used = start;
        wf_engine_reset_warm(eng);
    }
    return why;
}

// A kept literal is spelled in the persistent VFS arena or in the source arena's kept part, which ends at src_hwm: tag
// entries [from, to) of arr (eng->i64_src or eng->f64_src) for this unit, so that `#` and `##` keep the source's spelling
// (#5448, #6326). An entry spelled elsewhere, in the unit that made it, loses its spelling.
BUSTER_WF_COLD
static void wf_pre_refresh_lit_src_cold(const WfEngine* eng, uint64_t* arr, uint32_t from, uint32_t to, uint32_t src_hwm)
{
    const __m512i epoch = _mm512_set1_epi64((long long)((uint64_t)(eng->warm_reset_count + 1u) << 32));
    const __m512i off_bits = _mm512_set1_epi64(0xffffffff);
    const __m512i pre_base = _mm512_set1_epi64(BUSTER_WF_PRE_SRC_BASE);
    const __m512i pre_end = _mm512_set1_epi64(src_hwm < BUSTER_WF_VFS_BASE(eng) ? src_hwm : BUSTER_WF_VFS_BASE(eng));
    const __m512i vfs_base = _mm512_set1_epi64(BUSTER_WF_VFS_BASE(eng));
    const __m512i vfs_end = _mm512_set1_epi64((long long)eng->src_arena_cap);
#pragma clang loop unroll(disable)
    for (uint32_t i = from; i < to; i += 8u)
    {
        const __mmask8 live = _cvtu32_mask8(to - i >= 8u ? 0xffu : (1u << (to - i)) - 1u);
        const __m512i off = _mm512_and_si512(_mm512_maskz_loadu_epi64(live, arr + i), off_bits);
        const __mmask8 in_pre = _mm512_mask_cmplt_epu64_mask(_mm512_cmpge_epu64_mask(off, pre_base), off, pre_end);
        const __mmask8 in_vfs = _mm512_mask_cmplt_epu64_mask(_mm512_cmpge_epu64_mask(off, vfs_base), off, vfs_end);
        _mm512_mask_storeu_epi64(arr + i, live, _mm512_maskz_or_epi64((__mmask8)(in_pre | in_vfs), off, epoch));
    }
}

// The same for both literal pools, past the predefine snapshot's part.
BUSTER_WF_COLD
static void wf_pre_refresh_spellings_cold(WfEngine* eng, uint32_t i64_end, uint32_t f64_end, uint32_t src_hwm)
{
    const WfPredefSnap* const snap = eng->predef_snap;
    wf_pre_refresh_lit_src_cold(eng, eng->i64_src, snap != NULL ? snap->i64_count : 0u, i64_end, src_hwm);
    wf_pre_refresh_lit_src_cold(eng, eng->f64_src, snap != NULL ? snap->f64_count : 0u, f64_end, src_hwm);
}

// Writes a captured preamble's records back over a reset engine whose unit source is loaded.
BUSTER_WF_COLD
static void wf_pre_restore_cold(WfEngine* eng, const WfPrePool* pool, const WfPreEntry* ent, WfPreScalars* out_sc)
{
    const bool same_ent = (eng->last_pre_ent == ent && eng->last_pre_gen == pool->generation);
    const bool pre_mac_clean = same_ent && !eng->pre_mac_dirty && !eng->pre_mac_cache_dirty;
    const uint32_t pm = eng->predef_snap != NULL ? (eng->predef_snap->macro_count + 1u) : 0u;
    const uint32_t pmut = eng->pre_mut_mask;
    uint64_t skip_mask = 0u;
    if (same_ent)
    {
        skip_mask =
            (UINT64_C(1) << WF_PT_MACRO_IDENT_ID) |
            (UINT64_C(1) << WF_PT_PP_TOK_KIND) | (UINT64_C(1) << WF_PT_PP_TOK_LEN) |
            (UINT64_C(1) << WF_PT_PP_TOK_FLAGS) | (UINT64_C(1) << WF_PT_PP_TOK_DATA) |
            (UINT64_C(1) << WF_PT_PP_PARAM_IDS) | (UINT64_C(1) << WF_PT_PP_HS_POOL) |
            (UINT64_C(1) << WF_PT_PP_FLAT_DEPS) | (UINT64_C(1) << WF_PT_PP_PLAN_DEPS) |
            (UINT64_C(1) << WF_PT_PP_TMPLS) | (UINT64_C(1) << WF_PT_PP_BC) |
            (UINT64_C(1) << WF_PT_I64_POOL) | (UINT64_C(1) << WF_PT_I64_TYPE) | (UINT64_C(1) << WF_PT_I64_IS_LL) |
            (UINT64_C(1) << WF_PT_I64_SRC) | (UINT64_C(1) << WF_PT_ENUM_POOL) |
            (UINT64_C(1) << WF_PT_F64_POOL) | (UINT64_C(1) << WF_PT_F64_KIND) | (UINT64_C(1) << WF_PT_F64_LD_HI) |
            (UINT64_C(1) << WF_PT_F64_SRC) |
            (UINT64_C(1) << WF_PT_ARR_INFO) | (UINT64_C(1) << WF_PT_FN_SIG_EXT) |
            (UINT64_C(1) << WF_PT_LAZY_TOK_K) | (UINT64_C(1) << WF_PT_LAZY_TOK_D) |
            (UINT64_C(1) << WF_PT_INL_PARAM_IDS) | (UINT64_C(1) << WF_PT_INL_PARAM_TYPES) |
            (UINT64_C(1) << WF_PT_INL_KIND) | (UINT64_C(1) << WF_PT_INL_DATA) |
            (UINT64_C(1) << WF_PT_SYM_DIRTY) | (UINT64_C(1) << WF_PT_TAG_DIRTY) |
            (UINT64_C(1) << WF_PT_LINK_LOG) | (UINT64_C(1) << WF_PT_REDECLARED);
        if ((pmut & BUSTER_WF_PMUT_ENUMS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_TYPE_ROWS);
        }
        if ((pmut & BUSTER_WF_PMUT_LAZY_PROTOS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_LAZY_PROTOS);
        }
        if ((pmut & BUSTER_WF_PMUT_STRUCTS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_STRUCTS);
        }
        if ((pmut & BUSTER_WF_PMUT_LAZY_STRUCTS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_LAZY_STRUCTS);
        }
        if ((pmut & BUSTER_WF_PMUT_STRUCT_FIELDS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_STRUCT_FIELDS);
        }
        if ((pmut & BUSTER_WF_PMUT_FN_SIGS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_FN_SIGS);
        }
        if ((pmut & BUSTER_WF_PMUT_INL_DEFS) == 0u)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_INL_DEFS);
        }
        if (pre_mac_clean)
        {
            skip_mask |= (UINT64_C(1) << WF_PT_MACRO_FLAT_DEP) | (UINT64_C(1) << WF_PT_MACRO_PDEP) | (UINT64_C(1) << WF_PT_MACRO_RAW_SPAN);
        }
    }
    if (!pre_mac_clean && eng->macro_raw_span_max != 0u)
    {
        const uint32_t rclear = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
        memset(eng->macro_raw_span, 0, (size_t)(rclear + 1u) * sizeof(uint64_t));
        eng->macro_raw_span_max = 0u;
    }
    const bool hdr_cache_clean = same_ent && (pmut & BUSTER_WF_PMUT_HDR_CACHE) == 0u;
    const uint8_t* p = pool->store + ent->snap_off;
    const uint8_t* const end = p + ent->snap_len;
    while (p < end)
    {
        const WfPreRec* const r = (const WfPreRec*)p;
        const uint8_t* const pay = (const uint8_t*)(r + 1);
        if (r->kind == WF_PRE_K_TABLE)
        {
            const uint8_t tab = r->tab;
            bool skip_tab = ((skip_mask >> tab) & UINT64_C(1)) != 0u;
            if (!skip_tab && (tab == WF_PT_MACROS || tab == WF_PT_MAC_FAST || tab == WF_PT_MACRO_DEF_HASH))
            {
                const uint32_t esz = tab == WF_PT_MACROS ? (uint32_t)sizeof(WfMacro)
                                                         : (tab == WF_PT_MAC_FAST ? (uint32_t)sizeof(WfMacFast) : 8u);
                if (r->arg < pm * esz)
                {
                    const uint32_t m0 = r->arg / esz;
                    const uint32_t m1 = (r->arg + r->len) / esz;
                    const uint32_t lim = m1 < pm ? m1 : pm;
                    for (uint32_t m = m0; m < lim; m += 1u)
                    {
                        wf_note_snap_mid(eng, m);
                    }
                }
                else if (pre_mac_clean)
                {
                    skip_tab = true;
                }
            }
            if (!skip_tab)
            {
                if (BUSTER_UNLIKELY(tab == WF_PT_HDR_CACHE))
                {
                    if (r->arg == 0u)
                    {
                        wf_hdr_ht_clear(eng);
                    }
                    if (!hdr_cache_clean)
                    {
                        memcpy(wf_pre_table_base(eng, tab) + r->arg, pay, r->len);
                    }
                    const uint32_t c0 = r->arg / (uint32_t)sizeof(WfHdrCacheEntry);
                    const uint32_t c1 = (r->arg + r->len) / (uint32_t)sizeof(WfHdrCacheEntry);
                    const WfHdrCacheEntry* const hc = eng->hdr_cache;
                    for (uint32_t ci = c0; ci < c1; ci += 1u)
                    {
                        wf_hdr_ino_put(eng, ci, hc[ci].dev, hc[ci].ino);
                        if (hc[ci].req_angled)
                        {
                            wf_hdr_ang_put(eng, ci, hc[ci].req_hash);
                        }
                    }
                }
                else
                {
                    uint8_t* const dst_base = wf_pre_table_base(eng, tab);
                    if (dst_base != NULL)
                    {
                        memcpy(dst_base + r->arg, pay, r->len);
                        if (BUSTER_UNLIKELY(tab == WF_PT_MACRO_RAW_SPAN && r->len >= 8u))
                        {
                            const uint32_t rend = (r->arg + r->len) / 8u - 1u;
                            if (rend > eng->macro_raw_span_max)
                            {
                                eng->macro_raw_span_max = rend;
                            }
                        }
                        if (BUSTER_UNLIKELY(tab == WF_PT_MAC_FAST && pm != 0u))
                        {
                            const uint32_t m0 = r->arg / (uint32_t)sizeof(WfMacFast);
                            const uint32_t m1 = (r->arg + r->len) / (uint32_t)sizeof(WfMacFast);
                            if (m0 < pm)
                            {
                                const uint32_t lim = m1 < pm ? m1 : pm;
                                for (uint32_t m = (m0 > 0u ? m0 : 1u); m < lim; m += 1u)
                                {
                                    const uint32_t mid_id = eng->macro_ident_id[m];
                                    if (mid_id != 0u && mid_id < BUSTER_WF_MAX_IDENTS && eng->macro_of_ident[mid_id] == (uint16_t)m)
                                    {
                                        eng->mac_fast_id[mid_id] = eng->mac_fast[m];
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else if (r->kind == WF_PRE_K_ARR)
        {
            uint16_t* const slots = eng->arr_ht_slots;
            uint16_t* const ht = eng->arr_ht;
            if (!same_ent)
            {
                memcpy(slots, pay, r->len);
            }
            for (uint32_t i = 2u; i <= r->arg; i += 1u)
            {
                ht[slots[i] % BUSTER_WF_ARRAY_SLOTS] = (uint16_t)i;
            }
        }
        else if (r->kind == WF_PRE_K_SCALARS)
        {
            if (out_sc != NULL)
            {
                memcpy(out_sc, pay, sizeof(WfPreScalars));
                wf_pre_apply_scalars_cold(eng, out_sc);
            }
            else
            {
                WfPreScalars sc;
                memcpy(&sc, pay, sizeof(sc));
                wf_pre_apply_scalars_cold(eng, &sc);
            }
        }
        else if (r->kind == WF_PRE_K_FIELD)
        {
            uint8_t* const dst = (uint8_t*)eng + r->arg;
            if (BUSTER_LIKELY(r->len == 4u))
            {
                uint32_t v;
                memcpy(&v, pay, 4u);
                memcpy(dst, &v, 4u);
            }
            else if (BUSTER_LIKELY(r->len == 1u))
            {
                dst[0] = pay[0];
            }
            else if (r->len == 8u)
            {
                uint64_t v;
                memcpy(&v, pay, 8u);
                memcpy(dst, &v, 8u);
            }
            else
            {
                memcpy(dst, pay, r->len);
            }
        }
        else if (r->kind == WF_PRE_K_SPARSE)
        {
            uint8_t* const restrict base = wf_pre_table_base(eng, r->tab);
            const uint32_t n = base != NULL ? r->arg : 0u;
            const uint32_t* const restrict ids = (const uint32_t*)pay;
            const uint8_t* const restrict vals = pay + (((n * 4u) + 7u) & ~7u);
            if (r->elem == 1u)
            {
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    base[ids[i]] = vals[i];
                }
            }
            else if (r->elem == 2u)
            {
                uint16_t* const restrict b = (uint16_t*)base;
                const uint16_t* const restrict v = (const uint16_t*)vals;
                if (r->tab == WF_PT_TY_EXTRA)
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        wf_set_ty_extra_full(eng, ids[i], v[i]);
                    }
                }
                else if (r->tab == WF_PT_MAC_OF_IDENT)
                {
                    const uint32_t sid_hwm = eng->snap_id_hwm;
                    WfMacFast* const restrict mfid = eng->mac_fast_id;
                    const WfMacFast* const restrict mf = eng->mac_fast;
                    uint32_t i = 0u;
                    while (i < n && ids[i] <= sid_hwm)
                    {
                        const uint32_t id = ids[i];
                        wf_note_snap_id(eng, id);
                        const uint16_t mid = v[i];
                        b[id] = mid;
                        mfid[id] = mf[mid];
                        i += 1u;
                    }
                    const uint32_t pf_lim = n > 8u ? (n - 8u) : 0u;
                    for (; i < pf_lim; i += 1u)
                    {
                        const uint32_t pid = ids[i + 8u];
                        __builtin_prefetch(&b[pid], 1, 1);
                        __builtin_prefetch(&mfid[pid], 1, 1);
                        const uint32_t id = ids[i];
                        const uint16_t mid = v[i];
                        b[id] = mid;
                        mfid[id] = mf[mid];
                    }
                    for (; i < n; i += 1u)
                    {
                        const uint32_t id = ids[i];
                        const uint16_t mid = v[i];
                        b[id] = mid;
                        mfid[id] = mf[mid];
                    }
                }
                else
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        b[ids[i]] = v[i];
                    }
                }
            }
            else if (r->elem == 4u)
            {
                uint32_t* const restrict b = (uint32_t*)base;
                const uint32_t* const restrict v = (const uint32_t*)vals;
                if (r->tab == WF_PT_ASM_OFF)
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        wf_set_asm_off(eng, ids[i], v[i]);
                    }
                }
                else
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        b[ids[i]] = v[i];
                    }
                }
            }
            else
            {
                uint64_t* const restrict b = (uint64_t*)base;
                const uint64_t* const restrict v = (const uint64_t*)vals;
                if (r->tab == WF_PT_BINDS)
                {
                    const uint32_t sid_hwm = eng->snap_id_hwm;
                    uint32_t bdc = eng->bind_dirty_count;
                    uint32_t* const restrict bids = eng->bind_dirty_ids;
                    if (BUSTER_LIKELY(bdc + n <= 4096u))
                    {
                        uint32_t i = 0u;
                        while (i < n && ids[i] <= sid_hwm)
                        {
                            const uint32_t id = ids[i];
                            const uint64_t val = v[i];
                            const uint32_t add = (uint32_t)(b[id] == 0u && val != 0u);
                            bids[bdc] = id;
                            bdc += add;
                            b[id] = val;
                            i += 1u;
                        }
                        const uint32_t pf_lim = n > 8u ? (n - 8u) : 0u;
                        for (; i < pf_lim; i += 1u)
                        {
                            __builtin_prefetch(&b[ids[i + 8u]], 1, 1);
                            const uint32_t id = ids[i];
                            bids[bdc++] = id;
                            b[id] = v[i];
                        }
                        for (; i < n; i += 1u)
                        {
                            const uint32_t id = ids[i];
                            bids[bdc++] = id;
                            b[id] = v[i];
                        }
                    }
                    else
                    {
                        for (uint32_t i = 0u; i < n; i += 1u)
                        {
                            const uint32_t id = ids[i];
                            const uint64_t val = v[i];
                            if (b[id] == 0u && val != 0u)
                            {
                                if (bdc < 4096u)
                                {
                                    bids[bdc++] = id;
                                }
                                else
                                {
                                    bdc = 4097u;
                                }
                            }
                            b[id] = val;
                        }
                    }
                    eng->bind_dirty_count = bdc;
                }
                else if (r->tab == WF_PT_MAC_FAST)
                {
                    const uint32_t sm_hwm = eng->snap_mac_hwm;
                    WfMacFast* const restrict mfid = eng->mac_fast_id;
                    const uint32_t* const restrict mac_ids = eng->macro_ident_id;
                    const uint16_t* const restrict moi = eng->macro_of_ident;
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        const uint32_t mid = ids[i];
                        if (BUSTER_UNLIKELY(mid <= sm_hwm))
                        {
                            wf_note_snap_mid(eng, mid);
                        }
                        const uint64_t val = v[i];
                        b[mid] = val;
                        const uint32_t mid_id = mac_ids[mid];
                        if (mid_id != 0u && mid_id < BUSTER_WF_MAX_IDENTS && moi[mid_id] == (uint16_t)mid)
                        {
                            memcpy(&mfid[mid_id], &val, sizeof(val));
                        }
                    }
                }
                else
                {
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        b[ids[i]] = v[i];
                    }
                }
            }
        }
        else if (r->kind == WF_PRE_K_SET)
        {
            memcpy(&eng->members[r->arg], pay, sizeof(WfMemberSet));
        }
        else if (!same_ent)
        {
            memcpy(eng->src_arena + r->arg, pay, r->len);
        }
        p = pay + ((r->len + 15u) & ~15u);
    }
    eng->src_arena_used = ent->src_hwm;
    wf_ro_str_reset(eng);
    wf_pre_refresh_spellings_cold(eng, eng->i64_count, eng->f64_count, ent->src_hwm);
    wf_type_rows_index(eng);
    wf_link_log_apply_cold(eng);
    if (same_ent && eng->pre_inl_emitted_dirty && (pmut & BUSTER_WF_PMUT_INL_DEFS) == 0u && eng->inl_defs != NULL)
    {
        WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
        const uint32_t ninl = eng->inl_def_count;
        for (uint32_t di = 0u; di < ninl; di += 1u)
        {
            defs[di].emitted = false;
        }
    }
    eng->pre_hwm_macro = eng->macro_count;
    eng->pre_hwm_struct = eng->struct_count;
    eng->pre_hwm_sf = eng->struct_field_count;
    eng->pre_hwm_fn_sig = eng->fn_sig_count;
    eng->pre_hwm_inl = eng->inl_def_count;
    eng->pre_hwm_hdr = eng->hdr_cache_count;
    eng->pre_hwm_lazy_proto = eng->lazy_proto_count;
    eng->pre_hwm_type_row = eng->type_row_count;
    eng->pre_mut_mask = 0u;
    eng->pre_mac_dirty = false;
    eng->pre_mac_cache_dirty = false;
    eng->pre_inl_emitted_dirty = false;
    eng->pre_sticky_tainted = false;
}

// #5216: O(post-preamble dirty) sticky warm reset when unit U+1 shares the exact ready preamble of unit U.
// Leaves the entire preamble state resident in place (zero preamble restore, zero preamble wipe) and rolls back
// only post-preamble deltas plus any logged in-place mutations.
BUSTER_WF_COLD
static void wf_engine_reset_sticky_cold(WfEngine* eng, WfPrePool* pool, const WfPreEntry* ent, bool timed, uint64_t read_ns)
{
    WfPreSticky* const st = &pool->sticky;
    const WfPreScalars* const hwm = &st->hwm;
    eng->warm_reset_count += 1u;
#if BUSTER_WF_CHECK_LABELS
    memset(eng->label_off, 0xff, (size_t)(eng->label_off_cap + 1u) * sizeof(uint32_t));
#endif
    eng->deferred_warm_reset = false;
    eng->pre_mat_active_sid = 0u;
    eng->id_lazy_mode = 0u;
    eng->pp_baked_lazy = false;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    eng->hdr_replay_dir_idx = UINT32_MAX;
    if (eng->hdr_pool != NULL)
    {
        while (eng->hdr_pool->rec_depth > 0u)
        {
            eng->hdr_pool->rec_depth -= 1u;
            wf_hdr_rec_clear_tables_cold(&eng->hdr_pool->rec_stack[eng->hdr_pool->rec_depth]);
        }
    }

    // 1. Roll back post-preamble macros [hwm->macro_count + 1 .. eng->macro_count].
    const uint32_t hwm_mac = hwm->macro_count;
    const uint32_t old_mac = eng->macro_count;
    if (old_mac > hwm_mac)
    {
        const WfPredefSnap* const snap = eng->predef_snap;
        const uint32_t snap_nid = snap != NULL ? snap->ident_count : 0u;
        const uint64_t* const snap_idb = snap != NULL ? snap->is_defined_bits : NULL;
        const bool has_pdep = (eng->pp_plan_dep_used != 0u);
        const uint32_t* const restrict mac_ids = eng->macro_ident_id;
        uint16_t* const restrict moi = eng->macro_of_ident;
        WfMacFast* const restrict mfid = eng->mac_fast_id;
        uint64_t* const restrict imb = eng->is_macro_bits;
        uint64_t* const restrict idb = eng->is_defined_bits;
        if (BUSTER_UNLIKELY(has_pdep))
        {
            const uint64_t* const restrict pdep_bits = eng->pp_plan_dep_bits;
            uint32_t* const restrict imv = eng->ident_mac_ver;
            for (uint32_t m = hwm_mac + 1u; m <= old_mac; m += 1u)
            {
                const uint32_t mid_id = mac_ids[m];
                if (mid_id == 0u || mid_id >= BUSTER_WF_MAX_IDENTS)
                {
                    continue;
                }
                moi[mid_id] = 0u;
                memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                const uint32_t word = mid_id >> 6;
                const uint64_t bit = UINT64_C(1) << (mid_id & 63u);
                imb[word] &= ~bit;
                if (BUSTER_UNLIKELY(snap_idb != NULL && mid_id <= snap_nid && (snap_idb[word] & bit) != 0u))
                {
                    idb[word] |= bit;
                }
                else
                {
                    idb[word] &= ~bit;
                }
                if ((pdep_bits[word] & bit) != 0u)
                {
                    imv[mid_id] += 1u;
                }
            }
            memset(eng->macro_pdep + hwm_mac + 1u, 0, (size_t)(old_mac - hwm_mac) * sizeof(uint32_t));
        }
        else
        {
            for (uint32_t m = hwm_mac + 1u; m <= old_mac; m += 1u)
            {
                const uint32_t mid_id = mac_ids[m];
                if (mid_id == 0u || mid_id >= BUSTER_WF_MAX_IDENTS)
                {
                    continue;
                }
                moi[mid_id] = 0u;
                memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                const uint32_t word = mid_id >> 6;
                const uint64_t bit = UINT64_C(1) << (mid_id & 63u);
                imb[word] &= ~bit;
                if (BUSTER_UNLIKELY(snap_idb != NULL && mid_id <= snap_nid && (snap_idb[word] & bit) != 0u))
                {
                    idb[word] |= bit;
                }
                else
                {
                    idb[word] &= ~bit;
                }
            }
        }
        memset(eng->mac_fast + hwm_mac + 1u, 0, (size_t)(old_mac - hwm_mac) * sizeof(WfMacFast));
        if (eng->macro_raw_span_max > hwm_mac)
        {
            const uint32_t rmax = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
            memset(eng->macro_raw_span + hwm_mac + 1u, 0, (size_t)(rmax - hwm_mac) * sizeof(uint64_t));
            eng->macro_raw_span_max = hwm_mac;
        }
        eng->pp_macro_gen += 1u;
        st->sticky_bloom_adds += (old_mac - hwm_mac);
        eng->macro_count = hwm_mac;
    }
    if (st->undo_undef_cnt != 0u)
    {
        const bool has_pdep = (eng->pp_plan_dep_used != 0u);
        uint16_t* const restrict moi = eng->macro_of_ident;
        WfMacFast* const restrict mf = eng->mac_fast;
        WfMacFast* const restrict mfid = eng->mac_fast_id;
        uint64_t* const restrict imb = eng->is_macro_bits;
        uint64_t* const restrict idb = eng->is_defined_bits;
        const uint64_t* const restrict pdep_bits = eng->pp_plan_dep_bits;
        uint32_t* const restrict imv = eng->ident_mac_ver;
        for (uint32_t i = st->undo_undef_cnt; i > 0u; i -= 1u)
        {
            const WfPreUndoUndef* const u = &st->undo_undefs[i - 1u];
            const uint32_t uid = u->id;
            const uint32_t word = uid >> 6;
            const uint64_t bit = UINT64_C(1) << (uid & 63u);
            moi[uid] = (uint16_t)u->mid;
            mf[u->mid] = u->mf;
            mfid[uid] = u->mf;
            imb[word] |= bit;
            idb[word] |= bit;
            if (BUSTER_UNLIKELY(has_pdep && (pdep_bits[word] & bit) != 0u))
            {
                imv[uid] += 1u;
            }
        }
        st->undo_undef_cnt = 0u;
        eng->pp_macro_gen += 1u;
    }

    // 2. Clear member_l1 dirty slots and roll back post-preamble member hash slots.
    if (eng->struct_field_count != 0u || eng->memb_dirty_count != 0u)
    {
        WfMemberCache* const ml1 = eng->member_l1;
        uint64_t* const md = eng->member_l1_dirty;
        const __m512i vz = _mm512_setzero_si512();
        for (uint32_t w = 0u; w < (BUSTER_WF_MEMB_L1_SIZE / 64u); w += 8u)
        {
            const __m512i vw = _mm512_loadu_si512((const void*)(md + w));
            uint32_t nz = (uint32_t)_mm512_test_epi64_mask(vw, vw);
            if (BUSTER_UNLIKELY(nz != 0u))
            {
                uint64_t tmp[8] __attribute__((aligned(64)));
                _mm512_store_si512((void*)tmp, vw);
                _mm512_storeu_si512((void*)(md + w), vz);
                while (nz != 0u)
                {
                    const uint32_t j = (uint32_t)__builtin_ctz(nz);
                    nz &= nz - 1u;
                    uint64_t bits = tmp[j];
                    const uint32_t base = (w + j) << 6;
                    while (bits != 0u)
                    {
                        ml1[base + (uint32_t)__builtin_ctzll(bits)].full_key = 0u;
                        bits &= bits - 1u;
                    }
                }
            }
        }
        if (st->post_memb_cnt != 0u)
        {
            WfMemberSet* const ms = eng->members;
            const uint32_t nms = st->post_memb_cnt;
            const uint32_t* const slots = st->post_memb_slots;
            for (uint32_t i = 0u; i < nms; i += 1u)
            {
                const uint32_t pk = slots[i];
                WfMemberSet* const set = ms + (pk >> 2);
                const uint32_t w = pk & 3u;
                set->full_key[w] = 0u;
                set->byte_off[w] = 0u;
                set->field_type[w] = 0u;
                set->field_idx[w] = 0u;
            }
            st->post_memb_cnt = 0u;
        }
        eng->memb_dirty_count = hwm->memb_dirty_count;
    }

    // 3. Undo lazy-materialized or ABI-cached preamble WfStructInfo and WfFnSig entries.
    if (st->undo_struct_cnt != 0u)
    {
        for (uint32_t i = st->undo_struct_cnt; i > 0u; i -= 1u)
        {
            const WfPreUndoStruct* const u = &st->undo_structs[i - 1u];
            eng->structs[u->sid] = u->info;
        }
        st->undo_struct_cnt = 0u;
    }
    if (st->undo_fn_sig_cnt != 0u)
    {
        for (uint32_t i = st->undo_fn_sig_cnt; i > 0u; i -= 1u)
        {
            const WfPreUndoFnSig* const u = &st->undo_fn_sigs[i - 1u];
            eng->fn_sigs[u->sig_idx] = u->sig;
        }
        st->undo_fn_sig_cnt = 0u;
    }

    // 4. Reset preamble static-inline emitted flags.
    if (eng->pre_inl_emitted_dirty && eng->inl_defs != NULL)
    {
        WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
        const uint32_t ninl = hwm->inl_def_count;
        for (uint32_t di = 0u; di < ninl; di += 1u)
        {
            defs[di].emitted = false;
        }
        eng->pre_inl_emitted_dirty = false;
    }

    // 5. Undo in-place mutations FIRST, then zero post-preamble newly-dirtied ident slots.
    if (st->undo_bind_cnt != 0u)
    {
        WfBind* const restrict bs = eng->binds;
        for (uint32_t i = st->undo_bind_cnt; i > 0u; i -= 1u)
        {
            bs[st->undo_binds[i - 1u].id] = st->undo_binds[i - 1u].old;
        }
        st->undo_bind_cnt = 0u;
    }
    if (eng->bind_dirty_count > st->hwm_bind_dirty)
    {
        WfBind* const restrict bs = eng->binds;
        const uint32_t* const restrict bids = eng->bind_dirty_ids;
        const uint32_t nb = eng->bind_dirty_count;
        for (uint32_t i = st->hwm_bind_dirty; i < nb; i += 1u)
        {
            bs[bids[i]] = 0u;
        }
        eng->bind_dirty_count = st->hwm_bind_dirty;
    }

    if (st->undo_sym_cnt != 0u)
    {
        uint32_t* const restrict isi = eng->ident_sym_idx;
        for (uint32_t i = st->undo_sym_cnt; i > 0u; i -= 1u)
        {
            isi[st->undo_syms[i - 1u].id] = st->undo_syms[i - 1u].old;
        }
        st->undo_sym_cnt = 0u;
    }
    if (eng->sym_dirty_count > hwm->sym_dirty_count)
    {
        uint32_t* const restrict isi = eng->ident_sym_idx;
        const uint32_t* const restrict sids = eng->sym_dirty_ids;
        const uint32_t ns = eng->sym_dirty_count;
        for (uint32_t i = hwm->sym_dirty_count; i < ns; i += 1u)
        {
            isi[sids[i]] = 0u;
        }
        eng->sym_dirty_count = hwm->sym_dirty_count;
    }

    if (st->undo_tag_cnt != 0u)
    {
        uint32_t* const restrict tsi = eng->tag_struct_id;
        for (uint32_t i = st->undo_tag_cnt; i > 0u; i -= 1u)
        {
            tsi[st->undo_tags[i - 1u].id] = st->undo_tags[i - 1u].old;
        }
        st->undo_tag_cnt = 0u;
    }
    if (eng->tag_dirty_count > hwm->tag_dirty_count)
    {
        uint32_t* const restrict tsi = eng->tag_struct_id;
        const uint32_t* const restrict tids = eng->tag_dirty_ids;
        const uint32_t nt = eng->tag_dirty_count;
        for (uint32_t i = hwm->tag_dirty_count; i < nt; i += 1u)
        {
            tsi[tids[i]] = 0u;
        }
        eng->tag_dirty_count = hwm->tag_dirty_count;
    }

    if (st->undo_ty_extra_cnt != 0u)
    {
        uint16_t* const restrict te = eng->ident_ty_extra;
        for (uint32_t i = st->undo_ty_extra_cnt; i > 0u; i -= 1u)
        {
            te[st->undo_ty_extras[i - 1u].id] = st->undo_ty_extras[i - 1u].old;
        }
        st->undo_ty_extra_cnt = 0u;
    }
    if (eng->ty_extra_dirty_count > st->hwm_ty_extra_dirty)
    {
        uint16_t* const restrict te = eng->ident_ty_extra;
        const uint32_t* const restrict tids = eng->ty_extra_dirty_ids;
        const uint32_t nte = eng->ty_extra_dirty_count;
        for (uint32_t i = st->hwm_ty_extra_dirty; i < nte; i += 1u)
        {
            te[tids[i]] = 0u;
        }
        eng->ty_extra_dirty_count = st->hwm_ty_extra_dirty;
    }

    if (eng->has_asm_renames || st->undo_asm_cnt != 0u || eng->asm_dirty_count > st->hwm_asm_dirty)
    {
        if (st->undo_asm_cnt != 0u)
        {
            uint32_t* const restrict iao = eng->ident_asm_off;
            for (uint32_t i = st->undo_asm_cnt; i > 0u; i -= 1u)
            {
                iao[st->undo_asms[i - 1u].id] = st->undo_asms[i - 1u].old;
            }
            st->undo_asm_cnt = 0u;
        }
        if (eng->asm_dirty_count > st->hwm_asm_dirty)
        {
            uint32_t* const restrict iao = eng->ident_asm_off;
            const uint32_t* const restrict aids = eng->asm_dirty_ids;
            const uint32_t na = eng->asm_dirty_count;
            for (uint32_t i = st->hwm_asm_dirty; i < na; i += 1u)
            {
                iao[aids[i]] = 0u;
            }
            eng->asm_dirty_count = st->hwm_asm_dirty;
        }
        eng->has_asm_renames = hwm->has_asm_renames;
        eng->asm_str_top = st->hwm_asm_str_top;
    }

    // 6. Roll back fn_proto_idx: zero post-preamble lazy_protos FIRST, then undo overwritten preamble protos.
    if (eng->lazy_proto_count > hwm->lazy_proto_count)
    {
        uint16_t* const restrict fpi = eng->fn_proto_idx;
        const WfLazyProto* const restrict lps = eng->lazy_protos;
        const uint32_t lpc = eng->lazy_proto_count;
        for (uint32_t i = hwm->lazy_proto_count + 1u; i <= lpc; i += 1u)
        {
            fpi[lps[i].name_id] = 0u;
        }
    }
    if (st->undo_proto_cnt != 0u)
    {
        uint16_t* const restrict fpi = eng->fn_proto_idx;
        for (uint32_t i = st->undo_proto_cnt; i > 0u; i -= 1u)
        {
            fpi[st->undo_protos[i - 1u].id] = st->undo_protos[i - 1u].old;
        }
        st->undo_proto_cnt = 0u;
    }
    eng->lazy_proto_count = hwm->lazy_proto_count;

    // 7. Roll back arr_ht and header hash tables past HWM.
    if (eng->arr_count > hwm->arr_count)
    {
        uint16_t* const restrict aht = eng->arr_ht;
        const uint16_t* const restrict aslots = eng->arr_ht_slots;
        const uint32_t ac = eng->arr_count;
        for (uint32_t i = hwm->arr_count + 1u; i <= ac; i += 1u)
        {
            aht[aslots[i] % BUSTER_WF_ARRAY_SLOTS] = 0u;
        }
        eng->arr_count = hwm->arr_count;
    }
    if (eng->hdr_cache_count > hwm->hdr_cache_count)
    {
        uint16_t* const ht = eng->hdr_ino_ht;
        const uint16_t* const sl = eng->hdr_ino_slots;
        const uint32_t hc = eng->hdr_cache_count;
        for (uint32_t i = hwm->hdr_cache_count; i < hc; i += 1u)
        {
            ht[sl[i]] = 0u;
        }
        eng->hdr_cache_count = hwm->hdr_cache_count;
    }
    if (eng->hdr_ang_count > st->hwm_hdr_ang)
    {
        uint16_t* const ht = eng->hdr_ang_ht;
        const uint16_t* const sl = eng->hdr_ang_slots;
        const uint32_t ac = eng->hdr_ang_count;
        for (uint32_t i = st->hwm_hdr_ang; i < ac; i += 1u)
        {
            ht[sl[i]] = 0u;
        }
        eng->hdr_ang_count = st->hwm_hdr_ang;
    }
    {
        const uint32_t vc = eng->vfs_count < 1024u ? eng->vfs_count : 1024u;
        const size_t vfs_bw = (size_t)((vc + 63u) >> 6) * sizeof(uint64_t);
        if (vfs_bw != 0u)
        {
            memcpy(eng->hdr_vfs_seen, hwm->hdr_vfs_seen, vfs_bw);
            memcpy(eng->hdr_vfs_po, hwm->hdr_vfs_po, vfs_bw);
        }
    }

    // 8. Restore preamble syms and clear ELF section buffers.
    if (hwm->sym_count > 1u)
    {
        memcpy(eng->syms, st->saved_syms, (size_t)hwm->sym_count * sizeof(WfObjSym));
    }
    eng->sym_count = hwm->sym_count;
    eng->local_sym_count = hwm->local_sym_count;
    if (eng->rodata_used != 0u)
    {
        memset(eng->rodata, 0, eng->rodata_used);
    }
    if (eng->data_used != 0u)
    {
        memset(eng->data_sec, 0, eng->data_used);
    }
    if (eng->tdata_used != 0u)
    {
        memset(eng->tdata, 0, eng->tdata_used);
    }
    eng->text_used = 0u;
    eng->rodata_used = 0u;
    wf_ro_str_reset(eng);
    eng->data_used = 0u;
    eng->bss_used = 0u;
    eng->tdata_used = 0u;
    eng->tbss_used = 0u;
    eng->text_align = 0u;
    eng->rodata_align = 0u;
    eng->data_align = 0u;
    eng->bss_align = 0u;
    eng->tdata_align = 0u;
    eng->tbss_align = 0u;
    eng->realign_fn_count = 0u;
    eng->eh_event_count = 0u;
    eng->eh_pending_count = 0u;
    eng->fn_local_align = 0u;
    eng->stream_init.active = false;
    eng->reloc_count = 0u;
    eng->outside_fns = 0u;
    eng->outside_fns_seen = 0u;
    eng->null_tests = 0u;
    eng->raw_reloc_count = 0u;
    eng->late_object_count = 0u;
    eng->bss_has_gaps = false;
    eng->tls_reloc_count = 0u;
    eng->data_reloc_count = 0u;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_looks = 0u;
    eng->data_reloc_max_off = 0u;
    eng->data_reloc_from = 0u;
    eng->init_other.reloc_count = 0u;
    eng->init_other.reloc_max_off = 0u;
    wf_init_note_rewind(eng, 0u);
    eng->init_rep_count = 0u;
    eng->init_note_from = 0u;
    eng->elf_out_size = 0u;
    if (eng->elf_map != NULL || eng->elf_map_fd >= 0)
    {
        wf_elf_map_abort_cold(eng, false);
    }

    // 9. Restore preamble scalar HWMs (keeping monotonic PP/literal pools intact) and clear transient state.
    wf_type_rows_drop(eng, hwm->type_row_count);
    eng->stand_in_count = hwm->stand_in_count;
    eng->ptr_assign_cold = hwm->ptr_assign_cold;
    eng->redeclared_count = hwm->redeclared_count;
    eng->const_lit_count = 0u;
    eng->const_object_count = 0u;
    eng->const_not_null_count = 0u;
    eng->const_leaf_count = 0u;
    eng->init_keeps_notes = false;
    eng->const_image_open = false;
    eng->const_resolving = false;
    wf_const_locals_drop(eng);
    if (BUSTER_UNLIKELY(eng->link_log_count != hwm->link_log_count))
    {
        eng->link_log_count = hwm->link_log_count;
        wf_link_log_apply_cold(eng);
    }
    eng->struct_count = hwm->struct_count;
    eng->struct_field_count = hwm->struct_field_count;
    eng->fn_sig_count = hwm->fn_sig_count;
    eng->fn_sig_ext_used = hwm->fn_sig_ext_used;
    eng->vec_type_count = hwm->vec_type_count;
    eng->lazy_tok_used = hwm->lazy_tok_used;
    eng->inl_def_count = hwm->inl_def_count;
    eng->inl_param_used = hwm->inl_param_used;
    eng->inl_tok_used = hwm->inl_tok_used;
    eng->inl_data_used = hwm->inl_data_used;
    eng->pp_counter = hwm->pp_counter;
    eng->va_list_type = hwm->va_list_type;
    eng->decl_vec_size = hwm->decl_vec_size;
    eng->decl_attr_align = hwm->decl_attr_align;
    eng->decl_alias_target_id = hwm->decl_alias_target_id;
    eng->keep_fn_count = hwm->keep_fn_count;
    eng->attr_weak_count = hwm->attr_weak_count;
    eng->init_fn_count = hwm->init_fn_count;
    eng->sec_obj_count = hwm->sec_obj_count;
    eng->fn_align_count = hwm->fn_align_count;
    eng->cond_ran_mask = hwm->cond_ran_mask;
    eng->pragma_pack = hwm->pragma_pack;
    eng->pragma_pack_sp = hwm->pragma_pack_sp;
    if (hwm->pragma_pack_sp != 0u)
    {
        memcpy(eng->pragma_pack_stk, hwm->pragma_pack_stk, sizeof(eng->pragma_pack_stk));
    }
    eng->pragma_visibility = hwm->pragma_visibility;
    eng->pragma_visibility_sp = hwm->pragma_visibility_sp;
    if (hwm->pragma_visibility_sp != 0u)
    {
        memcpy(eng->pragma_visibility_stk, hwm->pragma_visibility_stk, sizeof(eng->pragma_visibility_stk));
    }
    eng->pragma_fenv_access = hwm->pragma_fenv_access;
    eng->last_type_code = hwm->last_type_code;
    eng->cond_active_cidx = hwm->cond_active_cidx;
    eng->cond_active_inc_depth = hwm->cond_active_inc_depth;
    const uint32_t keep_src_hwm = st->sticky_src_hwm > ent->src_hwm ? st->sticky_src_hwm : ent->src_hwm;
    wf_pre_refresh_spellings_cold(eng, st->sticky_i64_src_hwm, st->sticky_f64_src_hwm, keep_src_hwm);
    eng->has_macros = hwm->has_macros;
    eng->has_defines = hwm->has_defines;
    eng->decl_is_weak = hwm->decl_is_weak;
    eng->decl_is_inline = hwm->decl_is_inline;
    eng->decl_is_gnu_inline = hwm->decl_is_gnu_inline;
    eng->decl_is_tls = hwm->decl_is_tls;
    eng->decl_is_packed = hwm->decl_is_packed;
    eng->inl_has_nonstatic = hwm->inl_has_nonstatic;
    eng->inl_has_c99 = hwm->inl_has_c99;
    eng->fn_defined_again = hwm->fn_defined_again;
    eng->has_half_float_typedef = hwm->has_half_float_typedef;
    eng->in_tile_lazy = false;
    eng->has_in_tile_lazy = false;
    eng->multi_tile = false;

    eng->pp_if_depth = 0u;
    eng->mop_count = 0u;
    eng->flush_gen = 0u;
    eng->expr_stk_top = 0u;
    eng->expr_waits = 0u;
    eng->expr_cast_top = 0u;
    eng->expr_outer_live = 0u;
    eng->expr_ol_top = 0u;
    eng->call_leaf_top = 0u;
    eng->expr_cond_false_lbl = 0u;
    eng->qfn_count = 0u;
    eng->qfn_pused = 0u;
    eng->label_count = 0u;
    eng->patch_count = 0u;
    eng->fn_fixup_count = 0u;
    eng->label_data_fixup_count = 0u;
    eng->sym_alias_count = 0u;
    eng->decl_keep_fn = false;
    eng->emitting_deferred = false;
    wf_reset_dead_code(eng);
    wf_reset_decl_link_attrs(eng);
    eng->cleanup_count = 0u;
    eng->push_bytes = 0u;
    eng->stmt_expr = NULL;
    eng->cleanup_save_slot = 0;
    eng->cleanup_fn_active = false;
    eng->cleanup_base = 0u;
    eng->vm_eval = false;
    eng->vm_effects = false;
    eng->vm_params = false;
    eng->undo_count = 0u;
    eng->tag_undo_count = 0u;
    eng->list_names_kept = 0u;
    eng->list_scope = 0u;
    eng->list_name_count = 0u;
    eng->local_scope_depth = 0u;
    eng->cur_fn_name_id = 0u;
    eng->cur_fn_name_sym = 0u;
    eng->cur_fn_name_ty = 0u;
    eng->enum_const_count = hwm->enum_const_count;
    eng->lex_pos = 0u;
    eng->raw_bytes_count = 0u;
    eng->raw_byte_buf_used = 0u;
    eng->lex_in_raw_init = false;
    eng->lex_raw_need_comma = false;
    eng->lazy_tile_used = 0u;
    eng->always_inline_unit += 1u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->failed = false;
    eng->fail_stays = false;
    eng->fail_reason = NULL;
    eng->pp_macro_sp = 0u;
    eng->inc_depth = 0u;
    eng->dep_extra_count = 0u;
    eng->dep_seen_epoch += 1u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->pp_has_line_macros = false;
    eng->tile->dyn_line_count = 0u;
    eng->lex_stopped_at_dir = false;
    eng->pp_if_counter_stop = false;
    eng->pp_elif_resume = false;
    eng->pp_dep_capture_cnt = 0u;
    eng->pp_dep_capture_on = 0u;
    eng->tile->kind = eng->tile->kind_buf0;
    eng->tile->tok_len = eng->tile->tok_len_buf0;
    eng->tile->data = eng->tile->data_buf0;
    eng->tile->alt_kind = eng->tile->buf1_kind;
    eng->tile->alt_data = eng->tile->buf1_data;
#if BUSTER_WF_DBG
    eng->tile->pos = eng->tile->buf0_pos;
    eng->tile->alt_pos = eng->tile->buf1_pos;
#endif
    const uint32_t src_start = wf_source_bom_len(eng->src_arena, eng->src_len);
    eng->cur_src_start = src_start;
    eng->cur_src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].src_start = src_start;
    eng->inc_stack[0].src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].saved_pos = src_start;
    eng->inc_stack[0].line_off = src_start;
    eng->inc_stack[0].line_num = 1;
    eng->inc_stack[0].virt_file_off = eng->inc_stack[0].file_path_off;
    eng->inc_stack[0].virt_file_len = eng->inc_stack[0].file_path_len;
    eng->inc_stack[0].quoted_file_len = 0u;
    eng->src = eng->src_arena;
    eng->src_arena_used = keep_src_hwm;
    memset(&eng->stats, 0, sizeof(eng->stats));
    if (timed)
    {
        eng->stats.io_read_ns = read_ns;
    }
}

BUSTER_WF_COLD
static bool wf_pre_pool_ensure_scratch_cold(WfPrePool* pool)
{
    if (pool->scratch == NULL)
    {
        void* const xm = mmap(NULL, (size_t)BUSTER_WF_MAX_IDENTS * 40u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (xm != MAP_FAILED)
        {
            (void)madvise(xm, (size_t)BUSTER_WF_MAX_IDENTS * 40u, MADV_NOHUGEPAGE);
            pool->scratch = (uint8_t*)xm;
        }
    }
    return pool->scratch != NULL;
}

static inline uint64_t wf_pre_pool_batch_off(void)
{
    const uint64_t store_off = ((uint64_t)sizeof(WfPrePool) + 63u) & ~UINT64_C(63);
    const uint64_t store_end = store_off + (uint64_t)BUSTER_WF_PRE_STORE_BYTES;
    return (store_end + BUSTER_WF_HUGE_PAGE - 1u) & ~(BUSTER_WF_HUGE_PAGE - 1u);
}

static inline uint8_t* wf_pre_pool_batch_buf(WfPrePool* pool)
{
    const uint64_t batch_off = wf_pre_pool_batch_off();
    return (pool != NULL && pool->map_sz >= batch_off + (uint64_t)BUSTER_WF_BATCH_BUF_BYTES + BUSTER_WF_HUGE_PAGE)
               ? ((uint8_t*)pool + batch_off)
               : NULL;
}

BUSTER_WF_COLD
static WfPrePool* wf_pre_pool_get_cold(WfEngine* eng)
{
    WfPrePool* pool = eng->pre_pool;
    if (pool == NULL)
    {
        const uint64_t store_off = ((uint64_t)sizeof(WfPrePool) + 63u) & ~UINT64_C(63);
        const uint64_t store_end = store_off + (uint64_t)BUSTER_WF_PRE_STORE_BYTES;
        const uint64_t batch_off = wf_pre_pool_batch_off();
        const uint64_t need_bytes = eng->batch_large ? (batch_off + (uint64_t)BUSTER_WF_BATCH_BUF_BYTES) : store_end;
        const uint64_t map_sz = need_bytes + BUSTER_WF_HUGE_PAGE;
        void* const raw = mmap(NULL, (size_t)map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (raw != MAP_FAILED)
        {
            const uintptr_t aligned = ((uintptr_t)raw + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
            // Large batches (>=256 units, e.g. musl) use THPs across the whole pool+store to avoid 4 KiB
            // minor faults and dTLB pressure; small batches (Lua, c-testsuite) keep the first 2 MiB on 4 KiB
            // pages so they never zero a 2 MiB THP for a <256 KiB store.
            (void)madvise(raw, (size_t)map_sz, MADV_NOHUGEPAGE);
            if (eng->batch_large)
            {
                (void)madvise((void*)aligned, (size_t)need_bytes, MADV_HUGEPAGE);
            }
            else if (need_bytes > BUSTER_WF_HUGE_PAGE)
            {
                (void)madvise((void*)(aligned + BUSTER_WF_HUGE_PAGE), (size_t)(need_bytes - BUSTER_WF_HUGE_PAGE), MADV_HUGEPAGE);
            }
            pool = (WfPrePool*)aligned;
            pool->map_raw = raw;
            pool->map_sz = map_sz;
            pool->store = (uint8_t*)aligned + store_off;
            pool->scratch = NULL;
            eng->pre_pool = pool;
        }
        else
        {
            eng->pre_pool_off = true;
        }
    }
    return pool;
}

BUSTER_WF_COLD
static void wf_pre_pool_clear_cold(WfPrePool* pool)
{
    if (pool != NULL)
    {
        pool->entry_count = 0u;
        pool->generation += 1u;
        pool->store_used = 0u;
        pool->batch_first_sight = 0u;
        pool->batch_restored = 0u;
        pool->any_hoisted = false;
        pool->breaker_tripped = false;
        memset(pool->slots, 0, sizeof(pool->slots));
        memset(pool->hdr_tested_bloom, 0, sizeof(pool->hdr_tested_bloom));
    }
}

// Keep the index at most half full. Slots hold entry numbers plus one so
// the zero-filled mapping starts empty. A match always checks both strings.
static inline uint32_t wf_pre_find_slot(const WfPrePool* pool, const uint8_t* canon, uint32_t len,
                                        const char* path, uint32_t dir_len, uint64_t key)
{
    const uint32_t mask = 2u * BUSTER_WF_PRE_MAX_ENTRIES - 1u;
    uint32_t slot = (uint32_t)(key >> 32) & mask;
    while (pool->slots[slot] != 0u)
    {
        const WfPreEntry* const e = &pool->entries[pool->slots[slot] - 1u];
        if (e->key == key && e->block_len == len && e->dir_len == dir_len && memcmp(pool->store + e->block_off, canon, len) == 0 &&
            (dir_len == 0u || memcmp(pool->store + e->dir_off, path, dir_len) == 0))
        {
            break;
        }
        slot = (slot + 1u) & mask;
    }
    return slot;
}

typedef struct WfPreCachedScan WfPreCachedScan;
struct WfPreCachedScan
{
    const uint8_t* src;
    const uint8_t* canon;
    const WfPreLine* lines;
    uint32_t src_len;
    uint32_t first_quoted;
    uint32_t line_count;
    uint32_t canon_len;
    uint32_t skip;
    bool populate;
    bool quoted;
    bool scan_valid;
};

// Compiles one unit of a batch through the preamble pool. Callers may either call wf_engine_reset_warm
// beforehand or set eng->deferred_warm_reset = true to allow O(post-preamble dirty) sticky warm resets.
// When `pre` supplies pre-read source bytes (and optionally a `#define`-free cached preamble scan), the
// unit loads from memory and skips redundant preamble scanning (#6333).
BUSTER_WF_COLD
static bool wf_compile_unit_pooled_ex(WfEngine* eng, const char* path, bool timed, const WfPreCachedScan* pre)
{
    const bool pool_active = wf_pre_pool_active(eng)
#if BUSTER_WF_OPT
                             && !(eng->opt != NULL && eng->opt->cfg.opt_active &&
                                  (eng->opt->cfg.opt_level != WF_OPT_O0 || eng->opt->cfg.force_capture))
#endif
        ;
    if (eng->deferred_warm_reset && (eng->failed || !pool_active || eng->cli_include_count != 0u))
    {
        wf_engine_reset_warm(eng);
    }
    const bool has_pre_src = pre != NULL && pre->src != NULL;
    const uint64_t tr0 = timed ? wf_now_ns() : 0u;
    bool ok = has_pre_src ? wf_batch_load_source_cold(eng, path, pre->src, pre->src_len, pre->populate)
                          : wf_read_source_into_slab(eng, path);
    const uint64_t read_ns = timed ? (wf_now_ns() - tr0) : 0u;
    if (!ok && eng->deferred_warm_reset)
    {
        const char* const fr = eng->fail_reason;
        wf_engine_reset_warm(eng);
        eng->fail_reason = fr;
        eng->failed = true;
    }
    if (timed && !eng->deferred_warm_reset)
    {
        eng->stats.io_read_ns += read_ns;
    }
    WfPrePool* const pool = (ok && pool_active && eng->cli_include_count == 0u) ? wf_pre_pool_get_cold(eng) : NULL;
    if (pool != NULL)
    {
        wf_pp_init_sys_dirs_cold(eng);
        const uint64_t print = wf_pre_config_print(eng);
        if (print != pool->config_print)
        {
            const uint64_t config = wf_pre_config_hash(eng);
            if (config != pool->config)
            {
                wf_pre_pool_clear_cold(pool);
                eng->last_pre_ent = NULL;
            }
            pool->config = config;
            pool->config_print = print;
        }
        bool quoted = false;
        uint8_t canon_buf[BUSTER_WF_PRE_MAX_BLOCK];
        const uint8_t* canon = canon_buf;
        uint32_t blen = 0u;
        WfPreBounds bounds_buf;
        const WfPreLine* lines = bounds_buf.lines;
        uint32_t line_count = 0u;
        uint32_t first_quoted = UINT32_MAX;
        WfPreHoist hoists[BUSTER_WF_PRE_MAX_HOIST];
        uint32_t hoist_cnt = 0u;
        uint32_t skip = 0u;
        if (pre != NULL && pre->scan_valid)
        {
            canon = pre->canon;
            blen = pre->canon_len;
            quoted = pre->quoted;
            lines = pre->lines;
            line_count = pre->line_count;
            first_quoted = pre->first_quoted;
            skip = pre->skip;
        }
        else
        {
            skip = wf_pre_block_scan_ex(eng, pool, eng->src + eng->cur_src_start, (uint64_t)eng->cur_src_end - eng->cur_src_start,
                                        canon_buf, &blen, &quoted, &bounds_buf, hoists, &hoist_cnt);
            line_count = bounds_buf.count;
            first_quoted = bounds_buf.first_quoted;
            if (hoist_cnt > 0u)
            {
                pool->any_hoisted = true;
            }
        }
        const char* const slash = strrchr(path, '/');
        const uint32_t dlen = quoted && slash != NULL ? (uint32_t)(slash - path) : 0u;
        WfPreEntry* ent = NULL;
        WfPreEntry* cap_ent = NULL;
        bool cap_live = false;
        const uint64_t dir_key = dlen == 0u ? 0u : (uint64_t)wf_hash_long((const uint8_t*)path, dlen) * UINT64_C(0xc2b2ae3d27d4eb4f) + dlen;
        if (blen == 0u || line_count == 0u)
        {
            pool->no_block += 1u;
        }
        else
        {
            int32_t ready_idx = -1;
            WfPreEntry* ready_ent = NULL;
            int32_t seen_idx = -1;
            WfPreEntry* seen_ent = NULL;
            bool any_missing = false;
            bool full_missing = false;
            bool stale_reset = false;
            for (int32_t i = (int32_t)line_count - 1; i >= 0; i -= 1)
            {
                const WfPreLine line = lines[i];
                const uint32_t dir = line.len >= first_quoted ? dlen : 0u;
                const uint64_t key = (uint64_t)line.hash * UINT64_C(0x9e3779b97f4a7c15) ^ (dir != 0u ? dir_key : 0u);
                const uint32_t slot = wf_pre_find_slot(pool, canon, line.len, path, dir, key);
                if (pool->slots[slot] == 0u)
                {
                    any_missing = true;
                    if (i == (int32_t)line_count - 1)
                    {
                        full_missing = true;
                    }
                    continue;
                }
                WfPreEntry* const e = &pool->entries[pool->slots[slot] - 1u];
                if (e->state == BUSTER_WF_PRE_READY)
                {
                    if (!eng->batch_ident_persist || e->epoch != eng->batch_ident_epoch)
                    {
                        pool->stale += 1u;
                        wf_pre_pool_clear_cold(pool);
                        eng->last_pre_ent = NULL;
                        ready_idx = -1;
                        ready_ent = NULL;
                        seen_idx = -1;
                        seen_ent = NULL;
                        any_missing = true;
                        full_missing = true;
                        stale_reset = true;
                        break;
                    }
                    if (ready_ent == NULL)
                    {
                        ready_ent = e;
                        ready_idx = i;
                    }
                }
                else if (e->state == BUSTER_WF_PRE_SEEN && ready_ent == NULL)
                {
                    if (seen_ent == NULL && (i == (int32_t)line_count - 1 || e->hits >= 1u))
                    {
                        seen_ent = e;
                        seen_idx = i;
                    }
                    else if (i < (int32_t)line_count - 1)
                    {
                        e->hits += 1u;
                    }
                }
            }
            if (!stale_reset && any_missing)
            {
                const uint64_t need = (((uint64_t)blen + 15u) & ~UINT64_C(15)) + (((uint64_t)dlen + 15u) & ~UINT64_C(15));
                if (pool->store_used + need <= BUSTER_WF_PRE_STORE_BYTES)
                {
                    const uint64_t shared_block_off = pool->store_used;
                    memcpy(pool->store + shared_block_off, canon, blen);
                    const uint64_t shared_dir_off = shared_block_off + (((uint64_t)blen + 15u) & ~UINT64_C(15));
                    if (dlen != 0u)
                    {
                        memcpy(pool->store + shared_dir_off, path, dlen);
                    }
                    pool->store_used += need;
                    bool added_full = false;
                    for (uint32_t i = 0u; i < line_count; i += 1u)
                    {
                        const WfPreLine line = lines[i];
                        const uint32_t dir = line.len >= first_quoted ? dlen : 0u;
                        const uint64_t key = (uint64_t)line.hash * UINT64_C(0x9e3779b97f4a7c15) ^ (dir != 0u ? dir_key : 0u);
                        const uint32_t slot = wf_pre_find_slot(pool, canon, line.len, path, dir, key);
                        if (pool->slots[slot] != 0u)
                        {
                            continue;
                        }
                        if (pool->entry_count >= BUSTER_WF_PRE_MAX_ENTRIES)
                        {
                            pool->full += 1u;
                            break;
                        }
                        WfPreEntry* const e = &pool->entries[pool->entry_count];
                        pool->entry_count += 1u;
                        pool->slots[slot] = (uint16_t)pool->entry_count;
                        memset(e, 0, sizeof(*e));
                        e->key = key;
                        e->block_len = line.len;
                        e->dir_len = dir;
                        e->block_off = shared_block_off;
                        e->dir_off = dir != 0u ? shared_dir_off : 0u;
                        e->touched_off = UINT64_MAX;
                        e->state = BUSTER_WF_PRE_SEEN;
                        if (i == line_count - 1u)
                        {
                            added_full = true;
                        }
                    }
                    if (full_missing && added_full)
                    {
                        pool->first_sight += 1u;
                        pool->batch_first_sight += 1u;
                    }
                }
                else
                {
                    pool->full += 1u;
                }
            }
            if (seen_ent != NULL && seen_idx > ready_idx && eng->batch_ident_persist && eng->batch_rem_plus1 != 1u)
            {
                if (eng->deferred_warm_reset)
                {
                    wf_engine_reset_warm(eng);
                    if (timed)
                    {
                        eng->stats.io_read_ns = read_ns;
                    }
                }
                const uint64_t scratch_off = (uint64_t)BUSTER_WF_MAX_IDENTS * 12u;
                const uint64_t scratch_cap = (uint64_t)BUSTER_WF_MAX_IDENTS * 40u - scratch_off;
                // What doesn't fit there is read again, which a pipe's text can't be.
                const bool has_again = !eng->in_stream || eng->src_len <= scratch_cap;
                if (has_again && eng->batch_ident_persist && wf_pre_pool_ensure_scratch_cold(pool))
                {
                    eng->last_pre_ent = NULL;
                    const uint64_t saved_len = eng->src_len;
                    const bool saved_in_mem = !has_pre_src && saved_len <= scratch_cap;
                    if (saved_in_mem && saved_len > 0u)
                    {
                        memcpy(pool->scratch + scratch_off, eng->src, (size_t)saved_len);
                    }
                    if ((has_pre_src ? wf_batch_load_source_cold(eng, path, pool->store + seen_ent->block_off, seen_ent->block_len, false)
                                     : wf_load_source_buf_into_slab(eng, path, pool->store + seen_ent->block_off, seen_ent->block_len)) &&
                        eng->src_arena_used <= BUSTER_WF_PRE_SRC_BASE)
                    {
                        eng->src_arena_used = BUSTER_WF_PRE_SRC_BASE;
                        const bool track_touched = pool->any_hoisted;
                        const bool can_chain = ready_ent != NULL && ready_ent->state == BUSTER_WF_PRE_READY &&
                                               ready_ent->epoch == eng->batch_ident_epoch &&
                                               ready_ent->block_len < seen_ent->block_len &&
                                               (!track_touched || ready_ent->touched_off != UINT64_MAX);
                        if (track_touched)
                        {
                            memset(pool->cap_id_bits, 0, sizeof(pool->cap_id_bits));
                            if (can_chain)
                            {
                                memcpy(pool->cap_touched_bloom, pool->store + ready_ent->touched_off, sizeof(pool->cap_touched_bloom));
                            }
                            else
                            {
                                memset(pool->cap_touched_bloom, 0, sizeof(pool->cap_touched_bloom));
                            }
                        }
                        if (can_chain)
                        {
                            wf_pre_restore_cold(eng, pool, ready_ent, NULL);
                            eng->pre_skip = ready_ent->block_len;
                        }
                        eng->last_pre_ent = NULL;
                        eng->pre_hwm_macro = 0u;
                        eng->pre_hwm_struct = 0u;
                        eng->pre_hwm_sf = 0u;
                        eng->pre_hwm_fn_sig = 0u;
                        eng->pre_hwm_inl = 0u;
                        eng->pre_hwm_hdr = 0u;
                        eng->pre_hwm_lazy_proto = 0u;
                        eng->pre_mut_mask = 0u;
                        eng->pre_mac_dirty = true;
                        eng->pre_mac_cache_dirty = true;
                        eng->pre_inl_emitted_dirty = false;
                        eng->pre_capturing = track_touched;
                        eng->pre_building = true;
                        const bool built = wf_compile_memory(eng, false);
                        eng->pre_building = false;
                        eng->pre_capturing = false;
                        const bool partial_prefix = seen_idx < (int32_t)line_count - 1;
                        const WfPredefSnap* const ps_chk = eng->predef_snap;
                        const uint32_t ps_mc = (ps_chk != NULL && ps_chk->valid) ? ps_chk->macro_count : 0u;
                        const bool trivial_partial = built && partial_prefix &&
                                                     eng->macro_count <= ps_mc + 15u &&
                                                     eng->bind_dirty_count == 0u &&
                                                     eng->struct_count <= 1u &&
                                                     eng->hdr_cache_count <= 1u;
                        if (trivial_partial)
                        {
                            seen_ent->state = BUSTER_WF_PRE_SKIPPED;
                            wf_engine_reset_warm(eng);
                        }
                        else
                        {
                            const char* const why = built ? wf_pre_capture_cold(eng, pool, seen_ent) : "the preamble did not compile alone";
                            if (!built)
                            {
                                wf_engine_reset_warm(eng);
                            }
                            if (why == NULL)
                            {
                                seen_ent->state = BUSTER_WF_PRE_READY;
                                seen_ent->hits = 0u;
                                pool->captured += 1u;
                                ready_ent = seen_ent;
                                ready_idx = seen_idx;
                                cap_ent = seen_ent;
                                cap_live = true;
                            }
                            else
                            {
                                seen_ent->state = BUSTER_WF_PRE_REFUSED;
                                wf_pre_note_refusal(pool, why);
                            }
                        }
                    }
                    else
                    {
                        seen_ent->state = BUSTER_WF_PRE_REFUSED;
                        wf_pre_note_refusal(pool, "the preamble could not be loaded alone");
                        wf_engine_reset_warm(eng);
                    }
                    ok = has_pre_src ? wf_batch_load_source_cold(eng, path, pre->src, pre->src_len, false)
                                     : (saved_in_mem ? wf_load_source_buf_into_slab(eng, path, pool->scratch + scratch_off, saved_len)
                                                     : wf_read_source_into_slab(eng, path));
                    if (timed)
                    {
                        eng->stats.io_read_ns = read_ns;
                    }
                }
            }
            if (ready_ent != NULL && ready_idx >= 0)
            {
                ent = ready_ent;
                skip = lines[ready_idx].skip;
            }
        }
        const char* action = blen == 0u ? "no-block" : (ent == NULL ? "first-or-full" : "plain");
        bool did_restore = false;
        if (ok && ent != NULL && ent->state == BUSTER_WF_PRE_READY)
        {
            if (eng->src_arena_used <= BUSTER_WF_PRE_SRC_BASE)
            {
                bool hoist_ok = true;
                if (hoist_cnt > 0u)
                {
                    if (ent->touched_off == UINT64_MAX)
                    {
                        hoist_ok = false;
                    }
                    else
                    {
                        const uint64_t* const touched = (const uint64_t*)(pool->store + ent->touched_off);
                        for (uint32_t hi = 0u; hi < hoist_cnt; hi += 1u)
                        {
                            if (wf_pre_bloom_has(touched, hoists[hi].hash, hoists[hi].len))
                            {
                                wf_pre_bloom_add(pool->hdr_tested_bloom, hoists[hi].hash, hoists[hi].len);
                                hoist_ok = false;
                            }
                        }
                    }
                }
                if (hoist_ok)
                {
                    const WfPredefSnap* const ps_st = eng->predef_snap;
                    const bool sticky_ok = eng->deferred_warm_reset && !cap_live &&
                                           eng->last_pre_ent == ent && eng->last_pre_gen == pool->generation &&
                                           !eng->failed && eng->batch_ident_persist &&
                                           ps_st != NULL && ps_st->valid && eng->snap_arenas_ptr == ps_st &&
                                           eng->ident_count < 196608u && eng->str_pool_used < (5u << 20) && eng->t1_gen < 0x7ff0u &&
                                           !eng->pre_mac_dirty && eng->pre_mut_mask == 0u && !eng->pre_sticky_tainted &&
                                           !eng->batch_has_dyn_line_override && !eng->pp_has_line_macros && !eng->dep_track &&
                                           eng->bind_dirty_count <= 4096u && eng->sym_dirty_count <= 2048u &&
                                           eng->tag_dirty_count <= 1024u && eng->ty_extra_dirty_count <= 4096u &&
                                           eng->asm_dirty_count <= 1024u && eng->memb_dirty_count <= 2048u &&
                                           eng->pp_tok_used < (eng->pp_tok_cap * 3u) / 4u &&
                                           eng->pp_param_used < (eng->pp_param_cap * 3u) / 4u &&
                                           eng->pp_hs_used < (eng->pp_hs_cap * 3u) / 4u &&
                                           eng->pp_flat_dep_used < (eng->pp_flat_dep_cap * 3u) / 4u &&
                                           eng->pp_plan_dep_used < (eng->pp_plan_dep_cap * 3u) / 4u &&
                                           eng->pp_tmpl_used < (eng->pp_tmpl_cap * 3u) / 4u &&
                                           eng->pp_bc_used < (eng->pp_bc_cap * 3u) / 4u &&
                                           eng->i64_count < (BUSTER_WF_MAX_I64_POOL * 3u) / 4u &&
                                           eng->f64_count < (BUSTER_WF_MAX_F64_POOL * 3u) / 4u &&
                                           eng->pp_macro_gen < 60000u &&
                                           pool->sticky.sticky_bloom_adds < 512u;
                    if (sticky_ok)
                    {
                        wf_engine_reset_sticky_cold(eng, pool, ent, timed, read_ns);
                        pool->sticky_hits += 1u;
                        did_restore = true;
                    }
                    else if (cap_live && ent == cap_ent)
                    {
                        // Reuse the just-captured live preamble state directly (zero reset, zero restore!).
                        eng->src_arena_used = ent->src_hwm;
                        wf_ro_str_reset(eng);
                        eng->lex_pos = 0u;
                        eng->carry_brace = 0u;
                        eng->carry_paren = 0u;
                        eng->inc_depth = 0u;
                        eng->pp_if_depth = 0u;
                        eng->mop_count = 0u;
                        eng->flush_gen = 0u;
                        eng->qfn_count = 0u;
                        eng->qfn_pused = 0u;
                        eng->expr_stk_top = 0u;
                        eng->expr_waits = 0u;
                        eng->expr_cast_top = 0u;
                        eng->expr_outer_live = 0u;
                        eng->expr_ol_top = 0u;
                        eng->call_leaf_top = 0u;
                        eng->expr_cond_false_lbl = 0u;
                        eng->tile->dyn_line_count = 0u;
                        eng->lex_stopped_at_dir = false;
                        eng->pp_if_counter_stop = false;
                        eng->pp_elif_resume = false;
                        eng->hdr_replay_var = NULL;
                        eng->hdr_replay_dir_idx = UINT32_MAX;
                        eng->lazy_tile_used = 0u;
                        eng->always_inline_unit += 1u;
                        eng->raw_byte_buf_used = 0u;
                        eng->lex_in_raw_init = false;
                        eng->lex_raw_need_comma = false;
                        eng->emitting_deferred = false;
                        wf_reset_dead_code(eng);
                        eng->failed = false;
                        eng->fail_stays = false;
                        eng->fail_reason = NULL;
                        eng->elf_out_size = 0u;
                        eng->data_reloc_max_off = 0u;
                        eng->pp_dep_capture_cnt = 0u;
                        eng->pp_dep_capture_on = 0u;
                        eng->tile->kind = eng->tile->kind_buf0;
                        eng->tile->tok_len = eng->tile->tok_len_buf0;
                        eng->tile->data = eng->tile->data_buf0;
                        eng->tile->alt_kind = eng->tile->buf1_kind;
                        eng->tile->alt_data = eng->tile->buf1_data;
#if BUSTER_WF_DBG
                        eng->tile->pos = eng->tile->buf0_pos;
                        eng->tile->alt_pos = eng->tile->buf1_pos;
#endif
                        memset(&eng->stats, 0, sizeof(eng->stats));
                        if (timed)
                        {
                            eng->stats.io_read_ns = read_ns;
                        }
                        eng->pre_hwm_macro = eng->macro_count;
                        eng->pre_hwm_struct = eng->struct_count;
                        eng->pre_hwm_sf = eng->struct_field_count;
                        eng->pre_hwm_fn_sig = eng->fn_sig_count;
                        eng->pre_hwm_inl = eng->inl_def_count;
                        eng->pre_hwm_hdr = eng->hdr_cache_count;
                        eng->pre_hwm_lazy_proto = eng->lazy_proto_count;
                        eng->pre_mut_mask = 0u;
                        eng->pre_mac_dirty = false;
                        eng->pre_mac_cache_dirty = false;
                        eng->pre_inl_emitted_dirty = false;
                        eng->last_pre_ent = ent;
                        eng->last_pre_gen = pool->generation;
                        wf_pre_snapshot_sticky_hwm_cold(eng, pool, true);
                        cap_live = false;
                        did_restore = true;
                    }
                    else
                    {
                        if (eng->deferred_warm_reset || cap_live)
                        {
                            wf_engine_reset_warm(eng);
                            if (timed)
                            {
                                eng->stats.io_read_ns = read_ns;
                            }
                            cap_live = false;
                        }
                        if (eng->batch_ident_persist && ent->epoch == eng->batch_ident_epoch)
                        {
                            wf_pre_restore_cold(eng, pool, ent, &pool->sticky.hwm);
                            eng->last_pre_ent = ent;
                            eng->last_pre_gen = pool->generation;
                            wf_pre_snapshot_sticky_hwm_cold(eng, pool, false);
                            did_restore = true;
                        }
                    }
                    if (did_restore)
                    {
                        for (uint32_t hi = 0u; hi < hoist_cnt; hi += 1u)
                        {
                            wf_register_define_empty(eng, eng->src + eng->cur_src_start + hoists[hi].off, hoists[hi].len);
                        }
                        eng->pre_skip = skip;
                        ent->hits += 1u;
                        pool->restored += 1u;
                        pool->batch_restored += 1u;
                        action = sticky_ok ? "sticky" : (ent->block_len < blen ? "prefix" : "restored");
                    }
                }
                else
                {
                    action = "hoist-touched";
                }
            }
            else
            {
                pool->far_source += 1u;
                action = "far-source";
            }
        }
        if (eng->deferred_warm_reset || cap_live)
        {
            wf_engine_reset_warm(eng);
            if (timed)
            {
                eng->stats.io_read_ns = read_ns;
            }
        }
        if (!did_restore)
        {
            eng->last_pre_ent = NULL;
            eng->pre_hwm_macro = 0u;
            eng->pre_hwm_struct = 0u;
            eng->pre_hwm_sf = 0u;
            eng->pre_hwm_fn_sig = 0u;
            eng->pre_hwm_inl = 0u;
            eng->pre_hwm_hdr = 0u;
            eng->pre_hwm_lazy_proto = 0u;
            eng->pre_mut_mask = 0u;
            eng->pre_mac_dirty = true;
            eng->pre_mac_cache_dirty = true;
            eng->pre_inl_emitted_dirty = false;
            eng->pre_sticky_tainted = false;
        }
        if (eng->batch_rem_plus1 != 0u && eng->batch_rem_plus1 <= 24u && pool->batch_first_sight >= 16u && pool->batch_restored == 0u)
        {
            // Small batch with 16+ cumulative unseen full preambles, 0 restores so far, and <=24 units remaining:
            // trip the per-batch breaker (separate from CLI pre_pool_off and reset on wf_pre_pool_clear_cold).
            // This trades off any late repeated tail to avoid zero-reuse capture/scan cost on unique-header batches.
            pool->breaker_tripped = true;
            pool->breaker_trips += 1u;
        }
        if (eng->pre_trace)
        {
            fprintf(stderr, "preamble: %s %s entry=%d state=%u\n", action, path, ent != NULL ? (int)(ent - pool->entries) : -1,
                    ent != NULL ? (unsigned)ent->state : 0u);
        }
    }
    else
    {
        if (eng->deferred_warm_reset)
        {
            wf_engine_reset_warm(eng);
            if (timed)
            {
                eng->stats.io_read_ns = read_ns;
            }
        }
        eng->last_pre_ent = NULL;
        eng->pre_hwm_macro = 0u;
        eng->pre_hwm_struct = 0u;
        eng->pre_hwm_sf = 0u;
        eng->pre_hwm_fn_sig = 0u;
        eng->pre_hwm_inl = 0u;
        eng->pre_hwm_hdr = 0u;
        eng->pre_hwm_lazy_proto = 0u;
        eng->pre_mut_mask = 0u;
        eng->pre_mac_dirty = true;
        eng->pre_mac_cache_dirty = true;
        eng->pre_inl_emitted_dirty = false;
        eng->pre_sticky_tainted = false;
    }
    if (ok)
    {
        ok = wf_compile_memory(eng, timed);
    }
    if (!ok)
    {
        eng->last_pre_ent = NULL;
    }
    return ok;
}

static inline bool wf_compile_unit_pooled(WfEngine* eng, const char* path, bool timed)
{
    return wf_compile_unit_pooled_ex(eng, path, timed, NULL);
}

#define BUSTER_WF_BU_HAS_SRC 1u
#define BUSTER_WF_BU_QUOTED 2u
#define BUSTER_WF_BU_SCAN_VALID 4u

typedef struct WfBatchUnit WfBatchUnit;
struct WfBatchUnit
{
    uint64_t key;
    uint32_t src_off;
    uint32_t src_len;
    uint32_t canon_off;
    uint32_t lines_off;
    uint16_t canon_len;
    uint16_t skip;
    uint16_t line_count;
    uint16_t first_quoted;
    uint16_t dir_len;
    uint8_t flags;
    uint8_t pad;
};
_Static_assert(sizeof(WfBatchUnit) == 40u, "WfBatchUnit layout");

typedef struct WfBatchPlan WfBatchPlan;
struct WfBatchPlan
{
    WfBatchUnit* units;
    uint32_t* order;
    uint8_t* bump;
    uint32_t count;
    uint32_t src_pop_hwm;
};

// Output object stem derived from an input path, matching app/cc.c's default .o naming.
BUSTER_WF_COLD_END BUSTER_MAYBE_UNUSED
static const char* wf_batch_out_stem(const char* path, uint32_t* out_len)
{
    const char* const slash = strrchr(path, '/');
    const char* const base = slash != NULL ? slash + 1 : path;
    size_t blen = strlen(base);
    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
    {
        blen -= 2u;
    }
    *out_len = (uint32_t)blen;
    return base;
}

// Reads one regular source file into dst (up to max_read bytes) through the engine's cached dir-fd opener.
BUSTER_WF_COLD_END BUSTER_MAYBE_UNUSED
static bool wf_batch_read_one_cold(WfEngine* eng, const char* path, uint8_t* dst, uint32_t max_read, uint32_t* out_sz)
{
    bool ok = false;
    uint32_t sz = 0u;
    if (max_read > 0u)
    {
        const int fd = wf_open_source_cold(eng, path);
        if (fd >= 0)
        {
            const uint32_t first_cap = max_read < 65536u ? max_read : 65536u;
            const long raw = wf_read_input_at(fd, dst, first_cap, 0u);
            if (raw >= 0 && (uint32_t)raw < first_cap)
            {
                sz = (uint32_t)raw;
                ok = true;
            }
            else if (raw > 0 && (uint32_t)raw == first_cap)
            {
                struct stat st;
                if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                    st.st_size >= (off_t)first_cap && (uint64_t)st.st_size <= (uint64_t)max_read)
                {
                    sz = (uint32_t)st.st_size;
                    ok = wf_read_input_at(fd, dst + first_cap, sz - first_cap, first_cap) == (long)(sz - first_cap);
                }
            }
#if !BUSTER_WF_CXX
            if (BUSTER_UNLIKELY(ok && eng->pp_strict_ansi))
            {
                // Here already, since the preamble's place in the text is noted before the text is loaded.
                memset(dst + sz, 0, BUSTER_WF_SRC_PAD);
                const uint32_t length = wf_replace_trigraphs_cold(eng, dst, sz);
                eng->in_doubt |= length != sz ? BUSTER_WF_IN_DOUBT : 0u;
                sz = length;
            }
#endif
            if (BUSTER_UNLIKELY(raw == -ESPIPE))
            {
                // Its writer may wait for the object of a unit before it, and what it writes can be read once. So it stays open for
                // its turn.
                eng->in_stream_path = path;
                eng->in_stream_fd = fd;
            }
            else
            {
                (void)close(fd);
            }
        }
    }
    *out_sz = sz;
    return ok;
}

// Pre-reads an unordered large CLI batch into the preamble pool's trailing THP buffer in original directory
// order, scans each unit's preamble while hot in L1D, and builds an O(N) first-seen exact-key bucket order
// (#6333). Returns false without opening any file if the batch has special inputs, duplicate .o stems, or
// falls outside [BUSTER_WF_BATCH_MIN_UNITS, BUSTER_WF_BATCH_MAX_UNITS]. If the 8 MiB source cap or a file
// read fails mid-way, keeps exact CLI order while still serving already-read units from memory.
BUSTER_WF_COLD_END BUSTER_MAYBE_UNUSED
static bool wf_batch_preread_cold(WfEngine* eng, uint32_t in_count, char* const* in_files, WfBatchPlan* out_plan)
{
    bool ready = false;
    WfPrePool* const pool = (in_count >= BUSTER_WF_BATCH_MIN_UNITS && in_count <= BUSTER_WF_BATCH_MAX_UNITS &&
                             eng->batch_large && eng->cli_include_count == 0u && wf_pre_pool_active(eng))
                                ? wf_pre_pool_get_cold(eng)
                                : NULL;
    uint8_t* const base = wf_pre_pool_batch_buf(pool);
    if (base != NULL)
    {
        uint32_t ht_cap = 512u;
        while (ht_cap < in_count * 2u)
        {
            ht_cap <<= 1u;
        }
        const uint32_t ht_mask = ht_cap - 1u;
        uint32_t off = 0u;
        WfBatchUnit* const units = (WfBatchUnit*)(void*)(base + off);
        off += (uint32_t)sizeof(WfBatchUnit) * in_count;
        uint32_t* const order = (uint32_t*)(void*)(base + off);
        off += 4u * in_count;
        uint32_t* const next_unit = (uint32_t*)(void*)(base + off);
        off += 4u * in_count;
        uint32_t* const bucket_head = (uint32_t*)(void*)(base + off);
        off += 4u * in_count;
        uint32_t* const bucket_tail = (uint32_t*)(void*)(base + off);
        off += 4u * in_count;
        uint32_t* const ht = (uint32_t*)(void*)(base + off);
        off += 4u * ht_cap;
        off = (off + 63u) & ~63u;
        uint8_t* const bump = base + off;
        const uint32_t bump_cap = BUSTER_WF_BATCH_BUF_BYTES - off;

        // Pass 0: reject special inputs and duplicate .o basenames before opening any file, and note names like an output's.
        memset(ht, 0, (size_t)ht_cap * sizeof(uint32_t));
        bool paths_ok = true;
        bool like_output = false;
        for (uint32_t fi = 0u; fi < in_count && paths_ok; fi += 1u)
        {
            const char* const path = in_files[fi];
            if (wf_path_is_special_input(path))
            {
                paths_ok = false;
            }
            else
            {
                uint32_t slen = 0u;
                const char* const stem = wf_batch_out_stem(path, &slen);
                like_output = like_output || (stem[slen] == '\0' && wf_is_like_output(stem, slen));
                if (slen >= 1020u)
                {
                    paths_ok = false;
                }
                else
                {
                    const uint32_t h = wf_hash_long((const uint8_t*)stem, slen);
                    uint32_t slot = h & ht_mask;
                    while (ht[slot] != 0u)
                    {
                        const uint32_t prev = ht[slot] - 1u;
                        uint32_t plen = 0u;
                        const char* const pstem = wf_batch_out_stem(in_files[prev], &plen);
                        if (plen == slen && memcmp(pstem, stem, slen) == 0)
                        {
                            paths_ok = false;
                            break;
                        }
                        slot = (slot + 1u) & ht_mask;
                    }
                    if (paths_ok)
                    {
                        ht[slot] = fi + 1u;
                    }
                }
            }
        }

        if (paths_ok)
        {
            eng->in_doubt = like_output ? BUSTER_WF_IN_DOUBT : 0u;
            const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
            memset(ht, 0, (size_t)ht_cap * sizeof(uint32_t));
            uint8_t canon_tmp[BUSTER_WF_PRE_MAX_BLOCK];
            WfPreBounds bounds;
            uint32_t bump_used = 0u;
            uint32_t src_total = 0u;
            uint32_t bucket_count = 0u;
            uint32_t preread_count = 0u;
            bool complete = true;

            for (uint32_t fi = 0u; fi < in_count; fi += 1u)
            {
                const uint32_t rem_src = BUSTER_WF_BATCH_SRC_CAP - src_total;
                const uint32_t rem_bump = bump_cap - bump_used;
                const uint32_t max_read = rem_src < rem_bump ? rem_src : rem_bump;
                uint32_t sz = 0u;
                if (!wf_batch_read_one_cold(eng, in_files[fi], bump + bump_used, max_read, &sz))
                {
                    complete = false;
                    break;
                }
                const uint32_t src_off = bump_used;
                bump_used += sz;
                src_total += sz;

                const uint8_t* const s = bump + src_off;
                const uint32_t bom = wf_source_bom_len(s, sz);
                bool quoted = false;
                uint32_t blen = 0u;
                const uint32_t skip = wf_pre_block_scan_ex(eng, NULL, s + bom, (uint64_t)(sz - bom),
                                                           canon_tmp, &blen, &quoted, &bounds, NULL, NULL);
                const char* const path = in_files[fi];
                const char* const slash = quoted ? strrchr(path, '/') : NULL;
                const uint32_t dlen = slash != NULL ? (uint32_t)(slash - path) : 0u;

                WfBatchUnit* const u = &units[fi];
                u->key = 0u;
                u->src_off = src_off;
                u->src_len = sz;
                u->canon_off = 0u;
                u->lines_off = 0u;
                u->canon_len = 0u;
                u->skip = 0u;
                u->line_count = 0u;
                u->first_quoted = UINT16_MAX;
                u->dir_len = 0u;
                u->flags = BUSTER_WF_BU_HAS_SRC;
                u->pad = 0u;
                preread_count = fi + 1u;

                if (blen > 0u && bounds.count > 0u && dlen <= UINT16_MAX)
                {
                    const WfPreLine last = bounds.lines[bounds.count - 1u];
                    const uint64_t dir_key = dlen == 0u ? 0u : (uint64_t)wf_hash_long((const uint8_t*)path, dlen) * UINT64_C(0xc2b2ae3d27d4eb4f) + dlen;
                    const uint64_t key = (uint64_t)last.hash * UINT64_C(0x9e3779b97f4a7c15) ^ (dlen != 0u ? dir_key : 0u);
                    uint32_t slot = (uint32_t)(key ^ (key >> 32)) & ht_mask;
                    uint32_t bid = UINT32_MAX;
                    while (ht[slot] != 0u)
                    {
                        const uint32_t cand_b = ht[slot] - 1u;
                        const uint32_t rep = bucket_head[cand_b];
                        const WfBatchUnit* const ru = &units[rep];
                        if (ru->key == key && ru->canon_len == (uint16_t)blen && ru->dir_len == (uint16_t)dlen &&
                            memcmp(bump + ru->canon_off, canon_tmp, blen) == 0 &&
                            (dlen == 0u || memcmp(in_files[rep], path, dlen) == 0))
                        {
                            bid = cand_b;
                            break;
                        }
                        slot = (slot + 1u) & ht_mask;
                    }
#if !BUSTER_WF_CXX
                    const bool scan_valid = canon_tmp[0] == '#' && canon_tmp[1] == 'i';
#else
                    const bool scan_valid = false;
#endif
                    const uint32_t c_bytes = bid == UINT32_MAX ? blen : 0u;
                    const uint32_t l_off = (bump_used + c_bytes + 3u) & ~3u;
                    const uint32_t l_bytes = scan_valid ? bounds.count * (uint32_t)sizeof(WfPreLine) : 0u;
                    if (l_off + l_bytes > bump_cap)
                    {
                        complete = false;
                        break;
                    }
                    uint32_t canon_off = 0u;
                    if (bid == UINT32_MAX)
                    {
                        canon_off = bump_used;
                        memcpy(bump + canon_off, canon_tmp, blen);
                        bid = bucket_count++;
                        ht[slot] = bid + 1u;
                        bucket_head[bid] = fi;
                        bucket_tail[bid] = fi;
                    }
                    else
                    {
                        canon_off = units[bucket_head[bid]].canon_off;
                        next_unit[bucket_tail[bid]] = fi;
                        bucket_tail[bid] = fi;
                    }
                    next_unit[fi] = UINT32_MAX;
                    if (scan_valid)
                    {
                        memcpy(bump + l_off, bounds.lines, l_bytes);
                    }
                    bump_used = l_off + l_bytes;
                    u->key = key;
                    u->canon_off = canon_off;
                    u->lines_off = l_off;
                    u->canon_len = (uint16_t)blen;
                    u->skip = (uint16_t)skip;
                    u->line_count = (uint16_t)bounds.count;
                    u->first_quoted = bounds.first_quoted <= BUSTER_WF_PRE_MAX_BLOCK ? (uint16_t)bounds.first_quoted : UINT16_MAX;
                    u->dir_len = (uint16_t)dlen;
                    u->flags = (uint8_t)(BUSTER_WF_BU_HAS_SRC | (quoted ? BUSTER_WF_BU_QUOTED : 0u) |
                                         (scan_valid ? BUSTER_WF_BU_SCAN_VALID : 0u));
                }
                else
                {
                    const uint32_t bid = bucket_count++;
                    bucket_head[bid] = fi;
                    bucket_tail[bid] = fi;
                    next_unit[fi] = UINT32_MAX;
                }
            }

            if (complete)
            {
                uint32_t out = 0u;
                for (uint32_t b = 0u; b < bucket_count; b += 1u)
                {
                    for (uint32_t u = bucket_head[b]; u != UINT32_MAX; u = next_unit[u])
                    {
                        order[out++] = u;
                    }
                }
            }
            else
            {
                for (uint32_t i = 0u; i < in_count; i += 1u)
                {
                    order[i] = i;
                }
                for (uint32_t i = preread_count; i < in_count; i += 1u)
                {
                    units[i].flags = 0u;
                }
                eng->in_doubt |= BUSTER_WF_IN_LINKS_UNKNOWN;
            }
            out_plan->units = units;
            out_plan->order = order;
            out_plan->bump = bump;
            out_plan->count = in_count;
            out_plan->src_pop_hwm = 0u;
            ready = true;
            wf_perf_pop(eng, prev_stg);
        }
    }
    return ready;
}

BUSTER_WF_COLD_END BUSTER_MAYBE_UNUSED
static bool wf_batch_compile_unit_cold(WfEngine* eng, WfBatchPlan* plan, uint32_t fi, const char* path)
{
    const WfBatchUnit* const u = &plan->units[fi];
    bool ok = false;
    if ((u->flags & BUSTER_WF_BU_HAS_SRC) != 0u)
    {
        const uint64_t map_len = ((uint64_t)u->src_len + 4095u) & ~UINT64_C(4095);
        bool populate = false;
        if (eng->vfs_populate && map_len >= 8192u && map_len > (uint64_t)plan->src_pop_hwm)
        {
            populate = true;
            plan->src_pop_hwm = (uint32_t)map_len;
        }
        const bool scan_valid = (u->flags & BUSTER_WF_BU_SCAN_VALID) != 0u;
        const WfPreCachedScan pre = {
            .src = plan->bump + u->src_off,
            .canon = scan_valid ? (plan->bump + u->canon_off) : NULL,
            .lines = scan_valid ? (const WfPreLine*)(const void*)(plan->bump + u->lines_off) : NULL,
            .src_len = u->src_len,
            .first_quoted = u->first_quoted == UINT16_MAX ? UINT32_MAX : (uint32_t)u->first_quoted,
            .line_count = u->line_count,
            .canon_len = u->canon_len,
            .skip = u->skip,
            .populate = populate,
            .quoted = (u->flags & BUSTER_WF_BU_QUOTED) != 0u,
            .scan_valid = scan_valid,
        };
        ok = wf_compile_unit_pooled_ex(eng, path, false, &pre);
    }
    else
    {
        ok = wf_compile_unit_pooled(eng, path, false);
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_pre_pool_report(const WfEngine* eng, FILE* out)
{
    const WfPrePool* const pool = eng->pre_pool;
    if (pool != NULL)
    {
        fprintf(out,
                "preamble pool: restored=%u sticky=%u captured=%u refused=%u first_sight=%u no_block=%u full=%u stale=%u far_source=%u breaker_trips=%u entries=%u store=%llu bytes\n",
                pool->restored, pool->sticky_hits, pool->captured, pool->refused, pool->first_sight, pool->no_block, pool->full, pool->stale, pool->far_source,
                pool->breaker_trips, pool->entry_count, (unsigned long long)pool->store_used);
        for (uint32_t i = 0u; i < pool->reason_count; i += 1u)
        {
            fprintf(out, "  refused %u: %s\n", pool->reason_hits[i], pool->reasons[i]);
        }
    }
    else
    {
        fprintf(out, "preamble pool: off\n");
    }
}

// ---------------------------------------------------------------------------
// M0 Cold Instrumentation: Per-Stage Non-Multiplexed Perf, Census, and .wfr
// ---------------------------------------------------------------------------
#if BUSTER_WF_ENABLE_TRACE

BUSTER_WF_PRESERVE_COLD
static void wf_perf_switch_cold(WfEngine* eng, uint32_t new_stage)
{
    WfPerfStages* const ps = eng->perf_stages;
    if (!(ps == NULL || !ps->active || ps->fds[0] < 0))
    {
        uint64_t buf[3u + BUSTER_WF_PERF_MAX_EVENTS];
        const size_t want = (size_t)(3u + ps->num_events) * sizeof(uint64_t);
        const ssize_t got = read(ps->fds[0], buf, want);
        if ((size_t)got == want)
        {
            const uint32_t cur = ps->cur_stage;
            if (cur < WF_STG_COUNT)
            {
                ps->stage_enabled[cur] += buf[1] - ps->prev_enabled;
                ps->stage_running[cur] += buf[2] - ps->prev_running;
                for (uint32_t i = 0u; i < ps->num_events; i += 1u)
                {
                    ps->stage_val[cur][i] += buf[3u + i] - ps->prev_val[i];
                }
            }
            ps->prev_enabled = buf[1];
            ps->prev_running = buf[2];
            for (uint32_t i = 0u; i < ps->num_events; i += 1u)
            {
                ps->prev_val[i] = buf[3u + i];
            }
            ps->transitions += 1u;
        }
        ps->cur_stage = new_stage;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_bind_local_cold(WfEngine* eng, uint64_t prev, uint64_t nb)
{
    if (eng->census != NULL)
    {
        eng->census->locals_total += 1u;
        if (prev != 0u)
        {
            eng->census->locals_shadow += 1u;
        }
        if (wf_bind_is_local_reg(nb))
        {
            eng->census->locals_home += 1u;
        }
        else if (wf_bind_is_local_stack(nb))
        {
            eng->census->locals_frame += 1u;
        }
    }
}

BUSTER_WF_COLD
static uint8_t wf_census_ty_cls_cold(WfEngine* eng, uint32_t ty)
{
    uint8_t result;
    const uint32_t base = wf_ty_strip_bitfield(ty);
    if ((base & BUSTER_WF_TY_PTR_MASK) != 0u || (base & BUSTER_WF_TY_ARRAY) != 0u)
    {
        result = WF_CTY_PTR;
    }
    else
    {
        if (wf_ty_is_vector(eng, base))
        {
            result = WF_CTY_VEC;
        }
        else
        {
            if (wf_ty_is_ldouble(base))
            {
                result = WF_CTY_LDOUBLE;
            }
            else
            {
                if (wf_ty_is_i128(base))
                {
                    result = WF_CTY_I128;
                }
                else
                {
                    if (wf_ty_is_float(base))
                    {
                        result = wf_ty_is_f64(base) ? WF_CTY_F64 : WF_CTY_F32;
                    }
                    else
                    {
                        if ((base & BUSTER_WF_TY_STRUCT) != 0u)
                        {
                            result = WF_CTY_STRUCT;
                        }
                        else
                        {
                            if ((base & BUSTER_WF_TY_VOID) != 0u)
                            {
                                result = WF_CTY_VOID_OTHER;
                            }
                            else
                            {
                                const uint32_t sz = base & 3u;
                                const uint32_t uns = (base & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;
                                result = (uint8_t)(sz * 2u + uns);
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint8_t wf_census_val_form_cold(WfVal v)
{
    uint8_t result;
    if (v == 0u)
    {
        result = WF_CFORM_NONE;
    }
    else
    {
        if (wf_val_is_imm(v))
        {
            result = WF_CFORM_IMM;
        }
        else
        {
            if (wf_val_is_stack(v))
            {
                result = WF_CFORM_FRAME;
            }
            else
            {
                if (wf_val_is_lval(v))
                {
                    result = WF_CFORM_MEM;
                }
                else
                {
                    const uint8_t r = wf_val_reg(v);
                    if (r == WF_REG_RBX || r >= WF_REG_R12)
                    {
                        result = WF_CFORM_HOME;
                    }
                    else
                    {
                        result = WF_CFORM_TEMP;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static bool wf_rec_grow_cold(void** ptr, uint32_t* cap, uint32_t need, size_t elem_sz)
{
    bool result;
    bool done = false;
    if (need <= *cap)
    {
        result = true;
    }
    else
    {
        uint32_t ncap = *cap != 0u ? *cap : 1024u;
        while (ncap < need)
        {
            if (ncap > UINT32_MAX / 2u)
            {
                result = false;
                done = true;
                break;
            }
            ncap *= 2u;
        }
        if (!done)
        {
            void* const np = realloc(*ptr, (size_t)ncap * elem_sz);
            if (np == NULL)
            {
                result = false;
            }
            else
            {
                *ptr = np;
                *cap = ncap;
                result = true;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static void wf_rec_destroy_cold(WfRecorder* rec)
{
    if (rec != NULL)
    {
        free(rec->syms);
        free(rec->structs);
        free(rec->fields);
        free(rec->types);
        free(rec->funcs);
        free(rec->toks);
        free(rec->events);
        free(rec->i64s);
        free(rec->f64s);
        memset(rec, 0, sizeof(*rec));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_event_cold(
    WfEngine* eng, uint8_t ev_kind, uint8_t op_tok, uint32_t res_ty,
    uint64_t lhs_val, uint64_t rhs_val, uint8_t flags, uint32_t tok_pos, uint32_t aux)
{
    const uint8_t rcls = wf_census_ty_cls_cold(eng, res_ty);
    const uint8_t lf = wf_census_val_form_cold(lhs_val);
    const uint8_t rf = wf_census_val_form_cold(rhs_val);
    const uint8_t lt = lhs_val != 0u ? wf_census_ty_cls_cold(eng, wf_val_type(lhs_val)) : WF_CTY_VOID_OTHER;
    const uint8_t rt = rhs_val != 0u ? wf_census_ty_cls_cold(eng, wf_val_type(rhs_val)) : WF_CTY_VOID_OTHER;

    if (eng->census != NULL)
    {
        WfCensus* const c = eng->census;
        c->rec_total += 1u;
        if ((flags & 1u) != 0u)
        {
            c->rec_cold += 1u;
        }
        if (ev_kind < WF_REV_COUNT)
        {
            c->rec_by_ev[ev_kind] += 1u;
        }
        if (op_tok < 160u)
        {
            c->rec_by_tok_op[op_tok] += 1u;
        }
        c->rec_by_forms[lf][rf] += 1u;
        c->rec_by_ty[rcls] += 1u;
        if (rcls == WF_CTY_I128 || lt == WF_CTY_I128 || rt == WF_CTY_I128)
        {
            c->idiom_i128 += 1u;
        }
        if (rcls == WF_CTY_LDOUBLE || lt == WF_CTY_LDOUBLE || rt == WF_CTY_LDOUBLE)
        {
            c->idiom_ldouble += 1u;
        }
        if (rcls == WF_CTY_VEC || lt == WF_CTY_VEC || rt == WF_CTY_VEC)
        {
            c->idiom_vec += 1u;
        }
        if (ev_kind == WF_REV_CALL)
        {
            c->call_by_arity[aux < 7u ? aux : 7u] += 1u;
            if ((flags & 4u) != 0u)
            {
                c->call_indirect += 1u;
            }
            else
            {
                c->call_direct += 1u;
            }
            if ((flags & 8u) != 0u)
            {
                c->call_sret += 1u;
            }
        }
        else if (ev_kind == WF_REV_MEMBER)
        {
            if (op_tok == WF_TOK_DOT)
            {
                c->memb_dot += 1u;
            }
            else
            {
                c->memb_arrow += 1u;
            }
            const int32_t moff = (int32_t)aux;
            if (moff == 0)
            {
                c->memb_off_zero += 1u;
            }
            else if (moff >= -128 && moff <= 127)
            {
                c->memb_off_disp8 += 1u;
            }
            else
            {
                c->memb_off_disp32 += 1u;
            }
        }
    }

    WfRecorder* const rec = eng->rec;
    if (rec != NULL && rec->in_func)
    {
        if (wf_rec_grow_cold((void**)&rec->events, &rec->ev_cap, rec->ev_count + 1u, sizeof(WfRecEvent)))
        {
            const uint32_t rel = tok_pos >= eng->cur_fn_body_start ? (tok_pos - eng->cur_fn_body_start) : 0u;
            rec->events[rec->ev_count++] = (WfRecEvent){
                .ev_kind = ev_kind,
                .op_tok = op_tok,
                .res_ty_cls = rcls,
                .lhs_form = lf,
                .rhs_form = rf,
                .lhs_ty_cls = lt,
                .rhs_ty_cls = rt,
                .flags = flags,
                .tok_rel = rel,
                .aux = aux,
            };
            if ((flags & 1u) != 0u)
            {
                rec->funcs[rec->cur_func_idx].flags |= 4u;
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_func_begin_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t ret_ty, uint32_t body_start, uint32_t body_end,
    uint32_t nparams, const uint32_t* param_ids, const uint32_t* param_tys, bool is_var, bool is_sret)
{
    WfRecorder* const rec = eng->rec;
    if (!(rec == NULL || body_end < body_start))
    {
        const uint32_t tcnt = body_end - body_start;
        if (wf_rec_grow_cold((void**)&rec->funcs, &rec->func_cap, rec->func_count + 1u, sizeof(WfRecFunc)))
        {
            if (wf_rec_grow_cold((void**)&rec->toks, &rec->tok_cap, rec->tok_count + tcnt, sizeof(WfRecTok)))
            {
                const WfTile* const tile = eng->tile;
                const uint32_t tstart = rec->tok_count;
                for (uint32_t i = 0u; i < tcnt; i += 1u)
                {
                    const uint32_t p = body_start + i;
                    rec->toks[tstart + i] = (WfRecTok){
                        .kind = tile->kind[p],
                        .tok_len = 0u,
                        .bdepth = tile->brace_depth[p],
                        .pdepth = tile->paren_depth[p],
                        .data = tile->data[p],
                    };
                }
                rec->tok_count = tstart + tcnt;

                const uint32_t fidx = rec->func_count++;
                WfRecFunc* const fn = &rec->funcs[fidx];
                memset(fn, 0, sizeof(*fn));
                fn->unit_id = rec->cur_unit;
                fn->fn_id = fn_id;
                fn->ret_ty = ret_ty;
                fn->tok_start = tstart;
                fn->tok_count = tcnt;
                fn->ev_start = rec->ev_count;
                fn->i64_base = rec->cur_i64_base;
                fn->f64_base = rec->cur_f64_base;
                fn->nparams = (uint16_t)(nparams < BUSTER_WF_MAX_PARAMS ? nparams : BUSTER_WF_MAX_PARAMS);
                fn->flags = (is_var ? 1u : 0u) | (is_sret ? 2u : 0u);
                for (uint32_t a = 0u; a < fn->nparams; a += 1u)
                {
                    fn->param_ids[a] = param_ids[a] & BUSTER_WF_PARAM_ID_MASK;
                    fn->param_tys[a] = param_tys[a];
                    fn->param_codes[a] = (uint16_t)(param_ids[a] >> BUSTER_WF_PARAM_CODE_SHIFT);
                }
                rec->cur_func_idx = fidx;
                rec->in_func = true;
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_func_end_cold(WfEngine* eng, uint32_t nlocals, uint32_t frame_size, uint32_t mop_delta)
{
    WfRecorder* const rec = eng->rec;
    if (!(rec == NULL || !rec->in_func))
    {
        WfRecFunc* const fn = &rec->funcs[rec->cur_func_idx];
        fn->ev_count = rec->ev_count - fn->ev_start;
        fn->mop_count = mop_delta;
        fn->frame_size = frame_size;
        fn->nlocals = (uint16_t)(nlocals < 65535u ? nlocals : 65535u);
        rec->in_func = false;
    }
}

BUSTER_WF_COLD
static void wf_rec_unit_finalize_cold(WfEngine* eng)
{
    WfRecorder* const rec = eng->rec;
    if (rec != NULL)
    {
        const uint32_t uid = rec->cur_unit;
        if (eng->ident_count > rec->max_ident_id)
        {
            rec->max_ident_id = eng->ident_count;
        }

        // Append unit's i64 and f64 literal pools:
        if (eng->i64_count > 0u && wf_rec_grow_cold((void**)&rec->i64s, &rec->i64_cap, rec->i64_count + eng->i64_count, sizeof(int64_t)))
        {
            memcpy(rec->i64s + rec->i64_count, eng->i64_pool, (size_t)eng->i64_count * sizeof(int64_t));
            rec->i64_count += eng->i64_count;
        }
        if (eng->f64_count > 0u && wf_rec_grow_cold((void**)&rec->f64s, &rec->f64_cap, rec->f64_count + eng->f64_count, sizeof(double)))
        {
            memcpy(rec->f64s + rec->f64_count, eng->f64_pool, (size_t)eng->f64_count * sizeof(double));
            rec->f64_count += eng->f64_count;
        }

        // Append unit's file-scope bindings (globals, functions, typedefs, enum constants):
        for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
        {
            const WfBind b = eng->binds[id];
            if (b == 0u)
            {
                continue;
            }
            const uint8_t kind = (uint8_t)wf_bind_sym_kind(b);
            if (kind == WF_SYM_NONE)
            {
                continue;
            }
            if (!wf_rec_grow_cold((void**)&rec->syms, &rec->sym_cap, rec->sym_count + 1u, sizeof(WfRecSym)))
            {
                break;
            }
            const uint32_t ty = wf_val_type(b);
            const uint32_t sig = wf_bind_fn_call_sig(b);
            const uint32_t aux = kind == WF_SYM_FUNC ? (sig < BUSTER_WF_FUNC_NO_PARAMS_SIG ? sig : 0u) : eng->ident_sym_idx[id];
            const int64_t val = wf_bind_is_imm(b) ? (int64_t)wf_val_disp(b) : 0;
            rec->syms[rec->sym_count++] = (WfRecSym){
                .unit_id = uid,
                .ident_id = id,
                .ty = ty,
                .aux = aux,
                .val = val,
                .kind = kind,
                .code = wf_ident_code(eng, id),
            };
        }

        // Append unit's struct/union layouts and field lists:
        for (uint32_t sid = 1u; sid <= eng->struct_count; sid += 1u)
        {
            const WfStructInfo* const si = &eng->structs[sid];
            if (!wf_rec_grow_cold((void**)&rec->structs, &rec->struct_cap, rec->struct_count + 1u, sizeof(WfRecStruct)))
            {
                break;
            }
            const uint32_t fstart = rec->field_count;
            uint32_t fcnt = 0u;
            uint32_t fi = si->first_field;
            uint32_t guard = 0u;
            while (fi != 0u && fi < eng->struct_field_count && guard < 4096u)
            {
                const WfStructField* const sf = &eng->struct_fields[fi];
                if (!wf_rec_grow_cold((void**)&rec->fields, &rec->field_cap, rec->field_count + 1u, sizeof(WfRecField)))
                {
                    break;
                }
                rec->fields[rec->field_count++] = (WfRecField){
                    .ident_id = sf->field_id,
                    .byte_off = sf->byte_off,
                    .ty = sf->field_type,
                    .bf_pos = wf_ty_is_bitfield(sf->field_type) ? (uint8_t)sf->bf_meta : 0u,
                    .bf_width = (uint8_t)((sf->bf_meta >> 8) & 0xffu),
                    .code = (uint16_t)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT),
                };
                fcnt += 1u;
                fi = sf->next_field;
                guard += 1u;
            }
            rec->structs[rec->struct_count++] = (WfRecStruct){
                .unit_id = uid,
                .sid = sid,
                .size = si->size,
                .align = si->align,
                .first_field = fstart,
                .field_count = fcnt,
                .is_union = 0u,
                .is_vector = si->is_vector ? 1u : 0u,
                .pad = 0u,
            };
        }
        // And the unit's types that have rows, which the codes above number:
        const uint32_t nt = eng->type_row_count;
        if (nt != 0u && wf_rec_grow_cold((void**)&rec->types, &rec->type_cap, rec->type_count + nt, sizeof(WfRecType)))
        {
            for (uint32_t n = 1u; n <= nt; n += 1u)
            {
                rec->types[rec->type_count++] = (WfRecType){
                    .unit_id = uid,
                    .number = n,
                    .row = eng->types->slots[n].row,
                    .enum_word = eng->types->slots[n].row.kind == WF_ROW_ENUM ? eng->types->slots[n].info.word : 0u,
                };
            }
        }
        rec->cur_unit += 1u;
    }
}

BUSTER_WF_COLD
static bool wf_rec_write_all_cold(int fd, const void* buf, size_t nbytes)
{
    bool result;
    bool done = false;
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0u;
    while (sent < nbytes)
    {
        const ssize_t w = write(fd, p + sent, nbytes - sent);
        if (w <= 0)
        {
            result = false;
            done = true;
            break;
        }
        sent += (size_t)w;
    }
    if (!done)
    {
        result = true;
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_rec_write_file_cold(const WfRecorder* rec, const char* path)
{
    bool result;
    if (rec == NULL || path == NULL)
    {
        result = false;
    }
    else
    {
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
        {
            result = false;
        }
        else
        {
            const WfRecFileHeader hdr = {
                .magic = BUSTER_WF_REC_MAGIC,
                .version = BUSTER_WF_REC_VERSION,
                .n_units = rec->cur_unit,
                .n_funcs = rec->func_count,
                .n_syms = rec->sym_count,
                .n_structs = rec->struct_count,
                .n_fields = rec->field_count,
                .n_toks = rec->tok_count,
                .n_events = rec->ev_count,
                .n_i64s = rec->i64_count,
                .n_f64s = rec->f64_count,
                .n_idents = rec->max_ident_id,
                .n_types = rec->type_count,
            };
            bool ok = wf_rec_write_all_cold(fd, &hdr, sizeof(hdr)) &&
                      wf_rec_write_all_cold(fd, rec->funcs, (size_t)rec->func_count * sizeof(WfRecFunc)) &&
                      wf_rec_write_all_cold(fd, rec->syms, (size_t)rec->sym_count * sizeof(WfRecSym)) &&
                      wf_rec_write_all_cold(fd, rec->structs, (size_t)rec->struct_count * sizeof(WfRecStruct)) &&
                      wf_rec_write_all_cold(fd, rec->fields, (size_t)rec->field_count * sizeof(WfRecField)) &&
                      wf_rec_write_all_cold(fd, rec->toks, (size_t)rec->tok_count * sizeof(WfRecTok)) &&
                      wf_rec_write_all_cold(fd, rec->events, (size_t)rec->ev_count * sizeof(WfRecEvent)) &&
                      wf_rec_write_all_cold(fd, rec->i64s, (size_t)rec->i64_count * sizeof(int64_t)) &&
                      wf_rec_write_all_cold(fd, rec->f64s, (size_t)rec->f64_count * sizeof(double)) &&
                      wf_rec_write_all_cold(fd, rec->types, (size_t)rec->type_count * sizeof(WfRecType));
            if (close(fd) != 0)
            {
                ok = false;
            }
            result = ok;
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_call_args_cold(WfEngine* eng, const uint32_t* arg_s, const uint32_t* arg_e, uint32_t nargs)
{
    WfCensus* const c = eng->census;
    if (c != NULL)
    {
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const uint32_t lim = nargs < BUSTER_WF_MAX_PARAMS ? nargs : BUSTER_WF_MAX_PARAMS;
        for (uint32_t a = 0u; a < lim; a += 1u)
        {
            const uint32_t as = arg_s[a];
            const uint32_t ae = arg_e[a];
            uint32_t form = WF_CFORM_TEMP;
            if (ae <= as)
            {
                form = WF_CFORM_NONE;
            }
            else if (ae == as + 1u)
            {
                const uint8_t k = kinds[as];
                if (k == WF_TOK_INT || k == WF_TOK_CHAR || k == WF_TOK_INT64 || k == WF_TOK_FLOAT)
                {
                    form = WF_CFORM_IMM;
                }
                else if (k == WF_TOK_STR)
                {
                    form = WF_CFORM_GLOBAL;
                }
                else if (k == WF_TOK_IDENT)
                {
                    const WfBind b = eng->binds[datas[as]];
                    if (wf_bind_is_local_reg(b))
                    {
                        form = WF_CFORM_HOME;
                    }
                    else if (wf_bind_is_local_stack(b))
                    {
                        form = WF_CFORM_FRAME;
                    }
                    else if (wf_bind_is_imm(b))
                    {
                        form = WF_CFORM_IMM;
                    }
                    else
                    {
                        form = WF_CFORM_GLOBAL;
                    }
                }
            }
            else if (ae == as + 3u && (kinds[as + 1u] == WF_TOK_ARROW || kinds[as + 1u] == WF_TOK_DOT))
            {
                form = WF_CFORM_MEM;
            }
            c->call_arg_forms[form] += 1u;
        }
    }
}

// #5521 M0.3 / #5535 review fix: Exact lowered-CFG acyclicity & Hecht-Ullman dominator-back-edge
// reducibility analyzer over emitted control-flow micro-ops (trace-only; excluded from buster-cc).
typedef struct WfCfgLblMap WfCfgLblMap;
struct WfCfgLblMap
{
    uint32_t lbl;
    uint32_t bb;
};

typedef struct WfCfgEdge WfCfgEdge;
struct WfCfgEdge
{
    uint32_t src;
    uint32_t dst;
};

typedef struct WfCfgLblPos WfCfgLblPos;
struct WfCfgLblPos
{
    uint32_t id;
    uint32_t pos;
};

typedef struct WfCfgGotoPos WfCfgGotoPos;
struct WfCfgGotoPos
{
    uint32_t target_id;
    uint32_t pos;
};

typedef struct WfCfgSummary WfCfgSummary;
struct WfCfgSummary
{
    uint32_t struct_loops;
    uint32_t fwd_gotos;
    uint32_t bwd_gotos;
    uint32_t computed_gotos;
    bool exact_acyclic;
    bool exact_irreducible;
    bool unresolved_ind;
    bool incomplete;
};

BUSTER_WF_PRESERVE_COLD
static void wf_census_push_cfg_ev_cold(WfCensus* c, uint8_t op, uint32_t lbl)
{
    if (c != NULL)
    {
        if (c->cfg_ev_count == c->cfg_ev_cap)
        {
            const uint32_t ncap = c->cfg_ev_cap != 0u ? (c->cfg_ev_cap * 2u) : 256u;
            if (ncap > c->cfg_ev_cap)
            {
                WfCfgEv* const nev = (WfCfgEv*)realloc(c->cfg_evs, (size_t)ncap * sizeof(WfCfgEv));
                if (nev != NULL)
                {
                    c->cfg_evs = nev;
                    c->cfg_ev_cap = ncap;
                }
                else
                {
                    c->cfg_oom = 1u;
                }
            }
            else
            {
                c->cfg_oom = 1u;
            }
        }
        if (c->cfg_ev_count < c->cfg_ev_cap)
        {
            c->cfg_evs[c->cfg_ev_count++] = (WfCfgEv){
                .lbl = lbl,
                .op = op,
                .pad = { 0u, 0u, 0u },
            };
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_drain_mops_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        const uint32_t start = c->cfg_mop_cursor;
        const uint32_t end = eng->mop_count;
        for (uint32_t i = start; i < end; i += 1u)
        {
            const uint64_t mop = eng->mops[i];
            const uint32_t flags = (uint32_t)((mop >> 20) & 0xffu);
            if ((flags & (BUSTER_WF_MOP_FLAG_RAW | BUSTER_WF_MOP_FLAG_BRANCH)) == (BUSTER_WF_MOP_FLAG_RAW | BUSTER_WF_MOP_FLAG_BRANCH))
            {
                // A jump-table entry (#5744) is an edge to its label, as the compare chain's `je` was.
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JCC, (uint32_t)(mop >> 32));
                c->cfg_had_non_label = 0u;
                continue;
            }
            if ((flags & BUSTER_WF_MOP_FLAG_RAW) != 0u)
            {
                c->cfg_had_non_label = 1u;
                continue;
            }
            const uint32_t op = (uint32_t)(mop & 0x3fu);
            const uint32_t hi = (uint32_t)(mop >> 32);
            if (op == WF_MOP_LABEL)
            {
                const uint8_t ev = c->cfg_had_non_label != 0u ? (uint8_t)WF_CFG_EV_LABEL_SPLIT : (uint8_t)WF_CFG_EV_LABEL_ALIAS;
                wf_census_push_cfg_ev_cold(c, ev, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_JMP_REL32)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JMP, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_JCC_REL32)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JCC, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_RET || op == WF_MOP_LEAVE_RET)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_RET, 0u);
                c->cfg_had_non_label = 0u;
            }
            else if (op != WF_MOP_NOP)
            {
                c->cfg_had_non_label = 1u;
            }
        }
        c->cfg_mop_cursor = end;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_note_ind_jmp_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        wf_census_drain_mops_cold(eng);
        wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_IND_JMP, 0u);
        c->cfg_had_non_label = 0u;
    }
}

// After a jump table (#5744): its entries were drained as conditional edges; the last one ends the dispatch as the
// chain's `jmp default` did, with no edge into the code after the table.
BUSTER_WF_PRESERVE_COLD
static void wf_census_note_switch_table_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        wf_census_drain_mops_cold(eng);
        if (c->cfg_ev_count != 0u && c->cfg_evs[c->cfg_ev_count - 1u].op == WF_CFG_EV_JCC)
        {
            c->cfg_evs[c->cfg_ev_count - 1u].op = (uint8_t)WF_CFG_EV_JMP;
        }
        c->cfg_had_non_label = 0u;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_release_cold(WfCensus* c)
{
    if (c != NULL)
    {
        free(c->cfg_evs);
        c->cfg_evs = NULL;
        c->cfg_ev_count = 0u;
        c->cfg_ev_cap = 0u;
    }
}

BUSTER_WF_COLD
static uint32_t wf_cfg_find_lbl_bb(const WfCfgLblMap* map, uint32_t n, uint32_t lbl)
{
    uint32_t found = UINT32_MAX;
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (map[mid].lbl < lbl)
        {
            lo = mid + 1u;
        }
        else if (map[mid].lbl > lbl)
        {
            hi = mid;
        }
        else
        {
            found = map[mid].bb;
            break;
        }
    }
    return found;
}

BUSTER_WF_COLD
static bool wf_cfg_dom_dominates(const uint32_t* idom, uint32_t dom, uint32_t node)
{
    uint32_t cur = node;
    while (cur > dom)
    {
        cur = idom[cur];
    }
    return cur == dom;
}

// Exact CFG analysis over actual lowered direct-branch control-flow events:
//   0. Functions with missing events/OOM or unresolved branch labels are reported as `incomplete` (never classified).
//      Functions with computed-goto indirect jumps (WF_CFG_EV_IND_JMP) are reported separately as `unresolved_indirect`
//      rather than fabricating conservative cross-edges across disjoint jump targets (#5536 review fix).
//   1. Builds basic blocks directly from WF_MOP_LABEL / JMP / JCC / RET events (zero token heuristics).
//   2. Computes reachability + Reverse Post-Order (RPO) from entry block 0 via iterative DFS (zero recursion).
//   3. Exact acyclicity via Kahn's topological sort over the reachable CFG.
//   4. Exact reducibility via iterative Cooper-Harvey-Kennedy immediate dominators + Hecht-Ullman theorem:
//      a reachable CFG is reducible iff deleting all dominator back-edges (u -> w where w dom u) yields a DAG.
BUSTER_WF_COLD
static void wf_census_analyze_lowered_cfg_cold(
    const WfCensus* c, bool* out_acyclic, bool* out_irreducible, bool* out_unresolved_ind, bool* out_incomplete)
{
    bool acyclic = false;
    bool irreducible = false;
    bool unresolved_ind = false;
    bool incomplete = false;
    if (c == NULL || c->cfg_oom != 0u)
    {
        incomplete = true;
    }
    else if (c->cfg_ev_count == 0u)
    {
        acyclic = true;
    }
    else
    {
        const uint32_t nev = c->cfg_ev_count;
        for (uint32_t i = 0u; i < nev; i += 1u)
        {
            if (c->cfg_evs[i].op == WF_CFG_EV_IND_JMP)
            {
                unresolved_ind = true;
                break;
            }
        }
        if (!unresolved_ind)
        {
            const uint32_t cap = nev + 1u;
            WfCfgLblMap* const lbl_map = (WfCfgLblMap*)malloc((size_t)cap * sizeof(WfCfgLblMap));
            WfCfgEdge* const fall_edges = (WfCfgEdge*)malloc((size_t)cap * sizeof(WfCfgEdge));
            WfCfgEdge* const br_edges = (WfCfgEdge*)malloc((size_t)cap * sizeof(WfCfgEdge));
            uint32_t nlbl = 0u;
            uint32_t nfall = 0u;
            uint32_t nbr = 0u;

            if (lbl_map == NULL || fall_edges == NULL || br_edges == NULL)
            {
                incomplete = true;
            }
            else
            {
                uint32_t nb = 1u;
                uint32_t cur = 0u;
                bool prev_was_term = false;
                bool at_empty_start = true;
                for (uint32_t i = 0u; i < nev; i += 1u)
                {
                    const WfCfgEv ev = c->cfg_evs[i];
                    if (ev.op == WF_CFG_EV_LABEL_ALIAS)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                            prev_was_term = false;
                            at_empty_start = true;
                        }
                        else if (!at_empty_start)
                        {
                            const uint32_t nxt = nb++;
                            fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                            cur = nxt;
                            at_empty_start = true;
                        }
                        lbl_map[nlbl++] = (WfCfgLblMap){ .lbl = ev.lbl, .bb = cur };
                    }
                    else if (ev.op == WF_CFG_EV_LABEL_SPLIT)
                    {
                        const uint32_t nxt = nb++;
                        if (!prev_was_term)
                        {
                            fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                        }
                        cur = nxt;
                        prev_was_term = false;
                        at_empty_start = true;
                        lbl_map[nlbl++] = (WfCfgLblMap){ .lbl = ev.lbl, .bb = cur };
                    }
                    else if (ev.op == WF_CFG_EV_JMP)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        br_edges[nbr++] = (WfCfgEdge){ .src = cur, .dst = ev.lbl };
                        prev_was_term = true;
                        at_empty_start = false;
                    }
                    else if (ev.op == WF_CFG_EV_JCC)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        br_edges[nbr++] = (WfCfgEdge){ .src = cur, .dst = ev.lbl };
                        const uint32_t nxt = nb++;
                        fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                        cur = nxt;
                        prev_was_term = false;
                        at_empty_start = true;
                    }
                    else if (ev.op == WF_CFG_EV_RET)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        prev_was_term = true;
                        at_empty_start = false;
                    }
                }

                // Shell-sort label map by label ID for O(log nlbl) resolution.
                for (uint32_t gap = nlbl >> 1; gap > 0u; gap >>= 1)
                {
                    for (uint32_t i = gap; i < nlbl; i += 1u)
                    {
                        const WfCfgLblMap tmp = lbl_map[i];
                        uint32_t j = i;
                        while (j >= gap && lbl_map[j - gap].lbl > tmp.lbl)
                        {
                            lbl_map[j] = lbl_map[j - gap];
                            j -= gap;
                        }
                        lbl_map[j] = tmp;
                    }
                }

                // Resolve direct-branch target blocks and count degrees.
                uint32_t* const deg = (uint32_t*)calloc(nb + 1u, sizeof(uint32_t));
                uint32_t* const br_dst_bb = (uint32_t*)malloc((size_t)(nbr > 0u ? nbr : 1u) * sizeof(uint32_t));
                if (deg == NULL || br_dst_bb == NULL)
                {
                    incomplete = true;
                }
                else
                {
                    uint32_t total_edges = 0u;
                    for (uint32_t i = 0u; i < nfall; i += 1u)
                    {
                        deg[fall_edges[i].src] += 1u;
                        total_edges += 1u;
                    }
                    for (uint32_t i = 0u; i < nbr; i += 1u)
                    {
                        const uint32_t dst = wf_cfg_find_lbl_bb(lbl_map, nlbl, br_edges[i].dst);
                        br_dst_bb[i] = dst;
                        if (dst < nb)
                        {
                            deg[br_edges[i].src] += 1u;
                            total_edges += 1u;
                        }
                        else
                        {
                            incomplete = true;
                        }
                    }

                    if (!incomplete)
                    {
                        uint32_t* const head = (uint32_t*)calloc(nb + 1u, sizeof(uint32_t));
                        uint32_t* const to = (uint32_t*)malloc((size_t)(total_edges > 0u ? total_edges : 1u) * sizeof(uint32_t));
                        uint32_t* const fill = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                        if (head == NULL || to == NULL || fill == NULL)
                        {
                            incomplete = true;
                        }
                        else
                        {
                            for (uint32_t u = 0u; u < nb; u += 1u)
                            {
                                head[u + 1u] = head[u] + deg[u];
                            }
                            memcpy(fill, head, (size_t)nb * sizeof(uint32_t));
                            for (uint32_t i = 0u; i < nfall; i += 1u)
                            {
                                to[fill[fall_edges[i].src]++] = fall_edges[i].dst;
                            }
                            for (uint32_t i = 0u; i < nbr; i += 1u)
                            {
                                to[fill[br_edges[i].src]++] = br_dst_bb[i];
                            }

                            // Iterative DFS from entry 0 -> reachable set + Reverse Post-Order (RPO).
                            uint8_t* const vis = (uint8_t*)calloc(nb, 1u);
                            uint32_t* const dfs_u = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const dfs_e = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const po = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const rpo = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const rpo_id = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            if (vis == NULL || dfs_u == NULL || dfs_e == NULL || po == NULL || rpo == NULL || rpo_id == NULL)
                            {
                                incomplete = true;
                            }
                            else
                            {
                                for (uint32_t u = 0u; u < nb; u += 1u)
                                {
                                    rpo_id[u] = UINT32_MAX;
                                }
                                uint32_t dtop = 0u;
                                uint32_t nr = 0u;
                                vis[0] = 1u;
                                dfs_u[dtop] = 0u;
                                dfs_e[dtop] = head[0];
                                dtop += 1u;
                                while (dtop > 0u)
                                {
                                    const uint32_t u = dfs_u[dtop - 1u];
                                    const uint32_t e = dfs_e[dtop - 1u];
                                    if (e < head[u + 1u])
                                    {
                                        dfs_e[dtop - 1u] = e + 1u;
                                        const uint32_t w = to[e];
                                        if (vis[w] == 0u)
                                        {
                                            vis[w] = 1u;
                                            dfs_u[dtop] = w;
                                            dfs_e[dtop] = head[w];
                                            dtop += 1u;
                                        }
                                    }
                                    else
                                    {
                                        dtop -= 1u;
                                        po[nr++] = u;
                                    }
                                }
                                for (uint32_t i = 0u; i < nr; i += 1u)
                                {
                                    const uint32_t u = po[nr - 1u - i];
                                    rpo[i] = u;
                                    rpo_id[u] = i;
                                }

                                // Build reachable CSR graph in RPO index space (0 .. nr-1).
                                uint32_t* const rdeg = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                uint32_t* const pdeg = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                uint32_t* const indeg = (uint32_t*)calloc(nr, sizeof(uint32_t));
                                uint32_t* const q = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                if (rdeg == NULL || pdeg == NULL || indeg == NULL || q == NULL)
                                {
                                    incomplete = true;
                                }
                                else
                                {
                                    uint32_t nre = 0u;
                                    for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                    {
                                        const uint32_t u = rpo[iu];
                                        for (uint32_t e = head[u]; e < head[u + 1u]; e += 1u)
                                        {
                                            const uint32_t iw = rpo_id[to[e]];
                                            if (iw < nr)
                                            {
                                                rdeg[iu] += 1u;
                                                pdeg[iw] += 1u;
                                                indeg[iw] += 1u;
                                                nre += 1u;
                                            }
                                        }
                                    }
                                    uint32_t* const rhead = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                    uint32_t* const rto = (uint32_t*)malloc((size_t)(nre > 0u ? nre : 1u) * sizeof(uint32_t));
                                    uint32_t* const phead = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                    uint32_t* const pred = (uint32_t*)malloc((size_t)(nre > 0u ? nre : 1u) * sizeof(uint32_t));
                                    uint32_t* const rfill = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                    uint32_t* const pfill = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                    if (rhead == NULL || rto == NULL || phead == NULL || pred == NULL || rfill == NULL || pfill == NULL)
                                    {
                                        incomplete = true;
                                    }
                                    else
                                    {
                                        for (uint32_t i = 0u; i < nr; i += 1u)
                                        {
                                            rhead[i + 1u] = rhead[i] + rdeg[i];
                                            phead[i + 1u] = phead[i] + pdeg[i];
                                        }
                                        memcpy(rfill, rhead, (size_t)nr * sizeof(uint32_t));
                                        memcpy(pfill, phead, (size_t)nr * sizeof(uint32_t));
                                        for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                        {
                                            const uint32_t u = rpo[iu];
                                            for (uint32_t e = head[u]; e < head[u + 1u]; e += 1u)
                                            {
                                                const uint32_t iw = rpo_id[to[e]];
                                                if (iw < nr)
                                                {
                                                    rto[rfill[iu]++] = iw;
                                                    pred[pfill[iw]++] = iu;
                                                }
                                            }
                                        }

                                        // Exact acyclicity check via Kahn's topological sort over full reachable CFG.
                                        uint32_t qh = 0u;
                                        uint32_t qt = 0u;
                                        for (uint32_t i = 0u; i < nr; i += 1u)
                                        {
                                            if (indeg[i] == 0u)
                                            {
                                                q[qt++] = i;
                                            }
                                        }
                                        while (qh < qt)
                                        {
                                            const uint32_t iu = q[qh++];
                                            for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                            {
                                                const uint32_t iw = rto[e];
                                                indeg[iw] -= 1u;
                                                if (indeg[iw] == 0u)
                                                {
                                                    q[qt++] = iw;
                                                }
                                            }
                                        }
                                        acyclic = (qt == nr);

                                        // Exact reducibility check (Hecht & Ullman 1974): only cyclic CFGs can be irreducible.
                                        if (!acyclic)
                                        {
                                            uint32_t* const idom = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                            if (idom == NULL)
                                            {
                                                incomplete = true;
                                            }
                                            else
                                            {
                                                idom[0] = 0u;
                                                for (uint32_t i = 1u; i < nr; i += 1u)
                                                {
                                                    idom[i] = UINT32_MAX;
                                                }
                                                bool changed = true;
                                                while (changed)
                                                {
                                                    changed = false;
                                                    for (uint32_t b = 1u; b < nr; b += 1u)
                                                    {
                                                        uint32_t new_idom = UINT32_MAX;
                                                        for (uint32_t e = phead[b]; e < phead[b + 1u]; e += 1u)
                                                        {
                                                            const uint32_t p = pred[e];
                                                            if (idom[p] != UINT32_MAX)
                                                            {
                                                                if (new_idom == UINT32_MAX)
                                                                {
                                                                    new_idom = p;
                                                                }
                                                                else
                                                                {
                                                                    uint32_t f1 = p;
                                                                    uint32_t f2 = new_idom;
                                                                    while (f1 != f2)
                                                                    {
                                                                        while (f1 > f2)
                                                                        {
                                                                            f1 = idom[f1];
                                                                        }
                                                                        while (f2 > f1)
                                                                        {
                                                                            f2 = idom[f2];
                                                                        }
                                                                    }
                                                                    new_idom = f1;
                                                                }
                                                            }
                                                        }
                                                        if (new_idom != UINT32_MAX && idom[b] != new_idom)
                                                        {
                                                            idom[b] = new_idom;
                                                            changed = true;
                                                        }
                                                    }
                                                }
                                                // Delete all dominator back-edges (iu -> iw where iw dom iu); check remaining DAG.
                                                memset(indeg, 0, (size_t)nr * sizeof(uint32_t));
                                                for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                                {
                                                    for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                                    {
                                                        const uint32_t iw = rto[e];
                                                        if (!wf_cfg_dom_dominates(idom, iw, iu))
                                                        {
                                                            indeg[iw] += 1u;
                                                        }
                                                    }
                                                }
                                                qh = 0u;
                                                qt = 0u;
                                                for (uint32_t i = 0u; i < nr; i += 1u)
                                                {
                                                    if (indeg[i] == 0u)
                                                    {
                                                        q[qt++] = i;
                                                    }
                                                }
                                                while (qh < qt)
                                                {
                                                    const uint32_t iu = q[qh++];
                                                    for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                                    {
                                                        const uint32_t iw = rto[e];
                                                        if (!wf_cfg_dom_dominates(idom, iw, iu))
                                                        {
                                                            indeg[iw] -= 1u;
                                                            if (indeg[iw] == 0u)
                                                            {
                                                                q[qt++] = iw;
                                                            }
                                                        }
                                                    }
                                                }
                                                irreducible = (qt < nr);
                                                free(idom);
                                            }
                                        }
                                    }
                                    free(rhead);
                                    free(rto);
                                    free(phead);
                                    free(pred);
                                    free(rfill);
                                    free(pfill);
                                }
                                free(rdeg);
                                free(pdeg);
                                free(indeg);
                                free(q);
                            }
                            free(vis);
                            free(dfs_u);
                            free(dfs_e);
                            free(po);
                            free(rpo);
                            free(rpo_id);
                        }
                        free(head);
                        free(to);
                        free(fill);
                    }
                }
                free(deg);
                free(br_dst_bb);
            }
            free(lbl_map);
            free(fall_edges);
            free(br_edges);
        }
    }
    if (incomplete || unresolved_ind)
    {
        acyclic = false;
        irreducible = false;
    }
    *out_acyclic = acyclic;
    *out_irreducible = irreducible;
    *out_unresolved_ind = unresolved_ind;
    *out_incomplete = incomplete;
}

// Syntactic structured-loop and goto-direction summary counts paired with exact lowered-CFG acyclicity/irreducibility.
BUSTER_WF_COLD
static void wf_census_analyze_cfg_cold(
    const WfCensus* c, const WfTile* tile, uint32_t body_start, uint32_t body_end, WfCfgSummary* out)
{
    memset(out, 0, sizeof(*out));
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;

    uint32_t lbl_cap = 64u;
    uint32_t goto_cap = 64u;
    uint32_t nlbls = 0u;
    uint32_t ngotos = 0u;
    WfCfgLblPos* lbls = (WfCfgLblPos*)malloc((size_t)lbl_cap * sizeof(WfCfgLblPos));
    WfCfgGotoPos* gotos = (WfCfgGotoPos*)malloc((size_t)goto_cap * sizeof(WfCfgGotoPos));

    // Track `do` loops only to avoid double-counting the trailing `while (cond);`.
    uint8_t do_bdepths[128];
    uint8_t do_single[128];
    uint32_t ndo = 0u;
    bool stmt_start = true;
    bool syntax_oom = (lbls == NULL || gotos == NULL);

    if (!syntax_oom)
    {
        for (uint32_t i = body_start; i < body_end; i += 1u)
        {
            const uint8_t k = kinds[i];
            const uint8_t bd = bdepths[i];
            const uint8_t pd = pdepths[i];

            if (k == WF_TOK_RBRACE)
            {
                while (ndo > 0u && do_single[ndo - 1u] == 0u && bd < do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                    if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_KW_WHILE)
                    {
                        uint32_t q = i + 2u;
                        if (q < body_end && kinds[q] == WF_TOK_LPAREN)
                        {
                            const uint8_t target_pd = pdepths[q];
                            q += 1u;
                            while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == target_pd - 1u))
                            {
                                q += 1u;
                            }
                            if (q < body_end)
                            {
                                q += 1u;
                            }
                            if (q < body_end && kinds[q] == WF_TOK_SEMI)
                            {
                                i = q;
                            }
                        }
                    }
                }
                while (ndo > 0u && do_single[ndo - 1u] != 0u && bd <= do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                }
                stmt_start = true;
                continue;
            }

            if (stmt_start && k == WF_TOK_IDENT && i + 1u < body_end && kinds[i + 1u] == WF_TOK_COLON)
            {
                if (nlbls == lbl_cap)
                {
                    const uint32_t ncap = lbl_cap * 2u;
                    if (ncap > lbl_cap)
                    {
                        WfCfgLblPos* const nl = (WfCfgLblPos*)realloc(lbls, (size_t)ncap * sizeof(WfCfgLblPos));
                        if (nl != NULL)
                        {
                            lbls = nl;
                            lbl_cap = ncap;
                        }
                        else
                        {
                            syntax_oom = true;
                        }
                    }
                    else
                    {
                        syntax_oom = true;
                    }
                }
                if (nlbls < lbl_cap)
                {
                    lbls[nlbls++] = (WfCfgLblPos){ .id = datas[i], .pos = i };
                }
                i += 1u;
                stmt_start = true;
                continue;
            }

            if (k == WF_TOK_KW_FOR || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_DO)
            {
                out->struct_loops += 1u;
                if (k == WF_TOK_KW_DO)
                {
                    if (ndo < 128u && i + 1u < body_end)
                    {
                        const bool braced = (kinds[i + 1u] == WF_TOK_LBRACE);
                        do_bdepths[ndo] = braced ? bdepths[i + 1u] : bd;
                        do_single[ndo] = braced ? 0u : 1u;
                        ndo += 1u;
                    }
                }
                else if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_LPAREN)
                {
                    uint32_t q = i + 1u;
                    const uint8_t lp_pd = pdepths[q];
                    q += 1u;
                    while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == lp_pd - 1u))
                    {
                        q += 1u;
                    }
                    if (q < body_end)
                    {
                        i = q;
                    }
                }
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_IF && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LPAREN)
            {
                uint32_t q = i + 1u;
                const uint8_t lp_pd = pdepths[q];
                q += 1u;
                while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == lp_pd - 1u))
                {
                    q += 1u;
                }
                if (q < body_end)
                {
                    i = q;
                }
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_ELSE)
            {
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_GOTO)
            {
                if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_STAR)
                {
                    out->computed_gotos += 1u;
                }
                else if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_IDENT)
                {
                    if (ngotos == goto_cap)
                    {
                        const uint32_t ncap = goto_cap * 2u;
                        if (ncap > goto_cap)
                        {
                            WfCfgGotoPos* const ng = (WfCfgGotoPos*)realloc(gotos, (size_t)ncap * sizeof(WfCfgGotoPos));
                            if (ng != NULL)
                            {
                                gotos = ng;
                                goto_cap = ncap;
                            }
                            else
                            {
                                syntax_oom = true;
                            }
                        }
                        else
                        {
                            syntax_oom = true;
                        }
                    }
                    if (ngotos < goto_cap)
                    {
                        gotos[ngotos++] = (WfCfgGotoPos){ .target_id = datas[i + 1u], .pos = i };
                    }
                }
            }

            if (k == WF_TOK_SEMI && pd == 0u)
            {
                while (ndo > 0u && do_single[ndo - 1u] != 0u && bd <= do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                    if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_KW_WHILE)
                    {
                        uint32_t q = i + 2u;
                        if (q < body_end && kinds[q] == WF_TOK_LPAREN)
                        {
                            const uint8_t target_pd = pdepths[q];
                            q += 1u;
                            while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == target_pd - 1u))
                            {
                                q += 1u;
                            }
                            if (q < body_end)
                            {
                                q += 1u;
                            }
                            if (q < body_end && kinds[q] == WF_TOK_SEMI)
                            {
                                i = q;
                            }
                        }
                    }
                }
                stmt_start = true;
            }
            else if (k == WF_TOK_LBRACE || k == WF_TOK_COLON)
            {
                stmt_start = true;
            }
            else
            {
                stmt_start = false;
            }
        }

        for (uint32_t gi = 0u; gi < ngotos; gi += 1u)
        {
            for (uint32_t li = 0u; li < nlbls; li += 1u)
            {
                if (lbls[li].id == gotos[gi].target_id)
                {
                    if (lbls[li].pos < gotos[gi].pos)
                    {
                        out->bwd_gotos += 1u;
                    }
                    else
                    {
                        out->fwd_gotos += 1u;
                    }
                    break;
                }
            }
        }
    }
    free(lbls);
    free(gotos);
    wf_census_analyze_lowered_cfg_cold(c, &out->exact_acyclic, &out->exact_irreducible, &out->unresolved_ind, &out->incomplete);
    if (syntax_oom)
    {
        out->incomplete = true;
        out->exact_acyclic = false;
        out->exact_irreducible = false;
        out->unresolved_ind = false;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_func_scan_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t body_start, uint32_t body_end,
    uint32_t nlocals, uint32_t nparams, uint32_t mop_delta)
{
    WfCensus* const c = eng->census;
    if (!(c == NULL || body_end < body_start))
    {
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const uint8_t* const pdepths = tile->paren_depth;
        const uint32_t blen = body_end - body_start;

        c->funcs_total += 1u;
        c->toks_func_body += blen;
        c->params_total += nparams;
        c->fn_total_mops += mop_delta;

        WfCfgSummary cfg;
        wf_census_analyze_cfg_cold(c, tile, body_start, body_end, &cfg);
        const bool exact_cfg = !cfg.incomplete && !cfg.unresolved_ind;
        const bool irred = exact_cfg && cfg.exact_irreducible;
        const bool is_acyclic = exact_cfg && cfg.exact_acyclic;
        const uint64_t exp_calls = c->cur_fn_explicit_calls;
        const uint64_t imp_calls = c->cur_fn_implicit_calls;
        const bool is_leaf = (exp_calls == 0u && imp_calls == 0u);
        if (cfg.struct_loops > 0u)
        {
            c->fn_with_struct_loop += 1u;
        }
        if (cfg.fwd_gotos > 0u)
        {
            c->fn_with_fwd_goto += 1u;
        }
        if (cfg.bwd_gotos > 0u)
        {
            c->fn_with_bwd_goto += 1u;
            if (cfg.struct_loops == 0u)
            {
                c->fn_bwd_goto_no_struct_loop += 1u;
            }
        }
        if (cfg.computed_gotos > 0u)
        {
            c->fn_with_computed_goto += 1u;
        }
        if (cfg.incomplete)
        {
            c->fn_cfg_incomplete += 1u;
        }
        else if (cfg.unresolved_ind)
        {
            c->fn_cfg_unresolved_ind += 1u;
        }
        else
        {
            if (irred)
            {
                c->fn_irreducible_goto_duff += 1u;
            }
            if (is_acyclic)
            {
                c->fn_acyclic += 1u;
            }
        }
        if (is_leaf)
        {
            c->fn_leaf_true += 1u;
        }
        else if (exp_calls == 0u && imp_calls > 0u)
        {
            c->fn_leaf_explicit_only += 1u;
        }
        if (is_acyclic && is_leaf)
        {
            c->fn_acyclic_leaf += 1u;
        }
        if (c->fn_tsv_fp != NULL)
        {
            const uint8_t* const fn_str = wf_ident_ptr(eng, fn_id);
            const uint32_t fn_len = eng->ident_str_len[fn_id];
            const char* const unit = c->cur_unit_name != NULL ? c->cur_unit_name : "";
            const char* const cfg_status = cfg.incomplete ? "incomplete" : (cfg.unresolved_ind ? "unresolved_indirect" : "exact");
            const int irred_col = exact_cfg ? (irred ? 1 : 0) : -1;
            const int acyclic_col = exact_cfg ? (is_acyclic ? 1 : 0) : -1;
            fprintf((FILE*)c->fn_tsv_fp,
                    "%s\t%.*s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%llu\t%llu\t%u\t%s\n",
                    unit, (int)fn_len, (const char*)fn_str,
                    blen, nparams, nlocals, mop_delta,
                    cfg.struct_loops, cfg.fwd_gotos, cfg.bwd_gotos, cfg.computed_gotos,
                    irred_col, acyclic_col,
                    (unsigned long long)exp_calls, (unsigned long long)imp_calls,
                    is_leaf ? 1u : 0u, cfg_status);
        }

        uint32_t fb = 7u;
        if (blen <= 32u)
        {
            fb = 0u;
        }
        else if (blen <= 64u)
        {
            fb = 1u;
        }
        else if (blen <= 128u)
        {
            fb = 2u;
        }
        else if (blen <= 256u)
        {
            fb = 3u;
        }
        else if (blen <= 512u)
        {
            fb = 4u;
        }
        else if (blen <= 1024u)
        {
            fb = 5u;
        }
        else if (blen <= 4096u)
        {
            fb = 6u;
        }
        c->fn_len_hist[fb] += 1u;

        uint32_t lb = 7u;
        if (nlocals == 0u)
        {
            lb = 0u;
        }
        else if (nlocals <= 5u)
        {
            lb = 1u;
        }
        else if (nlocals <= 10u)
        {
            lb = 2u;
        }
        else if (nlocals <= 20u)
        {
            lb = 3u;
        }
        else if (nlocals <= 50u)
        {
            lb = 4u;
        }
        else if (nlocals <= 100u)
        {
            lb = 5u;
        }
        else if (nlocals <= 256u)
        {
            lb = 6u;
        }
        c->fn_locals_hist[lb] += 1u;

        // Scan body slices delimited by `;`, `{`, `}` (C1-V slice boundaries) and classify statements + idioms!
        uint32_t slice_start = body_start;
        for (uint32_t i = body_start; i < body_end; i += 1u)
        {
            const uint8_t k = kinds[i];
            if (k == WF_TOK_LPAREN && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LBRACE)
            {
                c->idiom_stmt_expr += 1u;
            }
            else if (k == WF_TOK_RPAREN && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LBRACE && i > body_start)
            {
                const uint8_t pk = kinds[slice_start];
                if (pk != WF_TOK_KW_IF && pk != WF_TOK_KW_WHILE && pk != WF_TOK_KW_FOR && pk != WF_TOK_KW_SWITCH)
                {
                    c->idiom_comp_lit += 1u;
                }
            }
            else if (k == WF_TOK_KW_SWITCH)
            {
                c->idiom_switch += 1u;
            }
            else if (k == WF_TOK_KW_GOTO)
            {
                c->idiom_goto += 1u;
                if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_STAR)
                {
                    c->idiom_computed_goto += 1u;
                }
            }
            else if (k == WF_TOK_KW_ASM)
            {
                c->idiom_inline_asm += 1u;
            }
            else if (k == WF_TOK_KW_BUILTIN_VA_ARG)
            {
                c->idiom_va_arg += 1u;
            }
            else if (k == WF_TOK_KW_STATIC || k == WF_TOK_KW_THREAD_LOCAL)
            {
                c->idiom_static_local += 1u;
            }
            else if (k == WF_TOK_KW_TYPEDEF || ((k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION || k == WF_TOK_KW_ENUM) &&
                                                i + 2u < body_end && (kinds[i + 1u] == WF_TOK_LBRACE || kinds[i + 2u] == WF_TOK_LBRACE)))
            {
                c->idiom_local_type += 1u;
            }
            else if (k >= WF_TOK_KW_ATOMIC_LOAD_N && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
            {
                c->idiom_atomic += 1u;
            }
            else if (k == WF_TOK_KW_CASE)
            {
                for (uint32_t q = i + 1u; q + 2u < body_end && kinds[q] != WF_TOK_COLON && q < i + 16u; q += 1u)
                {
                    if (kinds[q] == WF_TOK_DOT && kinds[q + 1u] == WF_TOK_DOT && kinds[q + 2u] == WF_TOK_DOT)
                    {
                        c->idiom_case_range += 1u;
                        break;
                    }
                }
            }

            const bool is_delim = (k == WF_TOK_SEMI && pdepths[i] == 0u) || k == WF_TOK_LBRACE || k == WF_TOK_RBRACE;
            if (is_delim)
            {
                const uint32_t slen = (i + 1u) - slice_start;
                if (slen > 0u)
                {
                    const uint8_t sk0 = kinds[slice_start];
                    uint32_t skind = WF_CSTMT_EXPR;
                    if (slen == 1u && sk0 == WF_TOK_SEMI)
                    {
                        skind = WF_CSTMT_EMPTY;
                    }
                    else if (sk0 == WF_TOK_LBRACE || sk0 == WF_TOK_RBRACE)
                    {
                        skind = WF_CSTMT_BLOCK;
                    }
                    else if (sk0 == WF_TOK_KW_IF)
                    {
                        skind = WF_CSTMT_IF;
                    }
                    else if (sk0 == WF_TOK_KW_ELSE)
                    {
                        skind = WF_CSTMT_ELSE;
                    }
                    else if (sk0 == WF_TOK_KW_WHILE)
                    {
                        skind = WF_CSTMT_WHILE;
                    }
                    else if (sk0 == WF_TOK_KW_FOR)
                    {
                        skind = WF_CSTMT_FOR;
                    }
                    else if (sk0 == WF_TOK_KW_DO)
                    {
                        skind = WF_CSTMT_DO;
                    }
                    else if (sk0 == WF_TOK_KW_SWITCH)
                    {
                        skind = WF_CSTMT_SWITCH;
                    }
                    else if (sk0 == WF_TOK_KW_CASE || sk0 == WF_TOK_KW_DEFAULT)
                    {
                        skind = WF_CSTMT_CASE;
                    }
                    else if (sk0 == WF_TOK_KW_RETURN)
                    {
                        skind = WF_CSTMT_RETURN;
                    }
                    else if (sk0 == WF_TOK_KW_BREAK)
                    {
                        skind = WF_CSTMT_BREAK;
                    }
                    else if (sk0 == WF_TOK_KW_CONTINUE)
                    {
                        skind = WF_CSTMT_CONTINUE;
                    }
                    else if (sk0 == WF_TOK_KW_GOTO)
                    {
                        skind = WF_CSTMT_GOTO;
                    }
                    else if (sk0 == WF_TOK_KW_ASM)
                    {
                        skind = WF_CSTMT_ASM;
                    }
                    else if (sk0 == WF_TOK_IDENT && slice_start + 1u < body_end && kinds[slice_start + 1u] == WF_TOK_COLON)
                    {
                        skind = WF_CSTMT_LABEL;
                    }
                    else if ((sk0 >= WF_TOK_KW_VOID && sk0 <= WF_TOK_KW_RESTRICT) ||
                             sk0 == WF_TOK_KW_BOOL || sk0 == WF_TOK_KW_FLOAT || sk0 == WF_TOK_KW_DOUBLE ||
                             sk0 == WF_TOK_KW_AUTO || sk0 == WF_TOK_KW_REGISTER || sk0 == WF_TOK_KW_INT128 || sk0 == WF_TOK_KW_FLOAT128 ||
                             sk0 == WF_TOK_KW_THREAD_LOCAL ||
                             (sk0 == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[slice_start]]) == WF_SYM_TYPEDEF))
                    {
                        skind = WF_CSTMT_DECL;
                    }
                    c->stmt_by_kind[skind] += 1u;
                    uint32_t sb = 7u;
                    if (slen <= 4u)
                    {
                        sb = 0u;
                    }
                    else if (slen <= 8u)
                    {
                        sb = 1u;
                    }
                    else if (slen <= 16u)
                    {
                        sb = 2u;
                    }
                    else if (slen <= 32u)
                    {
                        sb = 3u;
                    }
                    else if (slen <= 64u)
                    {
                        sb = 4u;
                    }
                    else if (slen <= 128u)
                    {
                        sb = 5u;
                    }
                    else if (slen <= 256u)
                    {
                        sb = 6u;
                    }
                    c->stmt_len_hist[sb] += 1u;
                    c->stmt_all_toks += slen;
                    if (slen <= 64u)
                    {
                        c->stmt_le64_count += 1u;
                        c->stmt_le64_toks += slen;
                    }
                }
                slice_start = i + 1u;
            }
        }
    }
}
#endif
